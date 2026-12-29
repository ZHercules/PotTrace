#pragma once
#include "RenderQueue.h"
#include "WarpContinuity.h"
#include <cstring>
#include <span>
#include <vector>

namespace pottrace::beauty::prerender {
// Host frames are immutable. The filter keeps the VS reference until the
// corresponding delivery. Only the worker's private scratch can outlive it.
struct PlaneSet {
    const uint8_t* y; int ys;
    const uint8_t* u; int us;
    const uint8_t* v; int vs;
    static PlaneSet packed(const uint8_t* data,unsigned w,unsigned h) {
        return {data,int(w),data+w*h,int(w),data+w*h+w/2,int(w)};
    }
    bool valid(int w) const {return y && u && v && ys>=w && us>=w/2 && vs>=w/2;}
    template<class F> bool rows(unsigned w,unsigned h,F fn) const {
        for(unsigned i=0;i<h;++i)
            if(!fn(y+size_t(i)*ys,w*i,w))return false;
        for(unsigned i=0;i<h/2;++i) {
            unsigned at=w*(h+i);
            if(!fn(u+size_t(i)*us,at,w/2) || !fn(v+size_t(i)*vs,at+w/2,w/2))return false;
        }
        return true;
    }
    void copy(unsigned w,unsigned h,std::vector<uint8_t>& out) const {
        out.resize(w*h*3/2);
        rows(w,h,[&](auto p,unsigned at,unsigned n){std::memcpy(out.data()+at,p,n);return true;});
    }
    bool same(unsigned w,unsigned h,PlaneSet other) const {
        if(!valid(w) || !other.valid(w))return false;
        auto equal=[](auto a,unsigned as,auto b,unsigned bs,unsigned len,unsigned count) {
            if(count && std::memcmp(a+size_t(count/2)*as,b+size_t(count/2)*bs,len))return false;
            for(unsigned i=0;i<count;++i)
                if(std::memcmp(a+size_t(i)*as,b+size_t(i)*bs,len))return false;
            return true;
        };
        return equal(y,ys,other.y,other.ys,w,h) && equal(u,us,other.u,other.us,w/2,h/2)
            && equal(v,vs,other.v,other.vs,w/2,h/2);
    }
};

// For strictly adjacent, completely identical inputs, prevent detector
// noise from changing the warp. Rerender each timestamp separately.
struct StableInput {
    uint64_t epoch{},previous{};
    bool next(uint64_t timeline,uint64_t n,unsigned w,unsigned h,PlaneSet in,std::span<const uint8_t> last) {
        const bool adjacent=timeline && epoch==timeline && n && previous==n-1;
        epoch=timeline;previous=n;
        return adjacent && last.size()==size_t(w)*h*3/2 && !last.empty()
            && in.same(w,h,PlaneSet::packed(last.data(),w,h));
    }
};

inline bool settledWarp(std::span<const uint32_t> prior,std::span<const uint32_t> current,
                        unsigned margin=1) {
    // Equivalent inputs in the upload queue must yield identical draws.
    // Only hold a settled field. A recovering tracker on a still scene
    // otherwise pins the first weak detection until the subject moves.
    if(prior.size()!=current.size() || prior.empty())return false;
    uint64_t before=0,after=0,difference=0;
    for(size_t i=0;i<current.size();++i) {
        const uint32_t a=prior[i],b=current[i];
        if(a==0x80008080u && b==a)continue;
        for(unsigned shift:{0u,24u}) {
            const int x=int((a>>shift)&255)-128, y=int((b>>shift)&255)-128;
            before+=std::abs(x);
            after+=std::abs(y);
            difference+=std::abs(x-y);
        }
    }
    const auto lo=std::min(before,after),hi=std::max(before,after);
    return lo && (hi-lo)*12*margin<=lo && difference*3*margin<=lo;
}
inline void stabilizeStillWarp(std::span<const uint32_t> prior,std::span<uint32_t> current) {
    if(std::equal(prior.begin(),prior.end(),current.begin(),current.end()) ||
       !settledWarp(prior,current))return;
    // Color and region selection always belong to the current detection.
    // Never turn a prior jaw offset into an eye offset or vice versa.
    for(size_t i=0;i<current.size();++i) {
        if((prior[i]^current[i])&0x8000u)continue;
        current[i]=(prior[i]&0xff0000ffu)|(current[i]&0x00ffff00u);
    }
}

// Two independent fits of byte-identical decoded pixels. Intersect their
// support before rendering. Never increase an axis, restore rejected skin,
// or turn an eye correction into a jaw correction. A changing tracker or
// a disappearing region must keep its own result.
inline bool commonFit(std::span<const uint32_t> prior,std::span<uint32_t> current) {
    if(prior.empty() || prior.size()!=current.size())return false;
    if(std::equal(prior.begin(),prior.end(),current.begin()))return true;
    uint64_t before=0,after=0,diff=0;
    bool displaced=false;
    for(size_t i=0;i<current.size();++i) {
        const uint32_t a=prior[i],b=current[i];
        if(a==0x80008080u && a==b)continue;
        displaced|=((a&0xff0000ffu)!=0x80000080u || (b&0xff0000ffu)!=0x80000080u);
        const int x=int((a>>16)&255),y=int((b>>16)&255);
        before+=x;after+=y;diff+=std::abs(x-y);
    }
    if(diff*6>std::min(before,after) || (!displaced && !before) ||
       (displaced && !settledWarp(prior,current)))return false;
    for(size_t i=0;i<current.size();++i) {
        const uint32_t a=prior[i],b=current[i];
        if(a==b)continue;
        const uint32_t skin=std::min(a&0xff0000u,b&0xff0000u);
        if((a^b)&0x8000u) {
            current[i]=skin|0x80008080u;
            continue;
        }
        const auto axis=[&](unsigned shift) {
            const int x=int((a>>shift)&255)-128,y=int((b>>shift)&255)-128;
            const int z=x*y<=0?0:(std::abs(x)<std::abs(y)?x:y);
            return uint32_t(128+z)<<shift;
        };
        current[i]=axis(0)|axis(24)|skin|std::min(a&0xff00u,b&0xff00u);
    }
    return true;
}

// A completed render is its immutable input plus exact changed byte runs.
// Never truncate a large change or publish an incomplete patch.
struct FramePatch {
    static constexpr unsigned limit=1024*1024;
    struct Run {unsigned offset,length;};
    std::vector<uint8_t> bytes;
    void clear() {
        std::fill(bytes.begin(),bytes.end(),uint8_t{});
        bytes.clear();
    }
    bool encode(PlaneSet src,std::span<const uint8_t> result,unsigned w,unsigned h) {
        clear();
        if(!w || !h || w>1920 || h>1080 || ((w|h)&1) || !src.valid(w) || result.size()!=w*h*3/2)return false;
        bool ok=src.rows(w,h,[&](auto p,unsigned at,unsigned n){
            auto q=result.data()+at;
            if(!std::memcmp(p,q,n))return true;
            unsigned first=0;
            while(first+64<=n && !std::memcmp(p+first,q+first,64))first+=64;
            while(n>=first+64 && !std::memcmp(p+n-64,q+n-64,64))n-=64;
            Run run{at+first,n-first};
            size_t start=bytes.size();
            if(start+sizeof(run)+run.length>limit)return false;
            const size_t needed=start+sizeof(run)+run.length;
            if(bytes.capacity()<needed)
                bytes.reserve(std::min<size_t>(limit,std::max(needed,bytes.capacity()*2+4096)));
            bytes.resize(needed);
            std::memcpy(bytes.data()+start,&run,sizeof(run));
            std::memcpy(bytes.data()+start+sizeof(run),q+first,run.length);
            return true;
        });
        if(!ok)clear();
        return ok;
    }
    bool apply(std::span<uint8_t> result) const {
        size_t at=0;
        while(at<bytes.size()) {
            Run run{};
            if(bytes.size()-at<sizeof(run))return false;
            std::memcpy(&run,bytes.data()+at,sizeof(run));
            at+=sizeof(run);
            if(!run.length || run.offset>=result.size() || result.size()-run.offset<run.length ||
                bytes.size()-at<run.length)return false;
            std::memcpy(result.data()+run.offset,bytes.data()+at,run.length);
            at+=run.length;
        }
        return true;
    }
};

// Give a contended producer one bounded turn to start. A producer that
// never achieves verified draws cannot keep suppressing normal rendering.
struct Handoff {
    Version owner{};
    uint64_t since{};
    void request(Version v,uint64_t now) {
        if(v!=owner){owner=v;since=now;}
    }
    bool active(Version v,uint64_t now) const {
        return v.segment && owner==v && now>=since && now-since<160;
    }
};

inline unsigned firstRenderLead(double fps) {
    return std::max(2u,unsigned(std::ceil(.04*fps)));
}

struct DeliveryHealth {
    unsigned warm{};
    uint8_t misses{};
    uint64_t first{};
    bool bypass(bool delivered,uint64_t now) {
        // Filling the buffer and bringing up the device can span many
        // 120 Hz frames. Exclude this interval without delaying playback.
        if(!warm)first=now;
        // Count attempts. A blocked pipeline may never deliver even one
        // frame and must not keep restarting the grace period forever.
        if(warm<8) {++warm;return false;}
        if(now<first || now-first<400)return false;
        misses=uint8_t((misses<<1)|!delivered);
        return std::popcount(misses)>=3;
    }
};
// Keep the host's buffer ceiling separate from actual production. A
// single stall is useful evidence, repeated slow work cannot be cured
// by retaining ever more inputs. Only charge time actually spent working.
class AdaptiveReserve {
    unsigned hz,base,ceiling,goal,quiet{},samples{};
    int64_t period;
public:
    AdaptiveReserve(double fps,unsigned slots,unsigned initial=0):hz(unsigned(std::ceil(fps))),
        base(std::min(slots,initial?initial:unsigned(std::ceil(fps*.25)))),ceiling(slots),goal(base),
        period(int64_t(1000000/fps)) {}
    unsigned target() const {return goal;}
    void observe(unsigned ready,int64_t costUs) {
        if(samples<hz/2){++samples;return;}
        const bool spike=costUs>=3*period;
        if(spike || (ready<base*3/5 && costUs<period)) {
            const auto extra=unsigned(std::min<int64_t>(hz/4,std::max<int64_t>(1,costUs/period)));
            goal=std::min(ceiling,std::max(goal,base+extra));
            quiet=0;
        } else if(ready+1>=goal && costUs<period*2) {
            if(++quiet>=hz*3) {goal=base;quiet=0;}
        } else quiet=0;
    }
};

// Stay live while a failed producer cools down. Retry only with a fresh
// prediction chain, and never while a different movie or command is bound.
struct RetryWindow {
    Version owner{};
    uint64_t until{};
    unsigned attempts{};
    void pause(Version v,uint64_t now) {
        if(owner!=v || now>=until+5000)attempts=0;
        owner=v;
        until=now+(350ull<<std::min(4u,attempts));
        if(attempts<4)++attempts;
    }
    bool active(Version v,uint64_t now) const {return v.segment && owner==v && now<until;}
};

struct RetiredDraw {
    Version stopped{};
    void stop(Version v) {
        if(v.segment && v.command && !blocks(v))stopped=v;
    }
    bool blocks(Version v) const {
        return stopped.segment && stopped.grant==v.grant &&
            (v.command>>41)<=(stopped.command>>41);
    }
};

// Every draw slot can still contain an identical decoded reconstruction.
inline constexpr unsigned stagedCount=8,stableCount=10;
inline constexpr uint64_t filterLimit=240*MiB;
inline Plan filterCapacity(int w,int h,double fps,uint64_t available=filterLimit) {
    if(w<160 || h<90 || w>1920 || h>1080 || ((w|h)&1) || !(fps>=15 && fps<=120))return {};
    const uint64_t size=uint64_t(w)*h*3/2;
    const uint64_t map=384ull*(384*std::min(w,h)/std::max(w,h))*sizeof(uint32_t);
    const auto limit=std::min(available,filterLimit);
    // Reserve, analysis and host handoff share the same decoded originals.
    // Charge every held frame, both worker buffers, the full patch capacity,
    // draw slots and detection maps, even before they are populated.
    struct Tier {unsigned reserveMs,analysisMs;};
    constexpr Tier tiers[]={{500,150},{400,150},{350,150},{300,150},{300,100},
                             {275,125},{250,150},{250,134},{200,150},{150,100},{100,50},{50,50}};
    for(auto tier:tiers) {
        const auto target=unsigned(std::ceil(fps*tier.reserveMs/1000));
        const auto horizon=unsigned(std::floor(fps*tier.analysisMs/1000));
        const unsigned originals=target+horizon+4,renders=target+2;
        if(originals>62 || originals-2>unsigned(fps*.75))continue;
        const uint64_t alignment=4*warp::tiles*warp::side*warp::side+
            2*map;
        // One immutable repaint source and one private reconstruction.
        const uint64_t bytes=(originals+2+stagedCount+2)*size+(renders+stagedCount+1)*FramePatch::limit+
            // CPU masks for host, shared reply and render job (<= 3 x 2.5 MiB).
            stableCount*map+alignment+MiB+8*MiB;
        if(bytes<=limit)
            return {originals,renders,target,int64_t(target*1000000/fps),int64_t(tier.analysisMs)*1000,bytes,limit};
    }
    return {};
}

inline bool fitsStride(Plan plan,unsigned w,unsigned h,PlaneSet p) {
    if(!plan.originals || !p.valid(w))return false;
    const uint64_t padding=uint64_t(h)*(p.ys-w)+uint64_t(h/2)*(uint64_t(p.us)+p.vs-w);
    return plan.bytes+padding*plan.originals<=plan.hostLimit;
}

struct FitKey {
    uint64_t timeline{},group{};
    bool operator==(const FitKey&) const=default;
};
struct LateFrame {
    using Handles=std::array<uint64_t,3>;
    Version version{};
    uint64_t created{},order{};
    FitKey fit{};
    bool earlier(const LateFrame& other) const {
        return created<other.created || (created==other.created && order<other.order);
    }
    unsigned w{},h{};
    std::vector<uint8_t> original;
    FramePatch changes;
    bool effect{};
    Handles matched{},alternate{};
    void resetUploads() {matched={};alternate={};}
    void forget(uint64_t id) {
        for(auto& value:matched)if(value==id)value=0;
        for(auto& value:alternate)if(value==id)value=0;
    }
    bool assign(Version value,uint64_t now,unsigned width,unsigned height,PlaneSet input,const FramePatch* patch) {
        version={};fit={};resetUploads();
        if (!value.segment || !value.command || !input.valid(width) ||
            !width || !height || width>1920 || height>1080 || ((width|height)&1))return false;
        w=width;h=height;
        input.copy(w,h,original);
        effect=patch!=nullptr;
        changes.clear();
        if(patch) {
            if(patch->bytes.size()>FramePatch::limit)return false;
            if(changes.bytes.capacity()<patch->bytes.size())changes.bytes.reserve(std::min<size_t>(FramePatch::limit,patch->bytes.capacity()));
            changes.bytes=patch->bytes;
        }
        version=value;created=now;
        return true;
    }
    // The producer intersects independently verified fits of the same
    // decoded image. Its intersection may narrow while an earlier draw
    // is staged. Only revise an unconsumed, byte-identical member.
    bool refine(const LateFrame& next) {
        if(!effect || !next.effect || !version.segment || version!=next.version ||
           !fit.timeline || !fit.group || fit!=next.fit || order>=next.order ||
           next.created<created || next.created-created>=500 || w!=next.w || h!=next.h ||
           original!=next.original || next.changes.bytes.size()>FramePatch::limit)return false;
        if(changes.bytes!=next.changes.bytes) {
            changes.bytes.reserve(next.changes.bytes.size());
            changes.clear();
            changes.bytes=next.changes.bytes;
        }
        return true;
    }
    bool resolve() {
        version={};
        return effect && changes.apply(original);
    }
    void observe(uint64_t resource,unsigned width,unsigned height,const void* src,unsigned pitch) {
        if(!version.segment || !resource)return;
        forget(resource);
        for(unsigned i=0;i<3;++i) {
            if(!src || width!=(i?w/2:w) || height!=(i?h/2:h) || pitch<width)continue;
            const auto target=original.data()+(i?w*h+(i-1)*w/2:0);
            // Early rejection only. Success always requires every row.
            if(std::memcmp(target+w*(height/2),static_cast<const uint8_t*>(src)+size_t(height/2)*pitch,width))continue;
            bool equal=true;
            for(unsigned row=0;row<height;++row)
                if(std::memcmp(target+w*row,static_cast<const uint8_t*>(src)+size_t(row)*pitch,width)){
                    equal=false;break;
                }
            // Neutral chroma can match both planes. Require two distinct
            // uploads and keep evidence for each until this draw.
            if(equal){alternate[i]=matched[i];matched[i]=resource;}
        }
    }
    bool ready(Version current,uint64_t now,Handles handles) const {
        for(unsigned i=0;i<3;++i)if(matched[i]!=handles[i] && alternate[i]!=handles[i])return false;
        return version.segment && current==version && now>=created && now-created<500 &&
            handles[0] && handles[1] && handles[2] && handles[1]!=handles[2] &&
            handles[0]!=handles[1] && handles[0]!=handles[2];
    }
};

// An additional Present can upload the just-confirmed source again, without
// consuming a new filter output. Require new evidence for ALL three planes.
// A new timeline, an ambiguous draw or even one changed byte wins immediately.
struct Repaint {
    LateFrame frame;
    std::vector<uint8_t> work;
    uint64_t ticket{},at{};
    unsigned remaining{};
    bool confirmed{};
    void remember(const LateFrame& source,uint64_t n) {
        confirmed=false;
        frame=source;
        frame.resetUploads();
        remaining=2;
        ticket=n;
    }
    void confirm(uint64_t n,Version version,uint64_t now) {
        confirmed=remaining && n && ticket==n && version==frame.version && frame.effect;
        if(confirmed && remaining==2)at=now;
    }
    LateFrame* take(Version version,uint64_t now,LateFrame::Handles ids,bool conflict) {
        const bool ok=confirmed && !conflict && now>=at && now-at<=50 && frame.ready(version,now,ids);
        confirmed=false;
        frame.resetUploads();
        if(ok)--remaining;
        else remaining=0;
        return ok?&frame:nullptr;
    }
};

// Consume equivalent uploads in arrival order. If the same source pixels
// have different proposed outputs there is no proof which was intended.
// Reject the draw. In A-B-A, deleting both A entries would let the next
// A consume a much later cycle and retire B before the player uploads it.
// Keep both candidates ambiguous until an intervening match advances
// the queue. A contiguous run has no such evidence, retire it together.
inline LateFrame* matchDraw(std::array<LateFrame,stagedCount>& frames,Version v,uint64_t now,
                            LateFrame::Handles ids,bool& conflict) {
    LateFrame *hit=nullptr,*last=nullptr;
    conflict=false;
    for(auto& f:frames) {
        if(!f.ready(v,now,ids))continue;
        if(hit && (hit->effect!=f.effect || hit->changes.bytes!=f.changes.bytes))conflict=true;
        if(!hit || f.earlier(*hit))hit=&f;
        if(!last || last->earlier(f))last=&f;
    }
    if(!conflict)return hit;
    const bool separated=std::any_of(frames.begin(),frames.end(),[&](const LateFrame& f){
        return f.version==v && hit->earlier(f) && f.earlier(*last) && now>=f.created &&
               now-f.created<500 && !f.ready(v,now,ids) && f.original!=hit->original;
    });
    for(auto& f:frames)if(f.ready(v,now,ids)) {
        if(!separated)f.version={};
        f.resetUploads();
    }
    return nullptr;
}

// The adapter feeds one ordered stream. Once a later upload has a unique
// match, an unconsumed earlier slot must not compete on a return pan.
inline unsigned retireEarlier(std::array<LateFrame,stagedCount>& frames,const LateFrame& hit) {
    unsigned retired=0;
    for(auto& f:frames)if(f.version==hit.version && f.earlier(hit)) {
        f.version={};
        f.resetUploads();
        ++retired;
    }
    return retired;
}

// Filter output can run concurrently with a multi-plane upload. A ring
// cursor alone can overwrite the current image even when another slot
// has been consumed. Only retire unmatched entries on overflow.
inline std::optional<unsigned> nextSlot(const std::array<LateFrame,stagedCount>& frames,
                                        Version v,uint64_t now) {
    std::optional<unsigned> oldest;
    for(unsigned i=0;i<frames.size();++i){
        const auto& f=frames[i];
        if(f.version!=v || (now>=f.created && now-f.created>=500))return i;
        if(f.matched!=LateFrame::Handles{} || f.alternate!=LateFrame::Handles{})continue;
        if(!oldest || f.earlier(frames[*oldest]))oldest=i;
    }
    return oldest;
}
}
