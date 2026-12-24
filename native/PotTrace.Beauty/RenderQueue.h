#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>

namespace pottrace::beauty::prerender {
inline constexpr uint64_t MiB=1024*1024;
inline constexpr unsigned maxOriginals=160,maxRenders=80;
inline constexpr int64_t maxLeadUs=750000;
inline constexpr int64_t maxExtraWaitUs=1000000;

// Sizes include pitch and alignment. Charge only extra allocations. The adapter
// supplies measured free space and its share of the per-device quota.
struct Budget {
    uint64_t originalBytes{},renderBytes{},workingBytes{},freeBytes{};
    uint64_t windowBytes=256*MiB,deviceUsedBytes{},cpuBytes{},otherCpuBytes{};
};
struct Plan {
    unsigned originals{},renders{},targetFrames{};
    int64_t targetUs{},horizonUs{};
    uint64_t bytes{},hostLimit{};
};
inline Plan plan(double fps,double rate,Budget b,int64_t pipelineUs=30000,bool extended=false) {
    const double hz=fps*rate;
    if (!(fps>0 && rate>0 && hz>0 && hz<=1000000) || pipelineUs<=0 || pipelineUs>maxLeadUs ||
        !b.renderBytes || b.cpuBytes>96*MiB || b.otherCpuBytes>192*MiB-b.cpuBytes ||
        b.deviceUsedBytes>=1024*MiB) return {};
    const auto limit=std::min({b.freeBytes/4,b.windowBytes,1024*MiB-b.deviceUsedBytes})*9/10;
    if (b.workingBytes>limit || b.originalBytes>limit || b.renderBytes>limit) return {};
    auto frames=[hz](int64_t us) {return static_cast<unsigned>(std::ceil(hz*double(us)/1000000));};
    constexpr struct Tier { int64_t target,horizon; } tiers[]{
        {300000,150000},{250000,150000},{200000,150000},{150000,100000},{100000,100000},{50000,50000}};
    for (const auto& t:tiers) {
        if (!extended && t.target>250000) continue;
        const auto target=frames(t.target);
        const auto originals=1+target+frames(t.horizon)+frames(pipelineUs);
        const auto renders=target+3;
        if (originals>maxOriginals || renders>maxRenders ||
            (originals-1)*1000000.>hz*maxLeadUs) continue;
        const auto bytes=originals*b.originalBytes+renders*b.renderBytes+b.workingBytes;
        if (bytes<=limit) return {originals,renders,target,t.target,t.horizon,bytes};
    }
    return {};
}

// A segment identifies one playback instance, track and processing format.
// grant versions the local option, command covers effects, mapping and edits.
struct Version {
    uint64_t segment{},grant{},command{};
    bool operator==(const Version&) const=default;
};
struct Frame {
    uint64_t number{};
    int64_t ptsUs{},durationUs{};
    bool operator==(const Frame&) const=default;
};
struct Job {
    Frame frame;
    Version version;
    unsigned original{},render{};
    uint64_t token{};
    bool operator==(const Job&) const=default;
};
struct Output {
    Frame frame;
    Version version;
    unsigned original{};
    std::optional<unsigned> render;
    uint64_t token{};
    bool direct{};
    bool operator==(const Output&) const=default;
};
struct Depth {
    bool currentReady{};
    unsigned frames{},rendered{},direct{};
    int64_t readyUs{},renderedUs{},directUs{};
};
struct Stats {
    uint64_t submitted{},rendered{},direct{},missed{},rejected{},displayed{},dropped{};
};
enum class Pressure { full,normal,low,critical };
enum class Sync { unknown,normal,reduce,stop };

// Supply reliable (video error - audio error) in the player's own time base.
// Start fresh on seek, pause, offset change or clock remapping. No sample
// means no evidence. A stopped path needs a new clock before it can resume.
class SyncGuard {
    int64_t window_=-1,last_=-1;
    unsigned above_{},below_{},highWindows_{};
    int64_t largestLow_{},smallestHigh_=30001;
    bool spike_{},stopped_{};
public:
    Sync sample(int64_t nowUs,std::optional<int64_t> errorUs) {
        if (stopped_ || nowUs<0 || nowUs<last_) {
            stopped_=true;
            return Sync::stop;
        }
        if (!errorUs) {
            *this={};
            return Sync::unknown;
        }
        const bool spike=*errorUs>30000 || *errorUs< -30000;
        if (spike && spike_) {
            stopped_=true;
            return Sync::stop;
        }
        last_=nowUs;
        spike_=spike;
        if (window_<0) window_=nowUs;
        if (nowUs-window_>=1000000) {
            // A median threshold needs just the counts and the two middle
            // values in the tied case, independent of sample rate.
            const bool high=above_>below_ || (above_==below_ && largestLow_+smallestHigh_>20000);
            highWindows_=high && nowUs-window_<2000000 ? highWindows_+1 : 0;
            window_+=((nowUs-window_)/1000000)*1000000;
            above_=below_=0;
            largestLow_=0;
            smallestHigh_=30001;
        }
        const auto absolute=spike ? 30001 : std::abs(*errorUs);
        if (absolute>10000) {++above_;smallestHigh_=std::min(smallestHigh_,absolute);}
        else {++below_;largestLow_=std::max(largestLow_,absolute);}
        return highWindows_>=2 ? Sync::reduce : Sync::normal;
    }
};

// One gate per open or confirmed seek. The player owns the timer and can
// always cancel it. canGrow must be false on EOF, stalls or clock loss.
class StartGate {
    int64_t start_,last_,budget_{},target_=INT64_MAX;
public:
    StartGate(int64_t startUs,int64_t spentUs,int64_t refreshUs,int64_t resumeUs,bool coordinated)
        : start_(startUs),last_(startUs) {
        if (coordinated && startUs>=0 && spentUs>=0 && spentUs<maxExtraWaitUs &&
            refreshUs>0 && refreshUs<250000 && resumeUs>=0 && resumeUs<maxExtraWaitUs)
            budget_=std::max<int64_t>(0,maxExtraWaitUs-spentUs-std::max<int64_t>({30000,2*refreshUs,resumeUs}));
    }
    int64_t remainingUs(int64_t nowUs) const {
        return nowUs>=last_ && budget_ ? std::max<int64_t>(0,budget_-(nowUs-start_)) : 0;
    }
    bool wait(int64_t nowUs,Depth d,int64_t targetUs,bool canGrow) {
        target_=std::min(target_,targetUs);
        if (!canGrow || target_<=0 || !remainingUs(nowUs) || (d.currentReady && d.readyUs>=target_))
            budget_=0;
        last_=nowUs;
        return budget_>0;
    }
};

// Serialize all calls, including telemetry, on the device owner thread or
// via an external lock. Slots index separate caller-owned pools. Never keep
// the lock while waiting for a player, model or GPU operation.
class Queue {
    struct Slot {
        Frame frame;
        unsigned original{};
        std::optional<unsigned> render;
        uint64_t token{},previous{},next{};
        bool pending{},direct{};
        bool ready() const {return direct || render.has_value();}
    };
    struct Receipt {
        std::optional<Output> output;
        uint64_t lineage{};
        bool confirmed{};
    };
    unsigned originals_,renders_,head_{},size_{};
    std::array<Slot,maxOriginals> frames_{};
    std::array<unsigned,maxOriginals> references_{};
    std::array<bool,maxRenders> occupied_{};
    std::array<Job,2> jobs_{};
    std::array<Receipt,maxOriginals> borrowed_{};
    Version version_{};
    double rate_{};
    std::optional<Frame> last_;
    uint64_t serial_{},state_{},lineage_{};
    bool started_{},ended_{},enabled_{};
    std::optional<int64_t> pauseStart_;
    unsigned char misses_{};
    Pressure pressure_=Pressure::normal;
    int64_t recovering_=-1;
    Stats stats_{};

    Slot& at(unsigned i) {return frames_[(head_+i)%maxOriginals];}
    const Slot& at(unsigned i) const {return frames_[(head_+i)%maxOriginals];}
    unsigned index(Frame f) const {
        if (!size_ || f.number<at(0).frame.number) return size_;
        const auto i=f.number-at(0).frame.number;
        return i<size_ && at(unsigned(i)).frame==f ? unsigned(i) : size_;
    }
    void discard(Slot& s) {
        if (s.render) occupied_[*s.render]=false;
        s={s.frame,s.original,{},++serial_};
    }
    void invalidateDependents(unsigned i) {
        while (i<size_ && at(i).previous) discard(at(i++));
    }
    void invalidateResults() {
        ++lineage_;
        state_=0;
        for (unsigned i=0;i<size_;++i) discard(at(i));
    }
    Slot* candidate(Frame f,Version v,uint64_t previous) {
        const unsigned i=index(f);
        if (pauseStart_ || !enabled_ || v!=version_ || i==size_ || at(i).pending || at(i).ready()) return nullptr;
        if (previous && previous!=(i ? at(i-1).next : state_)) return nullptr;
        return &at(i);
    }
public:
    Queue(unsigned originals,unsigned renders)
        : originals_(std::min(originals,maxOriginals)),renders_(std::min(renders,maxRenders)) {}
    // Invalidating a segment never releases an unfinished GPU or player read.
    void reset(Version v,double rate=1.) {
        invalidateResults();
        for (unsigned i=0;i<size_;++i) --references_[at(i).original];
        head_=size_=0;
        started_=ended_=false;
        last_.reset();
        pauseStart_.reset();
        misses_=0;
        pressure_=Pressure::normal;
        recovering_=-1;
        version_=v;
        rate_=(std::isfinite(rate) && rate>0) ? rate : 0;
        enabled_=true;
    }
    void update(Version v,bool enabled=true) {
        if (v.segment!=version_.segment) reset(v,rate_);
        if (v==version_ && enabled==enabled_) return;
        version_=v;
        enabled_=enabled;
        invalidateResults();
    }
    std::optional<unsigned> push(Frame f) {
        if (pauseStart_ || ended_ || !rate_ || f.ptsUs<0 || f.durationUs<=0 || f.ptsUs>INT64_MAX-f.durationUs ||
            (last_ && (last_->number==UINT64_MAX || f.number!=last_->number+1 || f.ptsUs<last_->ptsUs)) ||
            (size_ && double(f.ptsUs-at(0).frame.ptsUs)>maxLeadUs*rate_)) return {};
        for (unsigned id=0;id<originals_;++id) if (!references_[id]) {
            ++references_[id];
            at(size_++)={f,id,{},++serial_};
            last_=f;
            return id;
        }
        return {};
    }
    // previous names the state required by this prediction. Zero marks an
    // independent observation. next is the proposed state if actually used.
    std::optional<Job> begin(Frame f,Version v,uint64_t previous=0,uint64_t next=0) {
        auto* s=candidate(f,v,previous);
        if (!s) return {};
        auto job=std::find_if(jobs_.begin(),jobs_.end(),[](const Job& j){return !j.token;});
        if (job==jobs_.end()) return {};
        for (unsigned id=0;id<renders_;++id) if (!occupied_[id]) {
            occupied_[id]=true;
            ++references_[s->original];
            s->pending=true;
            s->previous=previous;
            s->next=next;
            s->token=++serial_;
            *job={f,v,s->original,id,s->token};
            return *job;
        }
        return {};
    }
    // Call exactly once per issued job after all its GPU access has ended,
    // even when cancelled, superseded, or invalidated by a seek.
    bool complete(Job j,bool success=true) {
        auto job=std::find(jobs_.begin(),jobs_.end(),j);
        if (!j.token || job==jobs_.end()) return false;
        *job={};
        --references_[j.original];
        const auto i=index(j.frame);
        if (i<size_ && at(i).token==j.token && j.version==version_) {
            if (success) {
                at(i).pending=false;
                at(i).render=j.render;
                return true;
            }
            discard(at(i));
            invalidateDependents(i+1);
        }
        ++stats_.rejected;
        occupied_[j.render]=false;
        return false;
    }
    bool direct(Frame f,Version v,uint64_t previous=0,uint64_t next=0) {
        auto* s=candidate(f,v,previous);
        if (!s) return false;
        s->direct=true;
        s->previous=previous;
        s->next=next;
        s->token=++serial_;
        return true;
    }
    // Only borrowed under the producer's lock. A completed job may have
    // been invalidated, submitted or recycled even within one Version.
    bool queued(const Job& j) const {
        const auto i=index(j.frame);
        return j.token && j.version==version_ && i<size_ && at(i).token==j.token &&
            at(i).original==j.original && at(i).render==j.render;
    }
    std::optional<Output> select(Frame f,Version v) const {
        if (!size_ || v.segment!=version_.segment || at(0).frame!=f) return {};
        const auto& s=at(0);
        const bool valid=enabled_ && v==version_ && (!s.previous || s.previous==state_);
        return Output{f,v,s.original,valid ? s.render : std::nullopt,s.token,valid && s.direct};
    }
    // Revalidate the snapshot at acceptance. The caller releases both surfaces
    // together only after the last output read. Submission is not display proof.
    bool submit(Output out,bool accepted=true,bool singleStep=false) {
        if (!accepted || (pauseStart_ && !singleStep) || select(out.frame,out.version)!=out) return false;
        auto& s=at(0);
        const bool used=out.render || out.direct;
        if (!s.previous || !used) ++lineage_;
        state_=used ? s.next : 0;
        if (!used) invalidateDependents(1);
        if (s.render && !out.render) occupied_[*s.render]=false;
        borrowed_[out.original]={out,lineage_};
        head_=(head_+1)%maxOriginals;
        --size_;
        started_=true;
        ++stats_.submitted;
        if (out.render) ++stats_.rendered;
        else if (out.direct) ++stats_.direct;
        else if (enabled_) ++stats_.missed;
        misses_=static_cast<unsigned char>((misses_<<1) | (!used && enabled_));
        return true;
    }
    // Optional player feedback before release. A late drop cannot invalidate
    // an unrelated prediction chain after a cut or a new segment.
    bool confirm(Output out,bool displayed) {
        if (out.original>=originals_) return false;
        auto& r=borrowed_[out.original];
        if (r.output!=out || r.confirmed) return false;
        r.confirmed=true;
        if (displayed) ++stats_.displayed;
        else {
            ++stats_.dropped;
            if (r.lineage==lineage_) {
                ++lineage_;
                state_=0;
                invalidateDependents(0);
            }
        }
        return true;
    }
    bool release(Output out) {
        if (out.original>=originals_ || borrowed_[out.original].output!=out) return false;
        borrowed_[out.original]={};
        if (out.render) occupied_[*out.render]=false;
        --references_[out.original];
        return true;
    }
    Depth depth() const {
        Depth d{};
        d.currentReady=started_ || (size_ && at(0).ready());
        if (!size_) return d;
        // Add adjacent media intervals as integers. Scaling each frame
        // separately can leave a full reserve just below its target.
        int64_t total=0,rendered=0;
        for (unsigned i=started_ ? 0u : 1u;i<size_;++i) {
            const auto& s=at(i);
            if (!s.ready()) break;
            const int64_t duration=i+1<size_ ? at(i+1).frame.ptsUs-s.frame.ptsUs : s.frame.durationUs;
            if (double(total+duration)>maxLeadUs*rate_) break;
            total+=duration;
            ++d.frames;
            if (s.render) {++d.rendered;rendered+=duration;}
            else ++d.direct;
        }
        d.readyUs=static_cast<int64_t>(double(total)/rate_);
        d.renderedUs=static_cast<int64_t>(double(rendered)/rate_);
        d.directUs=d.readyUs-d.renderedUs;
        return d;
    }
    Stats stats() const {return stats_;}
    bool overloaded() const {return std::popcount(misses_)>=2;}
    Pressure pressure(int64_t nowUs,int64_t targetUs,int64_t frameUs) {
        if (targetUs<=0 || targetUs>maxLeadUs || frameUs<=0 || frameUs>maxLeadUs || nowUs<0)
            return Pressure::critical;
        const auto d=depth();
        const auto ready=d.currentReady ? d.readyUs : 0;
        const auto critical=std::max(frameUs,targetUs*3/10),low=targetUs*6/10;
        const auto level=ready<critical ? Pressure::critical :
            ready<low || overloaded() ? Pressure::low : Pressure::normal;
        if (level>=pressure_) {
            pressure_=level;
            recovering_=-1;
        } else if (ready<=(pressure_==Pressure::critical ? critical : low)+frameUs)
            recovering_=-1;
        else if (recovering_<0 || recovering_>nowUs) recovering_=nowUs;
        else if (nowUs-recovering_>=500000) {
            pressure_=level;
            recovering_=-1;
        }
        return ready>=targetUs ? Pressure::full : pressure_;
    }
    // Call on pause and at the five-second timer. Originals and outstanding
    // reader references remain intact even when the ready pool expires.
    void pause(int64_t nowUs) {
        if (!pauseStart_) pauseStart_=nowUs;
        if (*pauseStart_<0 || nowUs<*pauseStart_ || nowUs-*pauseStart_>=5000000) {
            invalidateResults();
            pauseStart_=-1;
        }
    }
    void resume(int64_t nowUs) {
        if (pauseStart_) pause(nowUs);
        pauseStart_.reset();
    }
    void end() {ended_=true;}
    bool drained() const {return ended_ && !size_;}
};
}
