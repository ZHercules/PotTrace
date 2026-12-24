#pragma once
// Opt-in laboratory path. No handles to player files and no DirectShow samples
// or graphics resources survive the call that supplied them.
#include <windows.h>
#include <cstdint>
#include <string_view>

namespace decoded {
constexpr unsigned width=640, height=360, slots=16;
constexpr unsigned nvSize=width*height*3/2, rgbSize=width*height*4;
enum State : LONG { Empty, Filling, Pending, Rendering, Ready, Comparing };
inline LONG load(LONG& v) { return InterlockedCompareExchange(&v,0,0); }
inline LONG64 ticks() {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
struct Frame {
    LONG state, generation, serial, changed, command, stabilized, future, symmetric;
    LONG64 pts, finished, offered;
    BYTE nv12[nvSize], original[rgbSize], adjusted[rgbSize];
};
struct Receipt {
    LONG64 at, finished, pts;
    LONG generation, enabled, serial, reserve, changed, status;
};
struct Queue {
    LONG enabled, generation, stop, started, serial, submitted, overflow, rendered,
         errors, count, mode, pid, verified, rejected;
    Receipt rows[4096];
    Frame frames[slots];
    LONG presented,protect,healthy;

    // Only use the natural lead of the DirectShow graph. Below two
    // consecutive ready pictures spend the lead on producing output,
    // resuming symmetric lookahead gradually after sustained recovery.
    void observeReserve(LONG depth) {
        if(depth<2) {
            InterlockedExchange(&protect,1);
            healthy=0;
        } else if(depth>=4) {
            if(healthy<12 && ++healthy==12)InterlockedExchange(&protect,0);
        } else healthy=0;
    }

    bool canWait(const Frame& f) {
        const auto last=load(presented);
        return last>0 && f.serial-last>=(load(protect)?7:5) && f.serial-last<LONG(slots);
    }

    // Only the ordered consumer may inspect Pending samples. The producer
    // cannot recycle them until the worker has released them.
    Frame* successor(const Frame& f) {
        const auto n=unsigned(f.serial)+1;
        auto& g=frames[n%slots];
        if(load(g.state)!=Pending || unsigned(g.serial)!=n || g.command!=f.command ||
           g.generation!=f.generation || g.pts<=f.pts || uint64_t(g.pts)-uint64_t(f.pts)>700000)
            return nullptr;
        return &g;
    }

    // The filter never waits on the worker, even at end of stream or when
    // Studio is slow. Only copy the sample, never modify stream timing.
    void offer(LONG current, LONG64 pts, const BYTE* src,HANDLE wake) {
        auto command=load(enabled);
        if (!current || load(generation)!=current || !command) return;
        const LONG id=InterlockedIncrement(&serial);
        // A cold-start backlog would consume the first available model
        // results on frames that have already been presented unmodified.
        if (!load(started)) return;
        auto& f=frames[unsigned(id)%slots];
        auto state=load(f.state);
        if ((state!=Empty && state!=Ready) ||
            InterlockedCompareExchange(&f.state,Filling,state)!=state) {
            InterlockedIncrement(&overflow);
            return;
        }
        f.serial=id;
        f.pts=pts;
        f.generation=current;
        f.command=command;
        f.changed=0;
        f.stabilized=0;
        f.future=0;
        f.symmetric=0;
        f.offered=ticks();
        memcpy(f.nv12,src,nvSize);
        InterlockedIncrement(&submitted);
        InterlockedExchange(&f.state,Pending);
        if (wake) SetEvent(wake);
    }
};
static_assert(offsetof(Queue,rows)==56 && sizeof(Receipt)==48 && sizeof(Queue)<=34*1024*1024);

inline HANDLE event(bool creator=false) {
    wchar_t name[100]{};
    auto n=GetEnvironmentVariableW(L"POTTRACE_PP_RENDER",name,90);
    if (!n || n>=90) return nullptr;
    memcpy(name+n,L".Wake",sizeof(L".Wake"));
    return creator ? CreateEventW(nullptr,FALSE,FALSE,name) : OpenEventW(EVENT_MODIFY_STATE,FALSE,name);
}

inline Queue* connect(bool player=true) {
    wchar_t name[100]{};
    constexpr std::wstring_view prefix=L"Local\\PotTrace.PPRender.";
    auto n=GetEnvironmentVariableW(L"POTTRACE_PP_RENDER",name,100);
    if (n!=prefix.size()+32 || !std::wstring_view(name,n).starts_with(prefix) ||
        std::wstring_view(name+prefix.size(),32).find_first_not_of(L"0123456789abcdef")!=std::wstring_view::npos)
        return nullptr;
    auto handle=OpenFileMappingW(FILE_MAP_WRITE,FALSE,name);
    if (!handle) return nullptr;
    auto q=static_cast<Queue*>(MapViewOfFile(handle,FILE_MAP_WRITE,0,0,sizeof(Queue)));
    CloseHandle(handle);
    if (q && player) {
        auto pid=LONG(GetCurrentProcessId());
        auto owner=InterlockedCompareExchange(&q->pid,pid,0);
        if (owner && owner!=pid) { UnmapViewOfFile(q); return nullptr; }
    }
    return q;
}
}
