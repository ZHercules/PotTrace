#pragma once
#include "Retouch.h"
#include "Body.h"
#include "Lookahead.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

// Exactly one outstanding thumbnail. No file-backed
// pixels and no frame queue. Panel access ends before the RGB thumbnail.
namespace pottrace::beauty::preview {
constexpr unsigned edge=384, capacity=edge*edge;
constexpr LONG64 meshFlag=1LL<<35;
constexpr LONG bodyMeshFlag=16;
constexpr int revisionShift=36;
enum State : LONG { Free, Busy, Ready, Failed, Empty, Expired };
inline State missingResult(bool fault) { return fault ? Failed : Expired; }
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
// Only the presenter can commit an observation. On the next request the
// worker discards an unacknowledged candidate before processing a new frame.
struct Receipt {
    LONG offered,view,committed;
    LONG fps;
    LONG64 observed,segment,look;
    float faceRisk,eyeRisk,waistRisk,legRisk;
    lookahead::Regions subject;
    bool supportsWarp(const ShapeSettings& shape,LONG pose) const {
        // The host reports both eyes only for one usable face. A cropped
        // torso must not disable facial stabilization in combined mode.
        return (shape.body() && pose==LONG(ShapeStatus::Applied)) ||
            (subject.leftEye.x>0 && subject.rightEye.x>0);
    }
    int workMs() const { return fps>=15 && fps<=31 ? (fps<=25?31:26) : 22; }
    void confirm(LONG id) {
        if (offered==id) InterlockedExchange(&committed,id);
    }
    bool accepted(LONG id) {
        return id>0 && offered==id && InterlockedCompareExchange(&committed,0,0)==id;
    }
};
// Source rate wins. When the renderer cannot publish one, measure a
// sustained presentation cadence, including while effects are neutral.
class Cadence {
    uint64_t source{},first{};
    unsigned count{};
    LONG observed{};
public:
    LONG rate(uint64_t segment,double fps,bool paused,uint64_t us) {
        if (source!=segment || paused) {
            *this={}; source=segment;
            if (paused) return 0;
        }
        if (std::isfinite(fps) && fps>=1 && fps<=1000)
            return fps>=45?LONG(std::ceil(fps)):0;
        if (!first || us<=first || us-first>400000) {first=us;count=0;}
        else if (++count==8) {
            double measured=8e6/double(us-first);
            if (measured>=45 && measured<=500) observed=LONG(std::ceil(measured));
            else if (measured<38) observed=0;
            first=us;count=0;
        }
        return observed;
    }
};
// PotPlayer calls the add-on just before Present. Let the current image
// wait for its own work, then even out the difference between a full
// detection and a quick verification. Never accumulate a queue or catch up
// after pause/seek. Use microseconds and keep at least 20% for the player.
class PresentationDelay {
    uint64_t segment{};
    int64_t step{},targetUs{};
public:
    int64_t target(uint64_t source,double fps,int64_t now) {
        if (!source || !(fps>=15 && fps<=240)) {
            *this={};
            return now;
        }
        const auto period=std::llround(1e6/fps);
        // Use presentation cadence, including accelerated playback. Leave
        // room for the renderer and the next callback at short periods.
        const auto hold=std::min<int64_t>(24000,period*(fps>=80?32:fps>=45?45:65)/100);
        const auto expected=targetUs+period;
        const auto desired=now+hold;
        const auto tolerance=std::min<int64_t>(4500,period/5);
        const bool continuous=segment==source && step==period &&
            std::abs(desired-expected)<=tolerance;
        targetUs=continuous ? std::min<int64_t>(expected,now+std::min<int64_t>(25000,period*4/5)) : desired;
        segment=source;
        step=period;
        return targetUs;
    }
};
inline int presentationBudget(LONG fps,bool paused) {
    // For known rates include readback in the total budget. Unpaced
    // previews retain the existing post-readback timeout.
    if (paused) return 75000;
    if (fps>=45) return std::min(12000,815000/int(fps));
    if (fps>=15) return std::min(33000,850000/int(fps));
    return 24000;
}

// A queued GPU can take longer than the readback slice on every Present.
// Allow a bounded drain after consecutive misses, never reuse a thumbnail.
class ReadbackRecovery {
    uint64_t segment{};
    unsigned misses{},hold{};
public:
    int budget(LONG fps,uint64_t source) {
        if (source!=segment || fps<45) {segment=source;misses=hold=0;}
        if (fps<45) return 10000;
        if (misses>=2 || hold) return 8500;
        return std::min(4000,presentationBudget(fps,false)*2/5);
    }
    void observe(Status status,bool slow=false) {
        if (status==Rendered && slow) hold=12;
        else if (hold) --hold;
        misses=status==Late?std::min(misses+1,2u):0;
        if (status!=Rendered && misses==2) hold=0;
    }
};
// A nearly square thumbnail otherwise costs up to 78% more pixels
// than the usual widescreen analysis. Only for automatic body geometry.
inline unsigned bodyExtent(LONG fps,LONG width,LONG height) {
    return fps>=80 && std::min(width,height)*5LL>std::max(width,height)*4LL ? 320 : edge;
}
inline bool bodyGeometryOnly(LONG64 look,const ShapeSettings& shape) {
    return shape.body() && !shape.smallFace && !shape.smallHead && !shape.smooth &&
           !shape.white && look==(50LL<<14);
}
inline bool canTrackBetweenDetections(bool mesh,const Edits& edits,const ShapeSettings& shape) {
    // Interval observations own neither a brush identity nor a skin mask
    // and do not contain all of the joints for a distant head.
    return !mesh && !edits.count && !edits.target && !shape.smallHead && !shape.smooth && !shape.white;
}
struct RenderStatus {
    LONG64 command,tick;
    LONG mode,reserveMs,renderedFrames,analysisMs;
    void publish(LONG64 cmd,LONG active,LONG ready,LONG rendered,LONG analysis) {
        InterlockedExchange64(&tick,0);
        command=cmd; mode=active; reserveMs=ready; renderedFrames=rendered; analysisMs=analysis;
        InterlockedExchange64(&tick,LONG64(GetTickCount64()));
    }
};
static_assert(sizeof(RenderStatus)==32);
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
    LONG64 prerender;
    EditControl prior;
    ShapeSettings priorShape;
    LONG renderWriter;
    unsigned char rgb[capacity*3];
    uint32_t regions[capacity];
    Point meshes[maxFaces][meshPoints];
    int tracks[maxFaces];
    EditControl job;
    Letters letters;
    ShapeSettings jobShape;
    LONG rendererApi; // 9 or 11, only after a Present on the bound video surface

    Receipt ticket;

    RenderStatus buffer;
    BodyGrid bodyGrid;

    bool freeze(LONG64 cmd) {
        auto rev=LONG(cmd>>revisionShift);
        auto copy=[&](EditControl& src,ShapeSettings& settings) {
            if (InterlockedCompareExchange(&src.revision,0,0)!=rev) return false;
            job=src; jobShape=settings;
            return InterlockedCompareExchange(&src.revision,0,0)==rev;
        };
        return (copy(control,shape) || copy(prior,priorShape)) &&
            InterlockedCompareExchange64(&command,0,0)==cmd;
    }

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
static_assert(offsetof(Channel,prerender)==15800 && offsetof(Channel,prior)==15808 &&
              offsetof(Channel,priorShape)==16424 && offsetof(Channel,renderWriter)==16452);
static_assert(offsetof(Channel,ticket)==offsetof(Channel,rendererApi)+4 && sizeof(Receipt)==160);
static_assert(offsetof(Channel,meshCount)==112 && offsetof(Channel,displayedMeshes)==120 && offsetof(Channel,person)==124 &&
              offsetof(Channel,control)==128 && sizeof(EditControl)==616 && offsetof(Channel,hit)==744 &&
              offsetof(Channel,hit)+offsetof(HitMap,letters)==15760 && sizeof(Letters)==8 &&
              offsetof(Channel,shape)==15768 && offsetof(Channel,poseStatus)==15796 &&
              offsetof(Channel,rgb)==16456 && offsetof(Channel,bodyGrid)==16456+capacity*7+4*468*8+16+616+8+32+160+sizeof(RenderStatus));
static_assert(sizeof(BodyGrid)==capacity/8+33*8+8 && sizeof(Channel)==offsetof(Channel,bodyGrid)+sizeof(BodyGrid));
// Coexist with the optional decoded-frame probe. Neither renderer may
// wait on the other or submit two thumbnails using the same control block.
struct RenderLease {
    Channel& c;
    bool held;
    explicit RenderLease(Channel& channel):c(channel),
        held(InterlockedCompareExchange(&c.renderWriter,1,0)==0) {}
    RenderLease(const RenderLease&)=delete;
    ~RenderLease(){if (held) InterlockedExchange(&c.renderWriter,0);}
};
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
    return L"Local\\PotTrace.Face7."+std::to_wstring(pid)+L"."+std::to_wstring(creation);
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
