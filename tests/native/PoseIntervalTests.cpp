#include "PoseInterval.h"
#include "FaceChannel.h"
#include <algorithm>
#include <chrono>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <string_view>

using namespace pottrace::beauty;
namespace {
constexpr unsigned w=384,h=216;
using Image=std::vector<unsigned char>;
void check(bool ok,const char* message) {
    if (!ok) {std::cerr<<message<<'\n'; std::exit(1);}
}
Pose fixture() {
    Pose p;
    p.mask.resize(w*h);
    for (unsigned y=30;y<195;++y) for (unsigned x=161;x<223;++x)
        if (y<108 || (x>167 && x<185) || (x>199 && x<217)) p.mask[y*w+x]=1;
    for (int i:{0,1}) {
        float x=i?176.f:208.f;
        p.joints[11+i]={{x,44},.99f};
        p.joints[23+i]={{x,93},.99f};
        p.joints[25+i]={{x,135},.99f};
        p.joints[27+i]={{x,183},.99f};
    }
    p.joints[0]={{192,36},.99f};
    return p;
}
Image frame(const Pose& p,int dx=0,int dy=0) {
    Image img(3*w*h,21);
    for (int i=0;i<int(w*h);++i) if (p.mask[i])
        std::fill_n(img.data()+3*(i+dx+dy*int(w)),3,uint8_t(80+((i*149+i/37*187)%145)));
    return img;
}
void tests() {
    check(!decodedRefreshDue(false,100,150,16),"never hold the live renderer");
    check(!decodedRefreshDue(true,100,108,16),"allow the high-rate pose job to overlap");
    check(decodedRefreshDue(true,100,116,16),"refresh before the second 60 fps displacement");
    check(!poseWaitDue(true,100,116,120,true),"verify the current image before blocking for a pending anchor");
    check(poseWaitDue(true,100,124,120,true),"high-rate anchors must still refresh");
    check(poseWaitDue(true,100,116,120,false) && poseWaitDue(true,100,116,60,true),
          "do not delay refresh without a usable high-rate anchor");
    check(!poseWaitDue(false,100,130,120,true),"never wait for asynchronous live positioning");
    check(decodedRefreshDue(true,100,126,25),"refresh an aging face before expiry");
    check(!decodedRefreshDue(true,100,99,60) && !decodedRefreshDue(true,0,150,60),
          "do not wait across a clock reset or without a pending anchor");
    auto p=fixture();
    auto still=frame(p),pan=frame(p,4,-2);
    {
        PoseInterval arm;
        auto fit=p;
        fit.joints[13]={{174,60},1};
        arm.remember(w,h,still.data(),fit,100);
        auto follow=arm.verifyFast(w,h,pan.data(),116);
        check(follow && follow->joints[13].confidence>.6f && follow->joints[13].p.x==178 &&
              follow->joints[13].p.y==58,"verified elbow missing from translated mesh");
    }
    PoseRepeat repeat;
    repeat.remember(still,100);
    check(repeat.consume(still,108) && !repeat.consume(still,116),"bound anchor deferral to one check");
    repeat.remember(still,100);
    check(!repeat.consume(pan,108),"movement requires latest pose");
    repeat.remember(still,100);
    check(!repeat.consume(still,150),"old verification expired");
    repeat.remember(still,100);
    repeat.clear();
    check(!repeat.consume(still,108),"rejection must retire repeat evidence");
    // A decoded-frame worker may consume a newly completed observation.
    // Never reuse an expired observation or wait in the live Present path.
    auto latest=std::make_unique<PoseInterval>();
    latest->remember(w,h,still.data(),p,10);
    int waits=0;
    auto fresh=[&] {
        ++waits;
        latest=std::make_unique<PoseInterval>();
        latest->remember(w,h,still.data(),p,100);
        return true;
    };
    check(!verifiedPose(latest,w,h,pan.data(),116,false,fresh) && !waits,"live verification must not wait");
    auto recovered=verifiedPose(latest,w,h,pan.data(),116,true,fresh);
    check(waits==1 && recovered && recovered->joints[25].p.x==212,
          "retry must check a fresh observation against current pixels");
    check(verifiedPose(latest,w,h,still.data(),125,true,fresh) && waits==1,"do not delay a valid pose");
    latest.reset();
    Image cut(3*w*h,0);
    check(!verifiedPose(latest,w,h,cut.data(),132,true,fresh) && waits==2,
          "never apply a new observation across a cut");
    PoseInterval interval;
    auto scoreboard=[](Image img,int phase) {
        for(int y=2;y<16;++y)for(int x=126;x<233;++x){
            // A stationary monochrome display, with changing interior digits.
            const auto cell=x<138 || x>=221 ? 0 : phase;
            const auto ink=((x/7+y/7+cell)%2)?245:8;
            std::fill_n(img.data()+3*(y*w+x),3,uint8_t(ink));
        }
        return img;
    };
    auto old=scoreboard(still,0), changedDigits=scoreboard(pan,1);
    interval.remember(w,h,old.data(),p,100);
    check(bool(interval.verifyFast(w,h,changedDigits.data(),116)),"unrelated edge graphics disrupted torso");
    interval.remember(w,h,old.data(),p,100);
    for(int y=38;y<78;++y)std::fill_n(changedDigits.data()+3*(y*w+53),3*32,uint8_t(220));
    check(!interval.verifyFast(w,h,changedDigits.data(),116),"graphic must not hide a second subject");
    auto reset=[&]{interval.remember(w,h,still.data(),p,100);};
    {
        auto soft=p;
        soft.mask[135*w+215]=.62f;
        interval.remember(w,h,still.data(),soft,100);
        auto edge=interval.verify(w,h,pan.data(),116);
        check(edge && std::abs(edge->mask[133*w+219]-.62f)<.01f,
              "verification promoted a soft silhouette to full coverage");
    }
    reset();
    auto q=interval.verify(w,h,pan.data(),116);
    check(q && q->joints[25].p.x==212 && q->joints[25].p.y==133,"translation missed");
    check(q->mask.size()==w*h && q->mask[133*w+219]>.9f && q->mask[133*w+201]==0,"current support required");
    check(interval.verify(w,h,still.data(),133).has_value(),"return to original position");
    check(interval.verify(w,h,frame(p,-3).data(),150).has_value(),"reverse");
    check(!interval.verify(w,h,still.data(),166),"overlong chain");
    reset();
    check(!interval.verify(w,h,still.data(),171),"expired observation");
    reset();
    check(!interval.verify(w,h,still.data(),99),"clock discontinuity");
    reset();
    interval.clear();
    check(!interval.verify(w,h,still.data(),117),"clear invalidates");
    reset();
    check(!interval.verifyFast(w-1,h,still.data(),117),"resized frame");
    check(!interval.verifyFast(w,h,still.data(),124),"resuming after rejected observation");
    auto detached=p;
    std::fill(detached.mask.begin(),detached.mask.end(),0.f);
    for (unsigned y=55;y<110;++y) std::fill_n(detached.mask.data()+y*w+48,40,1.f);
    interval.remember(w,h,still.data(),detached,100);
    check(!interval.verifyFast(w,h,still.data(),108),"mask detached from subject");
    auto reject=[&](int x,int y,int width,int height,const char* reason,uint8_t color=240) {
        reset();
        auto changed=pan;
        for (int row=y;row<y+height;++row)
            std::fill_n(changed.data()+3*(row*w+x),width*3,color);
        check(!interval.verify(w,h,changed.data(),132),reason);
        reset();
        check(!interval.verifyFast(w,h,changed.data(),116),reason);
    };
    reject(164,30,63,70,"same-location replacement");
    reject(208,128,8,10,"knee occlusion");
    reject(227,55,2,33,"second foreground edge");
    reject(228,55,2,33,"second low contrast foreground edge",76);
    reject(48,42,32,67,"second subject");
    reject(0,42,4,67,"entering subject");
    reject(0,0,w,h,"cut");
    for (int mix:{45,50,55}) {
        reset();
        auto half=pan;
        for (unsigned i=3;i<half.size();++i)
            half[i]=uint8_t(((100-mix)*pan[i]+mix*pan[i-3])/100);
        auto joint=interval.verifyFast(w,h,half.data(),108);
        check(joint && std::abs(joint->joints[25].p.x-(212+mix*.01f))<.12f,
              "ambiguous near-half-pixel translation");
    }
    reset();
    auto quarter=pan;
    for (unsigned i=3;i<quarter.size();++i) quarter[i]=uint8_t((3*pan[i]+pan[i-3])/4);
    auto subpixel=interval.verify(w,h,quarter.data(),133);
    check(subpixel && std::abs(subpixel->joints[25].p.x-212.25f)<.06f,"fractional pan");
    reset();
    check(interval.verifyFast(w,h,quarter.data(),108).has_value(),"fast fractional pan");
    check(interval.verifyFast(w,h,still.data(),116).has_value(),"fast reversal");
    for (unsigned t:{124,132,140,148,156})
        check(interval.verifyFast(w,h,pan.data(),t).has_value(),"early fast expiry");
    check(!interval.verifyFast(w,h,still.data(),161),"fast expiry");
    reset();
    check(!interval.verifyFast(w,h,still.data(),161),"old fast observation");
    std::fill(still.begin(),still.end(),uint8_t(35));
    reset();
    check(!interval.verify(w,h,still.data(),117),"featureless input");
    for (unsigned i=0;i<w*h;++i) std::fill_n(still.data()+3*i,3,uint8_t((i%4)*70));
    reset();
    check(!interval.verify(w,h,still.data(),117),"periodic ambiguity");
    reset();
    check(!interval.verifyFast(w,h,still.data(),117),"fast periodic ambiguity");
}
// The optional synthetic clip carries a green fiducial. Its displacement
// is measured independently of both the skeleton and the interval search.
std::optional<double> marker(const Image& rgb) {
    double sum=0,weight=0;
    for (int y=0;y<64;++y) for (int x=0;x<120;++x) {
        const auto* c=rgb.data()+3*(y*w+x);
        int green=std::max(0,c[1]-std::max(c[0],c[2])-128);
        sum+=x*green;
        weight+=green;
    }
    if (weight<2000) return {};
    return sum/weight;
}
// Per-frame reference uses the same current fit, without temporal limits.
// Sum the actual encoded displacements so zero-strength Applied frames count.
double packedMotion(const FaceRegions& map) {
    double magnitude=0;
    for (auto p:map.pixels) {
        auto value=preview::pack(p);
        magnitude+=std::abs(int(value>>24)-128)*h+std::abs(int(value&255)-128)*w;
    }
    return magnitude;
}
using Clock=std::chrono::steady_clock;
double micros(Clock::time_point start) {
    return std::chrono::duration<double,std::micro>(Clock::now()-start).count();
}
double p95(std::vector<double>& samples) {
    if (samples.empty()) return 0;
    std::sort(samples.begin(),samples.end());
    return samples[(samples.size()-1)*95/100];
}
}
int main(int argc,char** argv) {
    if (argc==1) {tests(); return 0;}
    // Optional offline probe. Feed packed RGB24 frames at 384 x 216 on stdin.
    // Args: model directory, fps, interval|full, simulated detector delay
    // (frames, zero for synchronous), optional scripted clip start frame.
    PoseModel model(argv[1]);
    _setmode(_fileno(stdin),_O_BINARY);
    Image rgb(3*w*h);
    PoseInterval intervals[2];
    unsigned active=0;
    unsigned frames=0,verified=0,detected=0;
    int fps=argc>2?std::atoi(argv[2]):30;
    check(fps==30 || fps==60 || fps==90 || fps==120,"unsupported probe rate");
    bool allowInterval=argc<=3 || std::string_view(argv[3])!="full";
    const unsigned refresh=argc>4?unsigned(std::atoi(argv[4])):0;
    check(refresh<=7 && (!refresh || allowInterval),"invalid detector delay");
    const int firstFrame=argc>5?std::atoi(argv[5]):-1;
    double us=0,maxError=0,relative=0;
    std::optional<double> offsets[2];
    unsigned compared=0,applied=0,visible=0,reference=0,emptyApplied=0,late=0,changes=0;
    unsigned noLegs=0,noPose=0,weak=0;
    BodyMotion motion;
    const ShapeSettings shape{0,0,85,65,65};
    FaceRegions map{};
    map.width=w;map.height=h;map.pixels.resize(w*h);
    std::vector<double> detectTimes,shapeTimes,errors;
    auto detect=[&] {
        auto start=Clock::now();
        auto pose=model.detect(w,h,rgb.data());
        detectTimes.push_back(micros(start));
        if (detectTimes.back()>22000) ++late;
        if (!pose.mask.empty()) ++detected;
        return pose;
    };
    while (std::cin.read(reinterpret_cast<char*>(rgb.data()),rgb.size())) {
        uint64_t t=1+1000ULL*frames++/fps;
        auto mark=marker(rgb);
        // Optional independent ground truth for the scripted clip, in
        // source pixels. A nearest-sampled marker itself can move in
        // five-pixel steps after reduction to the analysis thumbnail.
        if (firstFrame>=0) {
            double phase=double((firstFrame+frames-1)%(6*fps))/fps;
            mark=phase>=1 && phase<5 ? .4*std::floor(72*std::sin(3.141592653589793*(phase-1))) : 0;
        }
        auto remember=[&](unsigned slot,const Pose& pose) {
            offsets[slot].reset();
            if (mark && !pose.mask.empty()) offsets[slot]=pose.joints[11].p.x-*mark;
            intervals[slot].remember(w,h,rgb.data(),pose,t);
        };
        if (refresh && (frames-1)%refresh==0) {
            // A detector result becomes visible only on its next cycle.
            // A rejected current frame receives no synchronous rescue.
            active=1-active;
            remember(1-active,detect());
        }
        auto& interval=intervals[active];
        const auto& offset=offsets[active];
        auto start=Clock::now();
        auto result=refresh?interval.verifyFast(w,h,rgb.data(),t):
                    allowInterval?interval.verify(w,h,rgb.data(),t):std::optional<Pose>{};
        const bool measured=!result;
        us+=micros(start);
        if (result) {
            ++verified;
            if (offset && mark) {
                ++compared;
                errors.push_back(std::abs(result->joints[11].p.x-*mark-*offset));
                maxError=std::max(maxError,errors.back());
            }
        }
        else if (!refresh) result=detect();
        if (!result) {++noPose;continue;}
        map.key={{1,1},frames};
        std::fill(map.pixels.begin(),map.pixels.end(),RegionPixel{});
        auto previous=motion.colors;
        start=Clock::now();
        auto state=applyShape(map,shape,{},*result,rgb.data(),&motion,{t});
        double actual=packedMotion(map);
        shapeTimes.push_back(micros(start));
        int difference=0;
        for (unsigned i=0;i<previous.size();++i)
            difference+=std::abs(previous[i]-motion.colors[i]);
        if (difference>=27*32) ++changes;
        if (actual) ++visible;
        if (state==ShapeStatus::Applied) {
            ++applied;
            if (!actual) ++emptyApplied;
            if (allowInterval && measured && !refresh) remember(active,*result);
        } else {
            if (state==ShapeStatus::NoPose) ++noPose;
            if (state==ShapeStatus::NoLegs) ++noLegs;
            interval.clear();
        }
        std::fill(map.pixels.begin(),map.pixels.end(),RegionPixel{});
        applyShape(map,shape,{},*result,rgb.data());
        if (auto baseline=packedMotion(map)) {
            ++reference;
            relative+=actual/baseline;
            if (actual<.2*baseline) ++weak;
        }
    }
    std::cout<<"frames="<<frames<<" verified="<<verified<<" detected="<<detected
             <<" verify_us="<<us/std::max(1u,frames)
             <<" compared="<<compared<<" p95_error_1080p_px="<<p95(errors)*5<<" max_error_1080p_px="<<maxError*5
             <<" applied="<<applied<<" no_pose="<<noPose<<" no_legs="<<noLegs
             <<" visible="<<visible<<" empty_applied="<<emptyApplied<<" reference="<<reference
             <<" strength="<<relative/std::max(1u,reference)<<" weak="<<weak<<" color_changes="<<changes
             <<" detect_p95_us="<<p95(detectTimes)<<" detect_over_22ms="<<late
             <<" shape_pack_p95_us="<<p95(shapeTimes)<<'\n';
    return visible && (!allowInterval || verified)?0:1;
}
