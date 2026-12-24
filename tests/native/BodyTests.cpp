#include "Body.h"
#include "FaceChannel.h"
#include <iostream>
#include <chrono>
#include <fcntl.h>
#include <io.h>

using namespace pottrace::beauty;
namespace {
void check(bool ok,const char* msg) {if (!ok) throw std::runtime_error(msg);}
void synthetic() {
    {
        MotionStrength start,live,unsafe;
        check(measureFirstFit(true,true,true,12,120) &&
              !measureFirstFit(true,true,true,12,60) && !measureFirstFit(true,true,true,31,120) &&
              !measureFirstFit(false,true,true,1,120) && !measureFirstFit(true,true,false,6,120),
              "high rate reentry must refit the first available frame only");
        MotionSample first{1},next{10},third{18};
        next.opening=third.opening=true;
        check(!start.update(first,1) && !start.update(next,1),"single interval started a warp");
        auto light=start.update(third,1);
        check(light>0 && light<.2f,"verified new segment did not ease in");
        check(!live.update(first,1) && !live.update({10},1) && !live.update({18},1),"live startup changed");
        check(!unsafe.update(first,1) && !unsafe.update(next,.4f) && !unsafe.update(third,1),
              "unreliable evidence accelerated a warp");
        third.skipped=true;
        check(!unsafe.update(third,1),"skipped frame accelerated a warp");
        check(!start.update({25},0),"occlusion retained startup gain");
        MotionStrength measured,weak,occluded,gap;
        first.measuredOpening=true;
        float seed=measured.update(first,1);
        check(seed>.10f && seed<.25f && measured.update(next,1)>seed,"verified first fit must ease in");
        check(!weak.update(first,.8f) && !occluded.update(first,1,false),"uncertain initial fit");
        first.skipped=true;
        check(!gap.update(first,1),"missing initial frame carried a warp");
    }
    constexpr unsigned w=180,h=240;
    std::vector<unsigned char> rgb(w*h*3);
    Pose pose{};
    pose.mask.resize(w*h);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        auto i=y*w+x;
        rgb[i*3]=166;rgb[i*3+1]=118;rgb[i*3+2]=94;
        if (x>=57 && x<=123 && y>=8 && y<=218) pose.mask[i]=1;
    }
    for (int side:{0,1}) {
        float s=side?1.f:-1.f;
        pose.joints[7+side]={{90+18*s,32},1};
        pose.joints[11+side]={{90+27*s,65},1};
        pose.joints[23+side]={{90+16*s,122},1};
        pose.joints[25+side]={{90+16*s,166},1};
        pose.joints[27+side]={{90+16*s,213},1};
    }
    pose.joints[0]={{90,33},1};
    Face face{};
    face.leftEye={81,29};face.rightEye={99,29};face.nose={90,35};
    face.oval={{90,10},{110,30},{90,54},{70,30}};
    auto build=[&](ShapeSettings s) {
        FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
        m.pixels[30*w+95].skin=.83f;
        applyShape(m,s,{face},pose,rgb.data());
        for(auto p:m.pixels) check(std::abs(p.dx)<=.0351f && std::abs(p.dy)<=.0351f,"unsafe displacement");
        check(!m.at(0,0).dx && !m.at(0,0).dy && !m.at(0,0).skin,"corner affected");
        return m;
    };
    check(!ShapeSettings{0,0,0,101}.valid() && !ShapeSettings{-1}.valid(),"control bounds");
    auto compact=build({100});
    check(compact.at(105,33).dx>0 && compact.at(74,33).dx<0 && !compact.at(90,65).dy,"small face");
    auto head=build({0,100});
    check(head.at(107,32).dx>0 && head.at(90,20).dy<0 && !head.at(105,100).dx,"head");
    auto neighbor=face;
    neighbor.leftEye.x+=40;neighbor.rightEye.x+=40;neighbor.nose.x+=40;
    for (auto& p:neighbor.oval) p.x+=40;
    FaceRegions ambiguous{};ambiguous.width=w;ambiguous.height=h;ambiguous.pixels.resize(w*h);
    applyShape(ambiguous,{100,100},{face,neighbor},pose,rgb.data());
    check(!ambiguous.at(107,32).dx && !ambiguous.at(90,20).dy,"overlapping face regions warped a head");
    auto waist=build({0,0,100});
    {
        BodyGrid grid{};
        check(grid.capture(pose,w,h) && grid.covers(108,94,w,h),"body mesh missing");
        check(grid.has(11) && grid.has(24) && grid.has(25) && !grid.has(13),"joint visibility");
        int edges=0;
        check(grid.anatomy(w,h,[&](Point a,Point b) {
            ++edges; return grid.inside(a,b,w,h);
        }) && edges>250,"joint-aligned triangles missing");
        // Conservative triangle relaxation may spread a spike but never
        // change total strength or pull a protected vertex into the field.
        Point peak{3,-2},adjacent{1,-1},zero{};
        grid.relax(peak,adjacent);
        check(peak.x<3 && peak.y>-2 && std::abs(peak.x+adjacent.x-4)<.001f &&
              std::abs(peak.y+adjacent.y+3)<.001f,"mesh smoothing lost strength");
        grid.relax(peak,zero);
        check(!zero.x && !zero.y,"protected mesh vertex moved");
        check(!grid.covers(14,96,w,h),"body mesh escaped support");
        pose.mask[94*w+108]=0;
        check(grid.capture(pose,w,h) && !grid.inside({106.5f,94.5f},{110.5f,94.5f},w,h),
              "mesh bridged a hole in the body");
        unsigned outer=0,hole=0;
        grid.trace(w,h,[&](Point a,Point b) {
            check(std::hypot(a.x-b.x,a.y-b.y)<=1.01f,"disconnected silhouette");
            if (a.x>106 && a.x<111 && a.y>92 && a.y<97) ++hole;
            else ++outer;
            return true;
        });
        check(outer==2*(67+211) && hole==4,"missing body outline or inner boundary");
        pose.mask[94*w+108]=1;
        check(grid.smoothEdge({57,91.5f},w,h).x==57,"straight edge moved");
        pose.mask[94*w+57]=0;
        check(grid.capture(pose,w,h),"silhouette notch");
        auto tip=grid.smoothEdge({58,94.5f},w,h);
        check(tip.x>57.5f && tip.x<57.9f && tip.y==94.5f,"mesh contour kept a one-row spike");
        pose.mask[94*w+57]=1;
        check(!grid.capture({},w,h) && !grid.covers(108,94,w,h) && !grid.has(11),"stale body mesh");
    }
    check(waist.at(108,94).dx>0 && waist.at(72,94).dx<0 && !waist.at(78,32).dx,"waist");
    {
        // The same high-contrast edge can fluctuate slightly in the model
        // mask when the subject moves across the analysis sampling grid.
        constexpr unsigned k=94*w+108;
        const auto original=rgb[(k-1)*3+1];
        rgb[(k-1)*3+1]=0;
        auto edge=[&](float confidence) {
            pose.mask[k]=confidence;
            return build({0,0,100}).pixels[k].dx;
        };
        float low=edge(.3999f), high=edge(.4001f);
        check(std::abs(high-low)<.01f*waist.pixels[k].dx,"body silhouette flickered at 40% coverage");
        check(edge(.1f)<waist.pixels[k].dx*.4f,"background edge protection lost");
        auto uneven=build({0,0,100,100,100});
        for (unsigned y=1;y<h;++y) for (unsigned x=1;x<w;++x) {
            const auto& p=uneven.at(x,y);
            for (auto q:{uneven.at(x-1,y),uneven.at(x,y-1)})
                check(std::abs(p.dx-q.dx)*w<.5f && std::abs(p.dy-q.dy)*h<.5f,
                      "isolated mask hole created a body contour spike");
        }
        pose.mask[k]=1;
        rgb[(k-1)*3+1]=original;
    }
    {
        // A dark vest against a bright sky. Isolated missing samples on
        // the outline must not carve a notch into a straight waist.
        auto saved=pose.mask;
        auto original=rgb;
        for (unsigned y=75;y<123;++y) for (unsigned x=57;x<=123;++x) {
            const auto i=y*w+x;
            bool outside=x<68 || x>111;
            pose.mask[i]=outside?0.f:1.f;
            rgb[3*i+1]=outside?245:24;
        }
        auto straight=build({0,0,85});
        for (int x:{68,111}) pose.mask[96*w+x]=.08f;
        auto nick=build({0,0,85});
        for (int x:{71,108}) {
            auto dx=[&](int row){return nick.at(x,row).dx*w;};
            check(std::abs(dx(96)-straight.at(x,96).dx*w)<.14f &&
                  std::abs(2*dx(96)-dx(95)-dx(97))<.14f,"contrast notch at waist");
            check(std::abs(dx(96))>2.55f,"lost waist strength at clothing edge");
        }
        check(!nick.at(48,96).dx && !nick.at(132,96).dx,"waist dragged distant scenery");
        pose.mask=std::move(saved);
        rgb=std::move(original);
    }
    auto legs=build({0,0,0,100});
    {
        // Isolate the hip seam from the knee detectors. A waist adjustment
        // must taper out at the pelvis, including when one hip is raised.
        for(unsigned x:{72u,108u}) {
            float prior=std::abs(waist.at(x,106).dx)*w;
            for(unsigned y=107;y<=125;++y) {
                auto p=waist.at(x,y);
                float current=std::abs(p.dx)*w;
                check(current<=prior+.02f && prior-current<=.40f,"waist kink entering pelvis");
                if (y>=122) check(!p.dx && !p.dy,"waist spilled onto thigh");
                prior=current;
            }
        }
        pose.joints[23].p.y=114;
        pose.joints[24].p.y=130;
        auto tilted=build({0,0,100});
        check(!tilted.at(74,115).dx && tilted.at(106,115).dx>0 &&
              !tilted.at(106,131).dx,"waist ignored sloping hip line");
        pose.joints[23].p.y=pose.joints[24].p.y=122;
        auto combined=build({0,0,100,100,100});
        auto below=build({0,0,0,100,100});
        for (auto x:{70u,78u,101u,110u}) {
            check(std::abs(combined.at(x,126).dx-below.at(x,126).dx)*w<.10f,
                  "leg blend amplified waist below pelvis");
        }
    }
    {
        BodyContour history;
        std::vector<Point> field(w*h,{1.f,-1.f});
        history.stabilize(field,rgb.data(),w,h);
        field.assign(w*h,{1.08f,-.94f});
        auto noise=rgb;
        for (auto& c:noise) c+=2;
        history.stabilize(field,noise.data(),w,h);
        check(field[0].x==1.f && field[0].y==-1.f,"still contour oscillated on mild noise");
        field[0]={0,0};
        field[1]={-1,1};
        field.back()={1.08f,-.94f};
        std::fill(noise.end()-w*3*5,noise.end(),uint8_t{});
        history.stabilize(field,noise.data(),w,h);
        check(!field[0].x && !field[0].y && field[1].x<0 && field[1].y>0,
              "old contour overrode lost or reversed support");
        check(field.back().x==1.08f,"moving edge retained a still contour");
        field[0]={1.f,-1.f};
        history.stabilize(field,noise.data(),w,h);
        check(field[0].x>0 && field[0].x<.2f && field[0].y<0 && field[0].y>-.2f,
              "a tiny static mask gap flashed back to full strength");
        for (int i=0;i<12;++i) {
            field[0]={1.f,-1.f};
            history.stabilize(field,noise.data(),w,h);
        }
        check(field[0].x>.85f && field[0].y<-.85f,"persistent support never recovered");
        history.clear();
        field.assign(w*h,{2.f,-2.f});
        history.stabilize(field,noise.data(),w,h);
        field[0]={1.25f,-1.25f};
        history.stabilize(field,noise.data(),w,h);
        check(field[0].x>1.45f && field[0].x<1.55f && field[0].y==-field[0].x,
              "unstable still edge or excessive retention");
        history.clear();
        field.assign(w*h,{1.1f,-.94f});
        history.stabilize(field,noise.data(),w,h);
        check(field[0].x==1.1f,"prior segment contaminated a new one");
    }
    check(legs.at(69,167).dx<0 && legs.at(79,167).dx>0 && !legs.at(110,90).dx,"legs");
    auto tall=build({0,0,0,0,100});
    check(tall.at(106,179).dy<0 && !tall.at(90,52).dy,"long legs");
    auto skin=build({0,0,0,0,0,100,100});
    check(skin.at(105,155).skin<-.3f && skin.at(95,30).skin==.83f && !skin.at(5,155).skin,"body mask");
    check((preview::pack(skin.at(105,155))&0xffff00)>0x008000,"packed body");
    pose.joints[27].confidence=.15f;
    check(!build({0,0,0,0,100}).at(106,179).dy,"lengthened occluded ankles");
    pose.joints[27].confidence=1;
    std::swap(pose.joints[27],pose.joints[28]);
    check(!build({0,0,0,0,100}).at(106,179).dy,"lengthened crossed legs");
    check(!build({0,0,0,100}).at(69,167).dx,"narrowed crossed legs");
    std::swap(pose.joints[27],pose.joints[28]);
    std::swap(pose.joints[25],pose.joints[26]);
    auto kneeCrossing=build({0,0,100,100,100,100,100});
    check(kneeCrossing.at(108,94).dx>0 && !kneeCrossing.at(69,167).dx && !kneeCrossing.at(106,179).dy,
          "crossed knees with uncrossed ankles must drop both leg effects only");
    std::swap(pose.joints[25],pose.joints[26]);
    pose.joints[23].confidence=.62f;
    auto weak=build({0,0,100});
    check(weak.at(108,94).dx>0 && weak.at(108,94).dx<waist.at(108,94).dx*.15f,
          "near-threshold waist used full displacement");
    pose.joints[23].confidence=1;
    {
        // A subpixel landmark correction can move all nine point samples
        // across the edges of fine fabric, despite unchanged local colors.
        auto shifted=pose;
        for (auto& j:shifted.joints) if (j.confidence) j.p.x+=1;
        std::vector<unsigned char> shirt(w*h*3);
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
            std::fill_n(shirt.data()+3*(y*w+x),3,uint8_t((x%2?145:45)+y/3));
        BodyMotion stable{};
        auto waistAt=[&](BodyMotion& history,const Pose& fit,unsigned id,bool skipped=false) {
            FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
            m.key={{1,1},id};
            MotionSample tick{33ULL*id};
            tick.skipped=skipped;
            applyShape(m,{0,0,85},{},fit,shirt.data(),&history,tick);
            return m.at(108,94).dx;
        };
        for (unsigned i=1;i<=8;++i) waistAt(stable,pose,i);
        auto gap=stable,cut=stable,uniform=stable;
        check(waistAt(stable,shifted,9)>0,"fabric edges triggered a false cut");
        check(!waistAt(gap,shifted,9,true),"ambiguous texture crossed an observation gap");
        std::fill(shirt.begin(),shirt.end(),uint8_t(230));
        check(!waistAt(cut,shifted,9),"new subject inherited the previous waist gain");
        std::fill(shirt.begin(),shirt.end(),uint8_t(122));
        check(!waistAt(uniform,shifted,9),"uniform same-mean replacement retained waist gain");
    }
    {
        BodyMotion fit{};
        auto field=[&](Pose p,unsigned frame,int dx=0) {
            FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
            m.key={{2,1},frame};
            for (auto& joint:p.joints) if (joint.confidence) joint.p.x+=dx;
            if (dx) for (unsigned y=0;y<h;++y) {
                auto start=p.mask.begin()+y*w;
                std::rotate(start,start+w-dx,start+w);
            }
            applyShape(m,{0,0,90,90,90},{},p,rgb.data(),&fit,{33ULL*frame});
            return m.at(125+dx,91).dx;
        };
        for (unsigned i=1;i<=8;++i) field(pose,i);
        const float initial=field(pose,9);
        Pose wider=pose;
        wider.joints[11].p.x-=.5f;
        wider.joints[12].p.x+=.5f;
        const float corrected=field(wider,10,4);
        check(initial>0 && std::abs(corrected-initial)<initial*.015f,
              "stationary width noise pulsed during a verified translation");
        check(std::abs(field(pose,11)-initial)<initial*.015f,"reversal dragged a silhouette");
    }
    BodyMotion history{};
    uint64_t frame=0;
    bool held=false;
    auto sample=[&](MotionSample tick,bool detected=true) {
        FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
        if (!held || !tick.paused) ++frame;
        held=tick.paused;
        m.key={{1,1},frame};
        applyShape(m,{0,100,100,100,100,100,100},detected?std::vector<Face>{face}:std::vector<Face>{},
                   pose,rgb.data(),&history,tick);
        return m;
    };
    check(!sample({0}).at(108,94).dx && !sample({40}).at(108,94).dx,
          "waist shape enabled without confirmation");
    for (unsigned t:{80,120,160}) sample({t});
    auto full=sample({200});
    check(full.at(108,90).dx==waist.at(108,90).dx && full.at(106,179).dy<0,
          "no full waist and leg recovery");
    {
        auto saved=history;
        auto serial=frame;
        MotionSample conflict{220};
        conflict.waistRisk=conflict.legRisk=.9f;
        const auto limited=sample(conflict).at(108,94).dx;
        const auto clear=sample({253}).at(108,94).dx;
        const auto normal=full.at(108,94).dx;
        check(limited>0 && clear>limited && clear-limited<.12f*normal,
              "one clear frame after a crossing rebounded too strongly");
        for(unsigned ms=286;ms<680;ms+=33)sample({ms});
        check(sample({700}).at(108,94).dx==normal,"crossing limit failed to release");
        history=saved;frame=serial;
    }
    auto future=sample({220,false,false,0,.9f});
    check(future.at(108,94).dx<.5f*full.at(108,94).dx && future.at(105,155).skin==full.at(105,155).skin,
          "future body risk missing or affected skin");
    auto resumed=sample({240});
    check(resumed.at(108,94).dx>future.at(108,94).dx && resumed.at(108,94).dx<full.at(108,94).dx,
          "future limit release discontinuity");
    auto paused=sample({250,true});
    check(paused.at(108,94).dx==resumed.at(108,94).dx,"paused body coefficient");
    auto before=history;
    check(sample({800,true}).at(108,94).dx==paused.at(108,94).dx,"paused redraw advanced body gain");
    history=before;
    check(sample({260,true,true}).at(108,94).dx==full.at(108,94).dx,"paused body adjustment");
    pose.joints[27].confidence=.59f;
    auto lost=sample({280});
    auto noLength=[](const FaceRegions& m){return (preview::pack(m.at(106,179))>>24)==128;};
    check(noLength(lost),"occluded ankle retained long leg effect");
    check(lost.at(108,90).dx==full.at(108,90).dx,"lost ankle withdrew waist");
    pose.joints[27].confidence=.69f;
    for (unsigned t:{320,360,400}) check(noLength(sample({t})),"weak ankle re-enabled length");
    pose.joints[27].confidence=1;
    check(noLength(sample({440})) && noLength(sample({480})),"reacquisition too early");
    for (unsigned t:{520,560,600}) sample({t});
    check(sample({640}).at(106,179).dy==full.at(106,179).dy,"confirmed leg failed to recover");
    pose.joints[25].p.x+=9;
    auto moving=sample({660});
    check(-moving.at(106,179).dy<-.5f*full.at(106,179).dy && moving.at(108,90).dx==full.at(108,90).dx,
          "knee motion did not independently limit length");
    pose.joints[25].p.x-=9;
    check(!sample({680},false).at(107,32).dx,"pose head enabled immediately on face loss");
    check(!sample({781}).at(108,94).dx,"geometry survived a stale time gap");
    for (unsigned t:{815,855,895,935,975}) sample({t});
    MotionSample legRisk{995};
    legRisk.legRisk=1;
    auto impending=sample(legRisk);
    check(-impending.at(106,179).dy<-.3f*full.at(106,179).dy &&
           impending.at(108,90).dx==full.at(108,90).dx,"leg trend should leave waist in place");
    MotionSample waistRisk{1015};
    waistRisk.waistRisk=1;
    auto turning=sample(waistRisk);
    check(turning.at(108,90).dx<.3f*full.at(108,90).dx &&
          -turning.at(106,179).dy> -impending.at(106,179).dy,"waist trend affected leg recovery");
    // Static image checks should still be required across missed submissions.
    MotionSample missingView{1035};
    missingView.skipped=true;
    check(!sample(missingView).at(108,90).dx,"uniform texture carried body strength across a gap");
    auto noSupport=pose.mask;
    std::fill(pose.mask.begin(),pose.mask.end(),0.f);
    check(!build({0,0,100,100,100}).at(108,94).dx,"waist warped an absent body");
    pose.mask=std::move(noSupport);
    FaceRegions folded{};folded.width=w;folded.height=h;folded.pixels.resize(w*h);
    folded.pixels[94*w+118].dx=.035f;folded.pixels[94*w+119].dx=-.035f;
    folded.pixels[184*w+106].dy=.035f;folded.pixels[185*w+106].dy=-.035f;
    applyShape(folded,{0,0,100,100,100},{face},pose,rgb.data());
    for (unsigned y=1;y<h;++y) for (unsigned x=1;x<w;++x) {
        auto v=folded.at(x,y);
        check((folded.at(x-1,y).dx-v.dx)*w<1 && (folded.at(x,y-1).dy-v.dy)*h<1,
              "combined displacement reversed adjacent source samples");
    }
    auto hole=155*w+105;
    pose.mask[hole]=.1f;
    check(!build({0,0,0,0,0,100,100}).pixels[hole].skin,"painted outside silhouette");
    pose.mask[hole]=1;
    rgb[3*hole]=rgb[3*hole+1]=rgb[3*hole+2]=130;
    check(!build({0,0,0,0,0,100,100}).pixels[hole].skin,"painted neutral clothing");
    for(auto& p:pose.joints) p.confidence=0;
    auto missing=build({0,0,100,100,100,100,100});
    for(auto p:missing.pixels) check(!p.dx && !p.dy && p.skin>=0,"stale pose");
    std::cout<<"Body masks, pose gates and inverse sampling passed\n";
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        synthetic();
        if(argc==1) return 0;
        _setmode(_fileno(stdin),_O_BINARY);
        constexpr unsigned w=384,h=216;
        std::vector<unsigned char> rgb(w*h*3);
        check(fread(rgb.data(),1,rgb.size(),stdin)==rgb.size(),"missing test frame");
        PoseModel model(argv[1]);
        for(int i=0;i<8;++i) {
            auto start=std::chrono::steady_clock::now();
            auto p=model.detect(w,h,rgb.data());
            std::cout<<"Pose ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<"\n";
            check(p.mask.size()==w*h && p.joints[11].confidence>.5f && p.joints[23].confidence>.5f,"pose detection");
            FaceRegions map{};map.width=w;map.height=h;map.pixels.resize(w*h);
            start=std::chrono::steady_clock::now();
            auto state=applyShape(map,{0,80,80,80,80,80,80},{},p,rgb.data());
            int bodySkin=0,warped=0;
            for (auto v:map.pixels) {
                auto packed=preview::pack(v);
                if ((packed&0xff0000ff)!=0x80000080u) ++warped;
                if (v.skin<0) ++bodySkin;
            }
            std::cout<<"Shape and pack ms="<<std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-start).count()<<" skin="<<bodySkin<<" warped="<<warped<<"\n";
            check(state==ShapeStatus::Applied && bodySkin>100 && warped>500,"body processing missing");
        }
        // A detector capped at one pose cannot expose ambiguous ownership.
        std::vector<unsigned char> pair(rgb.size());
        for (unsigned y=0;y<h;++y) for (unsigned side:{0u,1u})
            std::copy_n(rgb.data()+3*(y*w+w/4),3*w/2,pair.data()+3*(y*w+side*w/2));
        check(model.detect(w,h,pair.data()).mask.empty(),"multiple bodies accepted as one");
        std::fill(rgb.begin(),rgb.end(),static_cast<unsigned char>(110));
        check(model.detect(w,h,rgb.data()).mask.empty(),"held a stale pose");
    } catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
