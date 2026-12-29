#pragma once
#include <algorithm>
#include "MakeupProtocol.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
namespace pottrace::beauty::potqueue {
// Private StudioSampleV1 conventions. No clock is INT64_MIN. A new
// segment with a working reference clock can be awaiting Run instead.
constexpr int64_t awaitingRun=INT64_MIN+1;
constexpr unsigned runNotice=2;
constexpr int64_t retryDelay=1500;
// Three missed matches at 60 Hz consume about 50 ms. If even the
// newest completed picture cannot cover the next frame, reclaiming
// the live detector every 1.5 s makes visible periodic gaps.
constexpr int64_t exhaustionDelay=12000;
inline bool leadExhausted(double fps,unsigned missed,int64_t leadMs) {
    const bool exhausted=(fps>=55 && fps<=65 && missed>=3) || (fps>=23 && fps<=31 && missed>=4);
    return exhausted && leadMs<int64_t(std::ceil(1000/fps));
}
// A timer alone cannot say whether the GPU transfers and second
// render pass will fit again. Require 30 completed live frames using
// at most half the period on average before retrying on the same graph.
class LiveHeadroom {
    static constexpr unsigned window=30;
    int64_t costs[window]{};
    int64_t sum{},last{};
    unsigned count{},slot{};
    int rate{};
public:
    bool ready(int64_t now,int fps,int64_t us,bool drawn) {
        if (!drawn || !((fps>=23 && fps<=31) || (fps>=55 && fps<=65)) || us<0 || us>100000) {
            *this={};
            return false;
        }
        if (rate!=fps || now<last || now-last>100) *this={};
        rate=fps;last=now;
        sum+=us-costs[slot];
        costs[slot]=us;
        slot=(slot+1)%window;
        count=std::min(window,count+1);
        return count==window && sum*fps<=500000LL*window;
    }
};
inline bool deferRetry(int64_t now,int64_t until,int64_t stream,uint64_t failed=0,uint64_t current=0,
                       int64_t exhaustedUntil=0) {
    // A fresh DirectShow segment can start before the previous segment's
    // cooldown expires. Still prevent loops within its 180 ms opening.
    const bool fresh=stream==awaitingRun || (current && failed && current!=failed);
    if (!fresh && current && failed==current && now<exhaustedUntil) return true;
    return now<until && (!fresh || until-now>retryDelay-180);
}
// Keep decoded samples, renderer originals, final images, and the
// handoff to the presentation thread within one bounded host budget.
struct Budget {
    unsigned goal,ceiling;
    uint64_t bytes;
    bool overlap;
    unsigned people{};
    uint64_t paintPool{},warpPool{};
    static constexpr uint64_t basePaintPool=8ull<<20;
    // Optional deferred tiles can fill the entire remaining allowance.
    // Allocator retries must cross the tier boundary in one step.
    uint64_t requiredBytes() const {
        return bytes-(paintPool>basePaintPool?paintPool-basePaintPool:0);
    }
    // Account the actual cropped tiles, leaving one complete allocation
    // for the detector. Back-pressure delays analysis, never presentation.
    bool paintFull(uint64_t queued) const {
        return queued && queued+preview::MakeupLayout::limit*sizeof(uint32_t)>paintPool;
    }
};

// At most one next input and one preceding GPU result may overlap the
// detector. The thumbnail has no gains, so its key excludes the look.
struct Prefetch {
    unsigned serial{},extent{};
    bool matches(unsigned frame,unsigned scale) const {
        return serial && serial==frame && extent==scale;
    }
    static bool supported(double fps) {
        return (fps>=23.97 && fps<=31) || (fps>=55 && fps<=60);
    }
    static bool eligible(double fps,unsigned current,unsigned next,bool opening) {
        return !opening && supported(fps) && next && next==current+1;
    }
};
constexpr uint64_t MiB=1024*1024;
// Three samples can be in the decoder/renderer, two are analysis inputs
// and one is being rendered. Do not count any of them as finished frames.
constexpr unsigned graphSlots=3,workSlots=3;
constexpr uint64_t highRateLimit=552*MiB;
inline uint64_t queueLimit(double fps) {
    // 1080p60 needs 30 finished pictures plus the in-flight work.
    return fps>=55 && fps<=60?highRateLimit:fps>=45?544*MiB:368*MiB;
}
constexpr unsigned graphDepth=240+workSlots;
constexpr uint64_t fullLimit=4096*MiB;
inline uint64_t graphLimit(double fps) {return (fps<=60?800:120)*MiB;}
inline uint64_t availableForReserve(uint64_t physical,uint64_t commit,bool connected=false) {
    const auto free=std::min(physical,commit);
    // After graph connection the pool was already committed. Credit at
    // most its cap, and never more than a twelfth of remaining memory.
    return std::min(fullLimit,free/3+(connected?std::min(free/12,800*MiB):0));
}
inline double rate(int64_t duration) {
    if(duration<83333 || duration>666667)return 0;
    const double hz=10000000./duration;
    return std::abs(hz-std::round(hz))<.002?std::round(hz):hz;
}
// A single extended frame (e.g. at a splice) is still part of the
// same presentation sequence. Require a fresh graph for a rate change.
inline bool acceptInterval(double fps,int64_t duration,unsigned& irregular) {
    const double measured=rate(duration);
    if(!measured)return false;
    if(std::abs(fps-measured)<=.5){irregular=0;return true;}
    if(irregular || fps>60 || duration<=10000000./fps || duration>25000000./fps)return false;
    irregular=1;
    return true;
}
// Copy the active NV12 rows only. The graph may pad every row.
inline void copyInput(std::vector<uint8_t>& bytes,const uint8_t* data,unsigned w,unsigned h,unsigned stride) {
    const auto total=size_t(w)*h*3/2;
    if(stride==w) {
        bytes.assign(data,data+total);
        return;
    }
    bytes.resize(total);
    for(unsigned y=0;y<h+h/2;++y)
        std::memcpy(bytes.data()+size_t(y)*w,data+size_t(y)*stride,w);
}
constexpr unsigned maxFrameWidth=1920;
inline bool supportedSize(unsigned w,unsigned h) {
    return w>=160 && h>=90 && w<=maxFrameWidth && h<=1080 && !((w|h)&1);
}
inline Budget layout(unsigned w,unsigned h,double fps,uint64_t available=fullLimit) {
    if(!supportedSize(w,h) || !(fps>=15 && fps<=120))return {};
    const uint64_t frame=uint64_t(w)*h;
    // Two independent horizons, measured from the SAME playhead. Account
    // for the allocator, compact inputs/fields, original + worst-case patch,
    // both D3D workers, and FaceHost. Fall back by whole tiers, never by
    // silently dropping a due frame to make room for a more distant one.
    if(fps<=60)for(unsigned seconds:{2u,1u}) {
        const auto draws=unsigned(std::ceil(fps*seconds));
        const auto people=unsigned(std::ceil(fps*seconds*2));
        const auto headroom=graphSlots+workSlots;
        const auto pool=((frame*3/2+65535)&~65535ull)*(people+headroom);
        const auto warp=uint64_t(draws+headroom)*384*384*sizeof(uint32_t);
        const auto bytes=pool+warp+frame*(8*(draws+headroom)+2*(people-draws+headroom)+44)
                         +32*MiB+std::min<uint64_t>(576*MiB,(people+20)*2ull*MiB);
        const auto cap=std::min(fullLimit,available);
        if(bytes<=cap) {
            // The 32 MiB work allowance includes 8 MiB for in-flight masks.
            // Use only spare memory for a deeper deferred makeup queue.
            const auto extra=std::min<uint64_t>(128*MiB,cap-bytes);
            return {draws,draws+workSlots,bytes+extra,Prefetch::supported(fps),people,Budget::basePaintPool+extra,warp};
        }
    }
    const uint64_t limit=std::min(queueLimit(fps),available);
    // Charge both full-size pipeline textures and the private thumbnail.
    // On a constrained machine preserve the existing single-stage queue.
    const uint64_t maskWork=Budget::basePaintPool;
    const uint64_t pipeline=frame*20+8*MiB+maskWork;
    const bool overlap=Prefetch::supported(fps) &&
        limit>=pipeline+(unsigned(std::ceil(fps*.5))+workSlots+graphSlots)*frame*7;
    const uint64_t overhead=overlap?pipeline:frame*12+6*MiB+maskWork;
    if(limit<=overhead)return {};
    // Queued NV12 occupies less than the BGRA original that replaces it.
    // Charge the graph's NV12 separately. The output pool is shared so
    // larger changes can use room left by a smaller face on another frame.
    const auto slots=unsigned(std::min<uint64_t>(64,(limit-overhead)/(frame*7)));
    if(slots<7)return {};
    const auto ceiling=std::min(slots-graphSlots,unsigned(std::ceil(fps*(fps>60?.5:1.))));
    return {std::min(ceiling,unsigned(std::ceil(fps*(fps>60?.25:.5)))),ceiling,overhead+(ceiling+graphSlots)*frame*7,overlap};
}
inline unsigned poolSlots(Budget budget,double fps) {
    if(!budget.goal)return 0;
    if(budget.people)return budget.people+workSlots+graphSlots;
    // The allocator can only grow before the pins connect. Keep room for
    // a short workload spike, independently of the asynchronous pin FIFO.
    const auto extra=unsigned(std::ceil(fps*.1));
    const auto depth=std::min({graphDepth,budget.ceiling,budget.goal+extra+(fps>60?0:workSlots)});
    return depth+graphSlots;
}
inline unsigned deliveryDepth(Budget budget,unsigned target) {
    // The decoder queue includes the frame being rendered and both
    // analysis inputs. Neither is part of the finished reserve.
    if(budget.people)return budget.people+workSlots;
    return std::min(budget.ceiling,target+workSlots);
}
// The graph can burst an entire allocator's worth of originals on Run.
// Two unconverted NV12 samples (3 bytes/pixel) fit within the allowance
// of a single BGRA original (4 bytes/pixel). Reserve the last slot for
// conversion. Output patches and the graph allocator are charged apart.
inline bool fits(Budget budget,size_t ready,size_t pending) {
    if(budget.people)return ready<=budget.ceiling+graphSlots &&
        ready+pending<=budget.people+workSlots+graphSlots;
    const size_t limit=budget.ceiling+graphSlots-1;
    return budget.goal && ready<=limit && pending<=2*(limit-ready);
}
// Only count contiguous, completed observations. A revision invalidates
// the render horizon while the independently keyed observations survive.
struct Horizon {
    unsigned last,rendered{};
    int64_t ready{},analyzed{};
    bool gap{},stale{};
    void add(unsigned serial,int64_t duration,bool current,bool changed) {
        if(gap || serial!=last+1){gap=true;return;}
        last=serial;
        analyzed+=duration;
        stale|=!current;
        if(stale)return;
        ready+=duration;
        rendered+=changed;
    }
};
inline unsigned initialDepth(Budget b,double fps) {
    return b.people?unsigned(std::ceil(fps*.25)):std::min(b.goal,std::max(3u,b.goal/2));
}
inline unsigned growDepth(Budget b,double fps,unsigned depth,unsigned analyzed) {
    const auto wanted=analyzed+initialDepth(b,fps);
    return std::max(depth,std::min({depth+2,wanted,deliveryDepth(b,b.goal)}));
}
inline int64_t milliseconds(int64_t ticks){return (ticks+5000)/10000;}
inline bool needsDraw(Budget b,double fps,size_t ready,size_t observed,int64_t lead,uint64_t queuedPaint=0) {
    // Build 200 ms of context only after securing near-term display.
    // A near deadline, starvation or an end-of-stream tail overrides it.
    return observed && ready<=b.goal &&
        (ready<unsigned(std::ceil(fps*.2)) || lead<=160 || b.paintFull(queuedPaint) ||
         observed>unsigned(std::ceil(fps*.2)));
}
struct Crop {
    unsigned left{},top{},right{},bottom{};
    bool operator==(const Crop&) const=default;
    unsigned pitch() const {return 4*(right-left);}
    unsigned bytes() const {return pitch()*(bottom-top);}
};
// Include only the projected paint ROI plus bilinear footprint. Any
// displaced output pixels are already covered by the geometric crop.
inline Crop withMakeup(Crop box,const preview::MakeupFrame& paint,unsigned w,unsigned h) {
    if(paint.empty())return box;
    auto include=[&](const preview::MakeupTile& tile){
        if(!tile.width)return;
        Crop area{unsigned(std::max(0.f,tile.left*w-2)),unsigned(std::max(0.f,tile.top*h-2)),
                  std::min(w,unsigned(std::ceil(tile.right*w))+2),std::min(h,unsigned(std::ceil(tile.bottom*h))+2)};
        if(!box.bytes())box=area;
        else box={std::min(box.left,area.left),std::min(box.top,area.top),
                  std::max(box.right,area.right),std::max(box.bottom,area.bottom)};
    };
    for(auto& tile:paint.lips)include(tile);
    for(auto& tile:paint.face)include(tile);
    return box;
}
// Beauty.hlsl returns the original pixel where the mask is neutral and
// displacement is zero. A two-texel halo covers the bilinear footprint
// and rounding at non-integral thumbnail scales.
inline Crop bounds(const uint32_t* mask,unsigned cols,unsigned rows,unsigned w,unsigned h,bool classic=false) {
    const uint32_t neutral=classic?0x80808080u:0x80008080u;
    unsigned l=cols,t=rows,r=0,b=0;
    for(unsigned y=0;y<rows;++y)for(unsigned x=0;x<cols;++x){
        if(mask[y*cols+x]==neutral)continue;
        l=std::min(l,x);r=std::max(r,x+1);t=std::min(t,y);b=y+1;
    }
    if(!b)return {};
    return {(l>2?l-2:0)*w/cols,(t>2?t-2:0)*h/rows,
            std::min(w,((r+2)*w+cols-1)/cols),std::min(h,((b+2)*h+rows-1)/rows)};
}
// The final image is the exact original plus a lossless rectangular patch.
// Compare alpha too. An untouched row never grows the output allocation.
inline Crop changed(const uint8_t* before,const uint8_t* after,unsigned w,unsigned h) {
    Crop r{w,h,0,0};
    for(unsigned y=0;y<h;++y,before+=4*w,after+=4*w){
        if(!std::memcmp(before,after,4*w))continue;
        unsigned lo=0,hi=w;
        while(lo+16<=w && !std::memcmp(before+lo*4,after+lo*4,64))lo+=16;
        while(hi>=lo+16 && !std::memcmp(before+hi*4-64,after+hi*4-64,64))hi-=16;
        while(lo<hi && !std::memcmp(before+lo*4,after+lo*4,4))++lo;
        while(hi>lo && !std::memcmp(before+hi*4-4,after+hi*4-4,4))--hi;
        r.left=std::min(r.left,lo);r.right=std::max(r.right,hi);
        r.top=std::min(r.top,y);r.bottom=y+1;
    }
    return r.bottom?r:Crop{};
}
// Even a completely empty shot can prevent 30 consecutive live draws.
// Bound the 12 s overload backoff to 15 s from the original failure.
inline int64_t extendPause(int64_t now,int64_t until,int64_t retry) {
    if(now>=until || !retry)return until;
    const auto deadline=retry-retryDelay+exhaustionDelay+3000;
    return std::max(until,std::min(now+750,deadline));
}
// Protect the first confirmed handoff even before the queue has grown.
// Re-arm only after another stretch with at least 100 ms of finished
// pictures. No additional wait in Present.
class Refill {
    unsigned stable{};
    bool armed{};
    int64_t until{};
public:
    void presented(unsigned finished,bool startup=false) {
        stable=(finished>=6 || (startup && !until))?std::min(12u,stable+1):0;
        if(stable==12)armed=true;
    }
    bool protect(double fps,int64_t now,int64_t painted,int64_t input,int64_t newest,bool behind=true) {
        if(fps<55 || fps>60 || !input || now<input || now-input>=100 || newest<now+100)return false;
        if(now<until)return true;
        if(!behind || !armed || !painted || now<painted || now-painted>=100)return false;
        stable=0;
        armed=false;
        until=now+120;
        return true;
    }
    bool recent(int64_t now) const {return until && now<until+500;}
};
// Consecutive decoded timestamps can have byte-identical images. Resolve
// different predictions only on uninterrupted order and a stable graph clock.
struct Phase {
    unsigned serial{};
    // Keep the fractional remainder. At 120 Hz truncating toward zero
    // on every update can hold a 3 ms bias indefinitely.
    double offset{};
    // A live submission would restart the shared detector and cancel
    // its first decoded observations. Yield only while inputs arrive.
    bool starting(int64_t start,int64_t lastInput,int64_t now) const {
        return lastInput>=start && now>=lastInput &&
               now-start<160 && now-lastInput<100;
    }
    // When enabling mid-playback, decoder creation can precede frame
    // one by half a second. Give the worker its short startup window
    // at the actual switch, only if a later input can cover recovery.
    bool protectHandoff(int64_t due,int64_t lastInput,int64_t now,int64_t newest,double fps) const {
        if(!due || !lastInput || !Prefetch::supported(fps))return false;
        const auto period=int64_t(std::ceil(1000/fps));
        return now>=due-period && now<due+180 && now>=lastInput && now-lastInput<100 &&
               newest>=now+2*period;
    }
    bool rebuilding(int64_t start,int64_t lastInput,int64_t now) const {
        return !serial && starting(start,lastInput,now);
    }
    bool refilling(int64_t start,int64_t lastInput,int64_t now,double fps,unsigned submitted,unsigned waits) const {
        // After startup a 50/60 Hz queue can still have a brief shortage.
        // Only wait for submitted work, on a limited number of callbacks.
        return (fps>=45 || (fps>=23 && fps<=31)) && serial && submitted>serial && waits<12 &&
               lastInput>=start && now>=lastInput && now-lastInput<100 && (fps<=60 || now-start<1000);
    }
    int64_t refillUntil(int64_t start,int64_t lastInput,int64_t now,double fps,unsigned submitted,
                        int64_t newestDue,unsigned newest,unsigned& waits) const {
        if(!refilling(start,lastInput,now,fps,submitted,waits) || submitted<=newest)return 0;
        if(newest && (newestDue<now-60 || newestDue>=now+12))return 0;
        // A single deadline from the original Present, including GPU
        // readback. Only spend it on outstanding work within one period.
        ++waits;
        // The refill path can take over before the first sixteen
        // buffered pictures have aired. Only spend a longer slot
        // when at least two decoded inputs are already available.
        if (fps>=55 && fps<=60 && serial<16 && submitted-serial>=2 && waits<=4)
            return now+15;
        return now+std::min<int64_t>(fps<=31?16:9,int64_t(std::ceil(1000/fps)));
    }
    static constexpr int64_t waitBudget(double fps) { return fps>60 ? 12 : 8; }
    int64_t recoveryLead(int64_t now,int64_t due,int64_t newest,double fps,
                         unsigned first,unsigned misses,bool startingJob) const {
        // Once a late worker has lost the display, chasing each due PTS
        // can restart the live tracker on every other frame. Catch up only
        // when a later input with a full processing budget already exists.
        if (first==1) return 0;
        // The first confirmed 60 Hz handoff can be followed by a burst
        // of Present callbacks. Do not skip an on-time successor on the
        // first miss. One job may already be in flight when we check
        // its successor. Never extend a late or repeated miss.
        if (fps>=55 && fps<=60 && serial && serial<16 && (first==serial+1 || first==serial+2) &&
            misses==1 && due>=now) return 0;
        if (((fps>=55 && fps<=65) || (fps>=23 && fps<=31)) && misses) {
            // Once presentation overtakes analysis, a mixed face/pose
            // pass can miss each successive display. Use only decoded
            // inputs already in the queue. Never delay presentation.
            const auto period=int64_t(std::ceil(1000/fps));
            if (due<=now+period/2 && newest>=now+2*period) return now+2*period;
        }
        if (fps<100 || (!misses && (serial || !startingJob))) return 0;
        // A 120 Hz frame can still be early by a few milliseconds and
        // already be too late to analyze and transfer. Prefer one extra
        // full budget when the decoder has supplied it, without waiting.
        const auto budget=waitBudget(fps);
        if (due>now+budget/2 || newest<now+budget) return 0;
        return now+(newest>=now+2*budget?2:1)*budget;
    }
    bool behind(int64_t now,int64_t due,double fps,bool startingJob=false,unsigned misses=0) const {
        if(fps>60 && serial && misses && !startingJob)return due<now;
        // Preserve the first decoded observation, even near its deadline.
        // Only abandon a start that's already over one frame behind.
        // After it, a slow detector must not keep chasing already shown
        // frames. Present generally starts 5 ms before the reference time.
        // At startup Present can still wait for the matching picture.
        // Keep at least 3 ms of its budget for work after the usual
        // 5 ms early callback. This never extends the display deadline.
        return fps>60 && (startingJob ? now-due>waitBudget(fps)-5-3 :
            !serial && now-due>int64_t(std::ceil(1000/fps)));
    }
    // PotPlayer paints the first decoded sample while the graph is still
    // paused, before Run can publish a stream offset. This is a preview of
    // that sample only. Never derive a playback timestamp from it.
    bool preview(bool awaiting,unsigned sample,int64_t created,int64_t now) const {
        return awaiting && !serial && sample==1 && now>=created && now-created<40;
    }
    bool adjacent(unsigned next,int64_t skew,int64_t period) const {
        return serial && next==serial+1 && std::abs(skew-offset)*5<period*2;
    }
    bool repaint(unsigned sample,int64_t age,int64_t period) const {
        return serial && serial==sample && age>=0 && age<period;
    }
    void confirm(unsigned next,int64_t skew) {
        offset=(serial && next==serial+1)?(3*offset+double(skew))*.25:double(skew);
        serial=next;
    }
};
enum class Handoff { Live, LastLive, Decoded };
struct Stamp {
    int64_t due{},frameMs{};
    // Present normally precedes the stream clock by about 5 ms. Scheduling
    // may be approximate. Using a picture still requires an exact pixel match.
    Handoff handoff(int64_t at) const {
        const auto lead=due-at-5;
        if(lead>frameMs+frameMs/2)return Handoff::Live;
        return lead>frameMs/2 ? Handoff::LastLive : Handoff::Decoded;
    }
    bool needsLive(int64_t at,bool rendered) const {
        return due>0 && (rendered || handoff(at)!=Handoff::Decoded);
    }
    bool waitForLive(int64_t at,bool priorLive,bool rendered,double fps) const {
        // A restarted 60 Hz session may still have a retired negative
        // ticket while the renderer has half a second of live originals.
        return (priorLive && needsLive(at,rendered)) ||
               (fps>=55 && fps<=60 && due>0 && handoff(at)==Handoff::Live);
    }
    bool safe(int64_t at) const {
        if(due<=0 || at<0)return false;
        return at>=due-std::max<int64_t>(40,frameMs*2) && at<=due+std::max<int64_t>(60,frameMs*2);
    }
};
// Both timestamps refer to DirectShow stream time. Use the player's
// reference clock for scheduling, never shift the stream or resample audio.
inline Stamp stamp(int64_t pts,int64_t duration,int64_t stream,int64_t now) {
    // The clock may precede Run's scheduled start. This is a signed
    // stream offset, unlike a missing reference clock (INT64_MIN).
    if(stream < -2500000 || pts<0 || (stream<0 && pts>INT64_MAX+stream) ||
       duration<75000 || duration>750000 ||
       now<0 || now>INT64_MAX-5000)return {};
    const auto lead=pts-stream;
    if(lead < -800000 || lead>50000000)return {};
    return {now+lead/10000,(duration+9999)/10000};
}
inline bool sequential(int64_t previous,int64_t duration,int64_t next) {
    return previous>=0 && next>previous && duration>=75000 && duration<=750000 &&
        std::abs((next-previous)-duration)<=duration/4;
}
inline bool acceptSpacing(int64_t previous,int64_t duration,int64_t next,double fps,bool& splice) {
    if(sequential(previous,duration,next)){splice=false;return true;}
    // Some splitters keep the nominal duration on an isolated long
    // frame. Keep queued pictures at their true times, never interpolate
    // across the missing interval or relax a repeated timing error.
    if(splice || previous<0 || next<=previous || fps<15 || fps>60 ||
       std::abs(rate(duration)-fps)>.5 || next-previous<=duration+duration/4 ||
       next-previous>duration*5/2)return false;
    splice=true;
    return true;
}
}
