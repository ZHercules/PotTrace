#pragma once
#include <windows.h>
#include <string>

namespace pottrace::mpv {
// No paths, pictures or face data. A stale panel cannot apply the previous
// film's edits to a new swapchain, even while the statistics host is paused.
struct Surface {
    volatile LONG current; // zero when idle, negative while paused
    volatile LONG bound;
    volatile LONG redraw;
    volatile LONG rendererReady;
    bool matches(LONG token) const noexcept {
        const auto active=current;
        return token>0 && rendererReady==1 && bound==token && (active==token || active==-token);
    }
};
struct SurfaceLink {
    HANDLE file{};
    Surface* view{};
    explicit SurfaceLink(bool create,bool potPlayer=false) {
        FILETIME t{},a{},b{},c{};
        if (!GetProcessTimes(GetCurrentProcess(),&t,&a,&b,&c)) return;
        const auto start=(ULONGLONG(t.dwHighDateTime)<<32)|t.dwLowDateTime;
        auto name=(potPlayer?L"Local\\PotTrace.PotPlayer.":L"Local\\PotTrace.Mpv.")+
                  std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(start);
        if (create) {
            file=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Surface),name.c_str());
            if (GetLastError()==ERROR_ALREADY_EXISTS) return;
        } else file=OpenFileMappingW(FILE_MAP_READ,FALSE,name.c_str());
        if (file) view=static_cast<Surface*>(MapViewOfFile(file,create?FILE_MAP_WRITE:FILE_MAP_READ,0,0,sizeof(Surface)));
        if (view && create && potPlayer) InterlockedExchange(&view->rendererReady,1);
    }
    SurfaceLink(const SurfaceLink&)=delete;
    ~SurfaceLink(){ if(view) UnmapViewOfFile(view); if(file) CloseHandle(file); }
};
}
