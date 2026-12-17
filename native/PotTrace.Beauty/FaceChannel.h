#pragma once
#include "Retouch.h"
#include "Body.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

// Exactly one outstanding thumbnail. No file-backed
// pixels and no frame queue. Panel access ends before the RGB thumbnail.
namespace pottrace::beauty::preview {
constexpr unsigned edge=384, capacity=edge*edge;
constexpr LONG64 meshFlag=1LL<<35;
constexpr int revisionShift=36;
enum State : LONG { Free, Busy, Ready, Failed, Empty };
enum Status : LONG { Waiting, Rendered, NoFace, Late, Unsupported, DeviceError, Original, Unavailable };
struct EditControl {
    LONG revision,flags,opacity,tint,thick,compare;
    Edits edits;
};
// Public display tokens only. Descriptors never leave the face host.
struct Letters {
    char visible[maxFaces];
    LONG selected;
};
struct HitMap {
    LONG sequence,count,ids[maxFaces];
    RECT destination;
    Point points[maxFaces][meshPoints]; // normalized display coordinates
    Letters letters;
};
struct Channel {
    LONG64 playerStart, heartbeat, main, surface, command;
    LONG status, online, views, rendered, missed, worker;
    LONG frame;
    unsigned width, height;
    LONG done, state, ack, panel, paused, elapsed, reused;
    LONG clear, completed, meshCount, meshRequested, displayedMeshes, person;
    EditControl control;
    HitMap hit;
    ShapeSettings shape;
    LONG poseStatus;
    unsigned char rgb[capacity*3];
    uint32_t regions[capacity];
    Point meshes[maxFaces][meshPoints];
    int tracks[maxFaces];
    EditControl job;
    Letters letters;
    ShapeSettings jobShape;
    LONG rendererApi; // 9 or 11, only after a Present on the bound video surface

    void clearMeshes() {
        meshCount=0;
        letters={};
        SecureZeroMemory(meshes,sizeof(meshes));
        SecureZeroMemory(tracks,sizeof(tracks));
    }

    bool matches(LONG id,LONG64 expected) const {
        return state==Ready && done==id && frame==id && command==expected;
    }
};
static_assert(offsetof(Channel,rendererApi)==sizeof(Channel)-sizeof(LONG));
static_assert(offsetof(Channel,meshCount)==112 && offsetof(Channel,displayedMeshes)==120 && offsetof(Channel,person)==124 &&
              offsetof(Channel,control)==128 && sizeof(EditControl)==616 && offsetof(Channel,hit)==744 &&
              offsetof(Channel,hit)+offsetof(HitMap,letters)==15760 && sizeof(Letters)==8 &&
              offsetof(Channel,shape)==15768 && offsetof(Channel,poseStatus)==15796 &&
              offsetof(Channel,rgb)==15800 && sizeof(Channel)==15800+capacity*7+4*468*8+16+616+8+32);
inline bool validSize(unsigned w,unsigned h) {return w>=4 && h>=4 && w<=edge && h<=edge;}
inline std::optional<Settings> decode(LONG64 value) {
    if (value<=0 || !(value>>revisionShift) || !(value & ((1LL<<revisionShift)-1))) return {};
    auto get=[=](int bit){return int(value>>bit & 127);};
    Settings s{get(0),get(7),get(14)-50,true,false,get(21),get(28)};
    if (!s.valid()) return {};
    return s;
}
inline uint32_t pack(RegionPixel p) {
    if (!p.skin && !p.kind && !p.dx && !p.dy) return 0x80008080u;
    // D3DFMT_A8R8G8B8. Zero displacement is exactly 128, even after filtering.
    auto delta=[](float f) {return unsigned(128+std::lround(std::clamp(f/0.035f,-1.f,1.f)*127));};
    unsigned skin=unsigned(std::lround(std::clamp(p.skin,0.f,1.f)*255));
    unsigned kind=p.kind<0?1:p.kind>0?255:128;
    if (p.skin<0) kind=128+unsigned(std::lround(std::min(1.f,-p.skin)*127));
    return (delta(p.dy)<<24) | (skin<<16) | (kind<<8) | delta(p.dx);
}
inline LONG64 start(HANDLE process) {
    FILETIME a{},b{},c{},d{};
    if (!GetProcessTimes(process,&a,&b,&c,&d)) return 0;
    return (LONG64(a.dwHighDateTime)<<32)|a.dwLowDateTime;
}
inline std::wstring name(DWORD pid,LONG64 creation) {
    return L"Local\\PotTrace.Face5."+std::to_wstring(pid)+L"."+std::to_wstring(creation);
}
struct Handle {
    HANDLE h{};
    ~Handle(){if(h) CloseHandle(h);}
    Handle(const Handle&)=delete;
    explicit Handle(HANDLE value):h(value){}
};
struct Link {
    Handle file,request,reply;
    Channel* c;
    explicit Link(const std::wstring& id):
        file(OpenFileMappingW(FILE_MAP_WRITE,FALSE,id.c_str())),
        request(file.h ? OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,(id+L".in").c_str()):nullptr),
        reply(request.h ? OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,(id+L".out").c_str()):nullptr),
        c(reply.h ? static_cast<Channel*>(MapViewOfFile(file.h,FILE_MAP_WRITE,0,0,sizeof(Channel))):nullptr){}
    ~Link(){if(c) UnmapViewOfFile(c);}
};
}
