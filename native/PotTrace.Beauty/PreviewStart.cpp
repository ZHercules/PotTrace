// Called once by the optional PotPlayer extension.
// The listener owns all registrations and exits with its bound player.
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
bool regular(const fs::path& path, bool directory = false) {
    DWORD flags = GetFileAttributesW(path.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT)
        && bool(flags & FILE_ATTRIBUTE_DIRECTORY) == directory;
}

#ifndef POTTRACE_STUDIO
std::vector<wchar_t> environment(const fs::path& runtime) {
    // Supply the repo SDK to this WPF process only.
    const auto raw = GetEnvironmentStringsW();
    if (!raw) return {};
    struct Cleanup {
        LPWCH block;
        ~Cleanup() { FreeEnvironmentStringsW(block); }
    } cleanup{raw};
    std::vector<std::wstring> vars;
    for (auto p = raw; *p; p += wcslen(p) + 1) {
        if (_wcsnicmp(p, L"DOTNET_ROOT_X64=", 16) != 0) vars.emplace_back(p);
    }
    vars.push_back(L"DOTNET_ROOT_X64=" + runtime.wstring());
    std::sort(vars.begin(), vars.end(), [](const auto& a, const auto& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    std::vector<wchar_t> block;
    for (auto& v : vars) block.insert(block.end(), v.c_str(), v.c_str()+v.size()+1);
    block.push_back(0);
    return block;
}
#endif
}

extern "C" __declspec(dllexport) int WINAPI PotTrace_StartPreview() try {
    wchar_t buffer[32768]{};
    const DWORD size = GetModuleFileNameW(nullptr, buffer, ARRAYSIZE(buffer));
    if (!size || size >= ARRAYSIZE(buffer)) return 0;
    const fs::path exe(buffer);
    const auto player = exe.parent_path();
#ifdef POTTRACE_STUDIO
    const auto config = player / L"Extension/Playback/Statistics/pottrace-bridge.ini";
    if (exe.filename()!=L"PotPlayerMini64.exe" || !regular(config) ||
        !regular(player/L"PotTraceFace.addon64") ||
        GetPrivateProfileIntW(L"PotTrace",L"Studio",0,config.c_str())!=1) return 0;
    const auto collector=config.parent_path()/L"pottrace-collector.ini";
    if (!regular(collector)) return 0;
    GetPrivateProfileStringW(L"PotTrace",L"ProfileBackend",L"",buffer,ARRAYSIZE(buffer),collector.c_str());
    const bool registry=std::wstring_view(buffer)==L"Registry";
    bool ready = false;
    if (registry) {
        if (GetFileAttributesW((player/L"PotPlayerMini64.ini").c_str())!=INVALID_FILE_ATTRIBUTES) return 0;
        DWORD renderer=0,bytes=sizeof(renderer);
        ready = RegGetValueW(HKEY_CURRENT_USER,L"Software\\DAUM\\PotPlayerMini64\\Settings",L"VideoRen2",
                RRF_RT_REG_DWORD,nullptr,&renderer,&bytes)==ERROR_SUCCESS && renderer==15;
    } else {
        const auto ini=player/L"PotPlayerMini64.ini";
        if (!regular(ini)) return 0;
        GetPrivateProfileStringW(L"PotTrace",L"StudioRenderer",L"",buffer,ARRAYSIZE(buffer),config.c_str());
        const bool modern=std::wstring_view(buffer)==L"D3D11";
        ready = GetPrivateProfileIntW(L"Settings",L"VideoRen2",-1,ini.c_str())==(modern?15u:UINT_MAX);
    }
    const auto length=GetPrivateProfileStringW(L"PotTrace",L"HostPath",L"",buffer,ARRAYSIZE(buffer),config.c_str());
    if (!length || length>=ARRAYSIZE(buffer)-1) return 0;
    const fs::path host(buffer);
    const auto folder=host.parent_path();
    const auto program=folder/L"PotTrace.BeautyPreview.exe";
    if (!host.is_absolute() || host.filename()!=L"PotTrace.exe" || folder.parent_path().filename()!=L"versions" ||
        !regular(folder,true) || !regular(host) || !regular(program) || !regular(folder/L"PotTrace.BeautyPreview.dll")) return 0;
    // The extension starts the listener for guidance even without graphics.
    const auto graphics=config.parent_path()/L"ReShade64.dll";
    if (ready && regular(graphics) && !GetModuleHandleW(graphics.c_str()))
        LoadLibraryExW(graphics.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    std::wstring args=L"\"" + program.wstring() + L"\" --studio \"" + player.wstring()
        + L"\" --listen " + std::to_wstring(GetCurrentProcessId());
    wchar_t* environmentBlock=nullptr;
#else
    const auto out = player.parent_path().parent_path();
    if (exe.filename() != L"PotPlayerMini64.exe" || out.filename() != L"out" ||
        !player.parent_path().filename().wstring().starts_with(L"installed-collector-") ||
        !regular(player / L"PotPlayerMini64.ini")) return 0;
    const auto config = player / L"Extension/Playback/Statistics/pottrace-bridge.ini";
    if (!regular(config)) return 0;
    wchar_t channel[96]{};
    DWORD n = GetPrivateProfileStringW(L"PotTrace", L"Channel", L"", channel, ARRAYSIZE(channel), config.c_str());
    constexpr std::wstring_view prefix = L"beauty22859-";
    std::wstring_view name(channel, n);
    if (!name.starts_with(prefix) || n != prefix.size()+8) return 0;
    name.remove_prefix(prefix.size());
    if (name.find_first_not_of(L"0123456789abcdefghijklmnopqrstuvwxyz_") != name.npos) return 0;
    const auto folder = out / (L"beauty-manual-" + std::wstring(name)) / L"face-preview";
    const auto program = folder / L"PotTrace.BeautyPreview.exe";
    const auto runtime = out.parent_path() / L".tools/dotnet";
    for (const auto& path : {out,player.parent_path(),player,folder.parent_path(),folder})
        if (!regular(path, true)) return 0;
    if (!regular(program) || !regular(folder/L"PotTrace.BeautyPreview.dll") ||
        !regular(runtime/L"dotnet.exe")) return 0;
    auto env = environment(runtime);
    if (env.empty()) return 0;
    std::wstring args = L"\"" + program.wstring() + L"\" --test-copy \"" + player.wstring()
        + L"\" --listen " + std::to_wstring(GetCurrentProcessId());
    auto environmentBlock=env.data();
#endif
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), args.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, environmentBlock, folder.c_str(),
                        &startup, &process)) return 0;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 1;
} catch (...) { return 0; }
