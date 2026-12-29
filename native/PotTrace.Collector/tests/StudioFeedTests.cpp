#include "StudioFeed.h"
#include "StudioBuffers.h"
#include <fstream>
#include "StudioFeedFixture.h"
#include <cstdlib>
#include <cstdio>
#include <vector>

using namespace pottrace::studio;
using Microsoft::WRL::ComPtr;
#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "%d: %s\n", __LINE__, #test); std::quick_exit(1); } } while (false)

constexpr LONG width = 640, height = 360, bytes = width * height * 3 / 2;
constexpr REFERENCE_TIME interval = 166667;
CMediaType media() {
    CMediaType type;
    type.SetType(&MEDIATYPE_Video);
    type.SetSubtype(&MEDIASUBTYPE_NV12);
    type.SetFormatType(&FORMAT_VideoInfo2);
    type.SetSampleSize(bytes);
    VIDEOINFOHEADER2 header{};
    header.AvgTimePerFrame = interval;
    auto& bmp = header.bmiHeader;
    bmp.biSize = sizeof(bmp);
    bmp.biCompression = MEDIASUBTYPE_NV12.Data1;
    bmp.biWidth = width;
    bmp.biHeight = height;
    bmp.biBitCount = 12;
    bmp.biSizeImage = bytes;
    CHECK(type.SetFormat(reinterpret_cast<BYTE*>(&header), sizeof(header)));
    return type;
}
void formats() {
    auto type = media();
    auto& video = *reinterpret_cast<VIDEOINFOHEADER2*>(type.pbFormat);
    CHECK(layout(type).matrix == 6);
    video.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | (1 << 15);
    CHECK(layout(type).matrix == 1);
    video.dwControlFlags |= 15u << 27;
    CHECK(!layout(type));
    video.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | (1 << 12);
    CHECK(!layout(type));
    video.dwControlFlags = 0;
    video.dwInterlaceFlags = AMINTERLACE_IsInterlaced;
    CHECK(!layout(type));
    video.dwInterlaceFlags = 0x85;
    CHECK(layout(type).whole(AM_VIDEO_FLAG_WEAVE));
    CHECK(!layout(type).whole(0) && !layout(type).whole(AM_VIDEO_FLAG_WEAVE|AM_VIDEO_FLAG_REPEAT_FIELD));
    video.dwInterlaceFlags |= AMINTERLACE_1FieldPerSample;
    CHECK(!layout(type));
    video.dwInterlaceFlags = 0;
    video.AvgTimePerFrame = 83332;
    CHECK(!layout(type));
    video.AvgTimePerFrame = 666668;
    CHECK(!layout(type));
    video.AvgTimePerFrame = 83333;
    CHECK(layout(type));
    video.bmiHeader.biWidth = 641;
    CHECK(!layout(type));
    video.bmiHeader.biWidth = 672;
    video.bmiHeader.biSizeImage = 672 * height * 3 / 2;
    video.rcSource = {0, 0, width, height};
    auto fmt = layout(type);
    CHECK(fmt.width == width && fmt.stride == 672 && fmt.bytes() == video.bmiHeader.biSizeImage);
    video.bmiHeader.biHeight = 2160;
    CHECK(!layout(type));
    type.SetSubtype(&MEDIASUBTYPE_H264);
    CHECK(!layout(type));
}

struct Source final : CBaseOutputPin {
    using CBaseOutputPin::CBaseOutputPin;
    LONG requested{46};
    HRESULT CheckMediaType(const CMediaType*) override { return S_OK; }
    HRESULT DecideBufferSize(IMemAllocator* allocator, ALLOCATOR_PROPERTIES* request) override {
        request->cBuffers = requested;
        request->cbBuffer = bytes;
        ALLOCATOR_PROPERTIES actual{};
        return allocator->SetProperties(request, &actual);
    }
    LONG allocated() {
        ALLOCATOR_PROPERTIES props{};
        CHECK(m_pAllocator->GetProperties(&props) == S_OK);
        return props.cBuffers;
    }
    void verifyReleased() {
        CHECK(allocated() == requested);
        std::array<ComPtr<IMediaSample>, 46> buffers;
        for (auto& sample : buffers)
            CHECK(GetDeliveryBuffer(&sample, nullptr, nullptr, AM_GBF_NOWAIT) == S_OK);
    }
    HRESULT send(int index, LONG size = bytes) {
        ComPtr<IMediaSample> sample;
        auto available = GetDeliveryBuffer(&sample, nullptr, nullptr, AM_GBF_NOWAIT);
        if (available != S_OK)
            std::fprintf(stderr, "index %d, allocator %ld returned %08lx\n", index, allocated(), available);
        CHECK(available == S_OK);
        BYTE* data{};
        CHECK(sample->GetPointer(&data) == S_OK);
        *data = static_cast<BYTE>(index);
        REFERENCE_TIME begin = index * interval, end = begin + interval;
        CHECK(sample->SetTime(&begin, &end) == S_OK && sample->SetActualDataLength(size) == S_OK);
        CHECK(sample->SetSyncPoint(index % 2) == S_OK);
        LONGLONG first = index, last = index + 1;
        CHECK(sample->SetMediaTime(&first, &last) == S_OK);
        return Deliver(sample.Get());
    }
};

void allocator() {
    auto type = media();
    struct Limited final : CMemAllocator {
        using CMemAllocator::CMemAllocator;
        bool refuse{}, alter{};
        LONG maximum{LONG_MAX};
        unsigned attempts{};
        STDMETHODIMP SetProperties(ALLOCATOR_PROPERTIES* want, ALLOCATOR_PROPERTIES* got) override {
            if (want->cBuffers > 10) ++attempts;
            if ((refuse && want->cBuffers > 10) || want->cBuffers>maximum) return E_FAIL;
            auto value = *want;
            if (alter && want->cBuffers > 10) value.cbPrefix += 64;
            return CMemAllocator::SetProperties(&value, got);
        }
    };
    HRESULT hr = S_OK;
    ComPtr<Limited> pool = new Limited(NAME("Limited"), nullptr, &hr);
    CHECK(hr == S_OK);
    ALLOCATOR_PROPERTIES request{10, bytes, 64, 128}, current{}, original{};
    CHECK(pool->SetProperties(&request, &original) == S_OK);
    CHECK(increase(pool.Get(), type, original));
    CHECK(pool->GetProperties(&current) == S_OK && current.cBuffers == 246 &&
          current.cbAlign == 64 && current.cbPrefix == 128 && current.cbBuffer == bytes);
    restore(pool.Get(), original);
    // A decoder capped at the second tier must see each depth only once,
    // including when optional makeup tiles fill the first tier's headroom.
    pool->maximum=126;
    pool->attempts=0;
    CHECK(increase(pool.Get(),type,original,4096ull<<20));
    CHECK(pool->attempts==2 && pool->GetProperties(&current)==S_OK && current.cBuffers==126);
    restore(pool.Get(),original);
    pool->maximum=LONG_MAX;
    pool->refuse = true;
    CHECK(!increase(pool.Get(), type, original) && pool->GetProperties(&current) == S_OK && same(current, request));
    pool->refuse = false;
    pool->alter = true;
    CHECK(!increase(pool.Get(), type, original) && pool->GetProperties(&current) == S_OK && same(current, request));
    pool->alter = false;
    CHECK(pool->Commit() == S_OK);
    CHECK(!increase(pool.Get(), type, original) && pool->GetProperties(&current) == S_OK && same(current, request));
    CHECK(pool->Decommit() == S_OK);
    auto& video = *reinterpret_cast<VIDEOINFOHEADER2*>(type.pbFormat);
    video.AvgTimePerFrame = 83333;
    auto& bmp = video.bmiHeader;
    bmp.biWidth = 1920;
    bmp.biHeight = 1080;
    bmp.biSizeImage = 1920 * 1080 * 3 / 2;
    request.cbBuffer = LONG(bmp.biSizeImage);
    CHECK(pool->SetProperties(&request, &original) == S_OK);
    CHECK(increase(pool.Get(), type, original, 544ull<<20) && pool->GetProperties(&current) == S_OK &&
          current.cBuffers >= 36 && current.cBuffers * int64_t(current.cbBuffer) <= (120ll<<20));
    restore(pool.Get(),original);
    // At 240 MiB, 1080p120 has space for 14 buffers after reserving
    // 8 MiB for in-flight masks, including when falling back from 544 MiB.
    pool->maximum=20;
    CHECK(increase(pool.Get(), type, original, 544ull<<20) && pool->GetProperties(&current)==S_OK &&
          current.cBuffers==14 && current.cbPrefix==request.cbPrefix);
    restore(pool.Get(),original);
    pool->maximum=LONG_MAX;
    CHECK(increase(pool.Get(), type, original, 240ull<<20) && pool->GetProperties(&current)==S_OK &&
          current.cBuffers==14);
    restore(pool.Get(),original);
    CHECK(!increase(pool.Get(), type, original, 64ull<<20) && pool->GetProperties(&current)==S_OK &&
          same(current,request));
    video.AvgTimePerFrame = 166667;
    CHECK(increase(pool.Get(), type, original, 4096ull<<20) && pool->GetProperties(&current) == S_OK &&
          current.cBuffers == 246 && current.cBuffers * int64_t(current.cbBuffer) <= (800ll<<20));
    restore(pool.Get(),original);
    // Keep newly negotiated slots idle until the consumer explicitly
    // requests them. Never take any of the graph's original capacity.
    request.cBuffers=50;
    CHECK(pool->SetProperties(&request,&original)==S_OK && pool->Commit()==S_OK);
    ReserveSlots slots;
    slots.adjust(pool.Get(),50,12,0);
    CHECK(slots.held()==32);
    slots.adjust(pool.Get(),50,12,42);
    CHECK(slots.held()==5);
    slots.adjust(pool.Get(),50,12,243);
    CHECK(!slots.held());
    slots.adjust(pool.Get(),50,48,0);
    CHECK(slots.held()==2);
    slots.clear();
    CHECK(pool->Decommit()==S_OK);
    type = media();
    request = {10, 12 * 1024 * 1024, 64, 128};
    CHECK(pool->SetProperties(&request, &original) == S_OK);
    CHECK(!increase(pool.Get(), type, original) && pool->GetProperties(&current) == S_OK && same(current, request));
}
struct Sink final : CBaseInputPin {
    using CBaseInputPin::CBaseInputPin;
    std::vector<int> seen;
    HANDLE entered = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    HANDLE ready = CreateEvent(nullptr, TRUE, TRUE, nullptr);
    int eos{};
    bool reject{};
    STDMETHODIMP NotifyAllocator(IMemAllocator* allocator, BOOL readOnly) override {
        ALLOCATOR_PROPERTIES actual{};
        if (reject && SUCCEEDED(allocator->GetProperties(&actual)) && actual.cBuffers > 10)
            return VFW_E_BADALIGN;
        return CBaseInputPin::NotifyAllocator(allocator, readOnly);
    }
    ~Sink() override { CloseHandle(entered); CloseHandle(ready); }
    HRESULT CheckMediaType(const CMediaType*) override { return S_OK; }
    STDMETHODIMP Receive(IMediaSample* sample) override {
        SetEvent(entered);
        CHECK(WaitForSingleObject(ready, 4000) == WAIT_OBJECT_0);
        auto hr = CBaseInputPin::Receive(sample);
        if (hr != S_OK) return hr;
        REFERENCE_TIME begin{}, end{};
        BYTE* data{};
        CHECK(sample->GetTime(&begin, &end) == S_OK && sample->GetPointer(&data) == S_OK);
        CHECK(begin == (*data) * interval && end == begin + interval);
        CHECK(sample->IsSyncPoint() == ((*data % 2) ? S_OK : S_FALSE));
        LONGLONG first{}, last{};
        CHECK(sample->GetMediaTime(&first, &last) == S_OK && first == *data && last == first+1);
        seen.push_back(*data);
        return S_OK;
    }
    STDMETHODIMP BeginFlush() override {
        auto hr = CBaseInputPin::BeginFlush();
        SetEvent(ready);
        return hr;
    }
    STDMETHODIMP EndOfStream() override { ++eos; return S_OK; }
    void block() { ResetEvent(entered); ResetEvent(ready); }
};
template<typename Pin> struct Endpoint final : CBaseFilter {
    CCritSec lock;
    Pin pin;
    Endpoint(HRESULT* hr) : CBaseFilter(NAME("Endpoint"), nullptr, &lock, CLSID_NULL),
        pin(NAME("Pin"), this, &lock, hr, L"Pin") {}
    int GetPinCount() override { return 1; }
    CBasePin* GetPin(int index) override { return index == 0 ? &pin : nullptr; }
};

void negotiation(HMODULE module, LONG expected, bool reject = false) {
    auto factory = reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(module, "DllGetClassObject"));
    ComPtr<IClassFactory> cls;
    CHECK(factory(feedClass, IID_PPV_ARGS(&cls)) == S_OK);
    ComPtr<IBaseFilter> filter;
    CHECK(cls->CreateInstance(nullptr, IID_PPV_ARGS(&filter)) == S_OK);
    ComPtr<IPin> input, output;
    CHECK(filter->FindPin(L"In", &input) == S_OK && filter->FindPin(L"Out", &output) == S_OK);
    HRESULT hr = S_OK;
    ComPtr<Endpoint<Source>> source = new Endpoint<Source>(&hr);
    ComPtr<Endpoint<Sink>> sink = new Endpoint<Sink>(&hr);
    source->pin.requested = 10;
    sink->pin.reject = reject;
    ComPtr<IGraphBuilder> graph;
    CHECK(CoCreateInstance(CLSID_FilterGraphNoThread, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)) == S_OK);
    CHECK(graph->AddFilter(source.Get(), L"source") == S_OK && graph->AddFilter(filter.Get(), L"feed") == S_OK &&
          graph->AddFilter(sink.Get(), L"sink") == S_OK);
    auto type = media();
    CHECK(graph->ConnectDirect(&source->pin, input.Get(), &type) == S_OK);
    CHECK(graph->ConnectDirect(output.Get(), &sink->pin, &type) == S_OK);
    CHECK(source->pin.allocated() == expected);
}

void preferences(const wchar_t* binary) {
    namespace fs = std::filesystem;
    const auto directory = fs::absolute(L"test-feed-" + std::to_wstring(GetCurrentProcessId()));
    CHECK(fs::create_directory(directory));
    auto ini = directory / L"pottrace-collector.ini";
    auto file = directory / L"studio-prerender-v1.txt";
    const auto library = directory / L"Test.ax";
    CHECK(fs::copy_file(binary, library));
    HMODULE module = LoadLibraryW(library.c_str());
    CHECK(module);
    CHECK(WritePrivateProfileStringW(L"PotTrace", L"PolicyPath", (directory / L"absent.json").c_str(), ini.c_str()));
    negotiation(module, 10);
    std::ofstream(file, std::ios::binary) << "0";
    negotiation(module, 10);
    std::ofstream(file, std::ios::binary) << "1\\n";
    negotiation(module, 10);
    std::ofstream(file, std::ios::binary) << "1";
    negotiation(module, 246);
    negotiation(module, 10, true);
    CHECK(FreeLibrary(module));
    CHECK(fs::remove(file) && fs::remove(ini) && fs::remove(library) && fs::remove(directory));
}

void stream(HMODULE module, const wchar_t* addon) {
    wchar_t key[33]{}, name[80]{};
    swprintf_s(key, L"%032lx", GetCurrentProcessId());
    swprintf_s(name, L"Local\\PotTrace.StudioFeed.%s", key);
    CHECK(SetEnvironmentVariableW(L"POTTRACE_DRAW_COUNTERS", key));
    HANDLE file = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 64, name);
    auto meters = static_cast<LONG*>(MapViewOfFile(file, FILE_MAP_READ, 0, 0, 64));
    CHECK(meters);
    auto factory = reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(module, "DllGetClassObject"));
    auto health = reinterpret_cast<void(*)(uint64_t*)>(GetProcAddress(module, "PotTrace_StudioFeedHealth"));
    CHECK(factory && health);
    ComPtr<IClassFactory> cls;
    CHECK(factory(feedClass, IID_PPV_ARGS(&cls)) == S_OK);
    ComPtr<IBaseFilter> filter;
    CHECK(cls->CreateInstance(nullptr, IID_PPV_ARGS(&filter)) == S_OK);
    ComPtr<IPin> input, output;
    CHECK(filter->FindPin(L"In", &input) == S_OK && filter->FindPin(L"Out", &output) == S_OK);
    auto type = media();
    type.SetSubtype(&MEDIASUBTYPE_H264);
    CHECK(input->QueryAccept(&type) != S_OK);
    type.SetSubtype(&MEDIASUBTYPE_NV12);
    CHECK(input->QueryAccept(&type) == S_OK);
    HRESULT hr = S_OK;
    ComPtr<Endpoint<Source>> source = new Endpoint<Source>(&hr);
    ComPtr<Endpoint<Sink>> sink = new Endpoint<Sink>(&hr);
    CHECK(hr == S_OK);
    ComPtr<IGraphBuilder> graph;
    CHECK(CoCreateInstance(CLSID_FilterGraphNoThread, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)) == S_OK);
    CHECK(graph->AddFilter(source.Get(), L"source") == S_OK && graph->AddFilter(filter.Get(), L"feed") == S_OK &&
          graph->AddFilter(sink.Get(), L"sink") == S_OK);
    auto& src = source->pin;
    auto& dest = sink->pin;
    CHECK(graph->ConnectDirect(&src, input.Get(), &type) == S_OK);
    hr = graph->ConnectDirect(output.Get(), &dest, &type);
    if (FAILED(hr)) std::fprintf(stderr, "Output pin connection failed 0x%08lx\n", hr);
    CHECK(hr == S_OK);
    ComPtr<IReferenceClock> clock;
    CHECK(CoCreateInstance(CLSID_SystemClock, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&clock)) == S_OK);
    CHECK(filter->SetSyncSource(clock.Get()) == S_OK);
    CHECK(sink->Pause() == S_OK && filter->Pause() == S_OK && source->Pause() == S_OK);
    CHECK(src.DeliverNewSegment(0, 100000000, 1.0) == S_OK);
    CHECK(src.send(0) == S_OK && dest.seen.size() == 1);
    HMODULE fixture = LoadLibraryW(addon);
    CHECK(fixture);
    auto& stub = *reinterpret_cast<Fixture*(*)()>(GetProcAddress(fixture, "GetFixture"))();
    CHECK(src.send(1) == S_OK && stub.queries == 1 && !stub.frames && dest.seen.size() == 2);
    src.verifyReleased();
    stub.depth = 9;
    CHECK(src.send(2) == S_OK && stub.frames == 1 && stub.stream == noClock+1 && dest.seen.size() == 3);
    REFERENCE_TIME now{};
    CHECK(SUCCEEDED(clock->GetTime(&now)));
    CHECK(sink->Run(now) == S_OK && filter->Run(now) == S_OK && source->Run(now) == S_OK);
    CHECK(stub.starts==1 && stub.stream>=0);
    dest.block();
    for (int i = 3; i < 12; ++i) CHECK(src.send(i) == S_OK);
    CHECK(WaitForSingleObject(dest.entered, 2000) == WAIT_OBJECT_0);
    REFERENCE_TIME later{};
    CHECK(SUCCEEDED(clock->GetTime(&later)));
    CHECK(stub.frames == 10 && stub.pts == 11 * interval && stub.duration == interval &&
          stub.stream >= 0 && stub.stream <= later - now &&
          stub.marker == 11 && stub.width == width && stub.height == height &&
          stub.stride == width && stub.matrix == 6);
    SetEvent(dest.ready);
    stub.depth = 0;
    CHECK(src.send(12) == S_OK && stub.closes == 1 && dest.seen.size() == 13);
    src.verifyReleased();
    for (int i = 0; i < 13; ++i) CHECK(dest.seen[i] == i);
    stub.depth = 40;
    CHECK(src.send(13, bytes-1) == S_OK && stub.frames == 10);
    dest.block();
    for (int i = 14; i < 54; ++i) CHECK(src.send(i) == S_OK);
    CHECK(src.allocated() == 46);
    CHECK(WaitForSingleObject(dest.entered, 2000) == WAIT_OBJECT_0);
    // Exhaust the bounded queue with a stalled consumer, then flush with
    // the next producer inside Receive holding the base class receive lock.
    HRESULT blocked = S_OK;
    std::thread producing([&] { blocked = src.send(54); });
    auto deadline = GetTickCount64() + 2000;
    while (static_cast<volatile LONG*>(meters)[5] != 51 && GetTickCount64() < deadline) Sleep(1);
    ComPtr<IMediaSample> duringFlush;
    CHECK(src.GetDeliveryBuffer(&duringFlush, nullptr, nullptr, AM_GBF_NOWAIT) == S_OK);
    CHECK(meters[5] == 51 && src.DeliverBeginFlush() == S_OK);
    producing.join();
    CHECK(blocked == S_FALSE && src.Deliver(duringFlush.Get()) == S_FALSE && src.DeliverEndFlush() == S_OK);
    duringFlush.Reset();
    src.verifyReleased();
    CHECK(stub.closes == 2 && stub.flushes==1 && dest.seen.size() == 14);
    CHECK(src.DeliverNewSegment(40000000, 100000000, 1.0) == S_OK);
    for (int i = 0; i < 67; ++i) CHECK(src.send(i) == S_OK);
    CHECK(src.DeliverEndOfStream() == S_OK && dest.eos == 1 && dest.seen.size() == 81);
    src.verifyReleased();
    for (int i = 0; i < 67; ++i) CHECK(dest.seen[14+i] == i);
    CHECK(stub.closes == 2);
    CHECK(filter->Stop() == S_OK && stub.closes == 3 && stub.flushes==1);
    CHECK(filter->Run(now) == S_OK);
    CHECK(stub.starts==1);
    src.verifyReleased();
    auto queries = stub.queries;
    CHECK(src.DeliverNewSegment(0, 100000000, 2.0) == S_OK);
    CHECK(src.send(98) == S_OK && stub.queries == queries && dest.seen.back() == 98);
    CHECK(src.DeliverNewSegment(0, 100000000, 1.0) == S_OK);
    dest.block();
    CHECK(src.send(99) == S_OK && WaitForSingleObject(dest.entered, 2000) == WAIT_OBJECT_0);
    CHECK(filter->Pause() == S_OK && filter->Stop() == S_OK && stub.closes == 4);
    CHECK(filter->Pause() == S_OK);
    src.verifyReleased();
    stub.depth = 0;
    dest.block();
    std::thread passthrough([&] { blocked = src.send(100); });
    CHECK(WaitForSingleObject(dest.entered, 2000) == WAIT_OBJECT_0);
    CHECK(filter->Stop() == S_OK);
    passthrough.join();
    CHECK(blocked == S_FALSE);
    CHECK(source->Stop() == S_OK && sink->Stop() == S_OK);
    uint64_t stats[8]{};
    health(stats);
    CHECK(stats[0] == 1 && stats[7] == 40);
    for (unsigned i=0; i<8; ++i) CHECK(stats[i] == uint64_t(meters[i]));
    CHECK(meters[8] == 46 && meters[9] == 40 && meters[10] == 6 && meters[11] == width &&
          meters[12] == height && meters[13] == width && meters[14] > 0 && meters[15] > 0);
    CHECK(UnmapViewOfFile(meters) && CloseHandle(file));
    CHECK(FreeLibrary(fixture));
}

void clockRate() {
    // PotPlayer can change the graph clock without announcing a new rate.
    for (auto percent : {50, 90, 110, 150, 200}) {
        PlaybackClock clock;
        int64_t graph = 10000000, wall = 0;
        CHECK(clock.observe(graph, wall));
        auto advance = [&](int speed) {
            wall += 2000000;
            graph += 20000 * speed;
            return clock.observe(graph, wall);
        };
        CHECK(advance(100));
        CHECK(!advance(percent));
        CHECK(std::abs(clock.speed()-percent/100.) < .001);
        CHECK(!advance(percent));
        // Re-basing on a seek must not admit the first frame at the old speed.
        clock.rebase();
        CHECK(!clock.observe(graph, wall));
        CHECK(!advance(100));
        CHECK(!advance(percent));
        CHECK(!advance(100));
        CHECK(!advance(100));
        CHECK(!advance(100));
        CHECK(advance(100));
        CHECK(advance(101));
        CHECK(advance(99));
        CHECK(clock.speed() == 1);
    }
    // The audio clock can alternate between adjacent speeds. A 0.9x
    // stream must not alternate between 1x and 0.8x presentation budgets.
    PlaybackClock jitter;
    PlaybackClock coarse;
    CHECK(coarse.observe(0,0));
    // A 10 ms audio clock tick can straddle the boundary of a 150 ms
    // observation. Do not discard the whole pre-render buffer on jitter.
    CHECK(coarse.observe(1600000,1500000));
    CHECK(coarse.observe(3000000,3000000));
    CHECK(!coarse.observe(4350000,4500000));
    // Returning from an off-speed clock can land on alternating audio
    // tick boundaries. Four windows together establish the 1x cadence.
    for (int i=1;i<=4;++i)
        CHECK(coarse.observe(4350000+i*1500000+(i%2?100000:0),4500000+i*1500000)==(i==4));
    CHECK(coarse.speed()==1);
    CHECK(jitter.observe(0, 0));
    int64_t graph = 0;
    for (int i = 1; i <= 12; ++i) {
        graph += i % 2 ? 1600000 : 2000000;
        CHECK(!jitter.observe(graph, i * 2000000));
        if (i >= 4) CHECK(jitter.speed() == .9);
    }
    ClockHint hint;
    PlaybackClock uneven;
    CHECK(uneven.observe(0,0));
    CHECK(!uneven.observe(1600000,2000000));
    CHECK(!uneven.observe(3600000,4000000));
    CHECK(!uneven.observe(5600000,6000000));
    CHECK(!uneven.observe(7200000,8000000));
    int video{}, preview{};
    hint.update(&video, 2., 1000);
    CHECK(hint.read(&video, 1140) == 2.);
    CHECK(hint.read(&preview, 1140) == 1.);
    CHECK(hint.read(&video, 1600) == 1.);
    hint.update(&video, 1., 1600);
    CHECK(hint.read(&video, 1610) == 1.);
}

int wmain(int argc, wchar_t** argv) {
    CHECK(argc == 3 && SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    formats();
    clockRate();
    allocator();
    preferences(argv[1]);
    HMODULE module = LoadLibraryW(argv[1]);
    CHECK(module);
    stream(module, argv[2]);
    CHECK(FreeLibrary(module));
    CoUninitialize();
    std::puts("Studio NV12 layout, callback, delivery, flush, EOS and stop tests passed.");
}
