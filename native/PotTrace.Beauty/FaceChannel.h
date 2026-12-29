#pragma once
#include "Retouch.h"
#include "MakeupChannel.h"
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
constexpr LONG64 meshFlag=1LL<<40;
constexpr LONG bodyMeshFlag=16;
constexpr LONG brushGuideFlag=32;
constexpr int revisionShift=41;
// Bias each signed control by 101. Zero bytes are reserved for bypass.
constexpr LONG64 neutralLook=0x6565656565LL;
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
    static bool supportsWarp(const ShapeSettings& shape,LONG pose,bool oneFace) {
        // Keep facial stabilization active when the optional torso is
        // cropped, in both live and decoded playback.
        return oneFace || ((shape.body() || shape.smallHead) && pose==LONG(ShapeStatus::Applied));
    }
    bool supportsWarp(const ShapeSettings& shape,LONG pose) const {
        return supportsWarp(shape,pose,subject.leftEye.x>0 && subject.rightEye.x>0);
    }
    bool canRepaintLive() const {
        return segment>0 && fps>=15 && fps<=31 && observed>0;
    }
    bool samePresentation(LONG64 measuredAt) const {
        return canRepaintLive() && measuredAt>0 && observed>=measuredAt && observed-measuredAt<1000/fps;
    }
    int workMs() const {
        // Decoded jobs already have a separate 40 ms reply window. Leave
        // time for composition after a slow multi-crop detector result.
        if (fps<15 || fps>31) return 22;
        if (segment<0) return 32;
        return fps<=25?31:26;
    }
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
    LONG rate(uint64_t segment,double fps,bool paused,uint64_t us,bool handoff=false) {
        if (source!=segment || paused) {
            *this={}; source=segment;
            if (paused) return 0;
        }
        // Normal 24/30 fps playback sets the rate while pacing Present.
        // Handoff skips pacing, so carry its known rate to the worker here.
        if (std::isfinite(fps) && fps>=1 && fps<=1000) {
            // One truncated 100 ns DirectShow tick must not put live 60 Hz
            // pictures on a different tracking path from decoded pictures.
            if (fps>60 && fps<=1e7/166666) return 60;
            return fps>=45 || (handoff && fps>=15 && fps<=31) ? LONG(std::ceil(fps)) : 0;
        }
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
    static int64_t holdTime(double fps,int64_t period) {
        return std::min<int64_t>(24000,period*(fps>=80?32:fps>=45?45:65)/100);
    }
public:
    static int64_t handoffBudget(double fps) {
        if (!(fps>=15 && fps<=120)) return 4000;
        // During handoff there is no live presentation padding. Let the
        // decoded job finish in that slot, capped at half a frame at 45+ Hz.
        return fps<45 ? holdTime(fps,std::llround(1e6/fps)) : int64_t(500000/fps);
    }
    static int64_t decodedBudget(double fps,unsigned attempt) {
        // The first measurement can take longer than a frame. A couple
        // of back-to-back callbacks can follow while the player catches
        // up. Bound the entire transition, even if no match succeeds.
        if (fps>=45 && fps<=60 && attempt<4) {
            // At 60 Hz the initial pose and face pass can share up to
            // 28 ms. Do not expire the presentation before that deadline
            // and the first upload. This applies only to the first paint.
            if(!attempt)return fps>=55?34000:26000;
            return fps>=55?18500:16500;
        }
        // Once the first four fits are through, dropping straight to
        // half a period can still expire a verified pose mid-upload.
        // Bound the tail to one refresh interval and six callbacks.
        if (fps>=55 && fps<=60 && attempt<10) return 16000;
        return handoffBudget(fps);
    }
    int64_t target(uint64_t source,double fps,int64_t now) {
        if (!source || !(fps>=15 && fps<=240)) {
            *this={};
            return now;
        }
        const auto period=std::llround(1e6/fps);
        // Use presentation cadence, including accelerated playback. Leave
        // room for the renderer and the next callback at short periods.
        const auto hold=holdTime(fps,period);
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
inline int presentationBudget(LONG fps,bool paused,bool gridOrHandoff=false) {
    // For known rates include readback in the total budget. Unpaced
    // previews retain the existing post-readback timeout.
    if (paused) return 75000;
    // The 60 Hz combined live path must fit thumbnail readback,
    // detection and composition. Return as soon as the fit is ready.
    if (gridOrHandoff && fps>=55 && fps<=65) return std::min(14500,880000/int(fps));
    if (fps>=45) return std::min(12000,815000/int(fps));
    // The body grid and handoff can require direct pose inference. At
    // 30 Hz a 26 ms fit plus GPU readback can exceed the usual 85%.
    // Keep at least 10% for drawing. A completed fit returns immediately.
    if (fps>=15) return std::min(33000,(gridOrHandoff && fps<=31 ? 900000 : 850000)/int(fps));
    return 24000;
}

// On PotPlayer's unbuffered path a slow fit can miss by 1-3 ms,
// then invalidate several following observations. Spend only time earned
// on preceding quick frames, never increase a sustained overload's budget.
class LiveAllowance {
    uint64_t source{};
    LONG rate{};
    int credit{};
    uint64_t activated{};
    unsigned startupFrames{};
    int remaining{},period{};
    static bool supported(LONG fps) {return (fps>=24 && fps<=31) || (fps>=55 && fps<=65);}
public:
    // Immediately after enabling, the detector and the GPU may both
    // be cold. Cap the exception by both frame count and wall time.
    int opening(bool first,LONG fps,uint64_t us) {
        if (fps<55 || fps>65 || us<activated || us-activated>60000) startupFrames=0;
        if (first && fps>=55 && fps<=65) {
            activated=us;
            startupFrames=2;
            remaining=24000;
            return 28;
        }
        if (!startupFrames) return 0;
        return --startupFrames ? 20 : 17;
    }
    // While filling the first decoded queue, a fast pose can occasionally
    // exceed the Present slice. Charge actual overruns, including failures,
    // against one non-refillable allowance. Never sleep after a result.
    int transition(LONG fps,uint64_t us) {
        period=0;
        if (!remaining || fps<55 || fps>65 || us<activated || us-activated>700000) return 0;
        period=1000000/int(fps);
        return std::min(20000,period+remaining);
    }
    int extra(uint64_t segment,LONG fps) {
        if(!segment || segment!=source || fps!=rate || !supported(fps)) {
            remaining=period=credit=0; source=segment;rate=fps;
        }
        return credit;
    }
    void finish(int64_t elapsedUs,bool drawn) {
        if (period && elapsedUs>period)
            remaining=int(std::max<int64_t>(0,remaining-(elapsedUs-period)));
        period=0;
        if(!drawn || !source || !supported(rate) || elapsedUs<0) {credit=0;return;}
        const auto balance=credit+presentationBudget(rate,false,true)-elapsedUs;
        credit=int(std::clamp<int64_t>(balance,0,6000));
    }
};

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
        // Allow a transient GPU transfer to finish within the existing
        // 12 ms live deadline, including a rounded-up 60 Hz cadence.
        if (fps<=65) return 6500;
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
inline unsigned faceExtent(LONG fps,bool mesh,const Edits& edits,const ShapeSettings& shape,
                           LONG width=0,LONG height=0) {
    if (mesh || edits.count || edits.target || shape.smallHead || shape.manual()) return edge;
    // Only the analysis grid changes. The live and decoded rendering
    // paths still use the full video texture.
    if (fps>=55 && fps<=65) {
        // A 288-wide grid can put a distant pair below the minimum eye
        // span. Keep wide HD on one grid even with the panel's default
        // full-body skin pass, or when a shape slider crosses zero.
        const bool widescreen=height>0 && width*5LL>=height*8LL;
        if (widescreen && height>=720) return edge;
        if (!shape.body()) return 288;
        // Keep the compact mixed pass for smaller wide inputs only.
        if (widescreen && shape.globalSkin && (shape.face() || edits.slim || edits.eyes || shape.thinArm) &&
            !shape.torso() && !shape.thinLeg && !shape.legLength && !shape.neck && !shape.shoulders &&
            !shape.smooth && !shape.white) return 288;
    }
    return fps>=80 && !shape.body() ? 256 : edge;
}
inline bool bodyGeometryOnly(LONG64 look,const ShapeSettings& shape) {
    return shape.body() && !shape.face() && !shape.smallHead && !shape.skin() && look==neutralLook;
}
inline bool canTrackBetweenDetections(bool mesh,const Edits& edits,const ShapeSettings& shape) {
    // The 256-wide grid and the synchronous interval shortcut are
    // reserved for compact geometry. Skin still needs current evidence.
    return !mesh && !edits.count && !edits.target && !shape.smallHead && !shape.skin() && !shape.manual() && !shape.thinArm && !shape.neck;
}
struct RenderStatus {
    LONG64 command,tick;
    LONG mode,reserveMs,renderedFrames,analysisMs;
    // A confirmed format rejection carries no queue depth or frame receipt.
    void unsupported(LONG64 cmd) { publish(cmd,4,0,0,0); }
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

    // The display pass also reads controls while a decoded job owns job
    // and jobShape. It must never overwrite the worker's frozen packet.
    bool snapshot(LONG64 cmd,EditControl& packet,ShapeSettings& values) {
        auto rev=LONG(cmd>>revisionShift);
        auto copy=[&](EditControl& src,ShapeSettings& settings) {
            if (InterlockedCompareExchange(&src.revision,0,0)!=rev) return false;
            packet=src; values=settings;
            return InterlockedCompareExchange(&src.revision,0,0)==rev;
        };
        return (copy(control,shape) || copy(prior,priorShape)) &&
            InterlockedCompareExchange64(&command,0,0)==cmd;
    }

    bool freeze(LONG64 cmd) {
        if (!snapshot(cmd,job,jobShape)) return false;
        // Global lighting belongs only to Present. It does not change a
        // face fit, a pose or any pixel in the prerender correspondence.
        jobShape.light={};
        return true;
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
static_assert(offsetof(Channel,prerender)==15904 && offsetof(Channel,prior)==15912 &&
              offsetof(Channel,priorShape)==16528 && offsetof(Channel,renderWriter)==16660);
static_assert(offsetof(Channel,ticket)==offsetof(Channel,rendererApi)+4 && sizeof(Receipt)==160);
static_assert(offsetof(Channel,meshCount)==112 && offsetof(Channel,displayedMeshes)==120 && offsetof(Channel,person)==124 &&
              offsetof(Channel,control)==128 && sizeof(EditControl)==616 && offsetof(Channel,hit)==744 &&
              offsetof(Channel,hit)+offsetof(HitMap,letters)==15760 && sizeof(Letters)==8 &&
              offsetof(Channel,shape)==15768 && offsetof(Channel,poseStatus)==15900 &&
              offsetof(Channel,rgb)==16664 && offsetof(Channel,bodyGrid)==16664+capacity*7+4*468*8+16+616+8+136+160+sizeof(RenderStatus));
static_assert(sizeof(BodyGrid)==capacity/8+33*8+8 && sizeof(Channel)==offsetof(Channel,bodyGrid)+sizeof(BodyGrid));
// Live and decoded renderers share a single control block. Acquisition is
// non-blocking. Callers may wait on the idle signal within their deadlines.
struct RenderLease {
    Channel& c;
    bool held;
    HANDLE idle;
    explicit RenderLease(Channel& channel,HANDLE signal=nullptr):c(channel),
        held(InterlockedCompareExchange(&c.renderWriter,1,0)==0),idle(signal) {
        if(held && idle)ResetEvent(idle);
    }
    RenderLease(const RenderLease&)=delete;
    ~RenderLease(){
        if(!held)return;
        InterlockedExchange(&c.renderWriter,0);
        if(idle)SetEvent(idle);
    }
};
inline bool validSize(unsigned w,unsigned h) {return w>=4 && h>=4 && w<=edge && h<=edge;}
inline std::optional<Settings> decode(LONG64 value) {
    if (value<=0 || !(value>>revisionShift) || !(value & ((1LL<<revisionShift)-1))) return {};
    auto get=[=](int bit){return int(value>>bit & 255)-101;};
    Settings s{get(0),get(8),get(16),true,false,get(24),get(32)};
    if (!s.valid()) return {};
    return s;
}
// Sample at Present, independently of the model worker. Retry once if
// publication of a new slider revision overlapped the packet copy.
inline LONG64 portraitCommand(Channel& c,EditControl& packet,ShapeSettings& settings) {
    for (int attempt=0;attempt<2;++attempt) {
        const auto cmd=InterlockedCompareExchange64(&c.command,0,0);
        if (!decode(cmd) || c.clear) return 0;
        if (c.snapshot(cmd,packet,settings))
            return !packet.compare && settings.light.enabled() && settings.valid()?cmd:0;
    }
    return 0;
}
inline bool lightingOnly(LONG64 cmd,const EditControl& packet,const ShapeSettings& settings,
                         const MakeupLook& layers) {
    return (cmd&(meshFlag-1))==neutralLook && !(cmd&meshFlag) && !layers.active() &&
        !settings.active() && !packet.flags && !packet.edits.count && !packet.edits.target;
}
inline uint32_t pack(RegionPixel p,bool makeup=false) {
    if (!p.skin && !p.kind && !p.dx && !p.dy) return makeup?0x80808080u:0x80008080u;
    // D3DFMT_A8R8G8B8. Zero displacement is exactly 128, even after filtering.
    auto delta=[](float f) {return unsigned(128+std::lround(std::clamp(f/0.035f,-1.f,1.f)*127));};
    // Makeup needs a signed tint. With geometry already baked, R holds
    // signed face/body coverage and G carries tint instead of the warp kind.
    if (makeup) {
        auto channel=[](float v){return unsigned(128+std::lround(std::clamp(v,-1.f,1.f)*127));};
        return (delta(p.dy)<<24) | (channel(p.skin)<<16) | (channel(p.kind)<<8) | delta(p.dx);
    }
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
    return L"Local\\PotTrace.Face8."+std::to_wstring(pid)+L"."+std::to_wstring(creation);
}
struct Handle {
    HANDLE h{};
    ~Handle(){if(h) CloseHandle(h);}
    Handle(const Handle&)=delete;
    explicit Handle(HANDLE value):h(value){}
};
struct Link {
    Handle file,request,reply,idle;
    Channel* c;
    MakeupLink makeup;
    bool freeze(LONG64 cmd) {
        return c->freeze(cmd) && makeup.freeze(c->worker,c->job.revision) &&
            InterlockedCompareExchange64(&c->command,0,0)==cmd;
    }
    explicit Link(const std::wstring& id):
        file(OpenFileMappingW(FILE_MAP_WRITE,FALSE,id.c_str())),
        request(file.h ? OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,(id+L".in").c_str()):nullptr),
        reply(request.h ? OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,(id+L".out").c_str()):nullptr),
        idle(reply.h ? OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,(id+L".idle").c_str()):nullptr),
        c(reply.h ? static_cast<Channel*>(MapViewOfFile(file.h,FILE_MAP_WRITE,0,0,sizeof(Channel))):nullptr),
        makeup(id,c?c->panel:0){}
    ~Link(){if(c) UnmapViewOfFile(c);}
};
}
