#pragma once
#include "StudioFeed.h"
#include "VideoRate.h"
#include "../../PotTrace.Beauty/PotReserve.h"
#include <filesystem>

namespace pottrace::studio {
// The Studio panel owns this single byte. The adjacent collector INI only
// supplies the directory. Never open the history policy or start its service.
inline bool wantsBuffers() noexcept try {
    HMODULE module{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&wantsBuffers), &module)) return false;
    std::wstring path(32768, L'\0');
    const auto n = GetModuleFileNameW(module, path.data(), DWORD(path.size()));
    if (!n || n >= path.size()) return false;
    const auto ini = std::filesystem::path(path.substr(0, n)).parent_path() / L"pottrace-collector.ini";
    auto len = GetPrivateProfileStringW(L"PotTrace", L"PolicyPath", L"", path.data(),
                                        DWORD(path.size()), ini.c_str());
    if (len < 4 || len >= path.size()-1 || path[1] != L':' || path[2] != L'\\') return false;
    auto file = std::filesystem::path(path.substr(0, len)).parent_path() / L"studio-prerender-v1.txt";
    HANDLE input = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (input == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    char value{};
    DWORD received{};
    const bool enabled = GetFileInformationByHandle(input, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        !info.nFileSizeHigh && info.nFileSizeLow == 1 &&
        ReadFile(input, &value, 1, &received, nullptr) && received == 1 && value == '1';
    CloseHandle(input);
    return enabled;
} catch (...) { return false; }

// Some renderers eagerly fill the entire negotiated pool even when
// Studio is off. Keep only the extra empty buffers idle until the worker
// asks for depth. Never inspect them or block waiting for a free buffer.
class ReserveSlots {
    using Sample=Microsoft::WRL::ComPtr<IMediaSample>;
    std::array<Sample,pottrace::beauty::potqueue::graphDepth> idle{};
    unsigned count{};
public:
    unsigned held() const {return count;}
    void clear(){while(count)idle[--count].Reset();}
    void adjust(IMemAllocator* pool,unsigned total,unsigned original,unsigned depth) {
        namespace reserve=pottrace::beauty::potqueue;
        const unsigned available=std::max({18u,original,std::min(depth,reserve::graphDepth)+reserve::graphSlots});
        const unsigned goal=pool && total>available?std::min(total-available,unsigned(idle.size())):0;
        while(count>goal)idle[--count].Reset();
        while(count<goal){
            Sample sample;
            if(pool->GetBuffer(&sample,nullptr,nullptr,AM_GBF_NOWAIT)!=S_OK || !sample)break;
            idle[count++]=std::move(sample);
        }
    }
};
inline bool same(const ALLOCATOR_PROPERTIES& a, const ALLOCATOR_PROPERTIES& b) {
    return a.cBuffers == b.cBuffers && a.cbBuffer == b.cbBuffer &&
           a.cbAlign == b.cbAlign && a.cbPrefix == b.cbPrefix;
}
inline void restore(IMemAllocator* pool, ALLOCATOR_PROPERTIES original) {
    ALLOCATOR_PROPERTIES now{};
    if (FAILED(pool->GetProperties(&now)) || !same(now, original))
        pool->SetProperties(&original, &now);
}
inline bool increase(IMemAllocator* pool, const AM_MEDIA_TYPE& type, ALLOCATOR_PROPERTIES& before,
                     uint64_t available) {
    auto format = layout(type);
    const auto hz = videoRate(type);
    if (!format || !hz || FAILED(pool->GetProperties(&before)) ||
        before.cBuffers <= 0 || before.cbBuffer < LONG(format.bytes()) ||
        before.cbAlign <= 0 || before.cbPrefix < 0) return false;
    namespace reserve = pottrace::beauty::potqueue;
    const auto fps = reserve::rate(int64_t(std::llround(10000000.0 / hz)));
    const auto budget = reserve::layout(format.width, format.height, fps, available);
    // Negotiate before Commit. Allow another 100 ms of headroom when
    // possible so a spike can grow the live target without a reconnect.
    const auto bytes = (uint64_t(before.cbBuffer) + before.cbPrefix + 65535) & ~65535ull;
    if (bytes > 2*format.bytes()) return false;
    const auto limit = std::min(reserve::graphLimit(fps), available) / bytes;
    const auto wanted = LONG(std::min<uint64_t>(limit, reserve::poolSlots(budget, fps)));
    if (!budget.goal || wanted <= before.cBuffers) return false;
    auto request = before;
    request.cBuffers = wanted;
    ALLOCATOR_PROPERTIES actual{};
    if (pool->SetProperties(&request, &actual) == S_OK && same(request, actual)) return true;
    restore(pool, before);
    // Some decoders reject a larger pool but accept the previous tier.
    // Re-fetch the allocator properties only after a complete restoration.
    if (budget.people && SUCCEEDED(pool->GetProperties(&actual)) && same(actual,before))
        return increase(pool,type,before,budget.requiredBytes()-1);
    constexpr auto fallback=240*reserve::MiB;
    if (fps>=45 && available>fallback &&
        reserve::poolSlots(reserve::layout(format.width,format.height,fps,fallback),fps)<unsigned(wanted) &&
        SUCCEEDED(pool->GetProperties(&actual)) && same(actual,before))
        return increase(pool,type,before,fallback);
    return false;
}
inline bool increase(IMemAllocator* pool, const AM_MEDIA_TYPE& type, ALLOCATOR_PROPERTIES& before) {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    return GlobalMemoryStatusEx(&memory) &&
        increase(pool,type,before,pottrace::beauty::potqueue::availableForReserve(memory.ullAvailPhys,memory.ullAvailPageFile));
}
}
