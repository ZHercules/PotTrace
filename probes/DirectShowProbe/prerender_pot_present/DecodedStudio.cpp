// Dedicated test worker. It sees raw NV12 samples, never a path to a movie.
// Reproduce PotPlayer's 1:1 SDR conversion, then use Studio's own D3D11 passes.
#include "DecodedQueue.h"
#include "Preview11.h"
#include "ModelWorker.h"
#include "ContinuousTracking.h"
#include "WarpContinuity.h"
#include <thread>
#include <mutex>
#include <condition_variable>
#include <future>
#include <cstdio>
#include <memory>

using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;

namespace decoded {
struct Studio {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext> processor;
    ComPtr<ID3D11VideoProcessor> vp;
    ComPtr<ID3D11VideoProcessorInputView> input;
    ComPtr<ID3D11VideoProcessorOutputView> output;
    ComPtr<ID3D11Texture2D> nv, back, stage;
    Preview11 gpu;
    RECT rect{0,0,width,height};
    std::unique_ptr<Channel> channel=std::make_unique<Channel>();
    std::unique_ptr<ModelWorker> model;
    std::unique_ptr<PoseModel> pose;
    std::unique_ptr<PoseWorker> detector;
    ContinuousTracking tracking;
    LONG epoch{}, command{}, mode{};
    bool init(LONG effect, const wchar_t* models,int poseThreads) {
        if (effect<1 || effect>4) return false;
        mode=effect;
        if (mode>=2) model=std::make_unique<ModelWorker>(models,SkinMode::FaceOnly);
        if (mode>=3) {
            pose=std::make_unique<PoseModel>(models,poseThreads);
            if (mode==4) detector=std::make_unique<PoseWorker>(*pose);
        }
        if (FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&ctx)) ||
            FAILED(device.As(&video)) || FAILED(ctx.As(&processor))) return false;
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
        from.Nominal_Range=1; // SDR BT.601 studio range
        to.Nominal_Range=2;
        processor->VideoProcessorSetStreamColorSpace(vp.Get(),0,&from);
        processor->VideoProcessorSetOutputColorSpace(vp.Get(),&to);
        return gpu.prepare(device.Get(),back.Get(),rect);
    }
    bool copy(BYTE* bytes) {
        ctx->CopyResource(stage.Get(),back.Get());
        D3D11_MAPPED_SUBRESOURCE view{};
        if (FAILED(ctx->Map(stage.Get(),0,D3D11_MAP_READ,0,&view))) return false;
        for (unsigned y=0;y<height;++y)
            memcpy(bytes+y*width*4,static_cast<BYTE*>(view.pData)+y*view.RowPitch,width*4);
        ctx->Unmap(stage.Get(),0);
        return true;
    }
    struct Result {
        FrameKey key{};
        MotionSample sample{};
        std::optional<FaceRegions> found;
        Pose body;
        bool missing=true;
        bool single=false;
    };

    bool prepare(Frame& frame,Result& result) {
        ctx->UpdateSubresource(nv.Get(),0,nullptr,frame.nv12,width,0);
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable=TRUE;
        stream.pInputSurface=input.Get();
        if (FAILED(processor->VideoProcessorBlt(vp.Get(),output.Get(),0,1,&stream)) ||
            !copy(frame.original)) return false;
        if (mode==1) return true;
        auto& c=*channel;
        const bool reset=epoch!=frame.generation || command!=frame.command;
        if (reset) model->reset();
        epoch=frame.generation;
        command=frame.command;
        if (gpu.shrink(device.Get(),back.Get(),rect,c,std::chrono::milliseconds(35))!=Rendered) return false;
        c.width=gpu.tw; c.height=gpu.th;
        auto& key=result.key;
        key={{uint64_t(command),uint64_t(epoch)},uint64_t(frame.serial)};
        result.sample={1+uint64_t(frame.pts/10000)};
        AnalysisInput image{key,gpu.tw,gpu.th,{c.rgb,c.rgb+3*gpu.tw*gpu.th},false,{},false,true,result.sample,true};
        // A single continuous stream of detector evidence. Every frame
        // still has to pass current contour checks and the independent
        // multi-face veto. Never carry over a previous displacement map.
        if (mode==4) {
            tracking.configure(true,true,gpu.tw,gpu.th,reset);
            result.found=tracking.update(image,*model,detector.get(),result.body,result.missing,true,true);
            return true;
        }
        if (!model->submit(std::move(image))) return false;
        if (mode==3) result.body=pose->detect(gpu.tw,gpu.th,c.rgb);
        result.found=model->waitForResult(key,std::chrono::milliseconds(75));
        if (!result.found) { model->discard(key); return false; }
        return true;
    }

    struct Timeline {
        FaceTracker tracker;
        RegionBuilder builder;
        BodyMotion motion;
        Target target{};
    };
    warp::Guide guides[3];

    // Inference is parallel. Feed all observations to a *single* tracker
    // in decode order to avoid alternating between independent gains.
    bool compose(Timeline& line,Result& data) {
        if (mode==1) return true;
        if (!data.found) return false;
        if (line.target!=data.key.target) {
            line.tracker.reset();
            line.builder.reset();
            line.motion={};
            line.target=data.key.target;
        }
        auto& c=*channel;
        auto& map=*data.found;
        auto faces=std::move(map.pausedFaces);
        data.single=faces.size()<=1;
        if (mode>=3) {
            map.pixels.resize(gpu.tw*gpu.th);
            c.jobShape={0,0,75,65,55};
            if (mode!=4 || !data.missing) {
                auto state=applyShape(map,c.jobShape,faces,data.body,c.rgb,&line.motion,data.sample);
                data.single=data.single && state==ShapeStatus::Applied;
            } else data.single=false;
        } else {
            std::vector<unsigned char> rgb(c.rgb,c.rgb+3*gpu.tw*gpu.th);
            auto fields=line.tracker.analyze(data.key,gpu.tw,gpu.th,rgb,faces,data.sample);
            map=line.builder.build(data.key,fields,std::move(faces));
            line.tracker.keep(map.tracks);
        }
        if (map.pixels.size()!=gpu.tw*gpu.th) return false;
        for (size_t i=0;i<map.pixels.size();++i) c.regions[i]=pack(map.pixels[i]);
        return true;
    }

    bool finish(Frame& frame) {
        auto& c=*channel;
        c.job.flags=mode==1 ? 8 : 0;
        Settings look=mode==1 ? Settings{70,35,8} : mode==2 ?
                               Settings{55,30,5,true,false,75,50} : Settings{0,0,0,true,true,100,100};
        if (!gpu.draw(device.Get(),back.Get(),rect,c,look) || !copy(frame.adjusted)) return false;
        // Aggregate RGB change only after GPU completion. Synthetic IDs are
        // never inspected by this process and no source pixels are logged.
        LONG delta=0;
        for (unsigned i=0;i<rgbSize;i+=4) {
            for (unsigned c0=0;c0<3;++c0) delta+=std::abs(int(frame.original[i+c0])-frame.adjusted[i+c0]);
        }
        frame.changed=delta;
        return true;
    }
};

int run(Queue& q,const wchar_t* models,int lanes,int poseThreads) {
    if (lanes<1 || lanes>4 || poseThreads<1 || poseThreads>4) return 2;
    if (load(q.mode)==4 && lanes!=1) return 2;
    auto studios=std::make_unique<Studio[]>(lanes);
    std::vector<std::future<bool>> preparing;
    auto wake=event(true);
    if (!wake) return 3;
    for (int i=0;i<lanes;++i) preparing.emplace_back(std::async(std::launch::async,[&,i] {
        if (!studios[i].init(load(q.mode),models,poseThreads)) return false;
        // Prime D3D and inference on synthetic neutral pixels only. This
        // throw-away command cannot seed the movie's motion history.
        auto blank=std::make_unique<Frame>();
        memset(blank->nv12,128,nvSize);
        blank->command=blank->generation=blank->serial=INT_MAX;
        Studio::Result observation;
        Studio::Timeline temp{};
        return studios[i].prepare(*blank,observation) && studios[i].compose(temp,observation)
            && studios[i].finish(*blank);
    }));
    for (auto& task:preparing) if (!task.get()) { CloseHandle(wake); return 2; }
    Studio::Timeline line{};
    unsigned admitted{},next{},draw{};
    struct Fit {
        FrameKey key{};
        std::span<uint32_t> map;
        const warp::Guide* future{};
    };
    // At most one outstanding fit per inference lane. The next lane
    // cannot alter or release its raw map until this ticket has left draw.
    std::array<Fit,4> fits{};
    warp::State geometry;
    Target target{};
    std::mutex input,output;
    std::condition_variable changed;
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    auto lane=[&](std::stop_token token,Studio& studio) {
        while (!load(q.stop) && !token.stop_requested()) {
            Frame* first=nullptr;
            unsigned ticket{};
            auto fitWait=std::chrono::milliseconds(23);
            DWORD idle=30;
            {
                std::lock_guard lock(input);
                for (auto& f:q.frames) {
                    if (load(f.state)==Pending && (!first || f.serial<first->serial)) first=&f;
                }
                if(first && studio.mode!=1 && first->generation==load(q.generation) && first->command==load(q.enabled)) {
                    // Only spend existing decoder lead in this worker. No
                    // delay to offer/Present or indefinite wait at EOF.
                    auto a=q.successor(*first);
                    auto b=a?q.successor(*a):nullptr;
                    // The following inference lane can supply the second
                    // guide. Start this fit as soon as the first is ready.
                    if(a && a->pts-first->pts>250000)fitWait=std::chrono::milliseconds(41);
                    const bool enough=lanes>1?a!=nullptr:b!=nullptr;
                    if(!enough && q.canWait(*first) && ticks()-first->offered<frequency.QuadPart*36/1000) {
                        idle=2;
                        first=nullptr;
                    } else {
                        first->future=b?2:a?1:0;
                        if(a)studio.guides[1].capture(a->nv12,width,height,width);
                        if(b)studio.guides[2].capture(b->nv12,width,height,width);
                    }
                }
                if (first) {
                    ticket=admitted++;
                    InterlockedExchange(&first->state,Rendering);
                }
            }
            if (!first) { WaitForSingleObject(wake,idle); continue; }
            auto& f=*first;
            Studio::Result observation;
            auto current=[&]{return f.generation==load(q.generation) && f.command==load(q.enabled);};
            bool ok=false;
            try {
                if(studio.mode!=1)studio.guides[0].capture(f.nv12,width,height,width);
                ok=current() && studio.prepare(f,observation);
            }
            catch (const std::exception&) { ok=false; }
            {
                std::unique_lock lock(output);
                changed.wait(lock,[&]{return next==ticket;});
                try { ok=ok && current() && studio.compose(line,observation); }
                catch (const std::exception&) { ok=false; }
                auto& fit=fits[ticket%fits.size()];
                if(ok && observation.single)fit={observation.key,
                    {studio.channel->regions,size_t(studio.gpu.tw)*studio.gpu.th},
                    f.future?&studio.guides[1]:nullptr};
                else fit={};
                ++next;
                changed.notify_all();
                changed.wait(lock,[&]{return draw==ticket;});
                if(fit.map.empty() || !current())geometry.clear();
                else {
                    if(target!=fit.key.target)geometry.clear();
                    target=fit.key.target;
                    std::span<const uint32_t> following;
                    if(lanes>1 && f.future) {
                        if(next==ticket+1 && q.canWait(f))
                            changed.wait_for(lock,fitWait,[&]{return next!=ticket+1;});
                        const auto& after=fits[(ticket+1)%fits.size()];
                        if(next!=ticket+1 && after.key.target==target && after.key.frame==fit.key.frame+1) {
                            following=after.map;
                            if(f.future==1 && after.future) {
                                studio.guides[2]=*after.future;
                                f.future=2;
                            }
                        }
                    }
                    f.symmetric=!following.empty();
                    f.stabilized=LONG(geometry.apply(studio.guides[0],{studio.guides+1,size_t(f.future)},
                        fit.map,studio.gpu.tw,studio.gpu.th,fit.key.frame,observation.sample.ms,false,following));
                }
                fit={};
                ++draw;
            }
            changed.notify_all();
            ok=ok && current() && studio.finish(f);
            if (ok && studio.mode==4) InterlockedIncrement(observation.missing?&q.rejected:&q.verified);
            f.finished=ticks();
            if (ok) InterlockedIncrement(&q.rendered);
            else if (current()) InterlockedIncrement(&q.errors);
            InterlockedExchange(&f.state,ok ? Ready : Empty);
        }
    };
    std::vector<std::jthread> threads;
    for (int i=1;i<lanes;++i) threads.emplace_back(lane,std::ref(studios[i]));
    InterlockedExchange(&q.started,1);
    lane({},studios[0]);
    threads.clear();
    CloseHandle(wake);
    return 0;
}
}
int wmain(int argc,wchar_t** argv) {
    auto q=decoded::connect(false);
    if (!q || argc!=4) return 1;
    int result=3;
    try { result=decoded::run(*q,argv[1],_wtoi(argv[2]),_wtoi(argv[3])); }
    catch (const std::exception& e) { fprintf(stderr,"Studio worker failed %s\n",e.what()); }
    UnmapViewOfFile(q);
    return result;
}
