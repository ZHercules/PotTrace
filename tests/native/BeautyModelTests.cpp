#include "ModelWorker.h"
#include "Body.h"
#include <algorithm>
#include <cstring>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <fcntl.h>
#include <io.h>

using namespace pottrace::beauty;
using namespace std::chrono_literals;
namespace {
void check(bool condition,const char* why) {
    if (!condition) throw std::runtime_error(why);
}
// Avoid measuring two 15.6 ms scheduler ticks as model execution time.
void waitTick() {
    struct Timer {
        HANDLE handle=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
        ~Timer(){if(handle) CloseHandle(handle);}
    };
    static Timer timer;
    LARGE_INTEGER interval{};
    interval.QuadPart=-10000;
    if (timer.handle && SetWaitableTimer(timer.handle,&interval,0,nullptr,nullptr,FALSE))
        WaitForSingleObject(timer.handle,50);
    else std::this_thread::sleep_for(1ms);
}
FaceRegions waitFor(ModelWorker& worker, FrameKey key) {
    auto deadline=std::chrono::steady_clock::now()+5s;
    do {
        if (auto result=worker.take(key)) return std::move(*result);
        if (worker.failed()) throw std::runtime_error("model inference failed");
        waitTick();
    } while (std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error("model deadline exceeded");
}

void checkSideways(ModelWorker& worker,const std::vector<unsigned char>& portrait) {
    constexpr unsigned w=384,h=216;
    for (int turn:{1,-1}) {
        worker.reset();
        int track=0;
        Point last{};
        for (unsigned step=0;step<6;++step) {
            FrameKey key{{26,turn>0?1u:2u},step+1};
            AnalysisInput input{key,w,h,std::vector<unsigned char>(w*h*3,80),true};
            const int shift=int(step)*3;
            for (int y=0;y<int(h);++y) for (int x=0;x<int(w);++x) {
                int px=225+turn*(y-108)*2/3;
                int py=116-turn*(x-192-shift)*2/3;
                if (px>=0 && px<512 && py>=0 && py<512)
                    std::copy_n(&portrait[3*(py*512+px)],3,&input.rgb[3*(y*w+x)]);
            }
            check(worker.submit(std::move(input)),"sideways submission");
            auto map=waitFor(worker,key);
            check(map.meshes.size()==1 && map.tracks.size()==1,"sideways face lost");
            const auto& mesh=map.meshes.front();
            auto chin=mesh[152];
            check(turn*(mesh[263].y-mesh[33].y)>55 && turn*(mesh[17].x-chin.x)>10 &&
                  std::abs(chin.y-108)<25 && turn*(192+shift-chin.x)>55,"sideways coordinates");
            if (step) check(map.tracks[0]==track && std::abs(chin.x-last.x-3)<6 &&
                            std::abs(chin.y-last.y)<6,"jaw drift or track lost");
            track=map.tracks[0];
            last=chin;
        }
        std::cout<<"Sideways chin tracking turn="<<turn<<" passed"<<std::endl;
    }
    worker.reset();
}

void checkDistant(ModelWorker& worker,const std::vector<unsigned char>& portrait) {
    // Keep the real face at roughly 12-14 analysis pixels between eyes.
    // Move it, remove it entirely, then cut to the other side of the frame.
    constexpr unsigned w=384,h=216,size=152,top=52;
    constexpr Target target{13,5};
    uint64_t frame=0;
    worker.reset();
    for (int left : {0,3,6,9,-1,220,217,214,-1}) {
        FrameKey key{target,++frame};
        AnalysisInput job{key,w,h,std::vector<unsigned char>(3*w*h,108),true};
        if (left>=0) for (unsigned y=0;y<size;++y) for (unsigned x=0;x<size;++x)
            std::copy_n(portrait.data()+3*((y*512/size)*512+x*512/size),3,
                        job.rgb.data()+3*((top+y)*w+left+x));
        check(worker.submit(std::move(job)),"distant submission");
        auto map=waitFor(worker,key);
        check(map.meshes.size()==(left<0?0u:1u),"missing or stale distant mesh");
        if (left>=0) {
            check(map.meshes[0].size()==468,"incomplete face mesh");
            for (auto p:map.meshes[0])
                check(p.x>left+42 && p.x<left+92 && p.y>top+9 && p.y<top+63,"mesh crop origin");
        }
        unsigned skin=0;
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            auto p=map.at(x,y);
            if (p.skin>.25f) ++skin;
            if (p.skin || p.dx || p.dy)
                check(left>=0 && int(x)>left+42 && int(x)<left+92 && y>top+9 && y<top+63,
                      "stale or misplaced crop result");
        }
        std::cout<<"Distant face x="<<left<<" skin="<<skin<<std::endl;
        check(left<0 || skin>45,"distant portrait dropped");
    }
    FrameKey pairKey{target,++frame};
    AnalysisInput pair{pairKey,w,h,std::vector<unsigned char>(3*w*h,108),true};
    for (int left:{0,220}) for (unsigned y=0;y<size;++y) for (unsigned x=0;x<size;++x)
        std::copy_n(portrait.data()+3*((y*512/size)*512+x*512/size),3,
                    pair.rgb.data()+3*((top+y)*w+left+x));
    check(worker.submit(std::move(pair)),"distant pair submission");
    auto both=waitFor(worker,pairKey);
    check(both.meshes.size()==2 && both.tracks[0]!=both.tracks[1],"missed or duplicated distant portrait");
    worker.reset();
}

void checkSmallMotion(ModelWorker& worker,const std::vector<unsigned char>& portrait) {
    // Near the full-frame detector's minimum useful scale, switching between
    // full and crop detections must not displace eyes or cancel a moving jaw.
    constexpr unsigned w=384,h=216;
    worker.reset();
    int track=0;
    double jitter=0;
    std::vector<Point> last;
    for (int step=0;step<16;++step) {
        FrameKey key{{19,1},unsigned(step+1)};
        AnalysisInput job{key,w,h,std::vector<unsigned char>(3*w*h,95),true};
        for (int y=0;y<108;++y) for (int x=0;x<128;++x) {
            auto dst=((y+54)*w+x+120+step)*3;
            std::copy_n(&portrait[((2*y+10)*512+2*x+96)*3],3,&job.rgb[dst]);
        }
        check(worker.submit(std::move(job)),"small pan submission");
        auto map=waitFor(worker,key);
        check(map.meshes.size()==1 && map.tracks.size()==1,"small pan face lost");
        const auto& mesh=map.meshes.front();
        check(mesh.size()==meshPoints && (!step || track==map.tracks.front()),"small pan track lost");
        if (step) for (unsigned i=0;i<meshPoints;++i)
            jitter+=std::hypot(mesh[i].x-last[i].x-1,mesh[i].y-last[i].y);
        last=mesh;
        track=map.tracks.front();
        check(std::any_of(map.pixels.begin(),map.pixels.end(),[](auto p){return p.kind<0 && p.dx;}),
              "small pan lost eye adjustment");
    }
    jitter/=15*meshPoints;
    std::cout<<"Small face pan residual in analysis pixels="<<jitter<<std::endl;
    check(jitter<.23,"small pan landmarks unstable");
    worker.reset();
}

void checkPausedFit(ModelWorker& worker,const std::vector<unsigned char>& portrait) {
    worker.reset();
    FrameKey key{{24,1},1};
    AnalysisInput still{key,512,512,portrait,false,{},true};
    check(worker.submit(still),"paused fit request");
    auto first=waitFor(worker,key);
    check(first.meshes.empty() && first.pausedFaces.size()==1,"hidden paused mesh publication");
    auto& face=first.pausedFaces.front();
    auto id=face.track;
    check(id>0 && face.landmarks.size()==meshPoints,"paused detector fit missing");
    // The real portrait must drive all feature controls without a visible
    // overlay. Check each independently, including protected lip pixels.
    for (auto field:{&ShapeSettings::nose,&ShapeSettings::mouth,&ShapeSettings::brows,&ShapeSettings::ears,
                     &ShapeSettings::lipstick,&ShapeSettings::blush,&ShapeSettings::shadow}) {
        ShapeSettings settings{};
        settings.*field=-85;
        auto fit=first;
        for (auto& pixel:fit.pixels) pixel.dx=pixel.dy=pixel.kind=0;
        applyShape(fit,settings,first.pausedFaces,{},portrait.data());
        auto count=std::count_if(fit.pixels.begin(),fit.pixels.end(),[&](RegionPixel p) {
            return settings.makeup()?p.kind<-.01f:std::abs(p.dx)+std::abs(p.dy)>.00025f;
        });
        check(count>=8,"hidden mesh did not drive a feature or makeup effect");
    }
    Edits edits{};
    edits.target=id;
    edits.count=1;
    edits.ops[0]={Tool::Correct,1,.08f,0,.4f,1};
    auto adjusted=composePaused(key,512,512,portrait,first.pausedFaces,edits);
    check(adjusted.meshes.at(0)[1].x>face.nose.x+1,"paused correction not rendered");
    auto undone=composePaused(key,512,512,portrait,first.pausedFaces,{});
    check(undone.meshes.at(0)[1].x==face.nose.x && undone.tracks.at(0)==id,
          "paused correction fed back into source fit");
    check(undone.pixels.size()==first.pixels.size() &&
          !std::memcmp(undone.pixels.data(),first.pixels.data(),first.pixels.size()*sizeof(RegionPixel)),
          "paused undo or mesh toggle changed original map");
    worker.reset();
}

void checkDiscard(ModelWorker& worker,const std::vector<unsigned char>& portrait) {
    worker.reset();
    auto submit=[&](unsigned frame,bool blank=false) {
        FrameKey key{{32,1},frame};
        AnalysisInput input{key,512,512,portrait,true,{},false,true,MotionSample{20u*frame}};
        if (blank) std::fill(input.rgb.begin(),input.rgb.end(),static_cast<unsigned char>(110));
        check(worker.submit(std::move(input)),"continuity submission");
        return key;
    };
    auto first=waitFor(worker,submit(1));
    const int id=first.tracks.at(0);
    check(std::none_of(first.pixels.begin(),first.pixels.end(),[](auto p){return p.dx || p.dy;}),
          "live analysis skipped initial confirmation");
    auto stale=submit(2,true);
    check(waitFor(worker,stale).tracks.empty(),"blank analysis was not empty");
    worker.discard(stale);
    auto confirmed=waitFor(worker,submit(3));
    check(confirmed.tracks.at(0)==id && !confirmed.pausedFaces.at(0).motion,
          "discarded result changed the track or reused previous geometry");
    worker.discard(submit(4));
    worker.discard(submit(5));
    check(waitFor(worker,submit(6)).tracks.at(0)!=id,"track revived after two in-flight losses");
    worker.reset();
}

void checkGpu(const wchar_t* shader, bool hardware, std::unique_ptr<ModelWorker> worker,
              const std::vector<unsigned char>& rgb) {
    constexpr unsigned w=1920,h=1080;
    constexpr Target clip{8,1};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    check(SUCCEEDED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
        nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"D3D device");
    BeautyFrame renderer(device.Get(),shader);
    renderer.useModels(std::move(worker));
    renderer.bind(clip);
    std::vector<uint32_t> pixels(w*h);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        auto i=((y*288/h+12)*512+x*512/w)*3;
        pixels[y*w+x]=rgb[i]|(rgb[i+1]<<8)|(rgb[i+2]<<16)|0xff000000u;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w; desc.Height=h;
    desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),w*4,0};
    ComPtr<ID3D11Texture2D> source,staging;
    check(SUCCEEDED(device->CreateTexture2D(&desc,&data,&source)),"test portrait");
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&staging)),"test readback");
    uint64_t revision=0,frame=1;
    auto render=[&](Settings settings) {
        auto output=renderer.apply({clip,frame,++revision,settings});
        check(output!=nullptr,"missing GPU output");
        context->CopyResource(staging.Get(),output);
        D3D11_MAPPED_SUBRESOURCE memory{};
        check(SUCCEEDED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&memory)),"readback");
        std::vector<uint32_t> result(w*h);
        for (unsigned y=0;y<h;++y)
            std::memcpy(result.data()+y*w,static_cast<char*>(memory.pData)+y*memory.RowPitch,w*4);
        context->Unmap(staging.Get(),0);
        return result;
    };
    const Settings face{40,85,12,true}, eye{0,0,0,true,false,0,100}, jaw{0,0,0,true,false,100,0};
    auto begin=std::chrono::steady_clock::now();
    check(renderer.present(clip,frame,source.Get(),Signal::FullRangeSdr709),"present");
    check(renderer.requestAnalysis() && !renderer.requestAnalysis(),"duplicate request");
    check(render(face)==pixels,"pending analysis changed image");
    while (!renderer.pollRegions()) {
        check(std::chrono::steady_clock::now()-begin<3s,"no matching region");
        waitTick();
    }
    auto lit=render(face);
    auto first=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-begin);
    auto eyes=render(eye), slim=render(jaw);
    check(lit!=pixels && eyes!=pixels && slim!=pixels && eyes!=slim,"portrait effects missing");
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        if (x>590 && x<1110 && y>100 && y<710) continue;
        auto i=y*w+x;
        check(lit[i]==pixels[i] && eyes[i]==pixels[i] && slim[i]==pixels[i],"background distorted");
    }
    auto compare=std::chrono::steady_clock::now();
    for (int i=0;i<12;++i)
        check(render(eye)==eyes && render(jaw)==slim && render(face)==lit && render({})==pixels,
              "repeated changes accumulated");
    auto repeated=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-compare);
    std::cout<<"1080p "<<(hardware?"hardware":"warp")<<" first_ms="<<first.count()
             <<" 48_cached_readbacks_ms="<<repeated.count()<<std::endl;
    check(first<1s,"initial latency");
    std::vector<double> elapsed;
    for (int i=0;i<24;++i) {
        auto start=std::chrono::steady_clock::now();
        check(renderer.present(clip,++frame,source.Get(),Signal::FullRangeSdr709) &&
            renderer.requestAnalysis(),"streaming frame");
        while (!renderer.pollRegions()) {
            check(std::chrono::steady_clock::now()-start<1s,"analysis stalled");
            waitTick();
        }
        check(renderer.apply({clip,frame,++revision,face})!=nullptr,"cannot compose");
        elapsed.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    std::sort(elapsed.begin(),elapsed.end());
    std::cout<<"Sequential 1080p portrait to dispatch n=24 median_ms="<<elapsed[12]
             <<" p95_ms="<<elapsed[22]<<" max_ms="<<elapsed.back()<<std::endl;
    // Distinct frame IDs with a fixed image isolate the scheduling cost.
    // A late result must never be credited to the next frame.
    if (hardware) for (int fps : {30,60}) {
        constexpr int count=60;
        int matched=0;
        auto t0=std::chrono::steady_clock::now();
        for (int i=1;i<=count;++i) {
            const auto deadline=t0+std::chrono::microseconds(i*1000000/fps);
            check(renderer.present(clip,++frame,source.Get(),Signal::FullRangeSdr709) &&
                  renderer.requestAnalysis(),"scheduled input");
            bool ready=false;
            while (std::chrono::steady_clock::now()<deadline) {
                if (!ready && renderer.pollRegions() && std::chrono::steady_clock::now()<deadline) {
                    ready=true;
                    ++matched;
                    check(renderer.apply({clip,frame,++revision,face})!=nullptr,"scheduled output");
                }
                waitTick();
            }
        }
        std::cout<<"Fixed portrait at "<<fps<<" fps, on-time maps="<<matched<<"/"<<count<<std::endl;
    }
    check(renderer.present(clip,++frame,source.Get(),Signal::FullRangeSdr709) && renderer.requestAnalysis(),
          "new frame");
    check(renderer.present(clip,++frame,source.Get(),Signal::FullRangeSdr709) &&
          !renderer.pollRegions() && render(face)==pixels,"old result crossed frame");
    check(renderer.requestAnalysis(),"last frame");
    renderer.reset();
    check(!renderer.pollRegions() && !renderer.retained(),"reset left resources");
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        check(argc==4 || argc==5,"model directory, shader and device required");
        _setmode(_fileno(stdin),_O_BINARY);
        std::vector<unsigned char> rgb(512*512*3);
        check(bool(std::cin.read(reinterpret_cast<char*>(rgb.data()),rgb.size())),"fixture missing");
        bool local=argc==5 && std::wstring_view(argv[4])==L"local";
        std::cout<<(local?"Mesh-local segmentation":"Full semantic segmentation")<<std::endl;
        auto model=std::make_unique<ModelWorker>(argv[1],local?SkinMode::FaceOnly:SkinMode::Semantic);
        auto& worker=*model;
        constexpr FrameKey first{{17,1},1}, last{{17,1},8}, seek{{17,2},1};
        const auto start=std::chrono::steady_clock::now();
        check(worker.submit({first,512,512,rgb}),"initial submission");
        auto map=waitFor(worker,first);
        check(map.meshes.empty(),"mesh should default to off");
        auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start);
        int skin=0, eyes=0, jaw=0, background=0;
        for (unsigned y=0;y<512;++y) for (unsigned x=0;x<512;++x) {
            auto pixel=map.at(x,y);
            if (pixel.skin>.25f) {
                ++skin;
                if (x<160 || x>290 || y<42 || y>195) ++background;
            }
            if (pixel.dx || pixel.dy) {
                if (pixel.kind<0) ++eyes;
                if (pixel.kind>0) ++jaw;
            }
        }
        std::cout<<"Real portrait, skin="<<skin<<" outside="<<background<<" eyes="<<eyes<<" jaw="<<jaw
                 <<" first_analysis_ms="<<elapsed.count()<<std::endl;
        check(skin>400 && !background && eyes>40 && jaw>40,"face detection, warp or mask failed");
        check(!worker.submit({first,512,512,rgb}),"paused frame recomputed");
        for (uint64_t frame=2;frame<=8;++frame)
            check(worker.submit({{first.target,frame},512,512,rgb}),"submission failed");
        check(!worker.take(first) && waitFor(worker,last).key==last,"obsolete queue result");
        check(worker.submit({{last.target,9},512,512,rgb}),"start pending");
        worker.reset();
        check(worker.submit({seek,512,512,std::vector<unsigned char>(rgb.size(),100)}),"new epoch");
        check(!worker.waitForResult(last,100ms),"obsolete wait must not consume current mask");
        auto reply=worker.waitForResult(seek,3s);
        check(reply && reply->key==seek && !worker.take(seek),"bounded sidecar wait");
        auto blank=std::move(*reply);
        for (auto p:blank.pixels) check(!p.skin && !p.kind,"old landmarks leaked onto empty frame");
        std::cout<<"Latest frame, reset, no face and same-frame cache passed\n";
        if (local) {
            checkSideways(worker,rgb);
            checkDistant(worker,rgb);
            checkSmallMotion(worker,rgb);
            checkPausedFit(worker,rgb);
            checkDiscard(worker,rgb);
        }
        checkGpu(argv[2],std::wstring_view(argv[3])==L"hardware",std::move(model),rgb);
        return 0;
    } catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
