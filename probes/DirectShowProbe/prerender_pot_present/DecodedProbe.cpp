// Private graph feasibility check. No install entry points or file access.
#include <streams.h>
#include <dvdmedia.h>
#include <atomic>
#include <cstdint>
#include <new>
#include "DecodedQueue.h"

namespace {
constexpr GUID clsid = {0xbcef8fb6,0x31a0,0x46f4,{0xa9,0x4d,0x3b,0x0b,0xf2,0xe4,0xc3,0x93}};
constexpr int64_t unknown = INT64_MIN;
enum Event { Construct=1, Offer, Input, Output, RunGraph, PauseGraph, StopGraph, Segment,
             FlushBegin, FlushEnd, Sample, End, Destroy };
struct Row {
    int64_t event, instance, qpc, subtype, width, height, start, stop, stream, bytes, marker, flags;
};
struct Trace {
    LONG count, instances;
    Row rows[8192];
};
static_assert(sizeof(Trace) == 8 + 8192 * 96);

Trace* connectTrace() {
    wchar_t name[100]{};
    constexpr wchar_t prefix[] = L"Local\\PotTrace.PPProbe.";
    auto length = GetEnvironmentVariableW(L"POTTRACE_PP_GRAPH", name, 100);
    if (length != wcslen(prefix) + 32 || wcsncmp(name, prefix, wcslen(prefix))) return nullptr;
    HANDLE file = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
    if (!file) return nullptr;
    auto trace = static_cast<Trace*>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, sizeof(Trace)));
    CloseHandle(file);
    return trace;
}

bool planar(const CMediaType& type) {
    const auto& id = type.subtype;
    return id == MEDIASUBTYPE_NV12 || id == MEDIASUBTYPE_YV12 ||
           id == FOURCCMap(0x30323449) || id == MEDIASUBTYPE_IYUV;
}

const BITMAPINFOHEADER* format(const CMediaType& type) {
    if (!type.pbFormat) return nullptr;
    if (type.formattype == FORMAT_VideoInfo2 && type.cbFormat >= sizeof(VIDEOINFOHEADER2))
        return &reinterpret_cast<const VIDEOINFOHEADER2*>(type.pbFormat)->bmiHeader;
    if (type.formattype == FORMAT_VideoInfo && type.cbFormat >= sizeof(VIDEOINFOHEADER))
        return &reinterpret_cast<const VIDEOINFOHEADER*>(type.pbFormat)->bmiHeader;
    return nullptr;
}

int number(IMediaSample* sample, const CMediaType& type, int64_t bytes) {
    // Only the fixed, software-decoded test pattern has this marker.
    const auto h = format(type);
    if (!h || !planar(type) || h->biWidth != 640 || h->biHeight != 360 ||
        bytes < 640*360*3/2 || bytes > sample->GetSize()) return -1;
    BYTE* data = nullptr;
    if (sample->GetPointer(&data) != S_OK || !data) return -1;
    int n = 0;
    for (int bit=0; bit<12; ++bit) {
        int x = 8 + bit*16;
        auto a = data[8*640+x], b = data[24*640+x];
        if (a >= 180 && b <= 65) n |= 1 << bit;
        else if (a > 65 || b < 180) return -1;
    }
    return n;
}

class Probe final : public CTransInPlaceFilter {
    Trace* trace = connectTrace();
    decoded::Queue* queue = trace ? decoded::connect() : nullptr;
    HANDLE wake = queue ? decoded::event() : nullptr;
    LONG generation{};
    void invalidate() {
        auto id=InterlockedExchange(&generation,0);
        if (queue && id) InterlockedCompareExchange(&queue->generation,id+1,id);
    }
    LONG instance = trace ? InterlockedIncrement(&trace->instances) : 0;
    std::atomic<REFERENCE_TIME> offset{unknown};
    // Retain the first graph clock until teardown. A clock replacement
    // invalidates this measurement rather than racing an incoming sample.
    IReferenceClock* clock = nullptr;
    void log(Event event, const CMediaType* type=nullptr, int64_t start=unknown, int64_t stop=unknown,
             int64_t stream=unknown, int64_t bytes=0, int64_t marker=-1, int64_t flags=0) {
        if (!trace) return;
        auto slot = InterlockedIncrement(&trace->count) - 1;
        if (slot < 0 || slot >= 8192) return;
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        const auto h = type ? format(*type) : nullptr;
        trace->rows[slot] = {event, instance, counter.QuadPart, type ? type->subtype.Data1 : 0,
                            h ? h->biWidth : 0, h ? h->biHeight : 0, start, stop, stream, bytes, marker, flags};
    }
public:
    Probe(LPUNKNOWN outer, HRESULT* hr)
        : CTransInPlaceFilter(NAME("Private decoded probe"), outer, clsid, hr, false) { log(Construct); }
    ~Probe() override {
        log(Destroy);
        invalidate();
        if (queue) UnmapViewOfFile(queue);
        if (wake) CloseHandle(wake);
        if (clock) clock->Release();
        if (trace) UnmapViewOfFile(trace);
    }
    static CUnknown* WINAPI create(LPUNKNOWN outer, HRESULT* hr) {
        return new(std::nothrow) Probe(outer, hr);
    }
    HRESULT CheckInputType(const CMediaType* type) override {
        log(Offer, type);
        return trace && type && type->majortype == MEDIATYPE_Video && planar(*type)
            ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
    }
    HRESULT SetMediaType(PIN_DIRECTION direction, const CMediaType* type) override {
        auto hr = CTransInPlaceFilter::SetMediaType(direction, type);
        if (SUCCEEDED(hr)) log(direction == PINDIR_INPUT ? Input : Output, type);
        return hr;
    }
    HRESULT Transform(IMediaSample* sample) override {
        REFERENCE_TIME start{}, stop{}, stream=unknown;
        auto stamp = sample->GetTime(&start, &stop);
        auto base = offset.load();
        REFERENCE_TIME now{};
        if (base != unknown && clock && SUCCEEDED(clock->GetTime(&now))) stream = now-base;
        const auto& type = InputPin()->CurrentMediaType();
        auto bytes = sample->GetActualDataLength();
        if (queue && stamp==S_OK && start>=0 && stop>start && type.subtype==MEDIASUBTYPE_NV12 &&
            bytes==decoded::nvSize && bytes<=sample->GetSize() && sample->IsPreroll()!=S_OK) {
            const auto h=format(type);
            BYTE* data=nullptr;
            if (h && h->biWidth==decoded::width && h->biHeight==decoded::height &&
                sample->GetPointer(&data)==S_OK && data)
                queue->offer(decoded::load(generation),start,data,wake);
        }
        log(Sample, &type, SUCCEEDED(stamp) ? start : unknown, stamp == S_OK ? stop : unknown,
            stream, bytes, number(sample, type, bytes),
            (sample->IsDiscontinuity()==S_OK) | ((sample->IsPreroll()==S_OK) << 1));
        return S_OK;
    }
    STDMETHODIMP SetSyncSource(IReferenceClock* p) override {
        offset = unknown;
        return CTransInPlaceFilter::SetSyncSource(p);
    }
    STDMETHODIMP Run(REFERENCE_TIME start) override {
        IReferenceClock* current = nullptr;
        GetSyncSource(&current);
        bool usable = current && (!clock || current == clock);
        if (clock && current) current->Release();
        else if (current) clock = current;
        auto hr = CTransInPlaceFilter::Run(start);
        if (SUCCEEDED(hr) && usable) offset = start;
        log(RunGraph, nullptr, start);
        return hr;
    }
    STDMETHODIMP Pause() override { offset = unknown; log(PauseGraph); return CTransInPlaceFilter::Pause(); }
    STDMETHODIMP Stop() override { invalidate(); offset = unknown; log(StopGraph); return CTransInPlaceFilter::Stop(); }
    HRESULT NewSegment(REFERENCE_TIME start, REFERENCE_TIME stop, double rate) override {
        if (queue) InterlockedExchange(&generation,InterlockedIncrement(&queue->generation));
        log(Segment, nullptr, start, stop);
        return CTransInPlaceFilter::NewSegment(start, stop, rate);
    }
    HRESULT BeginFlush() override { invalidate(); log(FlushBegin); return CTransInPlaceFilter::BeginFlush(); }
    HRESULT EndFlush() override { log(FlushEnd); return CTransInPlaceFilter::EndFlush(); }
    HRESULT EndOfStream() override { log(End); return CTransInPlaceFilter::EndOfStream(); }
};
}

CFactoryTemplate g_Templates[] = {{L"Private decoded probe",&clsid,Probe::create,nullptr,nullptr}};
int g_cTemplates = 1;
extern "C" BOOL WINAPI DllEntryPoint(HINSTANCE,DWORD,LPVOID);
BOOL APIENTRY DllMain(HINSTANCE instance,DWORD reason,LPVOID reserved) {
    return DllEntryPoint(instance,reason,reserved);
}
