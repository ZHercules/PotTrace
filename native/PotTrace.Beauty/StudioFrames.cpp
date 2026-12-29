// Studio filter for a player-owned decoded clip. The filter is an
// optional, separate build target and never opens the original movie.
#include "DecodedRender.h"
#include "LateFrame.h"
#ifdef POTTRACE_CONTINUITY_PROBE
#include "../../probes/DirectShowProbe/Continuity.h"
#endif
#include "../PotTrace.Bridge/include/MotionSource.h"
#include "../PotTrace.Mpv/Surface.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace pottrace::beauty::prerender {
using namespace preview;
namespace {
std::atomic<uint64_t> nextTimeline{1};
using Planes=PlaneSet;
using Stage=int (*)(Version,unsigned,unsigned,PlaneSet,const FramePatch*,FitKey) noexcept;
struct Adapter {
    HMODULE module{};
    Stage fn{};
    Adapter() {
        if(GetModuleHandleExW(0,L"PotTraceFace.addon64",&module))
            fn=reinterpret_cast<Stage>(GetProcAddress(module,"PotTrace_StageFrameV3"));
    }
    ~Adapter(){if(module)FreeLibrary(module);}
};
// Aggregate diagnostics only in an explicitly instrumented test process.
struct Metrics {
    enum Key { Pull,Staged,NotStarted,Working,Rejected,StageFailed,Contended,BusyJob,
               Prepare,Wait,Missing,Finish,Patch,Stale,Bypass,Jobs,CopyUs,ModelUs,DrawUs,JobUs,
               Job8ms,Job12ms,Job20ms,Job40ms,PeakUs,Lead0,LeadLow,LeadFull,Stalls,StallMs,Depth0,
               Total=Depth0+maxRenders+1 };
    LONG* data{};
    using Clock=std::chrono::steady_clock;
    Metrics() {
        wchar_t key[34]{};
        if(GetEnvironmentVariableW(L"POTTRACE_DRAW_COUNTERS",key,34)!=32 ||
           wcsspn(key,L"0123456789abcdef")!=32)return;
        const auto id=std::wstring(L"Local\\PotTrace.RenderMetrics.")+key;
        if(auto handle=OpenFileMappingW(FILE_MAP_WRITE,FALSE,id.c_str())) {
            data=static_cast<LONG*>(MapViewOfFile(handle,FILE_MAP_WRITE,0,0,Total*sizeof(LONG)));
            CloseHandle(handle);
        }
    }
    ~Metrics(){if(data)UnmapViewOfFile(data);}
    void add(Key i,LONG n=1) const {if(data)InterlockedExchangeAdd(data+i,n);}
    void sample(unsigned ready) const {
        if(data)InterlockedIncrement(data+Depth0+std::min(ready,maxRenders));
    }
    void pauseTestWorker() const {
        if(!data)return;
        const LONG ms=InterlockedExchange(data+StallMs,0);
        if(ms==50 || ms==100 || ms==150 || ms==200 || ms==400) {
            add(Stalls);
            Sleep(DWORD(ms));
        }
    }
    Status late(Key i) const {add(i);return Late;}
    void elapsed(Key i,Clock::time_point t) const {
        if(!data)return;
        auto us=LONG(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-t).count());
        add(i,us);
        if(i==JobUs) {
            add(Jobs);
            if(us>8000)add(Job8ms);
            if(us>12000)add(Job12ms);
            if(us>20000)add(Job20ms);
            if(us>40000)add(Job40ms);
            if(us>data[PeakUs])InterlockedExchange(data+PeakUs,us);
        }
    }
};
struct Original {
    Planes planes{};
    lookahead::Frame sample;
};
struct Pending {
    Frame frame;
    unsigned slot;
    bool started=false,resetApplied=false;
    FitKey fit{};
    Job rendered{};
};
struct Stream {
    Adapter adapter;
    Metrics metrics;
    Stage stage() const {return adapter.fn;}
    const unsigned w,h;
    const double fps;
    const Plan limits;
    const std::wstring id=name(GetCurrentProcessId(),start(GetCurrentProcess()));
    mpv::SurfaceLink media{false};
    std::mutex mutex;
    std::condition_variable wake;
    Queue queue;
    Version version{},unsupported{};
    RetryWindow retry;
    AdaptiveReserve reserve;
    DeliveryHealth health;
    bool firstJob=true;
    uint64_t generation=nextTimeline++, predecessor=0, serial=0;
    int matrix=0;
    bool fullRange=false;
    std::deque<Pending> pending;
    std::vector<Original> originals;
    std::vector<FramePatch> renders;
    std::vector<uint8_t> scratch,finished;
    StableInput stable;
    warp::Guide guides[3];
    warp::State geometry;
    unsigned future{};
    bool repeatsNext{};
#ifdef POTTRACE_CONTINUITY_PROBE
    continuity::Trace trace;
#endif
    std::array<std::vector<uint32_t>,stableCount> maps;
    std::array<LONG,stableCount> poses{};
    std::array<uint64_t,stableCount> groups{};
    std::optional<size_t> repeat;
    std::atomic<bool> failed=false;
    std::jthread worker;
    std::vector<lookahead::Frame> samples;
    std::unique_ptr<DecodedRender> gpu;
    int analysisMs=0;
    Stream(int width,int height,double rate,Plan p):w(width),h(height),fps(rate),limits(p),
        queue(p.originals,p.renders),reserve(rate,p.targetFrames),originals(p.originals),renders(p.renders) {
        samples.reserve(lookahead::maxDecodedFrames);
    }
    ~Stream() {
        if (worker.joinable()) {
            {std::lock_guard lock(mutex);worker.request_stop();}
            wake.notify_one();
            worker.join();
        }
        if (version.segment) if(auto clear=stage())clear(version,0,1,{},nullptr,{});
        scrub();
    }
    void scrub(std::unique_lock<std::mutex>* lock=nullptr) {
        auto device=std::move(gpu);
        for (auto& o:originals) {
            o.planes={};
            SecureZeroMemory(&o.sample,sizeof o.sample);
        }
        auto erase=[]<class T>(std::vector<T>& bytes) {
            if(!bytes.empty())SecureZeroMemory(bytes.data(),bytes.size()*sizeof(T));
            std::vector<T>().swap(bytes);
        };
        for(auto& r:renders)erase(r.bytes);
        erase(scratch);erase(finished);
        geometry.clear();
        erase(geometry.previous.patches);
        erase(geometry.history);erase(geometry.next);
        for(auto& g:guides){g.clear();erase(g.patches);}
        for(auto& m:maps)erase(m);
        stable={};repeat.reset();
        SecureZeroMemory(samples.data(),samples.size()*sizeof(lookahead::Frame));
        samples.clear();
        // Only the worker owns the device. Allow new inputs and teardown
        // requests to proceed while the old driver's command list drains.
        if(lock)lock->unlock();
        if(device && device->context) {
            device->context->ClearState();
            device->context->Flush();
        }
        device.reset();
        if(lock)lock->lock();
    }
    bool format(int value,int full) {
        if ((value!=1 && value!=5 && value!=6) || (full!=0 && full!=1)) return false;
        if (matrix) return matrix==value && fullRange==bool(full);
        if (worker.joinable()) return false;
        matrix=value;
        fullRange=bool(full);
        return true;
    }
    Version active(Channel* c) const {
        auto screen=media.view;
        const LONG token=screen?screen->bound:0;
        if (failed || !c || !screen || token<=0 || screen->current!=token || !screen->matches(token) ||
            c->playerStart!=start(GetCurrentProcess()) ||
            c->online!=1 || !c->worker || !c->heartbeat || GetTickCount64()-c->heartbeat>900 ||
            c->paused || c->clear || c->prerender!=1 || c->rendererApi!=11 ||
            c->control.flags || c->control.compare || c->control.edits.count || c->control.edits.target) return {};
        if (!stage()) return {};
        auto cmd=InterlockedCompareExchange64(&c->command,0,0);
        auto hwnd=reinterpret_cast<HWND>(c->surface);
        DWORD pid=0;
        if (!hwnd || !GetWindowThreadProcessId(hwnd,&pid) || pid!=GetCurrentProcessId() ||
            GetAncestor(hwnd,GA_ROOT)!=reinterpret_cast<HWND>(c->main)) return {};
        auto seg=motion::segment(false,token);
        // A speed change invalidates the unit-rate buffer.
        const auto hz=motion::fps(false,token);
        if (std::abs(hz-fps)>.01 || screen->bound!=token) return {};
        if (!seg || !decode(cmd) || (cmd&meshFlag) || c->control.revision!=(cmd>>revisionShift)) return {};
        return {seg,(uint64_t(DWORD(c->worker))<<32)|DWORD(token),uint64_t(cmd)};
    }
    void invalidate(Version current) {
        if (version.segment) if(auto clear=stage())clear(version,0,1,{},nullptr,{});
        queue.reset(current);
        pending.clear();
        version=current;
        health={};
        reserve=AdaptiveReserve(fps,limits.targetFrames);
        firstJob=true;
        generation=nextTimeline++;
        predecessor=0;
        analysisMs=0;
        wake.notify_one();
    }
    int window() {
        Link link(id);
        auto current=active(link.c);
        std::lock_guard lock(mutex);
        if(current.segment && (current==unsupported || retry.active(current,GetTickCount64())))return 0;
        if (current!=version) invalidate(current);
        if(!current.segment)return 0;
        return int(limits.originals-2-(limits.targetFrames-reserve.target()));
    }
    int input(Frame f,Planes src) {
        Link link(id);
        auto current=active(link.c);
        std::lock_guard lock(mutex);
        if (current!=version) invalidate(current);
        if (!version.segment || !matrix) return 0;
        if(!fitsStride(limits,w,h,src)) {unsupported=current;invalidate({});return 0;}
        auto slot=queue.push(f);
        if (!slot) {invalidate(current);return 0;}
        auto& in=originals[*slot];
        in.planes=src;
        in.sample.epoch=version.segment;
        in.sample.mediaUs=f.ptsUs;
        for (unsigned y=0;y<lookahead::rows;++y) for (unsigned x=0;x<lookahead::columns;++x) {
            unsigned row=(2*y+1)*h/(2*lookahead::rows), col=(2*x+1)*w/(2*lookahead::columns);
            in.sample.luma[y*lookahead::columns+x]=src.y[size_t(src.ys)*row+col];
        }
        pending.push_back({f,*slot});
        if (!worker.joinable()) worker=std::jthread([this](std::stop_token stop) {
            try { run(stop); } catch (...) { failed=true; }
        });
        wake.notify_one();
        return 1;
    }
    int output(Frame f,Planes dst) {
        Link link(id);
        auto c=link.c;
        std::lock_guard lock(mutex);
        auto current=active(c);
        if (current!=version) invalidate(current);
        if (!version.segment || pending.empty() || !dst.valid(int(w))) return 0;
        if (f.number<pending.front().frame.number) return 0; // earlier unprocessed requests
        auto out=queue.select(f,current);
        if (!out || !originals[out->original].planes.same(w,h,dst)) {invalidate(current);return 0;}
        if (active(c)!=current || !queue.submit(*out)) {invalidate({});return 0;}
        metrics.add(Metrics::Pull);
        const bool resetApplied=pending.front().resetApplied;
        if(!out->render && !out->direct)
            metrics.add(resetApplied?Metrics::Rejected:pending.front().started?Metrics::Working:Metrics::NotStarted);
        // A failed prediction already started an independent timeline.
        // Repeating the reset when its original reaches the display would
        // also cancel a healthy job several frames in the future.
        if (!out->render && !out->direct && !resetApplied) {
            generation=nextTimeline++;
            predecessor=0;
        }
        bool staged=false;
        if (out->render || out->direct) {
            const FramePatch* patch=out->render?&renders[*out->render]:nullptr;
            // A later, still queued measurement can narrow a common fit
            // before either frame reaches the drawing adapter. Borrow its
            // patch only after checking this output's full original again.
            const auto fit=pending.front().fit;
            if(patch && fit.group)for(auto p=pending.rbegin();p!=pending.rend();++p) {
                if(p->fit!=fit || !queue.queued(p->rendered))continue;
                if(originals[p->slot].planes.same(w,h,dst))patch=&renders[p->rendered.render];
                break;
            }
            if (auto publish=stage()) staged=publish(current,w,h,dst,patch,fit)!=0;
            metrics.add(staged?Metrics::Staged:Metrics::StageFailed);
        }
        pending.pop_front();
        if(out->render && *out->render>=reserve.target()+2) {
            auto& bytes=renders[*out->render].bytes;
            SecureZeroMemory(bytes.data(),bytes.size());
            std::vector<uint8_t>().swap(bytes);
        }
        queue.release(*out);
        wake.notify_one();
        if (active(c)!=current) {invalidate({});return 0;} // Python still owns the unmodified original
        auto depth=queue.depth();
        metrics.sample(staged?depth.rendered:0);
        const auto cmd=LONG64(version.command);
        if (out->render || out->direct)
            c->buffer.publish(cmd,2,LONG(depth.readyUs/1000),LONG(depth.rendered),analysisMs);
        else InterlockedExchange64(&c->buffer.tick,0);
        if(!staged)InterlockedIncrement(&c->missed);
        if(health.bypass(staged,GetTickCount64())){
            // Keep playback moving. Retain the backoff across the Python
            // reset, then allow a new independent run on this same clip.
            metrics.add(Metrics::Bypass);
            retry.pause(current,GetTickCount64());
            invalidate({});
            InterlockedExchange64(&c->buffer.tick,0);
            return -1;
        }
        // Only the actual draw can acknowledge effect delivery.
        return staged?1:0;
    }
    Status process(Job j,uint64_t timeline,Link& link,size_t lead,bool identical) {
        // This worker has already borrowed future frames. Keep the live
        // Present deadline independent of the worker's GPU readback.
        const auto wait=std::chrono::milliseconds(std::clamp(int(lead*500/fps),10,32));
        auto c=link.c;
        if (active(c)!=j.version) return Late;
        if (c->state==Busy || !link.freeze(j.version.command) || c->job.flags ||
            c->job.compare || c->job.edits.count || !c->jobShape.valid()) return metrics.late(Metrics::BusyJob);
        auto settings=decode(j.version.command);
        if (!settings) return Late;
        if (c->jobShape.active()) {
            c->job.edits.slim=settings->slim;
            c->job.edits.eyes=settings->eyes;
            settings->slim=settings->eyes=100;
        }
        auto& ticket=c->ticket;
        ticket.fps=LONG(std::ceil(fps));
        // Use the same analysis grid across live and decoded frames.
        // The original and the rendered output retain their full size.
        const bool simpleBody=!link.makeup.enabled(c->job.revision) && c->jobShape.body() && canTrackBetweenDetections(false,c->job.edits,c->jobShape);
        const unsigned extent=fps>=100 && simpleBody ? 256 :
            faceExtent(ticket.fps,false,c->job.edits,c->jobShape,
                       gpu->rect.right-gpu->rect.left,gpu->rect.bottom-gpu->rect.top);
        if (!(identical && gpu->prepareIdentical(*c,extent))) {
            if (!gpu->effect.prepare(gpu->device.Get(),gpu->back.Get(),gpu->rect,extent) ||
                !gpu->prepare(scratch,*c,wait))return metrics.late(Metrics::Prepare);
        }
        if(active(c)!=j.version)return metrics.late(Metrics::Prepare);
        // Predictions restrict strength. The current image determines
        // support and texture before motion-compensated warp correction.
        auto signal=ticket.segment==-LONG64(timeline)?
            lookahead::decodedTrend(samples,ticket.subject,c->width,c->height):lookahead::Result{};
        ticket.faceRisk=signal.jaw; ticket.eyeRisk=signal.eyes;
        ticket.waistRisk=signal.waist; ticket.legRisk=signal.legs;
        ticket.segment=-LONG64(timeline);
        ticket.observed=1+j.frame.ptsUs/1000;
        ticket.view=LONG(j.frame.number%LONG_MAX)+1;
        ticket.look=j.version.command&(meshFlag-1);
        c->meshRequested=0;
        LONG index=c->frame==LONG_MAX?1:c->frame+1;
        c->frame=index;
        ResetEvent(link.reply.h);
        InterlockedExchange(&c->state,Busy);
        const auto modelStart=Metrics::Clock::now();
        SetEvent(link.request.h);
        if (WaitForSingleObject(link.reply.h,40)!=WAIT_OBJECT_0 ||
            active(c)!=j.version || c->done!=index || c->frame!=index) return metrics.late(Metrics::Wait);
        metrics.elapsed(Metrics::ModelUs,modelStart);
        if (c->state==Empty) return NoFace;
        if (!c->matches(index,j.version.command)) return metrics.late(Metrics::Missing);
        // Preserve identical-input draw identity. For different images only
        // stabilize current, verified, single-subject displacement vectors.
        const size_t length=size_t(gpu->effect.tw)*gpu->effect.th;
        const bool held=repeat && poses[*repeat]==c->poseStatus && maps[*repeat].size()==length;
        const bool eligible=ticket.supportsWarp(c->jobShape,c->poseStatus);
        [[maybe_unused]] unsigned stabilized=0;
        if(!eligible)geometry.clear();
        // At a turn, two byte-identical body frames may straddle a pose
        // refresh. Starting this run with a motion-biased field can yield
        // two conflicting uploads. Start from the independent fit, keeping
        // normal verification and the same equivalence threshold on repeats.
        else stabilized=geometry.apply(guides[0],{guides+1,future},{c->regions,length},
            gpu->effect.tw,gpu->effect.th,j.frame.number,j.frame.ptsUs/1000,
            held || (simpleBody && repeatsNext),{},c->poseStatus);
        // The next draw will need this same warp. Leave half its stability
        // tolerance for detector noise, or keep the independent fit. Never
        // relax the second frame's check to force an ambiguous draw.
        if(stabilized && repeatsNext && !settledWarp(geometry.history,{c->regions,length},2)) {
            std::copy_n(geometry.history.data(),length,c->regions);
            stabilized=0;
        }
        // A repeat can differ by only a skin-mask quantum even after
        // displacement stabilization. Require independent, confident fits
        // in the same prediction chain. Uncertain fits remain independent.
        auto& group=groups[j.frame.number%stableCount];
        const bool reliable=eligible && !ticket.faceRisk && !ticket.eyeRisk &&
            !ticket.waistRisk && !ticket.legRisk && (!c->jobShape.body() || simpleBody);
        group=reliable?j.token:0;
        if(held && reliable && groups[*repeat] && commonFit(maps[*repeat],{c->regions,length}))
            group=groups[*repeat];
        else if(held)stabilizeStillWarp(maps[*repeat],{c->regions,length});
        poses[j.frame.number%stableCount]=c->poseStatus;
        maps[j.frame.number%stableCount].assign(c->regions,c->regions+length);
        const auto drawStart=Metrics::Clock::now();
        MakeupFrame paint;
        link.makeup.receive(index,c->job.revision,paint);
        if(!gpu->finish(*c,*settings,finished,wait,paint.empty()?nullptr:&paint))return metrics.late(Metrics::Finish);
        if(gpu->effect.makeupSkipped)link.makeup.skipped(c->job.revision);
        if(!renders[j.render].encode(Planes::packed(scratch.data(),w,h),finished,w,h))
            return metrics.late(Metrics::Patch);
#ifdef POTTRACE_CONTINUITY_PROBE
        if(w==1920 && h==1080)
            trace.observe(timeline,j.frame.number,scratch.data(),finished.data(),false,future,stabilized);
#endif
        metrics.elapsed(Metrics::DrawUs,drawStart);
        if(active(c)!=j.version)return Late;
        return Rendered;
    }
    void run(std::stop_token stop) {
        std::unique_lock lock(mutex);
        while (!stop.stop_requested()) {
            // Never clear a surface while the worker is using it. An
            // explicit stop wakes this thread even without another input.
            if(!version.segment && gpu) {scrub(&lock);continue;}
            auto it=std::find_if(pending.begin(),pending.end(),[](auto& p){return !p.started;});
            // Do not outrun background detection on an empty result. A
            // direct frame consumes no render slot and must not let the
            // worker exhaust the entire future analysis window in a burst.
            const auto lead=size_t(it-pending.begin());
            if (it==pending.end() || lead>reserve.target()+1) {
                if (wake.wait_for(lock,std::chrono::milliseconds(500))==std::cv_status::timeout && gpu) {
                    invalidate({});
                    scrub(&lock);
                }
                continue;
            }
            if (!gpu) {
                lock.unlock();
                gpu=std::make_unique<DecodedRender>();
                if (!gpu->initialize(w,h,D3D_DRIVER_TYPE_HARDWARE,matrix,fullRange)) {failed=true;return;}
                lock.lock();
                continue;
            }
            if(firstJob) {
                // The first input is due in the very same callback. Leave
                // these requests to the live path. Start one independent
                // prediction far enough ahead to survive model handoff.
                const size_t seed=std::min(firstRenderLead(fps),reserve.target());
                if(lead<seed) {
                    it->started=true;
                    it->resetApplied=true;
                    continue;
                }
                firstJob=false;
            }
            const auto next=++serial;
            auto job=queue.begin(it->frame,version,predecessor,next);
            if (!job) {
                if (wake.wait_for(lock,std::chrono::milliseconds(500))==std::cv_status::timeout) {
                    invalidate({});
                    scrub(&lock);
                }
                continue;
            }
            // Snapshot before unlocking. PTOutput may release the borrowed
            // VS input while the GPU and the model are still processing.
            const auto jobStart=Metrics::Clock::now();
            metrics.add(!lead?Metrics::Lead0:lead<reserve.target()/2?Metrics::LeadLow:Metrics::LeadFull);
            const auto input=originals[job->original].planes;
            const bool unchanged=stable.next(generation,job->frame.number,w,h,input,scratch);
            const bool identical=unchanged && predecessor;
            if(!unchanged) input.copy(w,h,scratch);
            repeat.reset();
            // A static encoded image can alternate between several distinct
            // reconstructions. Compare the complete live originals, including
            // chroma. Only the last few consecutive successful detections in
            // this exact prediction chain are eligible for stabilization.
            if(!predecessor) {
                geometry.clear();
                for(auto& m:maps)m.clear();
            }
            for(unsigned step=1;step<stableCount && step<=lead;++step) {
                auto& old=*(it-step);
                auto& m=maps[old.frame.number%stableCount];
                if(m.empty() || old.frame.number+step!=job->frame.number)break;
                if(step==1 ? unchanged : input.same(w,h,originals[old.slot].planes)) {
                    repeat=old.frame.number%stableCount;break;
                }
            }
            it->started=true;
            repeatsNext=!repeat && it+1!=pending.end() &&
                input.same(w,h,originals[(it+1)->slot].planes);
            samples.clear();
            future=0;
            for (auto p=it;p!=pending.end() && samples.size()<lookahead::maxDecodedFrames;++p) {
                if (p->frame.ptsUs-it->frame.ptsUs>limits.horizonUs+int64_t(samples.size())) break;
                if(samples.size()<3) {
                    const auto src=originals[p->slot].planes;
                    guides[samples.size()].capture(src.y,w,h,unsigned(src.ys));
                    future=unsigned(samples.size());
                }
                samples.push_back(originals[p->slot].sample);
            }
            const auto epoch=generation;
            lock.unlock();
            metrics.elapsed(Metrics::CopyUs,jobStart);
            // Only in a probe with its own counters. The queue mutex and
            // thumbnail writer are both free while simulating a stall.
            metrics.pauseTestWorker();
            Link link(id);
            std::optional<RenderLease> lease;
            if (link.c) lease.emplace(*link.c,link.idle.h);
            // If the live renderer gets the thumbnail writer at every
            // Present, request a bounded handoff. Never block either thread.
            if(lease && !lease->held && active(link.c)==job->version) {
                if(auto publish=stage())publish(job->version,0,0,{},nullptr,{});
                // Let the outstanding live calculation finish. Never wait
                // under the queue mutex or in the player's Present.
                const auto until=jobStart+std::chrono::milliseconds(std::min(24,int(lead*500/fps)));
                while(!lease->held && Metrics::Clock::now()<until && !stop.stop_requested()) {
                    Sleep(1);
                    if(active(link.c)!=job->version)break;
                    lease.emplace(*link.c,link.idle.h);
                }
            }
            Status status=lease && lease->held?process(*job,epoch,link,lead,identical):metrics.late(Metrics::Contended);
            metrics.elapsed(Metrics::JobUs,jobStart);
            const auto jobUs=std::chrono::duration_cast<std::chrono::microseconds>(Metrics::Clock::now()-jobStart).count();
            lock.lock();
            if (generation!=epoch || active(link.c)!=job->version) status=metrics.late(Metrics::Stale);
            if(status!=Rendered){
                geometry.clear();
                for(auto& m:maps)m.clear();
            }
            auto completed=queue.complete(*job,status==Rendered);
            if (status==NoFace) completed=queue.direct(job->frame,job->version,predecessor,next);
            if (completed) {
                if(status==Rendered) {
                    reserve.observe(queue.depth().rendered,jobUs);
                    // The lock was released for inference. Only the exact
                    // surviving job can identify a group for output().
                    if(queue.queued(*job)) {
                        auto& p=pending[size_t(job->frame.number-pending.front().frame.number)];
                        p.rendered=*job;
                        p.fit={epoch,groups[job->frame.number%stableCount]};
                    }
                }
                // Commit only within the speculative timeline. Losing any
                // predecessor invalidates its dependents at output selection.
                link.c->ticket.confirm(link.c->frame);
                predecessor=next;
            } else if(generation==epoch) {
                for(auto& p:pending)if(p.frame==job->frame)p.resetApplied=true;
                generation=nextTimeline++;
                predecessor=0;
            }
            analysisMs=completed && samples.size()>=3?int((samples.back().mediaUs-samples.front().mediaUs)/1000):0;
        }
    }
};
}
}
using namespace pottrace::beauty::prerender;
extern "C" __declspec(dllexport) void* PTCreate(int w,int h,double fps,int host) noexcept try {
    // Only the isolated mpv adapter has demonstrated lossless lookahead.
    if (host!=2 || w<160 || h<90 || w>1920 || h>1080 || ((w|h)&1) || !(fps>=15 && fps<=120)) return nullptr;
    MEMORYSTATUSEX memory{};
    memory.dwLength=sizeof memory;
    if(!GlobalMemoryStatusEx(&memory))return nullptr;
    auto p=filterCapacity(w,h,fps,std::min(memory.ullAvailPhys,memory.ullAvailPageFile)/8);
    return p.targetFrames?new Stream(w,h,fps,p):nullptr;
} catch (...) {return nullptr;}
extern "C" __declspec(dllexport) void PTDestroy(Stream* s) noexcept {delete s;}
extern "C" __declspec(dllexport) int PTFormat(Stream* s,int matrix,int full) noexcept {
    return s && s->format(matrix,full);
}
extern "C" __declspec(dllexport) int PTWindow(Stream* s) noexcept try {
    return s?s->window():0;
} catch (...) {return 0;}
#define PT_FRAME_ARGS Stream* s,int64_t n,int64_t pts,int64_t duration, \
    uint8_t* y,int ys,uint8_t* u,int us,uint8_t* v,int vs
extern "C" __declspec(dllexport) int PTBorrowedInputV2(PT_FRAME_ARGS) noexcept try {
    return s && n>=0?s->input({uint64_t(n),pts,duration},{y,ys,u,us,v,vs}):0;
} catch (...) {if(s)s->failed=true;return 0;}
extern "C" __declspec(dllexport) int PTOutput(PT_FRAME_ARGS) noexcept try {
    return s && n>=0?s->output({uint64_t(n),pts,duration},{y,ys,u,us,v,vs}):0;
} catch (...) {if(s)s->failed=true;return 0;}
