#include "StudioFeed.h"
#include "StudioBuffers.h"
#include <chrono>

namespace pottrace::studio {
namespace {
namespace queue = pottrace::beauty::potqueue;
using Microsoft::WRL::ComPtr;
enum Counter { Created, Offered, Accepted, Received, Enabled, Submitted, Queued, Peak, CounterCount };
std::atomic<uint64_t> counters[CounterCount]{};

// Optional in-memory harness counters. No samples, paths or timestamps.
// The harness owns the mapping and provisions its name before graph creation.
struct Diagnostics {
    enum Metric { Buffers = CounterCount, Requested, Matrix, Width, Height, Stride, Clocked, LeadMs, Size };
    LONG* view{};
    Diagnostics() {
        wchar_t key[34]{}, name[80]{};
        if (GetEnvironmentVariableW(L"POTTRACE_DRAW_COUNTERS", key, 34) != 32 ||
            wcsspn(key, L"0123456789abcdef") != 32) return;
        swprintf_s(name, L"Local\\PotTrace.StudioFeed.%s", key);
        if (auto file = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name)) {
            view = static_cast<LONG*>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, Size * sizeof(LONG)));
            CloseHandle(file);
        }
    }
    ~Diagnostics() { if (view) UnmapViewOfFile(view); }
    void increment(Counter i) const {
        ++counters[i];
        if (view) InterlockedIncrement(view + i);
    }
    void maximum(unsigned i, LONG value) const {
        if (!view) return;
        LONG current = InterlockedCompareExchange(view + i, 0, 0);
        while (value > current) {
            const LONG prior = InterlockedCompareExchange(view + i, value, current);
            if (prior == current) break;
            current = prior;
        }
    }
    void offered(Layout format, int depth, int64_t pts, int64_t stream) const {
        if (!view) return;
        maximum(Requested, depth);
        InterlockedExchange(view + Matrix, format.matrix);
        InterlockedExchange(view + Width, format.width);
        InterlockedExchange(view + Height, format.height);
        InterlockedExchange(view + Stride, format.stride);
        if (stream >= 0) {
            InterlockedIncrement(view + Clocked);
            maximum(LeadMs, LONG(std::clamp<int64_t>((pts - stream) / 10000, 0, 10000)));
        }
    }
};

// Resolve only an already loaded add-on. Hold a reference across each call
// pair so unloading or reloading the add-on cannot leave a stale function.
struct Addon {
    using Submit = int(*)(void*, const unsigned char*, unsigned, unsigned, unsigned, int,
                          int64_t, int64_t, int64_t) noexcept;
    HMODULE module{};
    Submit submit{};
    Addon() {
        if (GetModuleHandleExW(0, L"PotTraceFace.addon64", &module))
            submit = reinterpret_cast<Submit>(GetProcAddress(module, "PotTrace_StudioSampleV1"));
    }
    ~Addon() { if (module) FreeLibrary(module); }
};

// Preserve the stock trans-in-place negotiation and both peers' chosen
// allocator. An unsuccessful request cannot prevent ordinary playback.
class StudioInput final : public CTransInPlaceInputPin {
public:
    using CTransInPlaceInputPin::CTransInPlaceInputPin;
    unsigned original{},total{};
    STDMETHODIMP NotifyAllocator(IMemAllocator* pool, BOOL readOnly) override {
        CAutoLock pin(m_pLock);
        original=total=0;
        const auto& type = CurrentMediaType();
        // The first connection can be temporary. Expanding it too early
        // would impose a new minimum on a renderer that hasn't agreed yet.
        auto output = m_pTIPFilter->GetPin(1);
        if (pool && output && output->IsConnected() && IsStopped() && layout(type) && wantsBuffers()) {
            ALLOCATOR_PROPERTIES before{};
            if (increase(pool, type, before)) {
                auto hr = CTransInPlaceInputPin::NotifyAllocator(pool, readOnly);
                if (hr == S_OK) {
                    ALLOCATOR_PROPERTIES actual{};
                    if(SUCCEEDED(pool->GetProperties(&actual)) && actual.cBuffers>before.cBuffers &&
                       actual.cBuffers>46){
                        original=unsigned(before.cBuffers);
                        total=unsigned(actual.cBuffers);
                    }
                    return hr;
                }
                restore(pool, before);
            }
        }
        return CTransInPlaceInputPin::NotifyAllocator(pool, readOnly);
    }
};

class Feed final : public CTransInPlaceFilter {
    Diagnostics stats;
    Delivery delivery;
    ReserveSlots slots;
    std::mutex state;
    ComPtr<IReferenceClock> clock;
    PlaybackClock playbackClock;
    const void* graph{};
    REFERENCE_TIME base{noClock};
    Layout format{};
    bool active{}, flushing{}, unitRate{true}, opening{};

    REFERENCE_TIME streamTime() {
        REFERENCE_TIME now{};
        if (!clock || FAILED(clock->GetTime(&now)) || now<0) return noClock;
        if (base==noClock) return opening ? queue::awaitingRun : noClock;
        if (base<0 && now>INT64_MAX+base) return noClock;
        using namespace std::chrono;
        using Ticks = duration<int64_t, std::ratio<1,10000000>>;
        const auto prior = playbackClock.speed();
        playbackClock.observe(now, duration_cast<Ticks>(steady_clock::now().time_since_epoch()).count());
        if (prior != 1. || playbackClock.speed() != 1.)
            liveClock.update(graph, playbackClock.speed(), GetTickCount64());
        return now-base;
    }

    void close(bool flush=false) {
        if (!active) return;
        active = false;
        Addon addon;
        if (addon.submit) addon.submit(this, nullptr, flush?1:0, 0, 0, 0, 0, 0, noClock);
    }
    unsigned offer(IMediaSample* sample) {
        std::lock_guard guard(state);
        if (flushing) return 0;
        const auto& props = *InputPin()->SampleProps();
        if (props.dwStreamId != AM_STREAM_MEDIA) return 0;
        if (props.dwSampleFlags & AM_SAMPLE_TYPECHANGED) {
            auto next = props.pMediaType ? layout(*props.pMediaType) : Layout{};
            if (next != format) close();
            format = next;
        }
        if (props.dwSampleFlags & AM_SAMPLE_DATADISCONTINUITY) close();
        REFERENCE_TIME start{}, end{};
        if (!unitRate || !format.whole(props.dwTypeSpecificFlags) || (props.dwSampleFlags & AM_SAMPLE_PREROLL) ||
            sample->GetTime(&start, &end) != S_OK || start < 0 || end <= start ||
            end - start < 83333 || end - start > 666667) {
            close();
            return 0;
        }
        Addon addon;
        const auto stream = streamTime();
        if (!playbackClock.allowed() || !addon.submit || addon.submit(this, nullptr, format.width, 1, format.stride,
                                         format.matrix, start, end - start, stream) <= 0) {
            close();
            return 0;
        }
        stats.increment(Enabled);
        BYTE* data{};
        const auto bytes = sample->GetActualDataLength();
        const LONG size = sample->GetSize();
        if (bytes != static_cast<LONG>(format.bytes()) || bytes > size ||
            sample->GetPointer(&data) != S_OK || !data) {
            close();
            return 0;
        }
        active = true;
        stats.increment(Submitted);
        const int depth = addon.submit(this, data, format.width, format.height, format.stride,
                                       format.matrix, start, end - start, stream);
        stats.offered(format, depth, start, stream);
        if (depth <= 0) close();
        // Include allocator padding in the cap, even for oversized pools.
        namespace reserve = pottrace::beauty::potqueue;
        const auto fps = reserve::rate(end - start);
        const auto limit = std::min(reserve::graphDepth, unsigned(reserve::graphLimit(fps) / unsigned(size)));
        return stream < 0 || depth <= 0 ? 0u : std::min(unsigned(depth), limit);
    }
public:
    Feed(LPUNKNOWN outer, HRESULT* hr)
        : CTransInPlaceFilter(NAME("PotTrace Studio Feed"), outer, feedClass, hr, false) {
        stats.increment(Created);
    }
    ~Feed() override { delivery.stop(); close(); }
    CBasePin* GetPin(int index) override {
        if (!m_pInput) {
            HRESULT hr = S_OK;
            m_pInput = new StudioInput(NAME("Studio input"), this, &hr, L"Input");
        }
        return CTransInPlaceFilter::GetPin(index);
    }
    HRESULT CheckInputType(const CMediaType* type) override {
        stats.increment(Offered);
        // A dynamic change during playback must not break the existing graph.
        // Invalidate the layout in offer() and transparently pass it through.
        if (type && layout(*type)) {
            stats.increment(Accepted);
            return S_OK;
        }
        return type && type->majortype == MEDIATYPE_Video && !IsStopped()
            ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
    }
    HRESULT SetMediaType(PIN_DIRECTION direction, const CMediaType* type) override {
        const auto hr = CTransInPlaceFilter::SetMediaType(direction, type);
        if (SUCCEEDED(hr) && direction == PINDIR_INPUT) {
            std::lock_guard guard(state);
            close();
            format = type ? layout(*type) : Layout{};
        }
        return hr;
    }
    HRESULT Transform(IMediaSample*) override { return S_OK; }
    HRESULT Receive(IMediaSample* sample) override {
        stats.increment(Received);
        const auto depth = offer(sample);
        auto* input=static_cast<StudioInput*>(m_pInput);
        if(input->total){
            std::lock_guard guard(state);
            if(!flushing && !UsingDifferentAllocators())
                slots.adjust(InputPin()->PeekAllocator(),input->total,input->original,depth);
        }
        unsigned queued{};
        auto hr = delivery.submit(OutputPin()->ConnectedIMemInputPin(), sample,
                                  UsingDifferentAllocators() ? 0u : depth, queued);
        if (hr != S_OK) return hr;
        if (!queued) {
            hr = CTransInPlaceFilter::Receive(sample);
            delivery.delivered();
            return hr;
        }
        stats.increment(Queued);
        stats.maximum(Peak, queued);
        auto peak = counters[Peak].load();
        while (peak < queued && !counters[Peak].compare_exchange_weak(peak, queued)) {}
        return S_OK;
    }
    HRESULT StartStreaming() override {
        delivery.reset();
        ALLOCATOR_PROPERTIES props{};
        if (stats.view && InputPin()->PeekAllocator() &&
            SUCCEEDED(InputPin()->PeekAllocator()->GetProperties(&props)))
            stats.maximum(Diagnostics::Buffers, props.cBuffers);
        std::lock_guard guard(state);
        flushing = false;
        return S_OK;
    }
    STDMETHODIMP SetSyncSource(IReferenceClock* next) override {
        CAutoLock filter(m_pLock);
        auto hr = CTransInPlaceFilter::SetSyncSource(next);
        if (SUCCEEDED(hr)) {
            std::lock_guard guard(state);
            if (next != clock.Get()) {
                liveClock.update(graph, 1., 0);
                playbackClock = {};
                base = noClock;
                opening = false;
                clock = next;
                close();
            }
        }
        return hr;
    }
    STDMETHODIMP Run(REFERENCE_TIME start) override {
        CAutoLock filter(m_pLock);
        auto hr = CTransInPlaceFilter::Run(start);
        std::lock_guard guard(state);
        base = SUCCEEDED(hr) ? start : noClock;
        graph = m_pGraph;
        playbackClock.rebase();
        // The first samples can be offered in Pause, before Run publishes
        // the graph's origin. They were delivered directly to the renderer.
        // Supply only the time offset, never play those samples again.
        if (std::exchange(opening,false) && active && !flushing) {
            Addon addon;
            const auto offset=streamTime();
            if (offset==noClock || !addon.submit ||
                addon.submit(this,nullptr,0,queue::runNotice,0,0,0,0,offset)<=0) close();
        }
        return hr;
    }
    STDMETHODIMP Pause() override {
        CAutoLock filter(m_pLock);
        {
            std::lock_guard guard(state);
            base = noClock;
        }
        return CTransInPlaceFilter::Pause();
    }
    STDMETHODIMP Stop() override {
        CAutoLock filter(m_pLock);
        const bool busy = delivery.cancel();
        bool unblock;
        {
            std::lock_guard guard(state);
            unblock = busy && !flushing;
            flushing = true;
            slots.clear();
            base = noClock;
            liveClock.update(graph, 1., 0);
            graph = nullptr;
            opening = false;
            close();
        }
        // A paused renderer can be blocked in Receive. Wake it before
        // CTransformFilter::Stop synchronizes with our receive thread.
        if (unblock) CTransInPlaceFilter::BeginFlush();
        auto hr = CTransInPlaceFilter::Stop();
        delivery.stop();
        if (unblock) CTransInPlaceFilter::EndFlush();
        return hr;
    }
    HRESULT BeginFlush() override {
        delivery.cancel();
        {
            std::lock_guard guard(state);
            flushing = true;
            slots.clear();
            opening = false;
            close(true);
        }
        return CTransInPlaceFilter::BeginFlush();
    }
    HRESULT EndFlush() override {
        CAutoLock receive(&m_csReceive);
        delivery.reset();
        auto hr = CTransInPlaceFilter::EndFlush();
        std::lock_guard guard(state);
        flushing = FAILED(hr);
        return hr;
    }
    HRESULT NewSegment(REFERENCE_TIME start, REFERENCE_TIME stop, double rate) override {
        CAutoLock receive(&m_csReceive);
        {
            std::lock_guard guard(state);
            close();
            // The current presentation guard assumes unit-rate PTS.
            // Let the player own all scheduling for other rates.
            unitRate = rate == 1.0;
            playbackClock.rebase();
            opening = unitRate && base==noClock;
        }
        auto hr = delivery.drain();
        return hr == S_OK ? CTransInPlaceFilter::NewSegment(start, stop, rate) : hr;
    }
    HRESULT EndOfStream() override {
        // Leave the Studio tail alive for the renderer's remaining presents.
        auto hr = delivery.drain();
        return hr == S_OK ? CTransInPlaceFilter::EndOfStream() : hr;
    }
};
}

CUnknown* WINAPI create(LPUNKNOWN outer, HRESULT* hr) {
    try { return new Feed(outer, hr); }
    catch (...) { if (hr) *hr = E_OUTOFMEMORY; return nullptr; }
}

extern "C" __declspec(dllexport) void PotTrace_StudioFeedHealth(unsigned long long* out) noexcept {
    if (out) for (unsigned i = 0; i != CounterCount; ++i) out[i] = counters[i].load();
}
}
