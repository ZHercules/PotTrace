#pragma once
#include "Recompose.h"

namespace pottrace::beauty::preview {
// A timed-out live request can release its writer before the detector
// signals completion. Only its matching receipt retires that work.
inline bool waitForFit(Channel& c,HANDLE event,LONG id,DWORD ms) {
    using namespace std::chrono;
    auto end=steady_clock::now()+milliseconds(ms);
    for(;;) {
        if(c.frame!=id)return false;
        if(InterlockedCompareExchange(&c.state,Busy,Busy)!=Busy)return c.done==id;
        const auto left=ceil<milliseconds>(end-steady_clock::now()).count();
        if(left<=0 || WaitForSingleObject(event,DWORD(left))!=WAIT_OBJECT_0)return false;
    }
}

// One optional neutral input, never a render result. The decoded writer
// and the detector own this slot exclusively while copying. Neither waits.
struct NextFit {
    LONG state;
    FitKey parent,next;
    unsigned char pixels[capacity*3];

    static bool adjacent(FitKey a,FitKey b) {
        return a.timeline<0 && a.timeline==b.timeline && a.view>0 && a.view<LONG_MAX &&
            b.view==a.view+1 && validSize(a.w,a.h) && a.w==b.w && a.h==b.h &&
            a.observed>0 && b.observed>a.observed &&
            b.observed-a.observed>=12 && b.observed-a.observed<=23;
    }
    bool offer(FitKey current,FitKey future,const unsigned char* rgb) {
        if(!rgb || !adjacent(current,future) || InterlockedCompareExchange(&state,Busy,Free)!=Free)return false;
        parent=current; next=future;
        memcpy(pixels,rgb,3*current.w*current.h);
        InterlockedExchange(&state,Ready);
        return true;
    }
    template<class Use>
    bool take(FitKey current,Use&& use) {
        if(InterlockedCompareExchange(&state,Busy,Ready)!=Ready)return false;
        struct Release {
            NextFit& slot;
            ~Release() {
                SecureZeroMemory(slot.pixels,sizeof(slot.pixels));
                InterlockedExchange(&slot.state,Free);
            }
        } release{*this};
        return parent==current && adjacent(current,next) && use(next,pixels);
    }
    void discard() {take({},[](FitKey,const unsigned char*){return false;});}
};
struct NextLink {
    Handle file{nullptr};
    NextFit* slot{};
    NextLink(const std::wstring& channel,LONG worker,bool host=false) {
        const auto id=channel+L".next."+std::to_wstring(worker);
        file.h=host?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(NextFit),id.c_str()):
            OpenFileMappingW(FILE_MAP_WRITE,FALSE,id.c_str());
        if(!file.h || (host && GetLastError()==ERROR_ALREADY_EXISTS))return;
        slot=static_cast<NextFit*>(MapViewOfFile(file.h,FILE_MAP_WRITE,0,0,sizeof(NextFit)));
    }
    ~NextLink(){if(slot)UnmapViewOfFile(slot);}
};
}
