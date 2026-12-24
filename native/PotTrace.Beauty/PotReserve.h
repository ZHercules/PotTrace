#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
namespace pottrace::beauty::potqueue {
// Private StudioSampleV1 conventions. No clock is INT64_MIN. A new
// segment with a working reference clock can be awaiting Run instead.
constexpr int64_t awaitingRun=INT64_MIN+1;
constexpr unsigned runNotice=2;
constexpr int64_t retryDelay=1500;
inline bool deferRetry(int64_t now,int64_t until,int64_t stream,uint64_t failed=0,uint64_t current=0) {
    // A fresh DirectShow segment can start before the previous segment's
    // cooldown expires. Still prevent loops within its 180 ms opening.
    const bool fresh=stream==awaitingRun || (current && failed && current!=failed);
    return now<until && (!fresh || until-now>retryDelay-180);
}
// Keep decoded samples, renderer originals, final images, and the
// handoff to the presentation thread within one bounded host budget.
struct Budget { unsigned goal, ceiling; uint64_t bytes; };
constexpr uint64_t MiB=1024*1024;
// Three samples can be in the decoder/renderer, two are analysis inputs
// and one is being rendered. Do not count any of them as finished frames.
constexpr unsigned graphSlots=3,workSlots=3;
constexpr uint64_t highRateLimit=544*MiB;
inline uint64_t graphLimit(double fps) {return (fps>60?120:96)*MiB;}
inline double rate(int64_t duration) {
    if(duration<83333 || duration>666667)return 0;
    const double hz=10000000./duration;
    return std::abs(hz-std::round(hz))<.002?std::round(hz):hz;
}
inline Budget layout(unsigned w,unsigned h,double fps,uint64_t available=highRateLimit) {
    if(w<160 || h<90 || w>1920 || h>1080 || ((w|h)&1) || !(fps>=15 && fps<=120))return {};
    const uint64_t frame=uint64_t(w)*h;
    const uint64_t limit=std::min(fps>60?highRateLimit:240*MiB,available);
    const uint64_t overhead=frame*12+6*MiB;
    if(limit<=overhead)return {};
    // Queued NV12 occupies less than the BGRA original that replaces it.
    // Charge the graph's NV12 separately. The output pool is shared so
    // larger changes can use room left by a smaller face on another frame.
    const auto slots=unsigned(std::min<uint64_t>(64,(limit-overhead)/(frame*7)));
    if(slots<7)return {};
    const auto ceiling=std::min(slots-graphSlots,unsigned(std::ceil(fps*.5)));
    return {std::min(ceiling,unsigned(std::ceil(fps*.25))),ceiling,overhead+(ceiling+graphSlots)*frame*7};
}
inline unsigned poolSlots(Budget budget,double fps) {
    if(!budget.goal)return 0;
    // The allocator can only grow before the pins connect. Keep room for
    // a short workload spike, independently of the asynchronous pin FIFO.
    const auto extra=unsigned(std::ceil(fps*.1));
    const auto depth=std::min({fps>60?40u:30u,budget.ceiling,budget.goal+extra});
    return depth+graphSlots;
}
inline unsigned deliveryDepth(Budget budget,unsigned target,double fps) {
    return std::min(budget.ceiling,target+(fps>60?workSlots:0));
}
// The graph can burst an entire allocator's worth of originals on Run.
// Two unconverted NV12 samples (3 bytes/pixel) fit within the allowance
// of a single BGRA original (4 bytes/pixel). Reserve the last slot for
// conversion. Output patches and the graph allocator are charged apart.
inline bool fits(Budget budget,size_t ready,size_t pending) {
    const size_t limit=budget.ceiling+graphSlots-1;
    return budget.goal && ready<=limit && pending<=2*(limit-ready);
}
struct Crop {
    unsigned left{},top{},right{},bottom{};
    bool operator==(const Crop&) const=default;
    unsigned pitch() const {return 4*(right-left);}
    unsigned bytes() const {return pitch()*(bottom-top);}
};
// Beauty.hlsl returns the original pixel where the mask is neutral and
// displacement is zero. A two-texel halo covers the bilinear footprint
// and rounding at non-integral thumbnail scales.
inline Crop bounds(const uint32_t* mask,unsigned cols,unsigned rows,unsigned w,unsigned h) {
    unsigned l=cols,t=rows,r=0,b=0;
    for(unsigned y=0;y<rows;++y)for(unsigned x=0;x<cols;++x){
        if(mask[y*cols+x]==0x80008080u)continue;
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
    bool rebuilding(int64_t start,int64_t lastInput,int64_t now) const {
        return !serial && starting(start,lastInput,now);
    }
    bool refilling(int64_t start,int64_t lastInput,int64_t now,double fps,unsigned submitted,unsigned waits) const {
        // A short starvation burst can follow the first successful paints.
        // Never wait for the decoder itself or turn this into a steady delay.
        return fps>60 && serial && submitted>serial && waits<12 &&
               lastInput>=start && now>=lastInput && now-lastInput<100 && now-start<1000;
    }
    int64_t refillUntil(int64_t start,int64_t lastInput,int64_t now,double fps,unsigned submitted,
                        int64_t newestDue,unsigned newest,unsigned& waits) const {
        if(!refilling(start,lastInput,now,fps,submitted,waits) || submitted<=newest)return 0;
        if(newest && (newestDue<now-60 || newestDue>=now+12))return 0;
        // A single deadline from the original Present, including GPU
        // readback. Only spend it on outstanding work within one period.
        ++waits;
        return now+std::min<int64_t>(9,int64_t(std::ceil(1000/fps)));
    }
    static constexpr int64_t waitBudget(double fps) { return fps>60 ? 12 : 8; }
    int64_t recoveryLead(int64_t now,int64_t due,int64_t newest,double fps,
                         unsigned first,unsigned misses,bool startingJob) const {
        // Once a late worker has lost the display, chasing each due PTS
        // can restart the live tracker on every other frame. Catch up only
        // when a later input with a full processing budget already exists.
        if (fps<100 || first==1 || (!misses && (serial || !startingJob))) return 0;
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
    void confirm(unsigned next,int64_t skew) {
        offset=(serial && next==serial+1)?(3*offset+double(skew))*.25:double(skew);
        serial=next;
    }
};
struct Stamp {
    int64_t due{},frameMs{};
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
       now<0 || now>INT64_MAX-1000)return {};
    const auto lead=pts-stream;
    if(lead < -800000 || lead>9500000)return {};
    return {now+lead/10000,(duration+9999)/10000};
}
inline bool sequential(int64_t previous,int64_t duration,int64_t next) {
    return previous>=0 && next>previous && duration>=75000 && duration<=750000 &&
        std::abs((next-previous)-duration)<=duration/4;
}
}
