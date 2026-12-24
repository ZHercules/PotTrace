#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>

namespace pottrace::motion {
// Process-local API only. Never place this table, a HANDLE or a source name
// on a control mapping. Times are search hints, not proof of a displayed frame.
struct Clock {
    uint64_t segment{}, sampledAt{}; // GetTickCount64
    int64_t positionMs{};
    double rate{};
    bool paused{};
};
using Valid=bool (*)(void*) noexcept;
struct Source {
    uint32_t size;
    uint64_t (*segment)(LONG token) noexcept;
    bool (*clock)(LONG token, Clock* out) noexcept;
    HANDLE (*acquire)(LONG token, uint64_t segment, uint64_t authorization, Valid valid, void* ctx) noexcept;
};
using FrameRate=double (*)(LONG token) noexcept;
inline std::atomic<FrameRate> rates[2]{};
using GraphSegment=uint64_t (*)(LONG token) noexcept;
inline std::atomic<GraphSegment> graphSegmentReader{};
inline const Source* source(bool potPlayer) noexcept {
    static std::atomic<const Source*> cached[2]{};
    auto& slot=cached[potPlayer];
    if(auto table=slot.load())return table;
    // A Studio add-on can start before the player plugin. Never load a DLL
    // on its behalf. Retain only a compatible, already loaded provider.
    HMODULE module=nullptr;
    if(!GetModuleHandleExW(0,potPlayer?L"PotTrace.Bridge.dll":L"PotTrace.dll",&module))return nullptr;
    using GetSource=const Source*(*)() noexcept;
    auto entry=reinterpret_cast<GetSource>(GetProcAddress(module,"PotTrace_MotionSourceV2"));
    const auto table=entry?entry():nullptr;
    if(!table || table->size!=sizeof(Source) || !table->segment || !table->clock || !table->acquire){
        FreeLibrary(module);
        return nullptr;
    }
    // Optional on older providers. Resolve once along with the clock, never
    // query the player or inspect a media file to answer a presentation.
    rates[potPlayer].store(reinterpret_cast<FrameRate>(GetProcAddress(module,"PotTrace_MotionFpsV1")));
    if(potPlayer)graphSegmentReader.store(reinterpret_cast<GraphSegment>(GetProcAddress(module,"PotTrace_GraphSegmentV1")));
    const Source* empty=nullptr;
    if(!slot.compare_exchange_strong(empty,table))FreeLibrary(module);
    return slot.load();
}
inline double fps(bool potPlayer,LONG token) noexcept {
    if(token<=0 || !source(potPlayer))return 0;
    auto read=rates[potPlayer].load();
    return read?read(token):0;
}
inline uint64_t segment(bool potPlayer,LONG token) noexcept {
    auto api=source(potPlayer);
    return api?api->segment(token):0;
}
inline uint64_t graphSegment(LONG token) noexcept {
    auto api=source(true);
    if(!api || token<=0)return 0;
    auto read=graphSegmentReader.load();
    return read?read(token):api->segment(token);
}
inline bool clock(bool potPlayer,LONG token,Clock& out) noexcept {
    out={};
    auto api=source(potPlayer);
    return api && api->clock(token,&out);
}
}
