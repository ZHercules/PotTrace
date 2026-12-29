#pragma once
// In-process PotPlayer Studio bridge. Samples come only from the player's
// negotiated NV12 pin. The original and all its timestamps stay untouched.
#include "PotReserve.h"
#include "OriginalFrame.h"
#include "NextFit.h"
#include "LateFrame.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <memory>
#include <thread>
#include <vector>

namespace pottrace::beauty::potqueue {
using namespace preview;
using prerender::Version;
using Microsoft::WRL::ComPtr;
inline int64_t tick(){
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Volatile counters in an explicitly provisioned test process only.
struct Counts {
    LONG* view{};
    Counts(const wchar_t* prefix=L"Local\\PotTrace.Draw.",unsigned words=17) {
        wchar_t key[34]{};
        if(GetEnvironmentVariableW(L"POTTRACE_DRAW_COUNTERS",key,34)!=32 ||
           wcsspn(key,L"0123456789abcdef")!=32)return;
        if(auto file=OpenFileMappingW(FILE_MAP_WRITE,FALSE,(std::wstring(prefix)+key).c_str())) {
            view=static_cast<LONG*>(MapViewOfFile(file,FILE_MAP_WRITE,0,0,words*sizeof(LONG)));
            CloseHandle(file);
        }
    }
    ~Counts(){if(view)UnmapViewOfFile(view);}
};
// Aggregate durations only, for an explicitly provisioned QA session.
// No image, path, playback timestamp or identity is exported.
struct JobTimes {
    static LONG* counters(){static Counts time(L"Local\\PotTrace.StudioTiming.",24);return time.view;}
    LONG* dst{counters()};
    using Clock=std::chrono::steady_clock;
    Clock::time_point last{dst?Clock::now():Clock::time_point{}};
    void step(int stage){
        if(!dst)return;
        const auto now=Clock::now();
        const auto elapsed=LONG(std::chrono::duration_cast<std::chrono::microseconds>(now-last).count());
        InterlockedIncrement(dst+stage*2);
        InterlockedAdd(dst+stage*2+1,elapsed);
        last=now;
    }
};

inline void count(unsigned i) {static Counts counters;if(counters.view)InterlockedIncrement(counters.view+i);}
inline LONG* diagnostics(){static Counts sync(L"Local\\PotTrace.StudioSync.",128);return sync.view;}
inline LONG* startup(){static Counts stats(L"Local\\PotTrace.StudioStart.",16);return stats.view;}

inline auto& channelName() {
    static const auto id=name(GetCurrentProcessId(),start(GetCurrentProcess()));
    return id;
}
inline Version current(Channel* c) {
    static pottrace::mpv::SurfaceLink media(false,true);
    auto surface=media.view;
    const LONG token=surface?surface->bound:0;
    if(!c || token<=0 || surface->current!=token || !surface->matches(token) ||
       c->playerStart!=start(GetCurrentProcess()) || c->online!=1 || !c->worker ||
       !c->heartbeat || GetTickCount64()-c->heartbeat>900 || c->paused || c->clear ||
       c->prerender!=1 || c->rendererApi!=11)return {};
    // During panel publication the previous command can still be current.
    // Read its matching snapshot, never a partially written next packet.
    auto command=InterlockedCompareExchange64(&c->command,0,0);
    ShapeSettings shape{};
    if(!replayAllowed(*c,command,shape)) {
        command=InterlockedCompareExchange64(&c->command,0,0);
        if(!replayAllowed(*c,command,shape))return {};
    }
    auto hwnd=reinterpret_cast<HWND>(c->surface);
    DWORD pid{};
    if(!hwnd || !GetWindowThreadProcessId(hwnd,&pid) || pid!=GetCurrentProcessId() ||
       GetAncestor(hwnd,GA_ROOT)!=reinterpret_cast<HWND>(c->main))return {};
    const auto segment=pottrace::motion::graphSegment(token);
    if(!segment || surface->bound!=token)return {};
    if(c->command!=command) {
        command=InterlockedCompareExchange64(&c->command,0,0);
        if(!replayAllowed(*c,command,shape))return {};
    }
    return {segment,(uint64_t(DWORD(c->worker))<<32)|DWORD(token),uint64_t(command)};
}
// Only input ownership ignores slider revisions. A patch is always
// matched against the complete command before touching the back buffer.
inline bool sameSource(Version a,Version b) {
    return a.segment && a.grant && a.segment==b.segment && a.grant==b.grant;
}
struct Picture {
    uint64_t command{};
    FitKey fit{};
    int64_t pts{},duration{};
    Stamp display{};
    Crop patch{},transfer{};
    unsigned serial{};
    std::vector<BYTE> nv12,output;
    OriginalFrame original;
    lookahead::Frame sample{};
    // Keep final motion-corrected fields for same-frame color edits.
    // No FaceHost pointer or render lease crosses this thread boundary.
    Settings controls{};
    ShapeSettings shape{};
    std::vector<uint32_t> field;
    MakeupFrame paint;
    size_t paintBytes{};
    bool matchesWarp(uint64_t otherCommand,const ShapeSettings& otherShape) const {
        return (command&(meshFlag-1))==(otherCommand&(meshFlag-1)) && shape==otherShape;
    }
    int support{};
    bool stabilize{},splice{};
    bool warped() const {
        return ((command^neutralLook)&(0xffffull<<24)) || shape.face() || shape.smallHead || shape.geometry();
    }
    size_t bytes() const {return output.capacity()+field.capacity()*sizeof(uint32_t);}
    void releaseInput(bool final=false){
        paint=MakeupFrame{};
        if(final || !warped()){
            if(!field.empty())SecureZeroMemory(field.data(),field.size()*sizeof(uint32_t));
            std::vector<uint32_t>().swap(field);
        }
        if(!nv12.empty())SecureZeroMemory(nv12.data(),nv12.size());
    }
    ~Picture(){
        releaseInput(true);
        if(!output.empty())SecureZeroMemory(output.data(),output.size());
        SecureZeroMemory(&sample,sizeof(sample));
    }
};
using Pic=std::shared_ptr<Picture>;
struct Device {
    unsigned width{},height{};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext> processor;
    ComPtr<ID3D11VideoProcessor> vp;
    ComPtr<ID3D11VideoProcessorInputView> input;
    ComPtr<ID3D11VideoProcessorOutputView> output;
    ComPtr<ID3D11Texture2D> nv,back,stage,finalStage;
    Preview11 gpu,standby;
    Prefetch prefetched{};
    std::unique_ptr<Channel> thumbnail;
    std::unique_ptr<NextLink> ahead;
    bool pipeline{},defer{};
    bool enablePipeline() {
        D3D11_TEXTURE2D_DESC desc{};
        stage->GetDesc(&desc);
        if(FAILED(device->CreateTexture2D(&desc,nullptr,&finalStage)))return false;
        thumbnail.reset(new(std::nothrow) Channel{});
        return thumbnail!=nullptr;
    }
    RECT rect{};
    warp::State geometry;
    uint64_t geometryCommand{};
    ShapeSettings geometryShape{};
    void checkGeometry(const Picture& picture) {
        // New paint revisions invalidate output pixels, not motion history.
        if(!picture.matchesWarp(geometryCommand,geometryShape))geometry.clear();
        geometryCommand=picture.command;
        geometryShape=picture.shape;
    }
    ~Device(){
        if(ahead && ahead->slot)ahead->slot->discard();
        if(thumbnail)SecureZeroMemory(thumbnail->rgb,sizeof(thumbnail->rgb));
        geometry.clear();
        if(ctx){ctx->ClearState();ctx->Flush();}
    }
    bool init(unsigned w,unsigned h,int matrix,IDXGIAdapter* adapter) {
        width=w;height=h;rect={0,0,LONG(w),LONG(h)};
        if(device)device->GetImmediateContext(&ctx);
        else if(FAILED(D3D11CreateDevice(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&ctx)))return false;
        if(!ctx || FAILED(device.As(&video)) || FAILED(ctx.As(&processor)))return false;
        ComPtr<ID3D11VideoProcessorEnumerator> formats;
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE,{60,1},width,height,
                                              {60,1},width,height,D3D11_VIDEO_USAGE_PLAYBACK_NORMAL};
        if (FAILED(video->CreateVideoProcessorEnumerator(&desc,&formats)) ||
            FAILED(video->CreateVideoProcessor(formats.Get(),0,&vp))) return false;
        D3D11_TEXTURE2D_DESC tex{width,height,1,1,DXGI_FORMAT_NV12,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_DECODER,0,0};
        if (FAILED(device->CreateTexture2D(&tex,nullptr,&nv))) return false;
        tex.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        tex.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&tex,nullptr,&back))) return false;
        tex.BindFlags=0; tex.Usage=D3D11_USAGE_STAGING; tex.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC in{};
        in.ViewDimension=D3D11_VPIV_DIMENSION_TEXTURE2D;
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC out{};
        out.ViewDimension=D3D11_VPOV_DIMENSION_TEXTURE2D;
        if (FAILED(device->CreateTexture2D(&tex,nullptr,&stage)) ||
            FAILED(video->CreateVideoProcessorInputView(nv.Get(),formats.Get(),&in,&input)) ||
            FAILED(video->CreateVideoProcessorOutputView(back.Get(),formats.Get(),&out,&output))) return false;
        processor->VideoProcessorSetStreamAutoProcessingMode(vp.Get(),0,FALSE);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE from{},to{};
        from.Nominal_Range=1;
        from.YCbCr_Matrix=matrix==1;
        to.Nominal_Range=2;
        processor->VideoProcessorSetStreamColorSpace(vp.Get(),0,&from);
        processor->VideoProcessorSetOutputColorSpace(vp.Get(),&to);
        // The frozen job selects the analysis size. Creating all sets of
        // textures and shaders on every high-rate seek delays frame one.
        return device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_0;
    }
    bool copy(Picture& f,bool final,Crop part={}) {
        if(final && !part.bytes())return true;
        auto texture=final && finalStage?finalStage.Get():stage.Get();
        D3D11_MAPPED_SUBRESOURCE view{};
        if (FAILED(ctx->Map(texture,0,D3D11_MAP_READ,0,&view))) return false;
        struct Mapping {
            ID3D11DeviceContext* context;
            ID3D11Texture2D* resource;
            ~Mapping(){context->Unmap(resource,0);}
        } mapping{ctx.Get(),texture};
        const auto raw=static_cast<const BYTE*>(view.pData);
        if(!final) {
            f.original.capture(raw,view.RowPitch,width,height);
            return true;
        }
        auto& bytes=f.output;
        Crop area{};
        {
            BYTE scanline[maxFrameWidth*4];
            for(unsigned y=part.top;y<part.bottom;++y){
                const auto start=4*part.left;
                auto row=changed(f.original.row(y,scanline)+start,raw+y*view.RowPitch+start,part.right-part.left,1);
                if(!row.bottom)continue;
                row.left+=part.left;row.right+=part.left;
                if(!area.bottom)area={row.left,y,row.right,y+1};
                area.left=std::min(area.left,row.left);
                area.right=std::max(area.right,row.right);
                area.bottom=y+1;
            }
            SecureZeroMemory(scanline,sizeof(scanline));
            f.patch=area;
        }
        bytes.resize(area.bytes());
        for (unsigned y=area.top;y<area.bottom;++y)
            memcpy(bytes.data()+(y-area.top)*area.pitch(),raw+y*view.RowPitch+area.left*4,area.pitch());
        return true;
    }
    bool convert(const Picture& f) {
        ctx->UpdateSubresource(nv.Get(),0,nullptr,f.nv12.data(),width,0);
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable=TRUE;
        stream.pInputSurface=input.Get();
        if(FAILED(processor->VideoProcessorBlt(vp.Get(),output.Get(),0,1,&stream)))return false;
        // Issue the full-resolution transfer alongside the thumbnail.
        // Its CPU copy can run while FaceHost processes this same frame.
        if(!defer)ctx->CopyResource(stage.Get(),back.Get());
        return true;
    }
    // Keep a separate source texture for the next exact sample. Only
    // a private scratch thumbnail is written while FaceHost owns c.
    bool preload(const Picture& f,unsigned extent) {
        prefetched={};
        if(!standby.prepare(device.Get(),back.Get(),rect,extent) || !convert(f) ||
           standby.shrink(device.Get(),back.Get(),rect,*thumbnail,std::chrono::milliseconds(12))!=Rendered)
            return false;
        prefetched={f.serial,extent};
        return true;
    }
    template<class Drain>
    bool render(Picture& f,std::span<const Pic> future,Link& link,Version v,double fps,uint64_t timeline,
                int64_t leaseDeadline,bool staged,bool opening,Drain&& drain) {
        JobTimes times;
        const auto warm=std::exchange(prefetched,Prefetch{});
        if(!warm.serial && !staged && !convert(f))return false;
        // At lower rates the thumbnail extent is independent of the controls.
        // Create the shaders and textures before claiming the detector so
        // a live frame can still use it while the new queue warms up.
        const bool fixedExtent=std::ceil(fps)<55;
        if(fixedExtent && !gpu.prepare(device.Get(),back.Get(),rect,edge))return false;
        auto& c=*link.c;
        std::optional<RenderLease> lease;
        const auto until=std::min(tick()+12,leaseDeadline);
        while(!lease.emplace(c,link.idle.h).held && tick()<until && sameSource(current(&c),v)){
            if(link.idle.h)WaitForSingleObject(link.idle.h,1);
            else Sleep(1);
        }
        if(lease->held && pipeline && c.state==Busy) {
            // The preceding live Present can time out just before it
            // signals the detector. Do not spend six jobs on one reply.
            const auto left=std::clamp<int64_t>(leaseDeadline+8-tick(),0,8);
            if(left)waitForFit(c,link.reply.h,c.frame,DWORD(left));
        }
        auto drawing=current(&c);
        if(!lease->held || !sameSource(drawing,v) || c.state==Busy || !link.freeze(LONG64(drawing.command)) ||
           !automatic(c.job,c.jobShape)){count(6);return false;}
        v=drawing;
        f.command=v.command;
        f.shape=c.jobShape;
        checkGeometry(f);
        auto settings=decode(LONG64(v.command));
        if(!settings)return false;
        if(c.jobShape.active()){
            c.job.edits.slim=settings->slim;
            c.job.edits.eyes=settings->eyes;
            settings->slim=settings->eyes=100;
        }
        const auto look=LONG64(v.command)&(meshFlag-1);
        const bool compact=!link.makeup.enabled(c.job.revision) && fps>=100 && canTrackBetweenDetections(false,c.job.edits,c.jobShape);
        const auto extent=fixedExtent?edge:compact?256:
            faceExtent(LONG(std::ceil(fps)),false,c.job.edits,c.jobShape,width,height);
        if(warm.matches(f.serial,extent)) {
            if(times.dst)InterlockedIncrement(times.dst+20);
            std::swap(gpu,standby);
            memcpy(c.rgb,thumbnail->rgb,size_t(gpu.tw)*gpu.th*3);
        } else {
            if(warm.serial && !convert(f))return false;
            if(!fixedExtent && !gpu.prepare(device.Get(),back.Get(),rect,extent))return false;
            if(gpu.shrink(device.Get(),back.Get(),rect,c,std::chrono::milliseconds(12))!=Rendered)return false;
        }
        c.width=gpu.tw;c.height=gpu.th;
        auto& t=c.ticket;
        std::array<lookahead::Frame,3> samples{f.sample};
        for(size_t i=0;i<future.size();++i)samples[i+1]=future[i]->sample;
        if(t.segment>0)if(auto stats=diagnostics())++stats[14];
        auto trend=t.segment==-LONG64(timeline)?
            lookahead::decodedTrend({samples.data(),future.size()+1},t.subject,c.width,c.height):lookahead::Result{};
        t.faceRisk=trend.jaw;t.eyeRisk=trend.eyes;t.waistRisk=trend.waist;t.legRisk=trend.legs;
        t.segment=-LONG64(timeline);t.observed=1+f.pts/10000;
        t.view=LONG(f.serial);t.fps=LONG(std::ceil(fps));t.look=look;
        f.fit={t.segment,t.observed,t.view,c.width,c.height};
        c.job.flags=retainFitFlag|(pipeline && fps>=55?nextFitFlag:0);
        const auto lead=leaseDeadline-tick();
        if(fps>=55 && fps<=60 && lead<35)c.job.flags|=shortLeadFlag;
        if((c.job.flags&nextFitFlag) && lead<250)c.job.flags|=refillFitFlag;
        c.meshRequested=0;
        auto index=c.frame==LONG_MAX?1:c.frame+1;
        c.frame=index;
        ResetEvent(link.reply.h);
        InterlockedExchange(&c.state,Busy);
        SetEvent(link.request.h);
        times.step(0);
        // The last result has a separate staging texture. With headroom,
        // submit the next observation before scanning that result's patch.
        const bool primeFirst=(c.job.flags&nextFitFlag) && lead>=100 && !future.empty();
        if(!primeFirst)drain();
        times.step(1);
        const bool originalReady=defer || staged || copy(f,false);
        times.step(2);
        if(pipeline && !future.empty() && Prefetch::eligible(fps,f.serial,future.front()->serial,opening)) {
            preload(*future.front(),extent);
        }
        if(prefetched.serial && (c.job.flags&nextFitFlag)) {
            if(!ahead || !ahead->slot)ahead=std::make_unique<NextLink>(channelName(),c.worker);
            if(ahead->slot) {
                const auto& next=*future.front();
                const FitKey key{f.fit.timeline,1+next.pts/10000,LONG(next.serial),f.fit.w,f.fit.h};
                ahead->slot->offer(f.fit,key,thumbnail->rgb);
            }
        }
        times.step(3);
        if(primeFirst)drain();
        // While the host locates the current subject, use only private,
        // immutable decoded pixels. Never touch its map before the reply.
        warp::Guide now,next[2];
        std::optional<warp::State::Motion> motion;
        size_t guides=0;
        bool repeated=false;
        auto capture=[&]{
            now.capture(f.nv12.data(),width,height,width);
            // Keep the risk checks above during catch-up. Limit extra
            // searches until there is room for two finished pictures.
            guides=fps>60 && leaseDeadline-tick()<20 ? size_t(0) : future.size();
            for(size_t i=0;i<guides;++i)next[i].capture(future[i]->nv12.data(),width,height,width);
            repeated=!future.empty() && f.nv12==future.front()->nv12;
        };
        // Motion matching uses only the original pictures. Overlap it
        // with detection on ordinary footage as well as high-rate video.
        if(!defer && geometry.width && (fps<=60 || leaseDeadline-tick()>=28)){
            capture();
            if(!repeated)motion.emplace(geometry.measure(now,{next,guides}));
        }
        times.step(4);
        if(!waitForFit(c,link.reply.h,index,40) ||
            !originalReady || !sameSource(current(&c),v) || c.frame!=index){count(7);return false;}
        if(ahead && ahead->slot){
            if(times.dst && ahead->slot->state==Free)InterlockedIncrement(times.dst+21);
            ahead->slot->discard();
        }
        times.step(5);
        if(c.state==Empty){geometry.clear();t.confirm(index);return true;}
        if(c.state!=Ready || c.job.revision!=LONG(v.command>>revisionShift))return false;
        if(times.dst) {
            InterlockedIncrement(times.dst+(c.poseStatus==LONG(ShapeStatus::Applied)?16:17));
            InterlockedIncrement(times.dst+(t.subject.leftEye.x?18:19));
        }
        link.makeup.receive(index,c.job.revision,f.paint);
        f.controls=*settings;
        const bool supported=t.supportsWarp(c.jobShape,c.poseStatus);
        if(defer) {
            f.field.assign(c.regions,c.regions+size_t(c.width)*c.height);
            f.support=c.poseStatus;
            f.stabilize=supported;
            t.confirm(index);
            return true;
        }
        if(supported) {
            if(!now.width)capture();
            geometry.apply(now,{next,guides},{c.regions,size_t(c.width)*c.height},
                           c.width,c.height,f.serial,uint64_t(t.observed),repeated,{},c.poseStatus,
                           motion ? &*motion : nullptr,fps>=55 && fps<=60);
        } else geometry.clear();
        times.step(6);
        if(!gpu.draw(device.Get(),back.Get(),rect,c,*settings,f.paint.empty()?nullptr:&f.paint))return false;
        if(gpu.makeupSkipped)link.makeup.skipped(c.job.revision);
        if(f.warped())f.field.assign(c.regions,c.regions+size_t(c.width)*c.height);
        const auto part=withMakeup(bounds(c.regions,c.width,c.height,width,height,f.shape.makeup()),f.paint,width,height);
        f.paint=MakeupFrame{};
        if(part.bytes()) {
            D3D11_BOX box{part.left,part.top,0,part.right,part.bottom,1};
            ctx->CopySubresourceRegion(finalStage?finalStage.Get():stage.Get(),0,part.left,part.top,0,back.Get(),0,&box);
            if(prefetched.serial){
                f.transfer=part;
                ctx->Flush();
            } else if(!copy(f,true,part))return false;
        }
        times.step(7);
        if(!sameSource(current(&c),v))return false;
        t.confirm(index);
        return true;
    }
    // A separate D3D context composes only the near horizon. Never stall
    // the detector on full-resolution readback or patch extraction.
    bool compose(Picture& f,std::span<const Pic> future) {
        if(f.splice)geometry.clear();
        if(!convert(f))return false;
        if(f.field.empty()){geometry.clear();return copy(f,false);}
        const auto cols=f.fit.w,rows=f.fit.h;
        if(!gpu.prepare(device.Get(),back.Get(),rect,std::max(cols,rows)) ||
           gpu.tw!=cols || gpu.th!=rows)return false;
        checkGeometry(f);
        if(!f.stabilize)geometry.clear();
        if(f.stabilize) {
            warp::Guide now,next[2];
            now.capture(f.nv12.data(),width,height,width);
            size_t n=0;
            for(auto& later:future) {
                if(later->fit.timeline!=f.fit.timeline || later->serial!=f.serial+n+1 ||
                   !later->matchesWarp(f.command,f.shape) || later->support!=f.support || !later->stabilize ||
                   later->fit.w!=cols || later->fit.h!=rows)break;
                next[n++].capture(later->nv12.data(),width,height,width);
            }
            const bool repeated=n && f.nv12==future.front()->nv12;
            geometry.apply(now,{next,n},f.field,cols,rows,f.serial,1+f.pts/10000,repeated,
                n?std::span<const uint32_t>(future.front()->field):std::span<const uint32_t>{},f.support);
        }
        if(!gpu.drawRegions(device.Get(),back.Get(),rect,f.field.data(),f.shape,f.controls,nullptr,
                            f.paint.empty()?nullptr:&f.paint))return false;
        const auto part=withMakeup(bounds(f.field.data(),cols,rows,width,height,f.shape.makeup()),f.paint,width,height);
        if(part.bytes()){
            D3D11_BOX box{part.left,part.top,0,part.right,part.bottom,1};
            ctx->CopySubresourceRegion(finalStage.Get(),0,part.left,part.top,0,back.Get(),0,&box);
        }
        return copy(f,false) && copy(f,true,part);
    }
};
inline std::atomic<uint64_t> nextTimeline{1};
inline std::atomic<int64_t> retryAfter{},exhaustedUntil{};
inline std::atomic<uint64_t> failedSegment{},shortRetrySegment{};
// Extend only an active no-reserve pause on this very segment. Do not
// revive an expired pause or overwrite a concurrent worker failure.
inline void observeLive(LONG token,LONG fps,int64_t startUs,bool drawn) {
    auto until=exhaustedUntil.load();
    if (!until) return;
    const auto nowUs=std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto now=nowUs/1000;
    if (until<=now || until-now>1000 || failedSegment!=pottrace::motion::graphSegment(token)) return;
    static thread_local LiveHeadroom live;
    if (!live.ready(now,fps,nowUs-startUs,drawn) && until-now<300){
        const auto next=extendPause(now,until,retryAfter);
        if(next>until)exhaustedUntil.compare_exchange_strong(until,next);
    }
}
// Keep only the adapter identity across a flush. Do not keep any old
// device, frame or swap chain alive while waiting for another segment.
inline std::atomic<uint64_t> lastAdapter{};
inline uint64_t identity(IDXGIAdapter* adapter) {
    DXGI_ADAPTER_DESC desc{};
    return SUCCEEDED(adapter->GetDesc(&desc))?std::bit_cast<uint64_t>(desc.AdapterLuid):0;
}
inline ComPtr<IDXGIAdapter> previousAdapter() {
    const auto id=lastAdapter.load();
    ComPtr<IDXGIFactory1> factory;
    if(!id || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))return {};
    ComPtr<IDXGIAdapter> item;
    for(UINT i=0;SUCCEEDED(factory->EnumAdapters(i,item.ReleaseAndGetAddressOf()));++i)
        if(identity(item.Get())==id)return item;
    return {};
}
// A graph flush or withdrawal of the graph's running clock can hand
// the bare device to the same filter and playback grant. All
// textures, contexts and tracking data have left scope before publication.
// The outgoing worker owns the deadline. The new worker never waits.
struct WarmDevice {
    ComPtr<ID3D11Device> device;
    uint64_t adapter{},grant{};
    void* owner{};
    static inline std::mutex mutex;
    static inline std::condition_variable wake;
    static inline WarmDevice* available{};
    static ComPtr<ID3D11Device> take(uint64_t id,uint64_t token,void* filter){
        std::lock_guard lock(mutex);
        if(!id || !available || available->adapter!=id ||
           available->grant!=token || available->owner!=filter)return {};
        auto result=std::move(available->device);
        available=nullptr;
        wake.notify_all();
        return result;
    }
    void offer(std::shared_ptr<struct Session>& old){
        if(!device || device->GetDeviceRemovedReason()!=S_OK)return;
        std::unique_lock lock(mutex);
        if(available)return;
        available=this;
        lock.unlock();
        old.reset();
        lock.lock();
        wake.wait_for(lock,std::chrono::milliseconds(100),[&]{return available!=this;});
        if(available==this)available=nullptr;
    }
};
struct Session {
    ComPtr<IDXGIAdapter> adapter;
    void* owner{};
    Version version{};
    unsigned w{},h{};
    int matrix{};
    double fps{};
    Budget budget{};
    std::mutex mutex;
    std::condition_variable wake,prepared,renderWake;
    std::deque<Pic> pending,identified,ready;
    size_t queuedPaint{}; // guarded by mutex, includes the compositor's front frame
    size_t waiting() const {return pending.size()+identified.size();}
    Pic spare;
    std::vector<BYTE> recycledInput; // One wiped NV12 allocation, guarded by mutex.
    int64_t paintedAt{};
    std::atomic<bool> closed{},handoffAllowed{};
    std::atomic<unsigned> target{};
    bool opening{},presented{},prerollWaited{},previewShown{};
    Stamp firstDecoded{};
    bool liveFinished{};
    unsigned handoffAttempts{};
    unsigned waits{},refillWaits{},initialViews{};
    int64_t created{};
    int64_t lastPts{-1},lastDuration{},lastInput{};
    unsigned serial{},misses{},irregular{};
    bool lastSplice{};
    Phase phase{};
    Refill refill{};
    bool canRepaint(int64_t at) const {
        return spare && !misses && spare->display.safe(at) &&
            phase.repaint(spare->serial,at-paintedAt,spare->display.frameMs);
    }
    void releaseLive() {
        liveFinished=true;
        wake.notify_one();
    }
    void stop() {
        closed=true;
        renderWake.notify_one();
        wake.notify_one();
        prepared.notify_one();
    }
    bool warming(int64_t now) const {
        return budget.people && now<std::max(created,firstDecoded.due)+2000;
    }
    void fail(bool exhausted=false) {
        if(!closed){
            const auto now=tick();
            failedSegment=version.segment;
            exhaustedUntil=exhausted?now+exhaustionDelay:0;
            retryAfter=now+retryDelay;
        }
        stop();
    }
    bool begin(int64_t stream) {
        std::lock_guard lock(mutex);
        const auto now=tick();
        if(!opening || closed || (pending.empty() && ready.empty()) || now-created>180)return false;
        // Both queues may already contain samples. Do not expose any
        // playback candidate until every timestamp has been validated.
        for(auto* queue:{&ready,&pending})for(auto& f:*queue){
            f->display=stamp(f->pts,f->duration,stream,now);
            if(!f->display.due)return false;
        }
        if(previewShown && !ready.empty())ready.pop_front();
        opening=false;
        wake.notify_one();
        prepared.notify_one();
        return true;
    }
    bool submit(const BYTE* data,unsigned stride,int64_t pts,int64_t duration,Stamp when) {
        auto pic=std::make_shared<Picture>();
        pic->pts=pts;pic->duration=duration;pic->display=when;
        {
            std::lock_guard lock(mutex);
            if(closed)return false;
            pic->nv12.swap(recycledInput);
        }
        copyInput(pic->nv12,data,w,h,stride);
        pic->sample.epoch=version.segment;pic->sample.mediaUs=pts/10;
        for(unsigned y=0;y<lookahead::rows;++y)for(unsigned x=0;x<lookahead::columns;++x){
            const auto row=(2*y+1)*h/(2*lookahead::rows),col=(2*x+1)*w/(2*lookahead::columns);
            pic->sample.luma[y*lookahead::columns+x]=pic->nv12[row*w+col];
        }
        std::lock_guard lock(mutex);
        if(closed || opening!=(!when.due))return false;
        if(!acceptInterval(fps,duration,irregular)){fail();return false;}
        if(lastPts>=0 && !acceptSpacing(lastPts,lastDuration,pts,fps,lastSplice)){count(8);stop();return false;}
        pic->splice=lastSplice;
        lastPts=pts;lastDuration=duration;
        lastInput=tick();pic->serial=++serial;
        if(spare && !fits(budget,ready.size()+1,waiting()+1))spare.reset();
        while(!opening && !ready.empty() && (ready.front()->display.due+90<lastInput ||
            !fits(budget,ready.size(),waiting()+1))){
            if(auto stats=diagnostics())++stats[ready.front()->display.safe(lastInput)?4:5];
            ready.pop_front();
        }
        if(!fits(budget,ready.size(),waiting()+1)){count(9);if(opening)stop();else fail();return false;}
        pending.push_back(std::move(pic));wake.notify_one();
        return true;
    }
    void run(WarmDevice& handoff){
        Link link(channelName());
        if(!link.c || !sameSource(current(link.c),version))return;
        Device device;
        device.device=WarmDevice::take(lastAdapter.load(),version.grant,owner);
        ComPtr<IDXGIAdapter> known;
        ComPtr<IDXGIDevice> dx;
        if(device.device && (FAILED(device.device.As(&dx)) || FAILED(dx->GetAdapter(&known))))
            device.device.Reset();
        if(!known)known=previousAdapter();
        {
            std::unique_lock lock(mutex);
            if(!adapter)adapter=known;
            if(!wake.wait_for(lock,std::chrono::milliseconds(120),[&]{return closed || adapter;}) || closed)return;
        }
        const auto id=identity(adapter.Get());
        if(device.device && identity(known.Get())!=id)device.device.Reset();
        if(!device.device)device.device=WarmDevice::take(id,version.grant,owner);
        if(!device.init(w,h,matrix,adapter.Get())){count(10);fail();return;}
        device.pipeline=budget.overlap && device.enablePipeline();
        if(auto stats=startup())stats[0]=LONG(tick()-created);
        handoff.device=device.device;
        handoff.adapter=id;
        handoff.grant=version.grant;
        handoff.owner=owner;
        auto timeline=nextTimeline++;
        prerender::AdaptiveReserve reserve(fps,budget.ceiling,budget.goal);
        unsigned faults=0;
        auto publish=[&](Pic frame,int64_t cost,bool beforeRun,bool deferred=false) {
            // releaseInput wiped the pixels before publication. Return one
            // allocation to the decoder and free any excess outside the lock.
            std::vector<BYTE> unused;
            unused.swap(frame->nv12);
            std::lock_guard lock(mutex);
            if(closed)return;
            if(recycledInput.empty())recycledInput.swap(unused);
            if(beforeRun)pending.pop_front();
            if(deferred){
                queuedPaint-=frame->paintBytes;
                identified.pop_front();
                if(frame->paintBytes)wake.notify_one();
            }
            if(auto stats=startup();stats && !stats[1]){
                stats[1]=LONG(tick()-created);stats[2]=frame->serial;stats[3]=beforeRun;
                stats[4]=opening?-999:LONG(frame->display.due-tick());
            }
            size_t bytes=frame->bytes();
            for(auto& picture:ready)bytes+=picture->bytes();
            const auto limit=size_t(w)*h*(budget.people?8:3)/2*(budget.ceiling+graphSlots)+budget.warpPool;
            if(spare && (bytes+spare->bytes()>limit ||
               !fits(budget,ready.size()+2,waiting())))spare.reset();
            if(bytes>limit){
                count(9);fail();return;
            }
            if(!frame->output.empty())reserve.observe(unsigned(ready.size()),cost);
            const auto depth=deliveryDepth(budget,reserve.target());
            if(!budget.people)target=phase.serial?depth:initialDepth(budget,fps);
            else if(phase.serial)target=growDepth(budget,fps,target.load(),unsigned(ready.size()+identified.size()+1));
            ready.push_back(std::move(frame));
            prepared.notify_one();
            count(3);
        };
        Pic previous;
        int64_t previousCost{};
        // Render and readback use the same immediate context, strictly on
        // this thread. Never put an incomplete GPU transfer into ready.
        auto drain=[&] {
            if(!previous)return;
            if(closed || !device.copy(*previous,true,previous->transfer) ||
               !sameSource(current(link.c),version)){stop();return;}
            publish(std::move(previous),previousCost,false);
        };
        // Keep the original fast path through the initial live handoff.
        // Only this worker touches the second D3D context and its history.
        std::jthread compositor;
        auto compose=[&](std::stop_token stop) {
            try {
                Device renderer;
                if(!renderer.init(w,h,matrix,adapter.Get()) || !renderer.enablePipeline()){
                    fail();return;
                }
                while(!closed && !stop.stop_requested()){
                    Pic frame;
                    std::array<Pic,2> next{};
                    unsigned n=0;
                    {
                        std::unique_lock lock(mutex);
                        renderWake.wait_for(lock,std::chrono::milliseconds(12),[&]{
                            return closed || stop.stop_requested() || (!identified.empty() &&
                                needsDraw(budget,fps,ready.size(),identified.size(),identified.front()->display.due-tick(),queuedPaint));
                        });
                        if(closed || stop.stop_requested())return;
                        if(identified.empty() || !needsDraw(budget,fps,ready.size(),identified.size(),
                                                          identified.front()->display.due-tick(),queuedPaint))continue;
                        frame=identified.front();
                        n=unsigned(std::min<size_t>(next.size(),identified.size()-1));
                        for(unsigned i=0;i<n;++i)next[i]=identified[i+1];
                        if(spare && spare.use_count()==1 && !canRepaint(tick())){
                            frame->original.swap(spare->original);
                            spare.reset();
                        }
                    }
                    const auto at=std::chrono::steady_clock::now();
                    if(!renderer.compose(*frame,{next.data(),n})){fail();return;}
                    if(!frame->field.empty() && renderer.gpu.makeupSkipped)
                        link.makeup.skipped(LONG(frame->command>>revisionShift));
                    frame->releaseInput();
                    if(!sameSource(current(link.c),version)){this->stop();return;}
                    const auto cost=std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now()-at).count();
                    if(auto stats=JobTimes::counters()){
                        InterlockedIncrement(stats+22);
                        InterlockedAdd(stats+23,LONG(cost));
                    }
                    publish(std::move(frame),cost,false,true);
                }
            }catch(...){fail();}
        };
        // Cold D3D initialization overlaps live playback. Waiting for a
        // minimum render depth here would starve the very workload that
        // needs parallel composition to exceed the display rate.
        if(budget.people)compositor=std::jthread(compose);
        while(!closed){
            Pic frame;
            std::array<Pic,2> following;
            unsigned ahead=0;
            bool beforeRun=false;
            int64_t leaseDeadline{};
            {
                std::unique_lock lock(mutex);
                if(opening && tick()-created>=180)break;
                // At EOS the filter can already have delivered the last
                // original while several seconds of work are still valid.
                if(!wake.wait_for(lock,std::chrono::milliseconds(opening?created+180-tick():500),
                    [&]{return closed || !pending.empty();})){
                    if(!opening && budget.people && ((!identified.empty() && identified.back()->display.due>=tick()) ||
                       (!ready.empty() && ready.back()->display.due>=tick())))continue;
                    break;
                }
                if(opening && tick()-created>=180)break;
                if(budget.people && !opening && phase.serial){
                    if(ready.size()+identified.size()>budget.people || budget.paintFull(queuedPaint)){
                        wake.wait_for(lock,std::chrono::milliseconds(20),[&]{
                            return closed || (ready.size()+identified.size()<=budget.people && !budget.paintFull(queuedPaint));
                        });
                        continue;
                    }
                    device.defer=true;
                }
                if(closed)break;
                // Start rendering immediately, including after a seek. Waiting
                // for the first PTS here spends the headroom needed to catch up.
                // Keep spare decoded frames for a growing target. Never
                // stall the graph or hold a near-due frame for this.
                if(!device.defer && !previous && ready.size()>reserve.target() && pending.front()->display.due-tick()>100)
                    wake.wait_for(lock,std::chrono::milliseconds(std::min(50,int(2000/fps))),
                        [&]{return closed || ready.size()<=reserve.target();});
                if(closed)break;
                // Converting a burst of originals must not displace a
                // finished picture that is still due for presentation.
                if(!fits(budget,ready.size(),waiting())){
                    if(!wake.wait_for(lock,std::chrono::milliseconds(100),[&]{
                        return closed || fits(budget,ready.size(),waiting());
                    }) || closed)break;
                }
                // A newly created D3D device may have missed the first
                // deadlines. Skip only work that cannot be ready, not
                // presentation. The graph still delivers every original.
                const auto now=tick();
                const bool catchingUp=waits<16 && pending.front()->serial>2 && phase.starting(created,lastInput,now);
                const auto lead=phase.recoveryLead(now,pending.front()->display.due,pending.back()->display.due,
                                                   fps,pending.front()->serial,misses,catchingUp);
                if(!opening && pending.size()>1 && (lead || phase.behind(now,pending.front()->display.due,fps,catchingUp,misses))){
                    const auto first=pending.front()->serial;
                    while(pending.size()>1 && (lead ? pending.front()->display.due<lead : catchingUp || phase.serial ?
                            phase.behind(now,pending.front()->display.due,fps,catchingUp,misses) :
                            pending.front()->display.due-now<12)){
                        pending.pop_front();
                        count(11);
                    }
                    // A single skipped job still needs independent
                    // current-image verification. Longer gaps start over.
                    if(first==1 || pending.front()->serial!=first+1)timeline=nextTimeline++;
                    device.geometry.clear();
                }
                // During Pause -> Run the decoded first image is available
                // before its absolute deadline. Leave it in pending so begin()
                // can stamp it. The worker never reads display outside mutex.
                beforeRun=opening;
                frame=pending.front();
                if(!beforeRun)pending.pop_front();
                leaseDeadline=beforeRun?created+180:frame->display.due;
                if(!device.defer && spare && spare.use_count()==1 && (!canRepaint(tick()) ||
                   !fits(budget,ready.size()+1,waiting()+1))){
                    frame->original.swap(spare->original);
                    spare.reset();
                }
                if(!beforeRun && frame->display.due<tick()-20){count(11);timeline=nextTimeline++;device.geometry.clear();continue;}
                // Hold only the worker, never the graph, if a safe lead exists.
                if(!previous && !beforeRun && pending.size()<2 && frame->display.due-tick()>int64_t(4000/fps)+30)
                    wake.wait_for(lock,std::chrono::milliseconds(int(2100/fps)),[&]{return closed || pending.size()>=2;});
                if(closed)break;
                ahead=unsigned(std::min<size_t>(pending.size()-beforeRun,2));
                if(frame->splice){timeline=nextTimeline++;device.geometry.clear();}
                for(unsigned i=0;i<ahead;++i) {
                    if(pending[i+beforeRun]->splice){ahead=i;break;}
                    following[i]=pending[i+beforeRun];
                }
            }
            if(!sameSource(current(link.c),version))break;
            // The first conversion and CPU transfer may take an entire
            // frame on a cold device. Stage this exact picture in advance
            // while live frames retain exclusive access to the detector.
            const bool staged=firstDecoded.due && frame->serial==1;
            if(staged){
                if(device.pipeline) {
                    // The live pass still owns the ticket. Only read the
                    // published controls and stage the neutral source.
                    const auto v=current(link.c);
                    ShapeSettings shape{};
                    if(auto settings=decode(LONG64(v.command));settings &&
                       replayAllowed(*link.c,LONG64(v.command),shape)){
                        Edits edits{};
                        edits.slim=settings->slim;edits.eyes=settings->eyes;
                        const auto extent=faceExtent(LONG(std::ceil(fps)),false,edits,shape,w,h);
                        if(device.preload(*frame,extent))
                            device.gpu.prepare(device.device.Get(),device.back.Get(),device.rect,extent);
                    }
                }
                if((!device.prefetched.serial && !device.convert(*frame)) || !device.copy(*frame,false) ||
                   (std::ceil(fps)<55 && !device.gpu.prepare(device.device.Get(),device.back.Get(),device.rect,edge))){
                    fail();return;
                }
                std::unique_lock lock(mutex);
                wake.wait_for(lock,std::chrono::milliseconds(firstDecoded.due-tick()),
                    [&]{return closed || liveFinished;});
                if(closed || !sameSource(current(link.c),version))break;
            }
            if(device.defer && previous){
                drain();
                if(closed)break;
            }
            const auto begin=std::chrono::steady_clock::now();
            const bool rendered=device.render(*frame,{following.data(),ahead},link,version,fps,timeline,
                                              leaseDeadline,staged,beforeRun,drain);
            if(!rendered){
                drain();
                if(beforeRun){
                    std::lock_guard lock(mutex);
                    pending.pop_front();
                }
                count(12);timeline=nextTimeline++;device.geometry.clear();
                if(++faults>=6){fail();break;}
                continue;
            }
            faults=0;
            if(!device.defer)frame->releaseInput();
            const auto cost=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now()-begin).count();
            if(auto stats=diagnostics()){
                ++stats[0];stats[1]+=LONG(cost);
                stats[2]=std::max(stats[2],LONG(cost));stats[3]+=cost>1000000/fps;
            }
            if(device.defer){
                std::lock_guard lock(mutex);
                frame->paintBytes=frame->paint.pixels.capacity()*sizeof(uint32_t);
                queuedPaint+=frame->paintBytes;
                identified.push_back(std::move(frame));
                renderWake.notify_one();
            } else if(frame->transfer.bytes()) {
                previous=std::move(frame);
                previousCost=cost;
            } else {
                publish(std::move(frame),cost,beforeRun);
            }
        }
    }
};
inline std::atomic<std::shared_ptr<Session>> session;
inline void retire(const std::shared_ptr<Session>& s) {
    if(!s)return;
    s->stop();
    auto prior=s;
    if(session.compare_exchange_strong(prior,{})){
        if(auto stats=diagnostics()){
            Link link(channelName());
            auto next=current(link.c);
            if(!sameSource(next,s->version))InterlockedIncrement(stats+(next.segment && next.segment!=s->version.segment?12:13));
        }
    }
}
struct Work { HMODULE module{};std::shared_ptr<Session> s; };
inline DWORD WINAPI worker(void* input) {
    HMODULE library{};
    {
        std::unique_ptr<Work> job(static_cast<Work*>(input));
        library=job->module;
        WarmDevice handoff;
        try {job->s->run(handoff);}catch(...){job->s->fail();}
        retire(job->s);
        if(job->s->handoffAllowed)handoff.offer(job->s);
    }
    FreeLibraryAndExitThread(library,0);
}
inline bool launch(std::shared_ptr<Session> s){
    auto work=std::make_unique<Work>();
    work->s=s;
    HMODULE library=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
        reinterpret_cast<LPCWSTR>(&worker),&library))return false;
    work->module=library;
    auto task=work.release();
    auto h=CreateThread(nullptr,0,worker,task,0,nullptr);
    if(!h){delete task;FreeLibrary(library);return false;}
    CloseHandle(h);
    return true;
}
inline int feed(void* owner,const BYTE* data,unsigned w,unsigned h,unsigned stride,int matrix,
                int64_t pts,int64_t duration,int64_t stream){
    auto s=session.load();
    if(!owner || (s && s->owner!=owner))return 0;
    if(!data && !h){
        if(s && w==1)s->handoffAllowed=true;
        if(s)if(auto stats=diagnostics())++stats[11];
        retire(s);
        return 0;
    }
    count(0);
    Link link(channelName());
    const auto v=current(link.c);
    if(s && (s->closed || !sameSource(s->version,v))){retire(s);s.reset();}
    if(!v.segment)return 0;
    if(!s && deferRetry(tick(),retryAfter,stream,failedSegment,v.segment,exhaustedUntil))return 0;
    if(!data && h==runNotice)return s && s->begin(stream)?int(s->target.load()):0;
    if(!data)return s?int(s->target.load()):1;
    if(stride<w || stride>16384 || (matrix!=1 && matrix!=6))return 0;
    const auto now=tick();
    auto when=stamp(pts,duration,stream,now);
    if(!when.due && stream!=awaitingRun){
        // Pause can withdraw the time origin just before BeginFlush.
        // Retire every frame immediately, retaining only a bare device.
        if(s && stream==INT64_MIN)s->handoffAllowed=true;
        count(4);retire(s);return 0;
    }
    const auto fps=rate(duration);
    if(s && (s->w!=w || s->h!=h || s->matrix!=matrix)){
        s->fail();return 0;
    }
    if(!s) {
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof memory;
        if(!GlobalMemoryStatusEx(&memory))return 0;
        auto budget=layout(w,h,fps,availableForReserve(memory.ullAvailPhys,memory.ullAvailPageFile,true));
        if(!budget.goal)return 0;
        s=std::make_shared<Session>();
        s->opening=stream==awaitingRun;s->created=now;
        // A fresh queue cannot cover pictures already in the graph.
        // Continue live until its first eligible PTS even if the preceding
        // presentation was still acquiring a subject after pause.
        const bool rendered=link.c->ack==LONG(v.command>>revisionShift) && link.c->status==Rendered;
        if(!s->opening && when.waitForLive(now,link.c->ticket.segment>0,rendered,fps))s->firstDecoded=when;
        s->w=w;s->h=h;s->fps=fps;s->matrix=matrix;s->owner=owner;s->version=v;
        s->budget=budget;s->target=initialDepth(budget,fps);
        std::shared_ptr<Session> empty;
        if(!session.compare_exchange_strong(empty,s))return 0;
        if(auto stats=startup())std::fill_n(stats,16,0L);
        if(auto stats=diagnostics())++stats[10];
        if(!launch(s)){retire(s);return 0;}
    }
    if(!s->submit(data,stride,pts,duration,when))return 0;
    count(1);
    return int(s->target.load());
}
struct Readback {
    std::unique_ptr<RecomposeLink> replay;
    LONG worker{};
    ComPtr<ID3D11Texture2D> stage;
    ID3D11Device* owner{};
    unsigned w{},h{};
    bool ensure(ID3D11Device* d,unsigned width,unsigned height){
        if(stage && owner==d && w==width && h==height)return true;
        stage.Reset();
        w=width;h=height;owner=d;
        D3D11_TEXTURE2D_DESC desc{w,h,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
        return SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&stage));
    }
};
inline thread_local Readback read;
inline bool matches(const D3D11_MAPPED_SUBRESOURCE& view,const Picture& f,unsigned w,unsigned h) {
    auto raw=static_cast<const BYTE*>(view.pData);
    return f.original.matches(raw,view.RowPitch,w,h);
}
// Lives outside the live RenderLease. Even an early return releases the
// worker only after the last live frame has relinquished the detector.
struct LivePass {
    std::shared_ptr<Session> next;
    ~LivePass(){
        if(!next)return;
        std::lock_guard lock(next->mutex);
        next->releaseLive();
    }
};
inline bool present(reshade::api::swapchain* chain,const reshade::api::rect* src,Channel* c,bool& fromLive,LivePass& live,Preview11& gpu) {
    auto s=session.load();
    if(!s || s->closed){read={};return false;}
    auto v=current(c);
    if(!sameSource(s->version,v)){retire(s);read={};return false;}
    if(chain->get_color_space()!=reshade::api::color_space::srgb)return false;
    auto d=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
    auto back=reinterpret_cast<ID3D11Texture2D*>(chain->get_current_back_buffer().handle);
    if(!d || !back)return false;
    {
        std::lock_guard lock(s->mutex);
        if(!s->presented){
            ComPtr<IDXGIDevice> dx;
            ComPtr<IDXGIAdapter> actual;
            if(FAILED(d->QueryInterface(IID_PPV_ARGS(&dx))) || FAILED(dx->GetAdapter(&actual)))return false;
            const auto id=identity(actual.Get());
            lastAdapter.store(id);
            if(!s->adapter)s->adapter=std::move(actual);
            else if(!id || id!=identity(s->adapter.Get())){s->stop();return false;}
            s->presented=true;
            s->wake.notify_one();
        }
    }
    RECT r{};
    if(src)r={src->left,src->top,src->right,src->bottom};
    else if(!GetClientRect(static_cast<HWND>(chain->get_hwnd()),&r))return false;
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    const auto w=s->w,h=s->h;
    const bool incompatible=r.right-r.left!=LONG(w) || r.bottom-r.top!=LONG(h) ||
        desc.SampleDesc.Count!=1 || desc.ArraySize!=1 || desc.MipLevels!=1 ||
        desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM || (desc.MiscFlags&D3D11_RESOURCE_MISC_RESTRICTED_CONTENT);
    if(r.left<0 || r.top<0 || r.right>LONG(desc.Width) || r.bottom>LONG(desc.Height) ||
       incompatible || !read.ensure(d,w,h)){
        if(incompatible && !s->closed && current(c)==v)c->buffer.unsupported(LONG64(v.command));
        count(13);s->fail();return false;
    }
    const auto now=tick();
    std::vector<Pic> possible;
    bool firstPaint=false,checkRepaint=false;
    int64_t catchUpUntil{};
    Phase phase;
    fromLive=s->firstDecoded.due && now<s->firstDecoded.due+160;
    auto rebuilding=[&]{
        if(s->closed)return false;
        const auto at=tick();
        const bool switching=s->liveFinished && s->budget.overlap && !s->pending.empty() &&
            s->phase.protectHandoff(s->firstDecoded.due,s->lastInput,at,s->pending.back()->display.due,s->fps);
        const bool behind=s->ready.empty() || s->ready.back()->display.due<=at;
        const bool recovering=!switching && s->budget.overlap && !fromLive && !s->pending.empty() &&
            s->refill.protect(s->fps,at,s->paintedAt,s->lastInput,s->pending.back()->display.due,behind);
        if(!switching && !recovering && (fromLive || !s->phase.starting(s->created,s->lastInput,at)))return false;
        // Signal the existing recovery skip without letting live
        // inference reset the observations of the next decoded job.
        if((switching || recovering) && behind)s->misses=1;
        InterlockedIncrement(&c->missed);
        c->status=Late;
        return true;
    };
    {
        std::unique_lock lock(s->mutex);
        // The first paint can itself block Run. Wait only for the first
        // sample's computation, with a small ceiling and flush cancellation.
        if(fromLive){
            if(!s->liveFinished){
                const auto step=s->firstDecoded.handoff(now);
                if(step==Handoff::Live)return false;
                if(step==Handoff::LastLive){live.next=s;return false;}
                // The preceding callback may have been skipped.
                s->releaseLive();
            }
            // A late previous candidate can still be in ready. Give the
            // matching job the same deadline even when the queue is nonempty.
            const auto budget=std::chrono::microseconds(
                PresentationDelay::decodedBudget(s->fps,s->handoffAttempts++));
            catchUpUntil=now+std::chrono::ceil<std::chrono::milliseconds>(budget).count();
            if(s->ready.empty()){
                s->prepared.wait_for(lock,budget,
                    [&]{return s->closed || !s->ready.empty();});
                if(s->closed || current(c)!=v)return false;
            }
        }else if(s->opening && !s->prerollWaited && s->phase.rebuilding(s->created,s->lastInput,now)){
            s->prerollWaited=true;
            s->prepared.wait_for(lock,std::chrono::milliseconds(32),[&]{
                return s->closed || !s->ready.empty();
            });
            if(s->closed || current(c)!=v)return false;
            if(!s->ready.empty() && s->phase.preview(s->opening,s->ready.front()->serial,s->created,tick())){
                possible.push_back(s->ready.front());
                firstPaint=true;
            }
        }else{
            if(s->waits<16 && s->phase.starting(s->created,s->lastInput,now)){
                ++s->waits;
                catchUpUntil=now+Phase::waitBudget(s->fps);
            }else if(!s->opening && s->ready.empty()){
                catchUpUntil=s->phase.refillUntil(s->created,s->lastInput,now,s->fps,s->serial,
                                                  0,0,s->refillWaits);
            }
            // Run can arrive concurrently with the second Present. It
            // must stamp the queue before any further paint is eligible.
            if(catchUpUntil && (s->opening || s->ready.empty())){
                s->prepared.wait_for(lock,std::chrono::milliseconds(catchUpUntil-tick()),[&]{
                    return s->closed || (!s->opening && !s->ready.empty());
                });
                if(s->closed || current(c)!=v)return false;
            }
        }
        phase=s->phase;
        checkRepaint=!s->opening && s->canRepaint(now);
        if(auto stats=startup();stats && s->initialViews<=16){
            if(!s->initialViews)stats[6]=LONG(now-s->created);
            stats[5]=++s->initialViews;
            if(s->opening)++stats[7];
            if(s->initialViews<=5)stats[9+s->initialViews]=s->ready.empty() || s->opening?-999:LONG(s->ready.back()->display.due-now);
        }
        if(!s->opening)for(auto& f:s->ready)if(f->display.safe(now))possible.push_back(f);
    }
    if(possible.empty() && !checkRepaint){
        std::lock_guard lock(s->mutex);
        if(auto stats=diagnostics()){
            ++stats[s->ready.empty()?6:s->ready.front()->display.due>now?7:8];
        }
        count(14);
        return rebuilding();
    }
    ComPtr<ID3D11DeviceContext> ctx;
    d->GetImmediateContext(&ctx);
    D3D11_BOX box{UINT(r.left),UINT(r.top),0,UINT(r.right),UINT(r.bottom),1};
    ctx->CopySubresourceRegion(read.stage.Get(),0,0,0,0,back,0,&box);
    D3D11_MAPPED_SUBRESOURCE data{};
    if(FAILED(ctx->Map(read.stage.Get(),0,D3D11_MAP_READ,0,&data)))return false;
    Pic hit,adjacent;
    bool ambiguous=false;
    auto stats=diagnostics();
    auto compare=[&](const Pic& f){
        if(!matches(data,*f,w,h))return;
        if(!hit)hit=f;
        else if(f->command!=v.command || hit->command!=v.command ||
                f->patch!=hit->patch || f->output!=hit->output)ambiguous=true;
        if(!firstPaint && phase.adjacent(f->serial,now-f->display.due,f->display.frameMs))adjacent=f;
    };
    for(auto& f:possible)compare(f);
    // An extra Present from a window repaint can arrive after the decoded
    // sample has already been consumed. Prefer any new scheduled sample.
    // Only the exact BGRA original may receive its own patch again.
    bool repaint=false;
    if(!hit && checkRepaint){
        std::lock_guard lock(s->mutex);
        if(s->canRepaint(now) && matches(data,*s->spare,w,h)){
            hit=s->spare;
            repaint=true;
        }
    }
    if(!hit && !firstPaint && !possible.empty() && possible.back()->display.due<now+12){
        // At high rates the matching job can finish during GPU readback.
        // Recheck new candidates against the same original, with a shared
        // deadline for this presentation.
        std::unique_lock lock(s->mutex);
        auto newest=possible.back()->serial;
        // A late picture left in ready is not evidence of a full queue.
        // If it did not match the original, let the next submitted job
        // finish under the same bound as an empty-queue refill.
        if(!catchUpUntil && !s->closed && s->phase.serial==phase.serial && current(c)==v)
            catchUpUntil=phase.refillUntil(s->created,s->lastInput,now,s->fps,s->serial,
                                           possible.back()->display.due,newest,s->refillWaits);
        auto advanced=[&]{return s->closed || (!s->ready.empty() && s->ready.back()->serial>newest);};
        // A delayed worker may first publish a picture that is already
        // behind the renderer. That wake-up is not the end of the budget.
        while(!hit && !s->closed){
            if(!advanced()){
                const auto remaining=catchUpUntil-tick();
                if(remaining<=0 || !s->prepared.wait_for(lock,std::chrono::milliseconds(remaining),advanced))break;
                if(s->closed)break;
            }
            if(s->closed || s->ready.empty())break;
            for(auto& f:s->ready)
                if(f->serial>newest && f->display.safe(now))compare(f);
            newest=s->ready.back()->serial;
            if(s->ready.back()->display.due>=now+12)break;
        }
    }
    ctx->Unmap(read.stage.Get(),0);
    possible.clear();
    std::unique_lock lock(s->mutex);
    // A flush may retire this segment during readback. Its result no
    // longer belongs to a live session and must not trigger fail/backoff.
    const auto latest=current(c);
    if(s->closed || !sameSource(latest,v) || s->phase.serial!=phase.serial)return false;
    if(latest!=v && hit && !repaint && !firstPaint && !adjacent && ambiguous)return false;
    v=latest;
    if(repaint && (s->spare!=hit || !s->canRepaint(now)))return false;
    if(ambiguous && adjacent){hit=adjacent;ambiguous=false;}
    adjacent.reset();
    if(!hit || ambiguous){
        count(ambiguous?15:5);
        if(fromLive && s->phase.rebuilding(s->created,s->lastInput,now))return false;
        if(rebuilding()){
            // Let the worker see the first late miss even while Present
            // is yielding to startup. Keep the normal retry bound after
            // startup and never treat an ambiguous match as a valid hit.
            if(!hit && !s->ready.empty() && s->ready.back()->display.due<=now)
                s->misses=std::max(s->misses,1u);
            return true;
        }
        const auto lead=s->ready.empty()?0:s->ready.back()->display.due-tick();
        ++s->misses;
        if(!ambiguous && leadExhausted(s->fps,s->misses,lead)){
            // A cold start or isolated dip after a healthy run does not establish sustained overload.
            // Allow just one ordinary retry before sustained-overload
            // protection takes precedence for the rest of this segment.
            const bool cold=(s->firstDecoded.due && now<s->firstDecoded.due+500) ||
                (s->phase.serial && s->warming(now));
            const bool retry=s->budget.overlap && (cold || s->refill.recent(now)) && !s->pending.empty() &&
                s->pending.back()->display.due>=now+100 && shortRetrySegment.exchange(v.segment)!=v.segment;
            s->fail(!retry);
        }
        else if(s->misses>=8)s->fail();
        return false;
    }
    std::optional<RecomposeLink::Read> fresh;
    MakeupFrame paint;
    ShapeSettings shape{};
    auto settings=decode(LONG64(v.command));
    bool visible=!hit->output.empty(),keepWarp=false;
    if(hit->command!=v.command) {
        // Only an exact BGRA and clock match can reach this branch.
        // Keep the queue moving during CPU composition of this one frame.
        lock.unlock();
        if(!read.replay || read.worker!=c->worker || !read.replay->slot) {
            read.worker=c->worker;
            read.replay=std::make_unique<RecomposeLink>(channelName(),read.worker);
        }
        const auto key=hit->fit;
        const auto end=tick()+(s->fps>=55 && s->fps<=60?11:s->fps>=45?8:15);
        LONG state=Failed;
        for(int attempt=0;attempt<2;++attempt) {
            const auto latestLook=current(c);
            if(!sameSource(latestLook,v) || s->closed)return false;
            v=latestLook;
            const auto left=end-tick();
            if(left<=0)break;
            if(replayAllowed(*c,LONG64(v.command),shape)) {
                keepWarp=hit->matchesWarp(v.command,shape) && hit->field.size()==size_t(key.w)*key.h;
                state=read.replay->get(key,LONG64(v.command),DWORD(left),fresh.emplace(),keepWarp);
                if(c->command==LONG64(v.command))break;
            }
            state=Failed;
        }
        if(state!=Ready && state!=Empty) {
            // A compact body-only fit cannot supply a newly requested
            // facial mask. Give live analysis exclusive access instead of
            // fighting the decoder on every intervening presentation.
            if(state==Failed && !s->closed && current(c)==v)s->fail();
            return false;
        }
        settings=decode(LONG64(v.command));
        if(!settings)return false;
        visible=state==Ready;
        if(visible && !fresh->slot->makeup.read(key.view,LONG(v.command>>revisionShift),paint))
            MakeupLink(channelName(),c->panel).skipped(LONG(v.command>>revisionShift));
        if(visible && (!gpu.prepare(d,back,r,std::max(key.w,key.h)) || gpu.tw!=key.w || gpu.th!=key.h))return false;
        if(shape.active())settings->slim=settings->eyes=100;
        lock.lock();
        if(s->closed || current(c)!=v || s->phase.serial!=phase.serial ||
           (repaint && (s->spare!=hit || !s->canRepaint(tick()))))return false;
    }
    if(firstPaint){
        if(s->ready.empty() || s->ready.front()!=hit ||
           !s->phase.preview(s->opening,hit->serial,s->created,tick()))return rebuilding();
        s->previewShown=true;
    }else if(!hit->display.safe(tick()))return false;
    s->misses=0;
    if(!firstPaint && !repaint){
        s->phase.confirm(hit->serial,now-hit->display.due);
        while(!s->ready.empty() && s->ready.front()->serial<=hit->serial)s->ready.pop_front();
        s->wake.notify_one();
        s->renderWake.notify_one();
    }
    Horizon horizon{hit->serial};
    if(!firstPaint){
        for(auto& f:s->ready){
            if(f->splice){horizon.gap=true;break;}
            horizon.add(f->serial,f->duration,f->command==v.command,!f->output.empty());
        }
        if(!horizon.gap)for(auto& f:s->identified){
            if(f->splice)break;
            horizon.add(f->serial,f->duration,false,false);
        }
    }
    const auto finished=horizon.rendered;
    if (s->fps<=60 && finished>=workSlots) s->refillWaits=0;
    const auto ack=InterlockedCompareExchange(&c->ack,0,0);
    if(s->closed || current(c)!=v)return false;
    if(stats && !firstPaint && !repaint){
        auto drift=LONG(std::abs(tick()-hit->display.due));
        ++stats[16+std::min(111L,drift)];
        stats[15]+=LONG(tick()-hit->display.due);
    }
    if(visible) {
        if(auto start=startup()){
            if(!start[8]){start[8]=hit->serial;start[9]=LONG(tick()-s->created);}
            if(s->initialViews && s->initialViews<=16)start[15]|=1L<<(s->initialViews-1);
        }
        if(fresh) {
            const auto field=keepWarp?hit->field.data():fresh->slot->regions;
            if(!gpu.drawRegions(d,back,r,field,shape,*settings,nullptr,paint.empty()?nullptr:&paint))return false;
            if(gpu.makeupSkipped)MakeupLink(channelName(),c->panel).skipped(LONG(v.command>>revisionShift));
            InterlockedIncrement(&c->reused);
        } else {
            const auto area=hit->patch;
            D3D11_BOX region{box.left+area.left,box.top+area.top,0,box.left+area.right,box.top+area.bottom,1};
            ctx->UpdateSubresource(back,0,&region,hit->output.data(),area.pitch(),0);
        }
        c->status=Rendered;
        InterlockedIncrement(&c->rendered);
        count(2);
    }else {
        if(stats)++stats[9];
        c->status=NoFace;
    }
    InterlockedIncrement(&c->completed);
    const auto readyMs=LONG(milliseconds(horizon.ready)),analysisMs=LONG(milliseconds(horizon.analyzed));
    c->buffer.publish(LONG64(v.command),!readyMs && analysisMs?1:2,readyMs,LONG(finished),analysisMs);
    InterlockedCompareExchange(&c->ack,LONG(v.command>>revisionShift),ack);
    count(16);
    // A repaint must never extend its own lifetime or advance the clock.
    if(!firstPaint && !repaint){
        // The preceding picture is no longer eligible. Give its allocation
        // to the next pending conversion instead of allocating a new 1080p
        // buffer on every Present. The worker overwrites every row before
        // publication, and dropped pictures wipe their buffers as usual.
        // During preroll the worker can still own the first pending item
        // after Run has stamped it. Only touch an unclaimed destination.
        if(!s->budget.people && s->spare && s->spare.use_count()==1 && !s->pending.empty() &&
           s->pending.front().use_count()==1 && s->pending.front()->original.empty() &&
           fits(s->budget,s->ready.size()+2,s->pending.size()))
            s->pending.front()->original.swap(s->spare->original);
        s->refill.presented(finished,s->warming(now));
        s->paintedAt=now;
        s->spare=std::move(hit);
    }
    return true;
}
}
extern "C" __declspec(dllexport) int PotTrace_StudioSampleV1(void* owner,const unsigned char* data,
        unsigned w,unsigned h,unsigned stride,int matrix,int64_t pts,int64_t duration,int64_t stream) noexcept try {
    return pottrace::beauty::potqueue::feed(owner,data,w,h,stride,matrix,pts,duration,stream);
} catch(...){return 0;}
