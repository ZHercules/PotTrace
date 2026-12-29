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
    {
        Face face{};
        face.leftEye={48,36};
        face.rightEye={82,36};
        face.gain.jaw=.7f;
        check(headFromMesh(true,{face}) && !headFromMesh(false,{face}) &&
              !headFromMesh(true,{}) && !headFromMesh(true,{face,face}),
              "small-head wait bypass escaped a single face");
        face.rightEye={65,36};
        check(!headFromMesh(true,{face}),"a distant face still needs a pose contribution");
        face.rightEye={82,36};
        face.gain.jaw=0;
        face.gain.profile=.5f;
        check(!headFromMesh(true,{face}),"profile lost its head pose");
    }
    check(poseRecoveryMs(true,60,true,true,false,2)==16 && poseRecoveryMs(true,60,true,true,false,3)==13 &&
          poseRecoveryMs(true,60,true,true,false,4)==12 && poseRecoveryMs(true,60,true,true,true,2)==16 &&
          poseRecoveryMs(true,60,true,true,true,3)==13 && poseRecoveryMs(true,60,true,true,true,4)==12 &&
          poseRecoveryMs(true,60,true,true,true,8)==12 && poseRecoveryMs(true,60,true,true,true,9)==9 &&
          !poseRecoveryMs(false,60,true,true,false,2),"pose opening wait escaped the initial fit window");
    check(poseRecoveryMs(true,60,true)==20 && poseRecoveryMs(true,50,true)==20,
          "give a moving subject a direct detection on a failed interval");
    check(!poseRecoveryMs(false,60,true) && !poseRecoveryMs(true,120,true) &&
          !poseRecoveryMs(true,60,false),"no extra pose wait on live, high-rate or face-only jobs");
    check(livePoseMs(true,60,true)==11 && livePoseMs(true,60,true,true)==14 &&
          !livePoseMs(false,60,true) && !livePoseMs(true,120,true) &&
          !livePoseMs(true,60,false),"unbounded live pose acquisition");
    check(poseRecoveryMs(true,60,true,true)==11 && poseRecoveryMs(true,60,true,true,true)==9 &&
          poseRecoveryMs(true,50,true,false)==20,"keep time for rendering even when a pose arrives late");
    // With a verified pose and a recent negative face scan, the next
    // scan may finish in parallel. Always poll for a new group veto.
    check(canOverlapFaceScan(60,100,117,true,true) && !canOverlapFaceScan(60,100,126,true,true) &&
          !canOverlapFaceScan(60,100,117,false,true) && !canOverlapFaceScan(60,100,117,true,false) &&
          !canOverlapFaceScan(60,0,17,true,true) && !canOverlapFaceScan(120,100,109,true,true),
          "skipped a required observation or stalled a measured torso");
    const auto normal=faceWait(true,false,true),shortWait=faceWait(true,true,true);
    check(facePollMs(true,60,400,416,false,normal)==6 &&
          facePollMs(true,60,400,417,false,shortWait)==3 && facePollMs(true,55,400,418,false,normal)==6,
          "pending prior face result must get a turn before 60 Hz requests give up");
    check(!facePollMs(true,60,400,400,false,normal) && !facePollMs(true,60,400,399,false,normal) &&
          !facePollMs(false,60,400,416,false,normal) && !facePollMs(true,60,400,416,true,normal) &&
          !facePollMs(true,120,400,417,false,normal) && facePollMs(true,30,400,433,false,normal)==4,
          "face poll blocked a current job, a new clock, live, or an unrelated rate");
    // A face that needs a second, closer crop can take more than
    // one 60 Hz interval. Both waits count from the same start time.
    const auto buffered=faceWait(true,false,false);
    check(buffered.poll>=13 && buffered.fit>=20 && buffered.fit<=25,
          "a healthy reserve discarded a measured small face");
    const auto late=faceWait(true,true,false);
    check(normal.poll==6 && normal.fit==10 && late.poll==3 && late.fit==8 &&
          faceWait(false,false,false).poll==6 && faceWait(false,false,false).fit==12,
          "a slow fit borrowed time during refill or without prefetch");
    FitDeadline budget;
    check(!budget.extend(100,true) && budget.extend(117,false) && !budget.extend(134,false) &&
          !budget.extend(217,false) && budget.extend(251,false),"a slow fit cannot drain every picture");
    check(!budget.extendPose(400,false,false,false) && !budget.extendPose(400,true,true,false) &&
          !budget.extendPose(400,true,false,true) && budget.extendPose(400,true,false,false) &&
          !budget.extendPose(417,true,false,false) && !budget.extend(425,false) && budget.extend(532,false),
          "pose retry spent live or refill time, or doubled the face recovery allowance");
    check(!decodedRefreshDue(false,100,150,16),"never hold the live renderer");
    check(!decodedRefreshDue(true,100,108,16),"allow the high-rate pose job to overlap");
    check(decodedRefreshDue(true,100,116,16),"refresh before the second 60 fps displacement");
    check(canRefreshPose(true,false,true,100,116) && canRefreshPose(true,false,true,100,150),
          "a late but still verifiable pose was abandoned while the queue was full");
    check(!canRefreshPose(true,false,false,100,116) && !canRefreshPose(true,false,true,100,100) &&
          !canRefreshPose(true,false,true,100,161) && !canRefreshPose(true,false,true,0,116) &&
          canRefreshPose(true,true,false,100,116) && canRefreshPose(false,false,false,100,116),
          "pose retry ignored the media clock, the refill budget or existing verification");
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
        PoseRecovery recovery;
        check(recovery.canWait(),"first frame cannot acquire a pose");
        PoseInterval observation;
        observation.remember(w,h,still.data(),{},100);
        recovery.observe(&observation);
        check(recovery.canWait(),"one missed shoulder pair disabled a moving subject");
        auto partial=p;
        partial.joints[12].confidence=.2f;
        observation.remember(w,h,still.data(),partial,117);
        recovery.observe(&observation);
        check(!recovery.canWait(),"two absent shoulder pairs still stalled the face pass");
        auto legs=recovery;
        legs.observe(&observation,true);
        check(legs.canWait() && !observation.verifyFast(w,h,still.data(),126),
              "visible leg failed to rearm detection or authorized an unverified torso");
        check(!recovery.request(true,60,117,134) && recovery.request(true,60,117,150),
              "negative decoded 60 Hz probes should refresh every second picture");
        check(recovery.request(false,60,117,134) && recovery.request(true,30,117,134) &&
              recovery.request(true,60,117,101),"no throttle on live presentation or a new timeline");
        check(!recovery.request(true,60,117,167,true) && recovery.request(true,60,117,183,true),
              "refilling may defer only three probes after confirmed absences");
        check(recovery.request(true,30,117,150,true) && recovery.request(false,60,117,134,true),
              "refill scheduling must not affect live or lower rate detectors");
        partial.joints[12].confidence=.4f;
        observation.remember(w,h,still.data(),partial,126);
        recovery.observe(&observation);
        check(recovery.canWait() && !observation.verifyFast(w,h,still.data(),142),
              "an uncertain shoulder should request a new fit without enabling a warp");
        check(recovery.request(true,60,126,143,true),"shoulder reacquisition must restore full cadence");
        partial=p;
        partial.joints[23]=partial.joints[24]={};
        observation.remember(w,h,still.data(),partial,134);
        recovery.observe(&observation);
        check(recovery.canWait(),"a cropped upper body did not resume its own detection");
        observation.clear();
        check(!observation.mayHaveShoulders(),"cleared observation retained support");
    }
    {
        PoseInterval arm;
        auto fit=p;
        fit.joints[13]={{174,60},1};
        fit.joints[7]={{185,39},1};
        fit.joints[8]={{199,40},1};
        fit.joints[19]={{165,78},1};
        fit.joints[31]={{174,188},1};
        arm.remember(w,h,still.data(),fit,100);
        check(arm.canVerifyAt(133) && !arm.canVerifyAt(165) && !arm.canVerifyAt(100),
              "only defer a refresh while an independent check is available");
        check(arm.canDeferFit(true,116) && arm.canDeferFit(true,119) &&
              !arm.canDeferFit(false,116) && !arm.canDeferFit(true,100) && !arm.canDeferFit(true,120),
              "only a fresh body measurement with sufficient lead can defer a redundant fit");
        auto follow=arm.verifyFast(w,h,pan.data(),116);
        check(!arm.canDeferFit(true,118) && arm.canVerifyAt(133),
              "a verified interval deferred a second measurement");
        check(!arm.canVerifyAt(116),"an observation must not verify its last input twice");
        check(follow && follow->verified && follow->joints[13].confidence>.6f && follow->joints[13].p.x==178 &&
              follow->joints[13].p.y==58,"verified elbow missing from translated mesh");
        for (int id:{7,8,19,31}) check(follow->joints[id].confidence>.6f &&
            follow->joints[id].p.x==fit.joints[id].p.x+4 && follow->joints[id].p.y==fit.joints[id].p.y-2,
            "verified head or extremity missing during playback");
    }
    {
        PoseCadence cadence;
        for(unsigned i=0;i<4;++i) {
            check(!cadence.stable(),"an unconfirmed body reduced the detector cadence");
            cadence.observe(true);
        }
        check(cadence.stable(),"a stable verified sequence could not defer one inference");
        cadence.observe(false);
        check(!cadence.stable(),"a failed verification did not immediately restore full cadence");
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
    check(!interval.canVerifyAt(118),"a rejected pose must not defer a refresh");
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
