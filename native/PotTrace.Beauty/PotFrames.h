#pragma once
// In-process PotPlayer Studio bridge. Samples come only from the player's
// negotiated NV12 pin. The original and all its timestamps stay untouched.
#include "PotReserve.h"
#include "LateFrame.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <memory>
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
       c->prerender!=1 || c->rendererApi!=11 || c->control.flags || c->control.compare ||
       c->control.edits.count || c->control.edits.target)return {};
    const auto command=InterlockedCompareExchange64(&c->command,0,0);
    if(!decode(command) || (command&meshFlag) || c->control.revision!=(command>>revisionShift))return {};
    auto hwnd=reinterpret_cast<HWND>(c->surface);
    DWORD pid{};
    if(!hwnd || !GetWindowThreadProcessId(hwnd,&pid) || pid!=GetCurrentProcessId() ||
       GetAncestor(hwnd,GA_ROOT)!=reinterpret_cast<HWND>(c->main))return {};
    const auto segment=pottrace::motion::graphSegment(token);
    if(!segment || surface->bound!=token || c->command!=command)return {};
    return {segment,(uint64_t(DWORD(c->worker))<<32)|DWORD(token),uint64_t(command)};
}
struct Picture {
    int64_t pts{},duration{};
    Stamp display{};
    Crop patch{};
    unsigned serial{};
    std::vector<BYTE> nv12,original,output;
    lookahead::Frame sample{};
    int analysis{};
    ~Picture(){
        for(auto* bytes:{&nv12,&original,&output})
            if(!bytes->empty())SecureZeroMemory(bytes->data(),bytes->size());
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
    ComPtr<ID3D11Texture2D> nv,back,stage;
    Preview11 gpu;
    RECT rect{};
    warp::State geometry;
    ~Device(){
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
        // The frozen job chooses 256 or 384. Creating both sets of
        // textures and shaders on every high-rate seek delays frame one.
        return device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_0;
    }
    bool copy(Picture& f,bool final,Crop part={}) {
        auto& bytes=final?f.output:f.original;
        if(final){
            if(!part.bytes())return true;
            D3D11_BOX box{part.left,part.top,0,part.right,part.bottom,1};
            ctx->CopySubresourceRegion(stage.Get(),0,part.left,part.top,0,back.Get(),0,&box);
        }
        else bytes.resize(size_t(width)*height*4);
        D3D11_MAPPED_SUBRESOURCE view{};
        if (FAILED(ctx->Map(stage.Get(),0,D3D11_MAP_READ,0,&view))) return false;
        const auto raw=static_cast<const BYTE*>(view.pData);
        Crop area{0,0,width,height};
        if(final){
            area={};
            for(unsigned y=part.top;y<part.bottom;++y){
                const auto start=4*part.left;
                auto row=changed(f.original.data()+y*width*4+start,raw+y*view.RowPitch+start,part.right-part.left,1);
                if(!row.bottom)continue;
                row.left+=part.left;row.right+=part.left;
                if(!area.bottom)area={row.left,y,row.right,y+1};
                area.left=std::min(area.left,row.left);
                area.right=std::max(area.right,row.right);
                area.bottom=y+1;
            }
            f.patch=area;
        }
        bytes.resize(area.bytes());
        for (unsigned y=area.top;y<area.bottom;++y)
            memcpy(bytes.data()+(y-area.top)*area.pitch(),raw+y*view.RowPitch+area.left*4,area.pitch());
        ctx->Unmap(stage.Get(),0);
        return true;
    }
    bool render(Picture& f,std::span<const Pic> future,Link& link,Version v,double fps,uint64_t timeline,
                int64_t leaseDeadline) {
        ctx->UpdateSubresource(nv.Get(),0,nullptr,f.nv12.data(),width,0);
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable=TRUE;
        stream.pInputSurface=input.Get();
        if(FAILED(processor->VideoProcessorBlt(vp.Get(),output.Get(),0,1,&stream)))return false;
        // Issue the full-resolution transfer alongside the thumbnail.
        // Its CPU copy can run while FaceHost processes this same frame.
        ctx->CopyResource(stage.Get(),back.Get());
        auto& c=*link.c;
        std::optional<RenderLease> lease;
        const auto until=std::min(tick()+12,leaseDeadline);
        while(!lease.emplace(c).held && tick()<until && current(&c)==v)Sleep(1);
        if(!lease->held || current(&c)!=v || c.state==Busy || !c.freeze(LONG64(v.command)) ||
           c.job.flags || c.job.compare || c.job.edits.count || !c.jobShape.valid()){count(6);return false;}
        auto settings=decode(LONG64(v.command));
        if(!settings)return false;
        if(c.jobShape.active()){
            c.job.edits.slim=settings->slim;
            c.job.edits.eyes=settings->eyes;
            settings->slim=settings->eyes=100;
        }
        const auto look=LONG64(v.command)&(meshFlag-1);
        const bool compact=fps>=100 && canTrackBetweenDetections(false,c.job.edits,c.jobShape);
        if(!gpu.prepare(device.Get(),back.Get(),rect,compact?256:edge) ||
           gpu.shrink(device.Get(),back.Get(),rect,c,std::chrono::milliseconds(12))!=Rendered)
            return false;
        c.width=gpu.tw;c.height=gpu.th;
        auto& t=c.ticket;
        std::array<lookahead::Frame,3> samples{f.sample};
        for(size_t i=0;i<future.size();++i)samples[i+1]=future[i]->sample;
        if(t.segment>0)if(auto stats=diagnostics())++stats[14];
        auto trend=t.segment==-LONG64(timeline)?
            lookahead::decodedTrend({samples.data(),future.size()+1},t.subject,c.width,c.height):lookahead::Result{};
        f.analysis=future.empty()?0:int((future.back()->pts-f.pts)/10000);
        t.faceRisk=trend.jaw;t.eyeRisk=trend.eyes;t.waistRisk=trend.waist;t.legRisk=trend.legs;
        t.segment=-LONG64(timeline);t.observed=1+f.pts/10000;
        t.view=LONG(f.serial);t.fps=LONG(std::ceil(fps));t.look=look;
        c.meshRequested=0;
        auto index=c.frame==LONG_MAX?1:c.frame+1;
        c.frame=index;
        ResetEvent(link.reply.h);
        InterlockedExchange(&c.state,Busy);
        SetEvent(link.request.h);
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
        if(fps>60 && geometry.width && leaseDeadline-tick()>=28){
            capture();
            if(!repeated)motion.emplace(geometry.measure(now,{next,guides}));
        }
        const bool originalReady=copy(f,false);
        if(WaitForSingleObject(link.reply.h,40)!=WAIT_OBJECT_0 || c.done!=index ||
            !originalReady || current(&c)!=v || c.frame!=index){count(7);return false;}
        if(c.state==Empty){geometry.clear();t.confirm(index);return true;}
        if(!c.matches(index,LONG64(v.command)))return false;
        const bool supported=t.supportsWarp(c.jobShape,c.poseStatus);
        if(supported) {
            if(!now.width)capture();
            geometry.apply(now,{next,guides},{c.regions,size_t(c.width)*c.height},
                           c.width,c.height,f.serial,uint64_t(t.observed),repeated,{},c.poseStatus,
                           motion ? &*motion : nullptr);
        } else geometry.clear();
        if(!gpu.draw(device.Get(),back.Get(),rect,c,*settings))return false;
        auto region=bounds(c.regions,c.width,c.height,width,height);
        if(!copy(f,true,region) || current(&c)!=v)return false;
        t.confirm(index);
        return true;
    }
};
inline std::atomic<uint64_t> nextTimeline{1};
inline std::atomic<int64_t> retryAfter{};
inline std::atomic<uint64_t> failedSegment{};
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
    std::condition_variable wake,prepared;
    std::deque<Pic> pending,ready;
    Pic spare;
    std::atomic<bool> closed{},handoffAllowed{};
    std::atomic<unsigned> target{};
    bool opening{},presented{},prerollWaited{},previewShown{};
    unsigned waits{},refillWaits{},initialViews{};
    int64_t created{};
    int64_t lastPts{-1},lastDuration{},lastInput{};
    unsigned serial{},misses{};
    Phase phase{};
    void stop() {
        closed=true;
        wake.notify_one();
        prepared.notify_one();
    }
    void fail() {
        if(!closed){
            failedSegment=version.segment;
            retryAfter=tick()+retryDelay;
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
        pic->nv12.resize(size_t(w)*h*3/2);
        for(unsigned y=0;y<h+h/2;++y)
            memcpy(pic->nv12.data()+size_t(y)*w,data+size_t(y)*stride,w);
        pic->sample.epoch=version.segment;pic->sample.mediaUs=pts/10;
        for(unsigned y=0;y<lookahead::rows;++y)for(unsigned x=0;x<lookahead::columns;++x){
            const auto row=(2*y+1)*h/(2*lookahead::rows),col=(2*x+1)*w/(2*lookahead::columns);
            pic->sample.luma[y*lookahead::columns+x]=pic->nv12[row*w+col];
        }
        std::lock_guard lock(mutex);
        if(closed || opening!=(!when.due))return false;
        if(lastPts>=0 && !sequential(lastPts,lastDuration,pts)){count(8);stop();return false;}
        lastPts=pts;lastDuration=duration;
        lastInput=tick();pic->serial=++serial;
        while(!opening && !ready.empty() && (ready.front()->display.due+90<lastInput ||
            !fits(budget,ready.size(),pending.size()+1))){
            if(auto stats=diagnostics())++stats[ready.front()->display.safe(lastInput)?4:5];
            ready.pop_front();
        }
        if(!fits(budget,ready.size(),pending.size()+1)){count(9);if(opening)stop();else fail();return false;}
        pending.push_back(std::move(pic));wake.notify_one();
        return true;
    }
    void run(WarmDevice& handoff){
        Link link(channelName());
        if(!link.c || current(link.c)!=version)return;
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
        if(auto stats=startup())stats[0]=LONG(tick()-created);
        handoff.device=device.device;
        handoff.adapter=id;
        handoff.grant=version.grant;
        handoff.owner=owner;
        auto timeline=nextTimeline++;
        prerender::AdaptiveReserve reserve(fps,budget.ceiling);
        unsigned faults=0;
        while(!closed){
            Pic frame;
            std::array<Pic,2> following;
            unsigned ahead=0;
            bool beforeRun=false;
            int64_t leaseDeadline{};
            {
                std::unique_lock lock(mutex);
                if(opening && tick()-created>=180)break;
                if(!wake.wait_for(lock,std::chrono::milliseconds(opening?created+180-tick():500),
                    [&]{return closed || !pending.empty();}) || (opening && tick()-created>=180))break;
                if(closed)break;
                // Start rendering immediately, including after a seek. Waiting
                // for the first PTS here spends the headroom needed to catch up.
                // Keep spare decoded frames for a growing target. Never
                // stall the graph or hold a near-due frame for this.
                if(ready.size()>reserve.target() && pending.front()->display.due-tick()>100)
                    wake.wait_for(lock,std::chrono::milliseconds(std::min(50,int(2000/fps))),
                        [&]{return closed || ready.size()<=reserve.target();});
                if(closed)break;
                // Converting a burst of originals must not displace a
                // finished picture that is still due for presentation.
                if(!fits(budget,ready.size(),pending.size())){
                    if(!wake.wait_for(lock,std::chrono::milliseconds(100),[&]{
                        return closed || fits(budget,ready.size(),pending.size());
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
                if(spare){
                    frame->original.swap(spare->original);
                    spare.reset();
                }
                if(!beforeRun && frame->display.due<tick()-20){count(11);timeline=nextTimeline++;device.geometry.clear();continue;}
                // Hold only the worker, never the graph, if a safe lead exists.
                if(!beforeRun && pending.size()<2 && frame->display.due-tick()>int64_t(4000/fps)+30)
                    wake.wait_for(lock,std::chrono::milliseconds(int(2100/fps)),[&]{return closed || pending.size()>=2;});
                if(closed)break;
                ahead=unsigned(std::min<size_t>(pending.size()-beforeRun,2));
                for(unsigned i=0;i<ahead;++i)following[i]=pending[i+beforeRun];
            }
            if(current(link.c)!=version)break;
            const auto begin=std::chrono::steady_clock::now();
            const bool rendered=device.render(*frame,{following.data(),ahead},link,version,fps,timeline,leaseDeadline);
            if(!rendered){
                if(beforeRun){
                    std::lock_guard lock(mutex);
                    pending.pop_front();
                }
                count(12);timeline=nextTimeline++;device.geometry.clear();
                if(++faults>=6){fail();break;}
                continue;
            }
            faults=0;
            SecureZeroMemory(frame->nv12.data(),frame->nv12.size());
            std::vector<BYTE>().swap(frame->nv12);
            const auto cost=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now()-begin).count();
            if(auto stats=diagnostics()){
                ++stats[0];stats[1]+=LONG(cost);
                stats[2]=std::max(stats[2],LONG(cost));stats[3]+=cost>1000000/fps;
            }
            std::lock_guard lock(mutex);
            if(closed)break;
            if(beforeRun)pending.pop_front();
            if(auto stats=startup();stats && !stats[1]){
                stats[1]=LONG(tick()-created);stats[2]=frame->serial;stats[3]=beforeRun;
                stats[4]=opening?-999:LONG(frame->display.due-tick());
            }
            size_t bytes=frame->output.capacity();
            for(auto& picture:ready)bytes+=picture->output.capacity();
            if(bytes>size_t(w)*h*3/2*(budget.ceiling+graphSlots)){
                count(9);fail();break;
            }
            if(!frame->output.empty())reserve.observe(unsigned(ready.size()),cost);
            const auto depth=deliveryDepth(budget,reserve.target(),fps);
            target=phase.serial?depth:std::min(depth,std::max(3u,budget.goal/2));
            ready.push_back(std::move(frame));
            prepared.notify_one();
            count(3);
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
            if(next!=s->version)InterlockedIncrement(stats+(next.segment && next.segment!=s->version.segment?12:13));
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
    if(s && (s->closed || s->version!=v)){retire(s);s.reset();}
    if(!v.segment)return 0;
    if(!s && deferRetry(tick(),retryAfter,stream,failedSegment,v.segment))return 0;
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
    if(s && (s->w!=w || s->h!=h || s->matrix!=matrix || std::abs(s->fps-fps)>.5)){
        s->fail();return 0;
    }
    if(!s) {
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof memory;
        if(!GlobalMemoryStatusEx(&memory))return 0;
        auto budget=layout(w,h,fps,std::min(memory.ullAvailPhys,memory.ullAvailPageFile)/8);
        if(!budget.goal)return 0;
        s=std::make_shared<Session>();
        s->opening=stream==awaitingRun;s->created=now;
        s->w=w;s->h=h;s->fps=fps;s->matrix=matrix;s->owner=owner;s->version=v;
        s->budget=budget;s->target=std::min(budget.goal,std::max(3u,budget.goal/2));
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
    for(unsigned y=0;y<h;++y)
        if(memcmp(raw+y*view.RowPitch,f.original.data()+y*w*4,w*4))return false;
    return true;
}
inline bool present(reshade::api::swapchain* chain,const reshade::api::rect* src,Channel* c) {
    auto s=session.load();
    if(!s || s->closed){read={};return false;}
    auto v=current(c);
    if(s->version!=v){retire(s);read={};return false;}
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
    if(r.left<0 || r.top<0 || r.right>LONG(desc.Width) || r.bottom>LONG(desc.Height) ||
       r.right-r.left!=LONG(w) || r.bottom-r.top!=LONG(h) || desc.SampleDesc.Count!=1 ||
       desc.ArraySize!=1 || desc.MipLevels!=1 || desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM ||
       desc.MiscFlags&D3D11_RESOURCE_MISC_RESTRICTED_CONTENT || !read.ensure(d,w,h)){
        count(13);s->fail();return false;
    }
    const auto now=tick();
    std::vector<Pic> possible;
    bool firstPaint=false;
    int64_t catchUpUntil{};
    Phase phase;
    auto rebuilding=[&]{
        if(s->closed || !s->phase.starting(s->created,s->lastInput,tick()))return false;
        InterlockedIncrement(&c->missed);
        c->status=Late;
        return true;
    };
    {
        std::unique_lock lock(s->mutex);
        // The first paint can itself block Run. Wait only for the first
        // sample's computation, with a small ceiling and flush cancellation.
        if(s->opening && !s->prerollWaited && s->phase.rebuilding(s->created,s->lastInput,now)){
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
        if(auto stats=startup();stats && s->initialViews<=16){
            if(!s->initialViews)stats[6]=LONG(now-s->created);
            stats[5]=++s->initialViews;
            if(s->opening)++stats[7];
            if(s->initialViews<=5)stats[9+s->initialViews]=s->ready.empty() || s->opening?-999:LONG(s->ready.back()->display.due-now);
        }
        if(!s->opening)for(auto& f:s->ready)if(f->display.safe(now))possible.push_back(f);
    }
    if(possible.empty()){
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
        else if(f->patch!=hit->patch || f->output!=hit->output)ambiguous=true;
        if(!firstPaint && phase.adjacent(f->serial,now-f->display.due,f->display.frameMs))adjacent=f;
    };
    for(auto& f:possible)compare(f);
    if(!hit && !firstPaint && possible.back()->display.due<now+12){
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
    std::lock_guard lock(s->mutex);
    // A flush may retire this segment during readback. Its result no
    // longer belongs to a live session and must not trigger fail/backoff.
    if(s->closed || current(c)!=v || s->phase.serial!=phase.serial)return false;
    if(ambiguous && adjacent){hit=adjacent;ambiguous=false;}
    adjacent.reset();
    if(!hit || ambiguous){
        count(ambiguous?15:5);
        if(rebuilding()){
            // Let the worker see the first late miss even while Present
            // is yielding to startup. Keep the normal retry bound after
            // startup and never treat an ambiguous match as a valid hit.
            if(!hit && !s->ready.empty() && s->ready.back()->display.due<=now)
                s->misses=std::max(s->misses,1u);
            return true;
        }
        if(++s->misses>=8)s->fail();
        return false;
    }
    if(firstPaint){
        if(s->ready.empty() || s->ready.front()!=hit ||
           !s->phase.preview(s->opening,hit->serial,s->created,tick()))return rebuilding();
        s->previewShown=true;
    }else if(!hit->display.safe(tick()))return false;
    s->misses=0;
    if(!firstPaint){
        s->phase.confirm(hit->serial,now-hit->display.due);
        while(!s->ready.empty() && s->ready.front()->serial<=hit->serial)s->ready.pop_front();
        s->wake.notify_one();
    }
    unsigned finished=0;
    int64_t time=0;
    auto expected=hit->serial+1;
    for(auto& f:s->ready){
        if(firstPaint || f->serial!=expected++)break;
        if(!f->output.empty())++finished;
        time+=f->duration;
    }
    const auto ack=InterlockedCompareExchange(&c->ack,0,0);
    if(s->closed || current(c)!=v)return false;
    if(stats && !firstPaint){
        auto drift=LONG(std::abs(tick()-hit->display.due));
        ++stats[16+std::min(111L,drift)];
        stats[15]+=LONG(tick()-hit->display.due);
    }
    if(!hit->output.empty()) {
        if(auto start=startup()){
            if(!start[8]){start[8]=hit->serial;start[9]=LONG(tick()-s->created);}
            if(s->initialViews && s->initialViews<=16)start[15]|=1L<<(s->initialViews-1);
        }
        const auto area=hit->patch;
        D3D11_BOX region{box.left+area.left,box.top+area.top,0,box.left+area.right,box.top+area.bottom,1};
        ctx->UpdateSubresource(back,0,&region,hit->output.data(),area.pitch(),0);
        c->status=Rendered;
        InterlockedIncrement(&c->rendered);
        count(2);
    }else {
        if(stats)++stats[9];
        c->status=NoFace;
    }
    InterlockedIncrement(&c->completed);
    c->buffer.publish(LONG64(v.command),2,LONG(time/10000),LONG(finished),hit->analysis);
    InterlockedCompareExchange(&c->ack,LONG(v.command>>revisionShift),ack);
    count(16);
    // Recycle one allocation only after the match and all readers release it.
    // It stays private to this playback segment and is wiped on retirement.
    if(!s->spare && hit.use_count()==1)s->spare=std::move(hit);
    return true;
}
}
extern "C" __declspec(dllexport) int PotTrace_StudioSampleV1(void* owner,const unsigned char* data,
        unsigned w,unsigned h,unsigned stride,int matrix,int64_t pts,int64_t duration,int64_t stream) noexcept try {
    return pottrace::beauty::potqueue::feed(owner,data,w,h,stride,matrix,pts,duration,stream);
} catch(...){return 0;}
