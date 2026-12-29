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
        check(decodedSplice(true,true,true,1921,60,1920) &&
              !decodedSplice(true,true,false,1921,60,1920) && !decodedSplice(true,true,true,1921,60,1919) &&
              !decodedSplice(false,true,true,1921,60,1920) && !decodedSplice(true,false,true,1921,60,1920) &&
              !decodedSplice(true,true,true,1,60,0) && !decodedSplice(true,true,true,1921,120,1920),
              "an in-flight pose can block the first measurement after a long decoded frame");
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
    {
        MotionSample crossing{100};
        crossing.handoff=true;
        MotionStrength shape,skin,uncertain;
        check(shape.update(crossing,1)==1 && skin.update(crossing,1,true,true)==1,
              "renderer handoff restarted a confirmed effect");
        check(!uncertain.update(crossing,.4f) && !shape.update({133},0),
              "renderer handoff bypassed local validity");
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
    {
        // A horizontal forearm has a vertical silhouette. One texel of
        // mask noise must not turn the warp off at the real colour edge.
        auto stretched=pose;
        stretched.joints[13]={{35,65},1};
        stretched.joints[15]={{10,65},1};
        auto pixels=rgb;
        for (int y=0;y<int(h);++y) for (int x=0;x<57;++x) {
            if (y>=60 && y<=70) stretched.mask[y*w+x]=1;
            else pixels[3*(y*w+x)+1]=215;
        }
        auto arm=[&](int strength) {
            FaceRegions m{{{1,1},1},w,h,std::vector<RegionPixel>(w*h)};
            applyShape(m,{.thinArm=strength},{},stretched,pixels.data());
            return m;
        };
        auto full=arm(75);
        auto isolated=[&](const Pose& fit,ShapeSettings style,std::vector<Face> people={}) {
            FaceRegions m{{{1,1},1},w,h,std::vector<RegionPixel>(w*h)};
            applyShape(m,style,people,fit,pixels.data());
            return m;
        };
        auto partial=stretched;
        partial.joints[12]={};
        auto crop=isolated(partial,{.waist=100,.thinArm=100,.globalSkin=1});
        check(crop.at(21,62).dy<-.0005f && crop.at(21,62).skin<0 && !crop.at(105,97).dx &&
              isolated(partial,{.thinArm=-100}).at(21,62).dy>.0005f,
              "one hidden shoulder disabled a visible arm or enabled a guessed torso");
        check(!isolated(partial,{.thinArm=100},{face,face}).at(21,62).dy,"ambiguous arm");
        BodyMotion fragment;
        auto playPartial=[&](unsigned frame) {
            MotionSample tick{1000+frame*17ULL};
            tick.automaticPortrait=true;
            FaceRegions m{{{1,1},frame},w,h,std::vector<RegionPixel>(w*h)};
            applyShape(m,{.thinArm=100},{},partial,pixels.data(),&fragment,tick);
            return m.at(21,62).dy;
        };
        check(!playPartial(1) && !playPartial(2) && playPartial(3)<0 && !playPartial(5),
              "intermittent arm fragment flashed or crossed a frame gap");
        for(unsigned frame=6;frame<15;++frame) playPartial(frame);
        partial.joints[15].confidence=.68f;
        check(playPartial(15)<-.0005f,"brief wrist uncertainty erased a confirmed visible arm");
        partial.joints[15].confidence=.35f;
        check(!playPartial(16),"missing wrist kept an unsupported forearm");
        partial.joints[15].confidence=1;
        check(playPartial(17)<0,"a single lost wrist restarted the entire confirmation period");
        auto hidden=partial;
        for(int y=0;y<int(h);++y)for(int x=12;x<17;++x) hidden.mask[y*w+x]=0;
        auto exposed=isolated(hidden,{.thinArm=100});
        check(exposed.at(24,62).dy<-.0005f && !exposed.at(15,62).dy && !exposed.at(11,62).dy,
              "an occluded end lost the long visible section or warped through the obstacle");
        for(int y=0;y<int(h);++y)for(int x=20;x<26;++x) partial.mask[y*w+x]=0;
        check(!isolated(partial,{.thinArm=100}).at(16,62).dy,"arm crossed an occluder");
        partial=pose;
        partial.joints[26]=partial.joints[28]={};
        check(isolated(partial,{.thinLeg=100}).at(71,188).dx<-.0005f,"lost independent shin");
        partial.joints[11]=partial.joints[12]=partial.joints[23]=partial.joints[24]={};
        {
            // Strong evidence for one leg alternates with a full fit.
            // Losing the other knee must not repeatedly restart the shin.
            BodyMotion legsHistory;
            for(unsigned n=1;n<17;++n) {
                auto seen=pose;
                if(n%2)seen.joints[26]=seen.joints[28]={};
                MotionSample tick{1000+17ULL*n};
                tick.automaticPortrait=true;
                FaceRegions m{{{1,1},n},w,h,std::vector<RegionPixel>(w*h)};
                applyShape(m,{.thinLeg=100},{},seen,pixels.data(),&legsHistory,tick);
                if(n>=11) check(m.at(70,186).dx<-.0005f && (!(n%2) || !m.at(102,186).dx),
                    "alternating far knee erased the continuously visible shin");
            }
        }
        auto shin=isolated(partial,{.thinLeg=-100,.legLength=100});
        check(shin.at(71,188).dx>.0005f && !shin.at(71,188).dy && !shin.at(108,188).dx,
              "partial shin altered the other leg or inferred height");
        partial.joints[26]=pose.joints[26];
        partial.joints[28]=pose.joints[27];
        partial.joints[27]=pose.joints[28];
        check(!isolated(partial,{.thinLeg=100}).at(86,188).dx,
              "crossing shins without a visible pelvis received two warps");
        {
            // Only the wrist and a strip to the bottom border remain.
            // Verify both long edges and taper before the wrist.
            Pose cropAtElbow{};
            cropAtElbow.mask.resize(w*h);
            cropAtElbow.joints[11]={{66,159},1};
            cropAtElbow.joints[12]={{122,159},1};
            cropAtElbow.joints[15]={{32,201},.94f};
            cropAtElbow.joints[17]={{25,189},.9f};
            cropAtElbow.joints[19]={{35,185},.9f};
            for(unsigned y=201;y<h;++y)for(unsigned x=24;x<=40;++x)cropAtElbow.mask[y*w+x]=1;
            auto visibleArm=[&] {
                BodyMotion motion;
                FaceRegions m{};
                for(unsigned n=1;n<10;++n) {
                    m={{{1,1},n},w,h,std::vector<RegionPixel>(w*h)};
                    MotionSample tick{1000+n*17ULL};
                    tick.automaticPortrait=true;
                    applyShape(m,{.thinArm=100},{},cropAtElbow,pixels.data(),&motion,tick);
                }
                return m;
            };
            auto armEnd=visibleArm();
            check(armEnd.at(26,221).dx<-.0005f && !armEnd.at(26,201).dx &&
                  !armEnd.at(51,221).dx,"lost or extended a verified cropped forearm");
            // The sleeve behind the wrist can share a mask. Use the
            // exposed skin edge, but never continue into the sleeve.
            auto saved=pixels;
            for(unsigned y=201;y<h;++y)for(unsigned x=24;x<=40;++x)
                std::copy_n(rgb.data()+3*(y*w+x),3,pixels.data()+3*(y*w+x));
            for(unsigned y=201;y<h;++y)for(unsigned x=41;x<=116;++x) {
                cropAtElbow.mask[y*w+x]=1;
                std::fill_n(pixels.data()+3*(y*w+x),3,uint8_t(35));
            }
            auto againstShirt=visibleArm();
            check(againstShirt.at(26,221).dx<-.0005f && !againstShirt.at(53,221).dx,
                  "shared shirt and wrist mask lost a visible forearm");
            pixels=saved;
            for(unsigned y=201;y<h;++y)for(unsigned x=41;x<=116;++x)cropAtElbow.mask[y*w+x]=0;
            for(unsigned x=24;x<=40;++x)cropAtElbow.mask[232*w+x]=0;
            auto croppedEnd=visibleArm();
            check(croppedEnd.at(26,221).dx<-.0005f && !croppedEnd.at(26,236).dx,
                  "an occluded end suppressed the entire wrist strip or leaked past its end");
            for(unsigned x=24;x<=40;++x)cropAtElbow.mask[216*w+x]=0;
            check(!visibleArm().at(26,221).dx,"wrist strip crossed a foreground hole");
        }
        {
            auto turned=face;
            turned.timed=true;
            turned.gain={1,0,0,.4f};
            turned.limits=turned.gain;
            turned.nose={102,35};
            auto profilePose=pose;
            profilePose.joints[0].p=turned.nose;
            BodyMotion motion;
            FaceRegions m{};
            for(unsigned n=1;n<=12;++n) {
                m={{{1,1},n},w,h,std::vector<RegionPixel>(w*h)};
                MotionSample tick{2000+17ULL*n};
                tick.automaticPortrait=true;
                applyShape(m,{.smallHead=100},{turned},profilePose,rgb.data(),&motion,tick);
            }
            check(m.at(88,31).dx<-.0003f && !m.at(88,63).dx,"measured profile lost head support or pulled shoulders");
        }
        auto rear=pose;
        rear.joints[0]={};
        auto back=isolated(rear,{.smallHead=100});
        check(back.at(81,32).dx<-.001f && !back.at(80,60).dx &&
              isolated(rear,{.smallHead=-100}).at(81,32).dx>.001f,"rear head support or shoulder protection");
        rear.joints[8]={};
        check(!isolated(rear,{.smallHead=100}).at(81,32).dx,"single ear guessed a head");
        auto openingArm=[&](bool skip) {
            BodyMotion history{};
            MotionSample time{1016};
            time.automaticPortrait=time.opening=true;
            time.skipped=skip;
            FaceRegions m{{{1,1},2},w,h,std::vector<RegionPixel>(w*h)};
            applyShape(m,{.thinArm=75},{},stretched,pixels.data(),&history,time);
            return m.at(37,60).dy;
        };
        check(openingArm(false)<.85f*full.at(37,60).dy && !openingArm(true),
              "a verified first arm fit did not establish its own strength");
        {
            BodyMotion history;
            for (unsigned frame:{1u,3u,4u}) {
                MotionSample tick{1000+frame*17ULL};
                tick.automaticPortrait=tick.opening=true;
                FaceRegions m{{{1,1},frame},w,h,std::vector<RegionPixel>(w*h)};
                applyShape(m,{.thinArm=75},{},stretched,pixels.data(),&history,tick);
                if (frame==4) check(m.at(37,60).dy<.8f*full.at(37,60).dy,
                    "one late live frame blocked the next independent arm fit");
            }
        }
        for (int x:{59,62,64,68}) {
            check(std::abs(full.at(x,60).dy)<.0001f && std::abs(full.at(x,70).dy)<.0001f,
                  "arm narrowing moved the shoulder cap or neckline");
        }
        auto wideShoulder=arm(-75);
        check(!wideShoulder.at(64,60).dy && wideShoulder.at(37,60).dy>.001f,
              "shoulder protection removed negative upper-arm adjustment");
        for(int x=1;x<57;++x) stretched.mask[60*w+x]=.05f;
        auto inset=arm(75),reverse=arm(-75);
        for (int x:{23,35,49}) {
            check(full.at(x,60).dy<-.001f && inset.at(x,60).dy<.75f*full.at(x,60).dy &&
                  reverse.at(x,60).dy>.001f,"one row of mask drift flickered a horizontal arm");
            check(!inset.at(x,45).dy,"arm smoothing reached distant background");
        }
        stretched.joints[15].confidence=0;
        check(!arm(75).at(14,60).dy,"lost wrist retained a forearm warp");
    }
    auto build=[&](ShapeSettings s) {
        FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
        m.pixels[30*w+95].skin=.83f;
        m.pixels[36*w+99].skin=.85f;
        applyShape(m,s,{face},pose,rgb.data());
        for(auto p:m.pixels) check(std::abs(p.dx)<=.0351f && std::abs(p.dy)<=.0351f,"unsafe displacement");
        check(!m.at(0,0).dx && !m.at(0,0).dy && !m.at(0,0).skin,"corner affected");
        return m;
    };
    {
        // The elbows and hips fall outside a close portrait. A visible
        // shoulder edge can be supported by the silhouette below the joint.
        auto cropped=pose;
        cropped.joints[23]=cropped.joints[24]={};
        auto arm=[&](int value) {
            FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
            applyShape(m,{.thinArm=value},{face},cropped,rgb.data());
            check(!m.at(90,80).dx && !m.at(57,38).dx && !m.at(57,160).dx,
                  "cropped arm affected center, head or missing limb");
            return m.at(57,79).dx;
        };
        check(arm(75)<-.001f && arm(-75)>.001f,"visible cropped upper arm did not respond");
        // Asking for an unmeasurable arm must not restart independent
        // skin and waist gains on every frame of the same torso.
        auto stream=[&](BodyMotion& history,const Pose& fit,unsigned frame,ShapeSettings settings) {
            FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
            m.key={{1,1},frame};
            auto state=applyShape(m,settings,{face},fit,rgb.data(),&history,{frame*33ULL});
            return std::pair{state,std::move(m)};
        };
        BodyMotion mixed{},single{},edge{};
        ShapeSettings both{.waist=75,.thinArm=75,.globalSkin=1};
        for (unsigned frame=1;frame<=8;++frame) {
            auto [state,m]=stream(mixed,pose,frame,both);
            auto reference=stream(single,pose,frame,{.waist=75,.globalSkin=1});
            check(state==ShapeStatus::NoPose && !m.at(57,68).dx,"missing arm passed validation");
            check(m.at(90,72).skin==reference.second.at(90,72).skin &&
                  m.at(108,94).dx==reference.second.at(108,94).dx,"missing arm reset torso gains");
            auto [status,close]=stream(edge,cropped,frame,{.thinArm=75});
            if (frame==8) check(status==ShapeStatus::Applied && close.at(57,79).dx<-.001f,
                              "cropped arm could not complete confirmation");
        }
        auto absent=pose;
        absent.joints[11]={};
        auto missing=stream(mixed,absent,9,both);
        auto restored=stream(mixed,pose,10,both);
        check(!missing.second.at(90,72).skin && !restored.second.at(108,94).dx,
              "unverified torso retained strength");
        for(auto& pixel:cropped.mask) pixel=1;
        check(!arm(75),"missing silhouette invented an arm edge");
        BodyMotion intermittent{};
        for (unsigned i=1;i<=8;++i) stream(intermittent,cropped,i,{.thinArm=75});
        auto visible=cropped;
        visible.mask=pose.mask;
        for (unsigned i=9;i<=10;++i) {
            auto hit=stream(intermittent,visible,i,{.thinArm=75});
            check(!hit.second.at(57,79).dx,"intermittent edge inherited full shoulder gain");
        }
        for (unsigned i=11;i<=16;++i) stream(intermittent,visible,i,{.thinArm=75});
        check(stream(intermittent,visible,17,{.thinArm=75}).second.at(57,79).dx<-.001f,
              "confirmed edge did not become active");
        check(!stream(intermittent,cropped,18,{.thinArm=75}).second.at(57,79).dx &&
              !stream(intermittent,visible,19,{.thinArm=75}).second.at(57,79).dx,
              "lost edge restarted at full strength");
        cropped.joints[11].p={16,82};
        cropped.joints[12].p={164,82};
        FaceRegions border{};border.width=w;border.height=h;border.pixels.resize(w*h);
        applyShape(border,{.thinArm=75},{face},cropped,rgb.data());
        check(!border.at(7,85).dx && !border.at(172,85).dx,"image border mistaken for cropped arm");
    }
    check(!ShapeSettings{0,0,0,101}.valid() && ShapeSettings{-100}.valid() && !ShapeSettings{-101}.valid(),"control bounds");
    {
        using Member=int ShapeSettings::*;
        auto opposite=[&](Member field,const char* message) {
            ShapeSettings s{};
            s.*field=100;
            auto forward=build(s);
            s.*field=-100;
            auto reverse=build(s);
            unsigned changed=0;
            for (unsigned i=0;i<w*h;++i) {
                auto a=forward.pixels[i],b=reverse.pixels[i];
                if (a.dx*b.dx<0 || a.dy*b.dy<0 || a.kind*b.kind<0) ++changed;
            }
            check(changed>=3,message);
        };
        auto original=face;
        face.oval.resize(36);
        for (int k=0;k<36;++k) {
            float angle=k*3.14159265f/18;
            face.oval[k]={90+20*std::sin(angle),32-22*std::cos(angle)};
        }
        face.landmarks.resize(meshPoints,face.nose);
        face.landmarks[61]={84,42};face.landmarks[291]={96,42};
        face.landmarks[105]={81,24};face.landmarks[334]={99,24};
        face.protect={{},{{83,40},{97,40},{97,44},{83,44}}};
        opposite(&ShapeSettings::smallFace,"small face sign");
        opposite(&ShapeSettings::narrow,"narrow face sign");
        opposite(&ShapeSettings::jaw,"jaw sign");
        opposite(&ShapeSettings::cheek,"cheek sign");
        opposite(&ShapeSettings::shortFace,"short face sign");
        opposite(&ShapeSettings::vFace,"V face sign");
        opposite(&ShapeSettings::chin,"chin sign");
        opposite(&ShapeSettings::nose,"nose sign");
        opposite(&ShapeSettings::mouth,"mouth sign");
        opposite(&ShapeSettings::brows,"brows sign");
        opposite(&ShapeSettings::ears,"ears sign");
        opposite(&ShapeSettings::lipstick,"lipstick sign");
        opposite(&ShapeSettings::shadow,"eye shadow sign");
        auto lips=build({.lipstick=100});
        check(lips.at(90,42).kind>0 && !lips.at(90,39).kind,"lip contour ignored");
        auto painted=build({.blush=-100});
        check(painted.at(99,36).kind<0 && !painted.at(90,42).kind,"blush coverage");
        face.gain={1,0,0,.9f};
        face.nose.x=98;
        const auto visible=build({.narrow=80,.jaw=40,.nose=100});
        check(visible.at(70,33).dx<0 && !visible.at(110,33).dx && !visible.at(98,35).dx,
              "partial profile modified the nose or far contour");
        check(build({.narrow=-80}).at(70,33).dx>0,"negative profile narrowing lost");
        face=original;
        opposite(&ShapeSettings::smallHead,"small head sign");
        opposite(&ShapeSettings::slimBody,"slim body sign");
        opposite(&ShapeSettings::waist,"waist sign");
        opposite(&ShapeSettings::thinLeg,"leg sign");
        opposite(&ShapeSettings::legLength,"leg length sign");
        opposite(&ShapeSettings::neck,"neck sign");
        opposite(&ShapeSettings::shoulders,"shoulders sign");
        opposite(&ShapeSettings::bust,"chest sign");
        opposite(&ShapeSettings::hips,"hips sign");
        opposite(&ShapeSettings::pushX,"manual horizontal sign");
        opposite(&ShapeSettings::pushY,"manual vertical sign");
        opposite(&ShapeSettings::expand,"manual expansion sign");
        auto localized=build({.centerX=-45,.radius=-60,.pushX=85});
        check(localized.at(74,96).dx<0 && !localized.at(102,96).dx,"local brush position");
        check(build({.slimBody=100}).at(107,77).dx>build({.waist=100}).at(107,77).dx,
              "body and waist share the same band");
        pose.joints[13]={{61,91},1};
        pose.joints[15]={{61,116},1};
        opposite(&ShapeSettings::thinArm,"arm sign");
        auto whole=build({.globalSkin=1});
        check(whole.at(61,104).skin<0 && whole.at(90,61).skin<0 && whole.at(74,186).skin<0 &&
              whole.at(95,30).skin==.83f && !whole.at(90,35).skin,"whole person skin coverage");
        pose.joints[13]=pose.joints[15]={};
        auto saved=pose.joints[0];
        pose.joints[0].p.x+=55;
        check(!build({.waist=100}).at(108,94).dx,"unrelated face and pose combined");
        pose.joints[0]=saved;
    }
    {
        // A flat shirt can have uniquely textured shoulders even though
        // the nine samples at its centre cannot identify the subject.
        auto fabric=rgb;
        for (int x0:{63,117}) for (int y=59;y<=71;++y) for (int x=x0-6;x<=x0+6;++x)
            std::fill_n(fabric.data()+3*(y*w+x),3,uint8_t((x*37+y*63+x*y)%211));
        auto fit=pose;
        fit.joints[13]={{61,91},1};
        fit.joints[15]={{61,116},1};
        BodyMotion motion;
        PoseRegistration alignment;
        auto arm=[&](unsigned id,bool skipped=false) {
            auto current=fit;
            alignment.align(current,w,h,fabric.data());
            FaceRegions m{{{7,1},id},w,h,std::vector<RegionPixel>(w*h)};
            MotionSample tick{1000+id*1000/60};
            tick.automaticPortrait=true;
            tick.skipped=skipped;
            applyShape(m,{.thinArm=100},{},current,fabric.data(),&motion,tick);
            float peak=0;
            for(const auto& p:m.pixels)peak=std::max(peak,std::abs(p.dx));
            return peak;
        };
        for(unsigned n=1;n<=14;++n)arm(n);
        const auto full=arm(15);
        check(full>.0005f,"arm never reached full gain");
        check(arm(17)>.95f*full && arm(20)>.95f*full,
              "a short detector timeout reset the gain of a re-identified arm");
        check(!arm(22,true),"a skipped presentation inherited a pose after a detector timeout");
        for(unsigned n=23;n<=37;++n)arm(n);
        fabric=rgb;
        check(!arm(39),"flat replacement inherited the previous body gain");
    }
    {
        PoseRegistration registration;
        auto image=rgb;
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            const auto light=static_cast<unsigned char>((x*37+y*63+x*y)%211);
            std::fill_n(image.data()+3*(y*w+x),3,light);
        }
        auto measured=pose;
        registration.align(measured,w,h,image.data());
        auto next=pose;
        next.joints[7].p.x+=1.6f;
        next.joints[0].p.y-=1.2f;
        registration.align(next,w,h,image.data());
        check(next.joints[7].p.x==pose.joints[7].p.x && next.joints[0].p.y==pose.joints[0].p.y,
              "static head inherited detector jitter");
        for (unsigned y=0;y<h;++y)
            std::rotate(image.begin()+3*w*y,image.begin()+3*(w*y+w-3),image.begin()+3*w*(y+1));
        next=pose;
        for (auto& j:next.joints) j.p.x+=3;
        next.joints[7].p.x-=1.4f;
        next.joints[8]={};
        registration.align(next,w,h,image.data());
        check(next.joints[7].p.x==pose.joints[7].p.x+3 && !next.joints[8].confidence,
              "motion registration lagged or revived a hidden ear");
        next.joints[7].p.x+=1;
        registration.align(next,w,h,rgb.data());
        check(next.joints[7].p.x==pose.joints[7].p.x+4,"replacement image reused a pose");
    }
    {
        auto fit=pose;
        auto colors=rgb;
        fit.joints[15]={{58,113},1};
        fit.joints[17]={{49,113},1};
        fit.joints[19]={{46,112},1};
        fit.joints[21]={{53,111},1};
        fit.joints[29]={{76,215},1};
        fit.joints[31]={{55,216},1};
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            if (fit.mask[y*w+x] || (x>=43 && x<57 && y>=110 && y<=115) ||
                (x>=52 && x<57 && y>=214 && y<=217) || (x<42 && x>=36 && y==113)) continue;
            auto c=colors.data()+3*(y*w+x);
            c[0]=116;c[1]=174;c[2]=225;
        }
        auto hidden=fit;
        hidden.joints[15]={};
        refineSilhouette(hidden,w,h,colors.data());
        check(!hidden.mask[113*w+46],"unverified hand grew from a missing wrist");
        refineSilhouette(fit,w,h,colors.data());
        check(fit.mask[113*w+46]>.55f && fit.mask[216*w+55]>.55f,"fingers and toes cut off");
        check(fit.mask[113*w+40]<.5f && fit.mask[108*w+50]<.5f,"hand extended through background");
        BodyGrid grid{};
        check(grid.capture(fit,w,h) && grid.has(19) && grid.has(31),"distal joints dropped");
        bool hand=false,foot=false;
        grid.anatomy(w,h,[&](Point a,Point b) {
            if (std::min(a.x,b.x)<52 && a.y<120) hand=true;
            if (std::min(a.x,b.x)<58 && a.y>200) foot=true;
            return true;
        });
        check(hand && foot,"mesh stopped at the wrist or ankle");
    }
    auto compact=build({100});
    check(compact.at(105,33).dx>0 && compact.at(74,33).dx<0 && !compact.at(90,65).dy,"small face");
    auto head=build({0,100});
    check(head.at(107,32).dx>0 && head.at(90,20).dy<0 && !head.at(105,100).dx,"head");
    {
        // A small but detected face can be below the facial warp threshold.
        // Use only independent pose support on this same head.
        auto tiny=face;
        tiny.leftEye.x=84;tiny.rightEye.x=96;tiny.gain.jaw=0;
        auto point=[&](Face f,Pose p) {
            FaceRegions map{};map.width=w;map.height=h;map.pixels.resize(w*h);
            applyShape(map,{.smallHead=100},{f},p,rgb.data());
            check(!map.at(110,60).dx && !map.at(110,60).dy,"tiny face moved a shoulder");
            return map.at(103,32).dx;
        };
        const float distant=point(tiny,pose);
        check(distant>0,"small face vetoed a verified pose head");
        for (float span:{13.1f,14.f,15.f,16.5f,18.f,19.f,20.f}) {
            auto approaching=tiny;
            approaching.leftEye.x=90-.5f*span;
            approaching.rightEye.x=90+.5f*span;
            const float t=(span-13.f)/7.f;
            approaching.gain.jaw=t*t*(3-2*t);
            float dx=point(approaching,pose);
            check(dx>.85f*distant && dx<1.15f*distant,"head size jumped during approach");
        }
        auto hidden=pose;
        hidden.joints[0]={};
        check(!point(tiny,hidden),"missing nose still enabled pose head");
        tiny.nose.x+=40;
        check(!point(tiny,pose),"pose head transferred to a different face");
        auto covered=face;covered.gain.jaw=0;
        check(!point(covered,pose),"normal face protection bypassed");
        covered.slim=SlimFit{{18,0},{-20,10},{20,10}};
        covered.gain.cheeks[1]=1;
        auto forehead=[&]() {
            FaceRegions map{{{1,1},1},w,h,std::vector<RegionPixel>(w*h)};
            applyShape(map,{.smallHead=100},{covered},pose,rgb.data());
            check(!map.at(74,38).dx && !map.at(78,62).dy,"hidden cheek or shoulder moved");
            return map.at(100,18).dx;
        };
        check(forehead()>.001f,"measured upper head followed a shadow at one jaw");
        covered.limits.eyes=0;
        check(!forehead(),"unverified upper head survived");
    }
    // A tapered neck below a long face used to anchor the tip of
    // the chin while the lower lip moved upwards at full strength.
    for(int value:{-100,100}) {
        auto tall=face;
        tall.oval.resize(ovalIds.size());
        for(unsigned i=0;i<tall.oval.size();++i){
            float a=i*6.2831853f/tall.oval.size();
            tall.oval[i]={90+20*std::sin(a),36-26*std::cos(a)};
        }
        auto lowered=pose;
        lowered.joints[11].p.y=lowered.joints[12].p.y=92;
        auto render=[&](Face f){
            FaceRegions m{{{1,1},1},w,h,std::vector<RegionPixel>(w*h)};
            applyShape(m,{.smallHead=value},{f},lowered,rgb.data());
            return m;
        };
        auto m=render(tall);
        auto dy=[&](int y){return m.at(90,y).dy*h*(value/100);};
        check(dy(51)>2.f && dy(61)>.66f*dy(51),"small head stopped before the chin");
        check(!dy(72) && !dy(92) && !m.at(110,77).dx,"chin correction leaked into neck or shoulders");
        tall.oval[18].y+=12;
        check(std::abs(render(tall).at(90,61).dy-m.at(90,61).dy)*h<.36f,
              "one bad chin vertex dragged the neck");
    }
    // A short run of noisy mesh vertices must not resize the entire
    // head. A consistent change across the contour should still respond.
    for (int value:{-90,90}) for (bool headOnly:{true,false}) {
        auto dense=face;
        dense.oval.resize(ovalIds.size());
        for (unsigned i=0;i<ovalIds.size();++i) {
            float t=i*6.2831853f/ovalIds.size();
            dense.oval[i]={90+20*std::sin(t),32-22*std::cos(t)};
        }
        auto displacement=[&](Face f) {
            FaceRegions map{};map.width=w;map.height=h;map.pixels.resize(w*h);
            ShapeSettings s=headOnly?ShapeSettings{.smallHead=value}:ShapeSettings{.smallFace=value};
            applyShape(map,s,{f},pose,rgb.data());
            return map.at(headOnly?119:112,33).dx;
        };
        float ref=displacement(dense);
        auto wider=dense;
        for (int i:{9,10}) dense.oval[i].x+=4.f;
        for (auto& p:wider.oval) p.x=90+(p.x-90)*1.2f;
        check(ref*value>0 && std::abs(displacement(dense)-ref)<std::abs(ref)*.025f,
              "two noisy cheek vertices resized an entire face");
        check(std::abs(displacement(wider)-ref)>std::abs(ref)*.035f,
              "reliable change in face width was ignored");
    }
    // The shoulder plane and its upper edge must stay fixed, even when
    // the old radial head falloff reaches into the trapezius.
    for (int strength:{-100,100}) for (bool withFace:{false,true}) {
        FaceRegions map{};map.width=w;map.height=h;map.pixels.resize(w*h);
        applyShape(map,{.smallHead=strength},withFace?std::vector<Face>{face}:std::vector<Face>{},pose,rgb.data());
        check(map.at(103,32).dx*strength>0,"missing signed head warp");
        for (unsigned y=54;y<=74;++y) for (unsigned x=51;x<129;++x)
            check(!map.at(x,y).dx && !map.at(x,y).dy,"head dragged the shoulder line");
    }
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
        auto cropped=pose;
        cropped.joints[23].confidence=cropped.joints[24].confidence=0;
        check(grid.capture(cropped,w,h) && grid.has(11) && !grid.has(23),"upper body mesh lost");
        check(!grid.capture({},w,h) && !grid.covers(108,94,w,h) && !grid.has(11),"stale body mesh");
    }
    check(waist.at(108,94).dx>0 && waist.at(72,94).dx<0 && !waist.at(78,32).dx,"waist");
    {
        // A slope cap still permits a pointed peak where two ramps meet.
        auto bent=pose;
        bent.joints[25].p={39,141};
        bent.joints[27].p={38,214};
        for(unsigned y=125;y<217;++y)
            for(unsigned x=29;x<74;++x)
                if (x<50 || y<151) bent.mask[y*w+x]=1;
        for(int value:{-100,100}) {
            auto shoulders=build({.shoulders=value});
            check(std::abs(shoulders.at(95,60).dx)*w<.1f &&
                  std::abs(shoulders.at(111,65).dx)*w>1.f,"shoulder width pulled the throat");
            auto neck=build({.neck=value});
            check(std::abs(neck.at(118,64).dy)<.35f*std::abs(neck.at(90,64).dy) &&
                  std::abs(neck.at(90,64).dy)*h>1.f,"neck length pulled the sleeve");
            FaceRegions m{{{1,1},1},w,h,std::vector<RegionPixel>(w*h)};
            ShapeSettings mixed{.thinLeg=value,.legLength=value,.neck=value,.shoulders=value};
            check(applyShape(m,mixed,{},bent,rgb.data())==ShapeStatus::Applied,"bent leg fit");
            auto inspect=[&](int l,int t,int r,int b) {
                float bend=0,peak=0;
                for(int y=t;y<b;++y) for(int x=l;x<r;++x) {
                    const auto i=y*w+x;
                    const auto& p=m.pixels[i];
                    peak=std::max({peak,std::abs(p.dx)*w,std::abs(p.dy)*h});
                    for (unsigned step:{1u,w}) {
                        auto& a=m.pixels[i-step];
                        auto& c=m.pixels[i+step];
                        bend=std::max({bend,std::abs(a.dx+c.dx-2*p.dx)*w,std::abs(a.dy+c.dy-2*p.dy)*h});
                    }
                }
                check(peak>1.f,"combined warp lost strength");
                return bend;
            };
            check(inspect(50,44,130,85)<.52f,"angular shoulder and neck warp");
            check(inspect(22,121,62,164)<.52f,"angular knee warp");
        }
    }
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
        auto gap=stable,confirmed=stable,cut=stable,uniform=stable;
        check(waistAt(stable,shifted,9)>0,"fabric edges triggered a false cut");
        check(!waistAt(gap,shifted,9,true),"ambiguous texture crossed an observation gap");
        shifted.verified=true;
        check(waistAt(confirmed,shifted,9,true)>0,"one late draw restarted verified body strength");
        std::fill(shirt.begin(),shirt.end(),uint8_t(230));
        check(!waistAt(cut,shifted,9),"new subject inherited the previous waist gain");
        std::fill(shirt.begin(),shirt.end(),uint8_t(122));
        check(!waistAt(uniform,shifted,9),"uniform same-mean replacement retained waist gain");
        // Coarser stripes move together across both the point probe
        // and its five-pixel neighborhood. The garment is unchanged.
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
            std::fill_n(shirt.data()+3*(y*w+x),3,uint8_t((x/3%2?181:43)+y/4));
        BodyMotion moving{};
        for (unsigned i=1;i<=8;++i) waistAt(moving,pose,i);
        auto drift=pose;
        for (auto& j:drift.joints) if (j.confidence) j.p.x+=3;
        auto interrupted=moving,turn=moving,cutPose=moving;
        check(waistAt(moving,drift,9)>0,"striped shirt reset waist strength");
        check(!waistAt(interrupted,drift,9,true),"coarse color crossed a skipped frame");
        for (int hip:{23,24}) drift.joints[hip].p.x+=7;
        check(waistAt(turn,drift,9)>0,"ordinary torso turn reset a verified striped shirt");
        for (int hip:{23,24}) drift.joints[hip].p.x+=7;
        check(!waistAt(cutPose,drift,9),"coarse color hid a discontinuous skeleton");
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
    {
        auto saved=history;
        auto serial=frame;
        // A small hip-width correction is independent of the shoulder
        // center and must not attenuate both sides of a confirmed torso.
        pose.joints[23].p.x-=1.25f;pose.joints[24].p.x+=1.25f;
        const auto corrected=sample({216});
        check(corrected.at(108,90).dx>.97f*full.at(108,90).dx,"hip-width noise pulsed the waist");
        pose.joints[23].p.x+=1.25f;pose.joints[24].p.x-=1.25f;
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
