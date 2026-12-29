#include "FaceInterval.h"
#include "ModelWorker.h"
#include "ContinuousTracking.h"
#include <chrono>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <numbers>

using namespace pottrace::beauty;
namespace {
constexpr unsigned w=384,h=216;
using Image=std::vector<unsigned char>;
void check(bool value,const char* reason) {
    if (!value) {std::cerr<<reason<<'\n';std::exit(1);}
}
Face fixture() {
    Face f{};
    f.leftEye={170,90}; f.rightEye={214,90}; f.nose={192,110};
    f.leftJaw={158,126}; f.rightJaw={226,126};
    f.oval={{192,48},{245,74},{238,132},{192,158},{146,132},{139,74}};
    f.protect={{{164,85},{176,85},{170,96}},{{208,85},{220,85},{214,96}},{{175,130},{209,130},{192,138}}};
    f.landmarks.assign(meshPoints,f.nose);
    return f;
}
Image pattern(float dx=0,float dy=0) {
    Image rgb(w*h*3,40);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        float u=x-dx,v=y-dy;
        if (u<118 || u>270 || v<27 || v>180) continue;
        float value=115+33*std::sin(.61f*u+.13f*v)+29*std::sin(.36f*v-.15f*u)+
                    21*std::sin(.45f*u+.55f*v)+18*std::sin(.0037f*(u-140)*(v-30));
        for (unsigned c=0;c<3;++c) rgb[(w*y+x)*3+c]=uint8_t(value+c*8);
    }
    return rgb;
}
void tests() {
    auto anchor=fixture();
    FaceInterval interval;
    auto first=pattern();
    auto scoreboard=[](Image img,int phase) {
        for(int y=2;y<16;++y)for(int x=126;x<233;++x){
            // A stationary monochrome display, with changing interior digits.
            const auto cell=x<138 || x>=221 ? 0 : phase;
            const auto ink=((x/7+y/7+cell)%2)?245:8;
            std::fill_n(img.data()+3*(y*w+x),3,uint8_t(ink));
        }
        return img;
    };
    auto old=scoreboard(first,0), changedDigits=scoreboard(first,1);
    interval.remember(w,h,old.data(),anchor,100);
    check(bool(interval.verify(w,h,changedDigits.data(),116)),"unrelated edge graphics disrupted face");
    interval.remember(w,h,old.data(),anchor,100);
    for(int y=81;y<98;++y)std::fill_n(changedDigits.data()+3*(y*w+161),3*18,uint8_t(180));
    check(!interval.verify(w,h,changedDigits.data(),116),"edge graphic must not hide occlusion");
    auto reset=[&] {interval.remember(w,h,first.data(),anchor,100);};
    reset();
    for (auto [dx,dy,t]:{std::tuple{4.f,-2.f,108},std::tuple{-2.4f,1.25f,116},std::tuple{.5f,0.f,125},
                         std::tuple{0.f,0.f,133},std::tuple{4.7f,-1.4f,145}}) {
        auto rgb=pattern(dx,dy);
        auto f=interval.verify(w,h,rgb.data(),t);
        if (!f) std::cerr<<"rejected synthetic step at "<<t<<" ms\n";
        check(f && std::abs(f->nose.x-192-dx)<.1f && std::abs(f->nose.y-110-dy)<.1f,"subpixel motion");
        check(std::abs(f->landmarks[0].x-f->nose.x)<.001f &&
              std::abs(f->protect[1][0].y-85-dy)<.1f && !f->motion && !f->track,"incomplete raw fit");
    }
    check(!interval.verify(w,h,first.data(),151),"stale fit accepted");
    reset();
    check(!interval.verify(w,h,first.data(),100),"duplicate observation");
    reset();
    interval.clear();
    check(!interval.verify(w,h,first.data(),111),"clear retained geometry");
    for (auto [x,y]:{std::pair{170,90},{214,90},{192,110},{158,126},{226,126},{192,158},
                    {146,132},{238,132},{192,48},{192,134},{26,42}}) {
        reset();
        auto occluded=first;
        int r=x==26?15:4;
        for (int row=y-r;row<=y+r;++row)
            std::fill_n(occluded.data()+3*(w*row+x-r),3*(2*r+1),uint8_t(245));
        check(!interval.verify(w,h,occluded.data(),116),"covered feature or entering subject");
        check(!interval.verify(w,h,first.data(),124),"failed check did not invalidate anchor");
    }
    // Each person needs their own current-pixel verification. A gap,
    // a clear, or one obscured face must never leak a peer into its place.
    {
        Image pair(w*h*3,40);
        Face other=anchor;
        auto shift=[](Face& f,float dx) {
            for (auto ptr:{&f.leftEye,&f.rightEye,&f.nose,&f.leftJaw,&f.rightJaw})ptr->x+=dx;
            for(auto& p:f.oval)p.x+=dx;
            for(auto& p:f.landmarks)p.x+=dx;
            for(auto& poly:f.protect)for(auto& p:poly)p.x+=dx;
        };
        Face left=anchor;
        shift(left,-92);shift(other,92);
        for (unsigned y=0;y<h;++y)for (int x:{118-92,118+92})
            std::copy_n(first.data()+3*(w*y+118),152*3,pair.data()+3*(w*y+x));
        FaceIntervals group;
        group.remember(w,h,pair.data(),{left,other},100);
        check(group.verify(w,h,pair.data(),117).size()==2,"two simultaneous anchors lost");
        for(int y=84;y<=92;++y)std::fill_n(pair.data()+3*(y*w+74),27,uint8_t(240));
        auto remaining=group.verify(w,h,pair.data(),133);
        check(remaining.size()==1 && remaining.front().nose.x>200,"occlusion erased or replaced a peer");
        check(group.verify(w,h,pair.data(),151).empty(),"group tracking extended the detector clock");
        group.remember(w,h,pair.data(),{other},180);
        group.clear();
        check(group.verify(w,h,pair.data(),196).empty(),"group survived a seek");
    }
    reset();
    auto changed=first;
    for (unsigned i=0;i<w*h;++i) {changed[3*i]+=30;changed[3*i+2]-=30;}
    check(!interval.verify(w,h,changed.data(),116),"same-luma colour change");
    std::fill(first.begin(),first.end(),uint8_t(90));
    reset();
    check(!interval.verify(w,h,first.data(),116),"flat texture");
    for (unsigned i=0;i<w*h;++i) std::fill_n(first.data()+3*i,3,uint8_t((i%4)*60));
    reset();
    check(!interval.verify(w,h,first.data(),117),"repeated pattern");
}
// Optional 60 Hz stress run. Feed consecutive 384 x 216 RGB24 frames of
// one visible face or one per half of the image, without a fiducial.
void movingFace(const char* folder,bool pair=false) {
    _setmode(_fileno(stdin),_O_BINARY);
    ModelWorker worker(folder,SkinMode::FaceOnly);
    ContinuousTracking tracker;
    tracker.configure(true,false,w,h,true);
    unsigned frames=0,detected=0,active=0;
    AnalysisInput frame{{{1,1},0},w,h,Image(w*h*3)};
    while (std::cin.read(reinterpret_cast<char*>(frame.rgb.data()),frame.rgb.size())) {
        MotionSample sample{1+1000ULL*frames/60};
        sample.automaticPortrait=true;
        sample.measuredOpening=frames==0;
        frame.motion=sample;
        frame.key.frame=++frames;
        Pose pose;
        bool missing=false;
        auto map=tracker.update(frame,worker,nullptr,pose,missing,false,true,60);
        tracker.settle(true);
        if (pair) {
            if (map.pausedFaces.size()!=2) continue;
            check(!tracker.allowsPose(sample.ms),"multiple faces authorized single-person pose");
            if (map.tracks.size()!=2 || map.tracks[0]==map.tracks[1]) continue;
            ++detected;
            bool left=false,right=false;
            for (unsigned i=0;i<map.pixels.size();++i) {
                auto p=map.pixels[i];
                if (p.kind>0 && std::abs(p.dx)*w>.1f) (i%w<w/2?left:right)=true;
            }
            active+=left && right;
            continue;
        }
        detected+=map.pausedFaces.size()==1;
        active+=std::any_of(map.pixels.begin(),map.pixels.end(),[](auto p){
            return std::abs(p.dx)*w>.1f || std::abs(p.dy)*h>.1f;
        });
    }
    std::cout<<"frames="<<frames<<" detected="<<detected<<" active="<<active<<'\n';
    if (pair) {
        check(frames>=60 && detected*2>=frames && active*2>=frames,"lost independent cheek displacements");
        return;
    }
    check(frames>=60 && detected*10>=frames*9,"lost a visible face during motion");
    check(active*4>=frames*3,"a moving face repeatedly lost displacement");
}
// Feed the public 120 fps fixture on stdin as 384 x 216 or 256 x 144 RGB24.
// With the optional "source" argument, feed the original 1920 x 1080 RGB24.
// The green fiducial is only read here, independently of face verification.
double marker(const Image& rgb,unsigned width) {
    double sum=0,weight=0;
    for (unsigned y=0;y<width/7;++y) for (unsigned x=0;x<width/4;++x) {
        const auto* p=rgb.data()+3*(y*width+x);
        int green=std::max(0,p[1]-std::max(p[0],p[2])-50);
        sum+=x*green;
        weight+=green;
    }
    check(weight>2000,"missing fixture marker");
    return sum/weight;
}
double displacement(unsigned frame) {
    // The fixture compositor aligns each horizontal translation to an
    // even column in YUV 4:2:0 before thumbnail resampling.
    double t=(frame%720)/120.;
    return t<1 || t>=5 ? 0 : 2*std::floor(72*std::sin(std::numbers::pi*(t-1))+1e-8);
}
void clip(const char* folder,unsigned width,bool original) {
    check(width==256 || width==384,"unsupported thumbnail width");
    const unsigned height=width*9/16;
    const double scale=1920./width;
    ModelWorker worker(folder,SkinMode::FaceOnly);
    _setmode(_fileno(stdin),_O_BINARY);
    unsigned frames=0,detected=0,attempts=0,accepted=0;
    Image rgb(3*width*height),source(original?1920*1080*3:0);
    auto& input=original?source:rgb;
    FaceInterval interval;
    double origin=0,baseline=0;
    std::vector<double> times,errors,known;
    using Clock=std::chrono::steady_clock;
    while (std::cin.read(reinterpret_cast<char*>(input.data()),input.size())) {
        double mark=marker(input,original?1920:width)*(original?1.:scale);
        // Optional source-resolution mode samples exactly the footprint
        // of the thumbnail shader, retaining an independent 1080p marker.
        if (original) for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            double u=(x+.5)*scale-.5,v=(y+.5)*scale-.5;
            unsigned col=unsigned(u),row=unsigned(v);
            double fx=u-col,fy=v-row;
            auto p=source.data()+3*(row*1920+col);
            for (unsigned c=0;c<3;++c) {
                auto sample=[&](unsigned i){return (1-fx)*p[i]+fx*p[i+3];};
                rgb[3*(y*width+x)+c]=uint8_t(.5+(1-fy)*sample(c)+fy*sample(c+1920*3));
            }
        }
        uint64_t ms=1+1000ULL*frames/120;
        if (frames++%6==0) {
            FrameKey key{{1,1},frames};
            AnalysisInput job{key,width,height,rgb,true};
            job.locateOnly=true;
            check(worker.submit(std::move(job)),"detector submission");
            auto result=worker.waitForResult(key,std::chrono::seconds(2));
            interval.clear();
            if (!result || result->pausedFaces.size()!=1) continue;
            ++detected;
            auto& f=result->pausedFaces.front();
            origin=f.nose.x*scale-mark;
            baseline=f.nose.x*scale-displacement(frames-1);
            interval.remember(width,height,rgb.data(),f,ms);
        } else {
            ++attempts;
            auto start=Clock::now();
            auto f=interval.verify(width,height,rgb.data(),ms);
            times.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count());
            if (!f) continue;
            ++accepted;
            errors.push_back(std::abs(f->nose.x*scale-mark-origin));
            known.push_back(std::abs(f->nose.x*scale-displacement(frames-1)-baseline));
        }
    }
    auto p95=[](auto& values) {
        if (values.empty()) return 0.;
        std::sort(values.begin(),values.end());
        return values[(values.size()-1)*95/100];
    };
    std::cout<<"frames="<<frames<<" anchors="<<detected<<" accepted="<<accepted<<" attempts="<<attempts
             <<" verify_us_p95="<<p95(times)<<" marker_error_1080p_px_p95="<<p95(errors)
             <<" script_error_1080p_px_p95="<<p95(known)<<"\n";
    check(attempts && accepted*100>=99*attempts,"insufficient verified intervals");
    check(p95(known)<=2 && (!original || p95(errors)<=2),"translation lagged the reference");
}
}
int main(int argc,char** argv) {
    if (argc==3 && std::string_view(argv[2])=="motion") movingFace(argv[1]);
    else if (argc==3 && std::string_view(argv[2])=="pair") movingFace(argv[1],true);
    else if (argc>1) clip(argv[1],argc>2?unsigned(std::atoi(argv[2])):w,argc>3 && std::string_view(argv[3])=="source");
    else tests();
}
