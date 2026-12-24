#pragma once
#include "../../native/PotTrace.Bridge/include/MotionSource.h"
#include <stdexcept>

// Test the ABI consumed by the separately built Studio DLL. Locate the
// exports of the real player integration linked into this test process.
namespace motion_fixture {
using pottrace::motion::Clock;
using pottrace::motion::Source;
inline const Source& api(){
    auto entry=GetProcAddress(GetModuleHandleW(nullptr),"PotTrace_MotionSourceV2");
    auto table=entry?reinterpret_cast<const Source*(*)()>(entry)():nullptr;
    if(!table || table->size!=sizeof(Source) || !table->segment || !table->clock || !table->acquire)
        throw std::runtime_error("Missing Studio source API");
    return *table;
}
inline bool allowed(void*) noexcept{return true;}
inline double fps(LONG token){
    auto entry=GetProcAddress(GetModuleHandleW(nullptr),"PotTrace_MotionFpsV1");
    if(!entry)throw std::runtime_error("Missing Studio frame rate");
    return reinterpret_cast<double(*)(LONG) noexcept>(entry)(token);
}
}
