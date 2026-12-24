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
    if (fps>60 && available>240*reserve::MiB && wanted>15 &&
        SUCCEEDED(pool->GetProperties(&actual)) && same(actual,before))
        return increase(pool, type, before, 240*reserve::MiB);
    return false;
}
inline bool increase(IMemAllocator* pool, const AM_MEDIA_TYPE& type, ALLOCATOR_PROPERTIES& before) {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    return GlobalMemoryStatusEx(&memory) &&
        increase(pool,type,before,std::min(memory.ullAvailPhys,memory.ullAvailPageFile)/8);
}
}
