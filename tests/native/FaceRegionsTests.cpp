#include "FaceRegions.h"
#include "Body.h"
#include "Retouch.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace pottrace::beauty;
namespace {
void check(bool good, const char* reason) {
    if (!good) throw std::runtime_error(reason);
}
constexpr unsigned w=260, h=144;
constexpr Target scene{1, 1};
Face face(float offset=0) {
    Face f{};
    f.oval = {{12,20},{65,6},{118,20},{112,100},{65,132},{18,100}};
    f.leftEye = {44,52}; f.rightEye = {86,52}; f.nose = {65,74};
    f.leftJaw = {28,87}; f.rightJaw = {102,87};
    f.protect = {{{32,40},{55,40},{55,58},{32,58}},
                 {{75,40},{98,40},{98,58},{75,58}},
                 {{47,85},{83,85},{83,97},{47,97}}};
    for (auto& p : f.oval) p.x+=offset;
    for (auto& poly : f.protect) for (auto& p : poly) p.x+=offset;
    for (auto p : {&f.leftEye,&f.rightEye,&f.leftJaw,&f.rightJaw,&f.nose}) p->x+=offset;
    return f;
}
Segmentation skin() {
    Segmentation m{w,h,std::vector<float>(w*h, .99f),std::vector<float>(w*h, .01f)};
    m.face[73*w+50] = 0; // accessory inside the face
    for (unsigned y=120;y<h;++y) for (unsigned x=180;x<240;++x) {
        m.body[y*w+x] = .96f;
        m.face[y*w+x] = .01f;
    }
    return m;
}
Face transform(float scale,float angle) {
    auto f=face();
    auto move=[&](Point& p) {
        const float x=p.x-65, y=p.y-52;
        p={130+scale*(x*std::cos(angle)-y*std::sin(angle)),
           62+scale*(x*std::sin(angle)+y*std::cos(angle))};
    };
    for (auto& p:f.oval) move(p);
    for (auto& poly:f.protect) for (auto& p:poly) move(p);
    for (auto p:{&f.leftEye,&f.rightEye,&f.nose,&f.leftJaw,&f.rightJaw}) move(*p);
    return f;
}

// The detector ends eight pixels short of a visible, rotated chin. Model
// landmarks and skin processing must converge on the same silhouette.
void checkJaw(float angle) {
    constexpr float radius=46;
    const Point u{std::cos(angle),std::sin(angle)},v{-u.y,u.x};
    auto location=[&](float x,float y) {return Point{130+x*u.x+y*v.x,72+x*u.y+y*v.y};};
    Face sample=transform(.85f,angle);
    sample.oval.clear();
    sample.landmarks.assign(meshPoints,location(0,0));
    for (int i=0;i<36;++i) {
        float a=i*3.14159265f/18;
        auto point=location(radius*std::sin(a),-radius*std::cos(a));
        sample.oval.push_back(point);
    }
    sample.landmarks[152]=sample.oval[18];
    std::vector<unsigned char> pixels(3*w*h);
    auto paint=[&](float extent,bool interrupted=false) {
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            float r=std::hypot(x+.5f-130,y+.5f-72);
            bool skinPixel=r<extent && !(interrupted && r>=48 && r<51);
            unsigned i=3*(y*w+x);
            pixels[i]=skinPixel?162:34;
            pixels[i+1]=skinPixel?112:25;
            pixels[i+2]=skinPixel?108:23;
        }
    };
    FaceTracker tracker;
    auto fit=[&](unsigned frame,bool show=true) {
        std::vector<Face> faces{sample};
        if (!show) faces[0].landmarks.clear();
        tracker.match({scene,frame},w,h,pixels,faces);
        return faces.front();
    };
    auto depth=[&](Point p){return (p.x-130)*v.x+(p.y-72)*v.y;};
    paint(54);
    auto f=fit(1);
    check(depth(f.oval[18])>52 && depth(f.oval[18])<=54.5f,"visible chin outside mesh");
    check(depth(f.landmarks[152])==depth(f.oval[18]),"chin hit point disagrees with mask");
    check(depth(f.oval[0])==depth(sample.oval[0]),"jaw refinement moved forehead");
    auto regions=RegionBuilder{}.build({scene,1},localSkin(w,h,pixels,{f}),{f});
    auto inside=location(0,49),outside=location(0,55);
    check(regions.at(unsigned(inside.x),unsigned(inside.y)).skin>.15f &&
          !regions.at(unsigned(outside.x),unsigned(outside.y)).skin,"chin skin or background");
    check(std::abs(depth(fit(2,false).oval[18])-depth(f.oval[18]))<.01f,"mesh toggle changed jaw");
    paint(200);
    check(depth(fit(3).oval[18])<46.1f,"continued onto a skin-colored neck");
    paint(54,true);
    check(depth(fit(4).oval[18])<49,"crossed a foreground obstruction");
    paint(46);
    check(depth(fit(5).oval[18])<46.5f,"already aligned contour expanded");

    // A shaded chin against the neck. Each individual step is below the
    // hard-edge threshold. The visible boundary moves while the model lags.
    auto shade=[&](float boundary) {
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            float r=std::hypot(x+.5f-130,y+.5f-72);
            int value=int(60+32*std::clamp(.5f+(boundary-r)*.25f,0.f,1.f));
            auto p=&pixels[3*(y*w+x)];
            p[0]=static_cast<unsigned char>(value+23);
            p[1]=p[2]=static_cast<unsigned char>(value);
        }
    };
    for (int frame=6;frame<=9;++frame) {
        float boundary=frame==9?47.5f:41.f+frame;
        shade(boundary);
        auto result=fit(frame);
        check(std::abs(depth(result.oval[18])-boundary)<1.1f,"missed a soft moving chin edge");
    }
    // A continuous lighting ramp with no localized edge is not a new jaw.
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        float r=std::hypot(x+.5f-130,y+.5f-72);
        auto p=&pixels[3*(y*w+x)];
        p[1]=p[2]=static_cast<unsigned char>(std::clamp(95+6*(46-r),40.f,180.f));
        p[0]=p[1]+20;
    }
    check(std::abs(depth(fit(10).oval[18])-radius)<.01f,"lighting gradient displaced chin");

    // Only one lower cheek is hidden by a dark lock. The outer row must
    // not pass through the inner row of the mesh when the fit contracts.
    auto side=[&](Point p){return (p.x-130)*u.x+(p.y-72)*u.y;};
    sample.landmarks[123]=location(-42,0);
    sample.landmarks[61]=location(-17,12);
    sample.protect={{location(-25,-13),location(-10,-15),location(-12,-7)},
                    {location(25,-13),location(10,-15),location(12,-7)},
                    {sample.landmarks[61],location(0,10),location(16,13)}};
    paint(radius);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        if (side({x+.5f,y+.5f})>=-36.f) continue;
        auto p=&pixels[3*(y*w+x)];
        p[0]=35; p[1]=26; p[2]=25;
    }
    tracker.reset();
    auto contracted=fit(11);
    check(std::abs(side(contracted.oval[26])+36)<2,"jaw remained over hair");
    check(side(contracted.landmarks[123])>side(contracted.oval[27]) &&
          side(contracted.landmarks[123])<-28,"inner cheek folded through jaw");
    check(std::abs(side(contracted.oval[10])-side(sample.oval[10]))<.8f &&
          std::abs(side(contracted.landmarks[61])+17)<.01f,"cheek correction moved opposite jaw or lip");
    check(std::abs(side(fit(12,false).oval[26])-side(contracted.oval[26]))<.1f,
          "hidden mesh changed inward fitting");
    // Remove two adjacent bundles on the same side. Use a new tracker
    // so the only support comes from the current image, not held offsets.
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        Point p{x+.5f,y+.5f};
        if (side(p)>-18 || depth(p)<-side(p)*.08f || depth(p)>-side(p)*.46f) continue;
        auto q=&pixels[3*(y*w+x)];
        q[0]=q[1]=q[2]=42;
    }
    tracker.reset();
    auto bridged=fit(13);
    check(std::abs(side(bridged.oval[25])+36)<3 && std::abs(side(bridged.oval[26])+36)<3,
          "two weak samples caused a jump across the lock");
    paint(200);
    check(std::abs(side(fit(14).oval[26])-side(sample.oval[26]))<.01f,"carried vanished hair onto cheek");
}

void checkProfile(float angle,float sign) {
    const Point u{std::cos(angle),std::sin(angle)},v{-u.y,u.x};
    auto location=[&](float x,float y) {return Point{130+sign*x*u.x+y*v.x,72+sign*x*u.y+y*v.y};};
    auto side=[&](Point p){return sign*((p.x-130)*u.x+(p.y-72)*u.y);};
    auto depth=[&](Point p){return (p.x-130)*v.x+(p.y-72)*v.y;};
    Face sample{};
    sample.leftEye=location(sign>0?-3.f:25.f,-18);
    sample.rightEye=location(sign>0?25.f:-3.f,-18);
    sample.nose=location(31,-3);
    sample.leftJaw=location(-26*sign,12);
    sample.rightJaw=location(26*sign,12);
    sample.protect={{location(-12,-22),location(28,-20),location(-6,-13)},
                    {location(7,11),location(33,12),location(24,20)},
                    {location(24,-4),sample.nose,location(25,1)}};
    sample.landmarks.assign(meshPoints,sample.nose);
    sample.landmarks[291]=sample.protect[1][1];
    // These can project onto the same pixel. Only the inner cheek row
    // belongs to the moving silhouette, not the inside of the smile.
    const int inner=sign>0?401:177;
    sample.landmarks[13]=sample.landmarks[inner]=location(27,1);
    for (unsigned i=0;i<36;++i) {
        float a=i*3.14159265f/18;
        float x=sign*std::sin(a);
        // On a turned head the projected far jaw can lie behind the lip.
        auto p=location(x*(x>0?28.f:45.f),-45*std::cos(a));
        sample.oval.push_back(p);
        sample.landmarks[ovalIds[i]]=p;
    }
    std::vector<unsigned char> rgb(w*h*3);
    auto paint=[&](bool boundary,bool crease,int shadow=78) {
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            Point p{x+.5f,y+.5f};
            float r=std::hypot(side(p)/45,depth(p)/55);
            int value=110;
            if (boundary && r>=1) value=crease?(r<1.06f?shadow:107):25;
            auto q=&rgb[(y*w+x)*3];
            q[0]=static_cast<unsigned char>(value+30);
            q[1]=q[2]=static_cast<unsigned char>(value);
        }
    };
    auto farSide=sign>0?9:27;
    JawOffsets offsets{};
    auto fit=[&](bool mesh=true) {
        Face f=sample;
        if (!mesh) f.landmarks.clear();
        refineJaw(f,w,h,rgb,28,offsets);
        return f;
    };
    paint(true,false);
    auto f=fit();
    check(std::abs(side(f.oval[farSide])-45)<2.5f,"foreshortened cheek behind mouth");
    check(std::abs(depth(f.oval[18])-55)<2.5f,"foreshortened chin ended early");
    check(std::abs(side(f.landmarks[291])-33)<.01f && std::abs(side(f.landmarks[1])-31)<.01f,
          "profile dragged lip or nose");
    check(std::abs(side(f.landmarks[13])-27)<.01f && side(f.landmarks[inner])>30 &&
          side(f.landmarks[inner])<side(f.oval[farSide]),"profile projected cheek dragged inner mouth");
    check(side(f.landmarks[ovalIds[farSide]])==side(f.oval[farSide]) &&
          std::abs(side(fit(false).oval[farSide])-side(f.oval[farSide]))<.15f,"mesh and profile mask diverged");
    // In a steep profile, the forehead and chin can both project
    // farther towards the nose than the model's far cheek.
    auto original=sample.oval;
    sample.oval[0]=location(30,-45);
    sample.oval[18]=location(30,45);
    offsets={};
    check(std::abs(side(fit().oval[farSide])-45)<2.5f,"projected face midpoint hid far cheek");
    sample.oval=original;
    offsets={};
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        float s=side({x+.5f,y+.5f});
        if (s>=34 && s<=40) std::fill_n(&rgb[(w*y+x)*3],3,static_cast<unsigned char>(19));
    }
    check(side(fit().oval[farSide])<=35,"far contour crossed a dark occluder");
    paint(true,false);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        Point p{x+.5f,y+.5f};
        if (side(p)>37 && std::hypot(side(p)/45,depth(p)/55)<1)
            std::fill_n(&rgb[(w*y+x)*3],3,static_cast<unsigned char>(151));
    }
    offsets={};
    check(std::abs(side(fit().oval[farSide])-45)<2.5f,"highlight erased the far cheek");
    paint(true,true);
    check(std::abs(depth(fit().oval[18])-55)<2.5f,"missed the chin crease against the neck");
    auto follow=[&]() {
        Face f=sample;
        f.motion=Point{.5f,0};
        refineJaw(f,w,h,rgb,28,offsets,true);
        return f;
    };
    paint(true,true,98);
    check(depth(follow().oval[18])>51,"small exposure change dropped a confirmed chin");
    paint(false,false);
    auto flat=follow();
    check(std::abs(depth(flat.oval[18])-45)<.01f && std::abs(side(flat.oval[farSide])-28)<.01f,
          "extrapolated a profile into uniform skin");
}

void checkCheekContour() {
    auto f=face(65);
    f.oval.clear();
    for (unsigned k=0;k<ovalIds.size();++k) {
        float t=k*3.14159265f/18;
        f.oval.push_back({130+46*std::sin(t),67-61*std::cos(t)});
    }
    auto masks=skin();
    masks.skin.assign(w*h,.99f);
    // A few alternating non-skin pixels at the cheek near the ear must
    // not imprint teeth on the shape field when the face is contracted.
    for (unsigned y=72;y<=96;y+=2) {
        masks.skin[y*w+167]=masks.skin[y*w+93]=0;
        masks.face[y*w+169]=masks.face[y*w+91]=0;
    }
    auto raw=RegionBuilder{}.build({scene,1},masks,{f});
    check(!raw.at(167,82).skin && !raw.at(169,82).skin && !raw.at(188,82).skin,
          "cheek warp leaked into the colour mask");
    // Ear lobes at ~0.7 eye spans must transition gradually into the
    // jaw. Preserve the peak lower down, on both sides of the mouth.
    for(int side:{-1,1}){
        const float upper=side*raw.at(130+side*45,82).dx*w;
        const float lower=side*raw.at(130+side*34,106).dx*w;
        check(lower>3.85f && upper>1 && upper<.58f*lower,"ear lobe pinched above lower jaw");
        check(std::abs(raw.at(130+side*45,63).dx)*w<.12f,"slimming pulled glasses");
    }
    check(!raw.at(130,90).dx && !raw.at(211,82).dx,"slim moved the mouth or distant background");
    auto shortJaw=f;
    for(auto& v:shortJaw.oval)if(v.y>84)v.y=84+(v.y-84)*.63f;
    auto shortField=RegionBuilder{}.build({scene,1},masks,{shortJaw});
    check(std::abs(shortField.at(164,116).dx)*w<.02f &&
          raw.at(164,116).dx*w>1.f,"slim ignored the measured chin and pinched the neck");
    std::vector<unsigned char> rgb(3*w*h,128);
    for (int sign:{-1,1}) {
        auto m=raw;
        for (auto& a:m.pixels) {
            float gain=a.kind<0?0.f:float(sign);
            a.dx*=gain; a.dy*=gain; a.kind=0;
        }
        applyShape(m,{.smallFace=100*sign},{f},{},rgb.data());
        float peak=0;
        for (int side:{-1,1}) for (unsigned y=70;y<=97;++y) for(int u=35;u<=52;++u) {
            unsigned x=130+u*side;
            auto p=m.at(x,y);
            float change=w*std::abs(m.at(x,y-1).dx-2*p.dx+m.at(x,y+1).dx);
            peak=std::max(peak,change);
        }
        check(peak<.21f,"skin notch created a spike in combined cheek displacement");
    }
    f.gain.jaw=0;
    auto hidden=RegionBuilder{}.build({scene,1},masks,{f});
    check(!hidden.at(175,82).dx,"unconfirmed cheek must remain still");
}

void checkMotion() {
    // A translated texture with a noisy fit, followed by a real expression
    // change. The moving image is the reference, not the previous screen x.
    FaceTracker tracker;
    RegionBuilder builder;
    auto observe=[&](unsigned frame,float pan,float error,bool expression=false,bool profile=false,bool mesh=true) {
        std::vector<unsigned char> rgb(3*w*h);
        for (int y=0;y<int(h);++y) for (int x=0;x<int(w);++x) {
            int v=100+int(15*std::sin(.44*(x-pan)+.2*y)+13*std::sin(.51*y-.17*(x-pan)));
            if (profile && expression && y>=85 && y<=105 && x-pan>=47 && x-pan<=83) v+=35;
            for (int c=0;c<3;++c) rgb[(y*w+x)*3+c]=static_cast<unsigned char>(v+c);
        }
        auto f=face(float(pan)+error);
        if (profile) {
            f.nose.x+=26;
            f.oval[4].y+=error;
        }
        f.landmarks.assign(meshPoints,f.nose);
        f.landmarks[152]=f.oval[4];
        f.landmarks[17]=f.protect[2][2];
        if (expression) f.landmarks[17].y=f.protect[2][2].y+=8;
        if (!mesh) f.landmarks.clear();
        std::vector<Face> now{f};
        tracker.match({scene,frame},w,h,rgb,now);
        auto& result=now.front();
        check(!mesh || (result.landmarks[152].x==result.oval[4].x &&
              result.landmarks[17].y==result.protect[2][2].y),"stabilized mesh disagreed with mask");
        auto map=builder.build({scene,frame},skin(),now);
        if (frame==2) check(map.at(48+unsigned(pan),52).kind<0,"confirmed pan disabled eye adjustment");
        return result;
    };
    auto first=observe(1,0,0);
    auto moved=observe(2,8,1.4f);
    check(first.track==moved.track && std::abs(moved.nose.x-73)<.25f,
          "detector jitter followed a confirmed pan");
    auto changed=observe(3,10,-1,true);
    check(changed.landmarks[17].y>104.5f,"expression was held by old landmarks");
    auto gap=observe(5,10,-1);
    check(gap.track!=changed.track && gap.nose.x==74,"tracked geometry crossed frame gap");

    tracker.reset();
    auto profile=observe(6,0,0,false,true);
    auto pan=observe(7,3,8,false,true);
    check(profile.track==pan.track && pan.nose.x==102 && pan.oval[4].y==140,
          "rigid translation overrode raw profile landmarks despite excessive residual");
    auto smile=observe(8,5,0,true,true);
    check(smile.track==profile.track && smile.landmarks[17].y>104.5f,
          "rigid profile fit suppressed a new expression");
    auto later=observe(10,6,6,false,true);
    check(later.track!=profile.track && later.oval[4].y==138,"rigid profile crossed a frame gap");
    auto hidden=observe(11,7,0,false,true,false);
    auto shown=observe(12,8,1,false,true);
    check(hidden.track==shown.track && shown.landmarks[152].y==shown.oval[4].y,
          "enabling profile mesh reused a partial fit");
    tracker.reset();
    observe(13,0,0,false,true);
    for (unsigned i=1;i<=6;++i) {
        auto slow=observe(13+i,.5f*i,i%2?2.f:0.f,false,true);
        check(slow.motion && std::abs(slow.motion->x-.5f)<.2f && std::abs(slow.motion->y)<.2f,
              "half-pixel profile motion snapped to an integer");
    }
}

void checkUnverifiedTranslation() {
    RegionBuilder builder;
    builder.build({scene,1},skin(),{face()});
    auto shifted=builder.build({scene,2},skin(),{face(3)});
    auto fresh=RegionBuilder{}.build({scene,2},skin(),{face(3)});
    check(shifted.at(51,52).dx==fresh.at(51,52).dx && shifted.at(31,87).dx==fresh.at(31,87).dx,
          "unverified positions blended a second time in the region builder");
}

void checkSceneEdge() {
    FaceTracker tracker;
    std::vector<unsigned char> pixels(w*h*3,68);
    auto detect=[&](unsigned n) {
        std::vector<Face> faces{face()};
        tracker.match({scene,n},w,h,pixels,faces);
        return faces.front().track;
    };
    auto id=detect(1);
    // Two bright slivers on the far side move through the old sampling
    // columns. The actual face and almost all of the image stay fixed.
    for(int x:{146,178})for(int y=0;y<int(h);++y)
        std::fill_n(pixels.begin()+3*(y*w+x),6,uint8_t(240));
    check(detect(2)==id,"thin moving background edges caused a scene reset");
    for(int y=0;y<int(h);++y)
        std::fill_n(pixels.begin()+3*(y*w+130),3*(w-130),uint8_t(220));
    check(detect(3)!=id,"genuine shot change retained the old face track");
}

void checkClosingFaces() {
    FaceTracker tracker;
    RegionBuilder builder;
    unsigned frame=0;
    std::vector<unsigned char> pixels(w*h*3);
    for(unsigned i=0;i<w*h;++i){
        pixels[3*i]=164; pixels[3*i+1]=115; pixels[3*i+2]=90;
    }
    auto pair=[&](int distance,bool reverse=false){
        std::vector<Face> faces{face(),face(float(distance))};
        if(reverse)std::reverse(faces.begin(),faces.end());
        FrameKey key{scene,++frame};
        auto mask=tracker.analyze(key,w,h,pixels,faces,{frame*33u});
        auto built=builder.build(key,mask,faces);
        tracker.keep(built.tracks);
        return faces;
    };
    for(int n=0;n<8;++n)pair(130);
    auto steady=pair(130);
    check(steady[0].gain.jaw>.95f && steady[1].gain.jaw>.95f,"separate faces lost strength");
    pair(125);
    pair(120);
    auto approaching=pair(115,true);
    check(approaching[1].track==steady[0].track && approaching[1].gain.jaw>.1f && approaching[1].gain.jaw<.85f,
          "adjacent contours remain at full strength until they overlap");
    pair(110);
    auto closer=pair(105);
    check(closer[0].gain.jaw<approaching[1].gain.jaw && closer[1].gain.eyes<approaching[0].gain.eyes,
          "crossing motion should attenuate both affected contours");
    auto overlap=pair(99);
    check(overlap[0].gain.jaw==0 && overlap[1].gain.eyes==0,"ambiguous shape still active");
    auto separate=pair(125);
    check(separate[0].gain.jaw==0 && separate[1].gain.jaw==0,"overlap inherited pre-crossing gains");
}

void checkRegionalMotion() {
    FaceTracker tracker;
    RegionBuilder builder;
    uint64_t frame=0;
    std::vector<unsigned char> rgb(w*h*3);
    auto sample=[&](MotionSample time,int pan=0,int jaw=0,bool covered=false,bool gray=false,float eyeDrift=0) {
        for (int y=0;y<int(h);++y) for (int x=0;x<int(w);++x) {
            int value=114+int(15*std::sin(.44*(x-pan)+.2*y)+13*std::sin(.51*y-.17*(x-pan)));
            auto c=&rgb[3*(y*w+x)];
            c[0]=static_cast<unsigned char>(value+48);
            c[1]=static_cast<unsigned char>(value);
            c[2]=static_cast<unsigned char>(value-16);
            if (gray) c[0]=c[2]=c[1];
            if (covered && x>25 && x<60 && y>34 && y<68) std::fill_n(c,3,static_cast<unsigned char>(0));
        }
        auto original=face(float(pan));
        original.leftJaw.x+=jaw;
        original.leftEye.x+=eyeDrift;
        original.rightEye.x-=eyeDrift;
        original.landmarks.assign(meshPoints,original.leftJaw);
        std::vector<Face> faces{original};
        FrameKey key{scene,++frame};
        auto masks=tracker.analyze(key,w,h,rgb,faces,time);
        auto map=builder.build(key,masks,faces);
        map.pausedFaces=faces;
        tracker.keep(map.tracks);
        return map;
    };
    // The face can pan rapidly while a silhouette ray alternates between
    // two edges. Filter only local distances, never the absolute position.
    {
        SlimFit old{{40,0},{-43,26},{43,26}};
        SlimFit noisy{{42,0},{-48,26},{43,26}};
        noisy.follow(old,17);
        check(noisy.across.x<40.6f && noisy.left.x>-44.5f && noisy.right.x==43,
              "one unstable cheek resized the entire slimming band");
        SlimFit turned{{40,0},{-58,26},{43,26}};
        turned.follow(old,17);
        check(turned.left.x==-58,"a large change in visible contour inherited the old cheek");
        SlimFit zoom{{53,0},{-49,26},{52,28}};
        zoom.follow(old,17);
        check(zoom.across.x==53 && zoom.left.x==-49,"a zoom inherited the previous face scale");
    }
    // In ordinary playback a new, fully measured face supplies its own
    // first-frame deformation. The old shot must contribute no landmarks.
    {
        auto first=sample({100});
        auto before=tracker;
        MotionSample cut{117};
        cut.automaticPortrait=true;
        auto other=rgb;
        for(auto& c:other)c+=48;
        auto analyze=[&](bool direct, bool cover, bool skip=false){
            auto next=before;
            auto image=other;
            if(cover)for(int y=30;y<65;++y)for(int x=20;x<60;++x)
                std::fill_n(&image[3*(y*w+x)],3,static_cast<unsigned char>(0));
            auto fresh=face(2);
            fresh.landmarks.assign(meshPoints,fresh.leftJaw);
            std::vector<Face> detected{fresh};
            auto time=cut;
            time.skipped=skip;
            next.analyze({scene,frame+1},w,h,image,detected,time,direct);
            return detected[0];
        };
        const auto clean=analyze(true,false);
        check(clean.track!=first.pausedFaces[0].track && clean.gain.jaw>.95f &&
              clean.gain.skin>.95f && clean.leftJaw.x==30,"clean cut blinked or inherited the previous face");
        check(!analyze(false,false).gain.jaw && !analyze(true,true).gain.jaw &&
              !analyze(true,false,true).gain.jaw,"unmeasured, covered or skipped frame bypassed confirmation");
        auto cutTo=[&](Face fresh,bool direct=true){
            auto next=before;
            fresh.landmarks.assign(meshPoints,fresh.nose);
            std::vector<Face> detected{fresh};
            next.analyze({scene,frame+1},w,h,other,detected,cut,direct);
            return detected.front();
        };
        // A smaller face can be fully visible, even though its allowed
        // displacement is reduced by the interocular scale.
        auto distant=cutTo(transform(.4f,0));
        check(distant.gain.jaw>.45f && distant.gain.jaw<.7f && distant.gain.jaw<=distant.limits.jaw,
              "clear smaller face lost its scale-limited jaw on a cut");
        check(!cutTo(transform(.4f,0),false).gain.jaw && !cutTo(transform(.32f,0)).gain.jaw,
              "estimated or tiny face bypassed reacquisition");
        auto turned=face();
        turned.nose={85,88};
        turned.oval.clear();
        for(int i=0;i<36;++i) {
            float a=i*3.14159265f/18;
            turned.oval.push_back({57+55*std::sin(a),65-58*std::cos(a)});
        }
        auto side=cutTo(turned);
        check(side.gain.profile>.7f && !side.gain.jaw && !side.gain.eyes &&
              !cutTo(turned,false).gain.profile,"a measured profile lost its visible cheek on a cut");
        tracker.reset();builder.reset();frame=0;
    }
    auto cold=sample({0});
    check(!cold.at(28,87).dx && !cold.at(48,52).dx && cold.at(55,70).skin>0,
          "initial geometry was not confirmed, or skin unnecessarily disabled");
    check(!sample({40}).at(28,87).dx && !sample({40}).at(28,87).dx,
          "duplicate submissions advanced confirmation");
    auto fading=sample({80});
    check(fading.at(28,87).dx<0 && fading.at(28,87).dx>-.009f,"no gradual recovery");
    for (unsigned i:{110,140,170}) sample({i});
    auto steady=sample({200});
    check(-steady.at(28,87).dx*w>3.7f && steady.at(55,70).skin>.95f,"steady face remained attenuated");
    {
        auto original=tracker;
        auto sequence=frame;
        // Two grid texels of jaw noise with an unchanged texture and
        // orbital landmarks must not pulse the complete face adjustment.
        for (unsigned i=1;i<=6;++i) {
            auto fit=sample({200+16*i},0,i%2?2:0);
            check(fit.pausedFaces.front().gain.jaw>.975f,"two-pixel jaw noise pulsed the entire face");
        }
        tracker=original;frame=sequence;
        // Opposite subpixel changes add up in the eye span even when
        // the two eye positions still agree with the image.
        for (unsigned i=1;i<=6;++i) {
            auto fit=sample({200+16*i},0,0,false,false,i%2?.95f:0.f);
            auto gain=fit.pausedFaces.front().gain;
            check(gain.jaw>.975f && gain.eyes>.975f,"subpixel eye jitter pulsed both eyes and jaw");
        }
        auto turn=sample({315},0,0,false,false,3.f);
        check(turn.pausedFaces.front().gain.eyes<.3f,"unreliable eye fit retained full strength");
        tracker=original;frame=sequence;
    }
    for (int x:{12,0}) {
        auto moved=sample({x?225u:250u},x);
        check(std::abs(moved.at(28+x,87).dx-steady.at(28,87).dx)<.00001f,
              "rapid verified pan or reversal suppressed an accurate jaw");
    }
    auto turn=sample({275},0,5);
    check(-turn.at(33,87).dx<-.5f*steady.at(28,87).dx &&
          turn.at(48,52).dx==steady.at(48,52).dx && turn.at(55,70).skin==steady.at(55,70).skin,
          "jaw residual withdrew independent eye or skin effects");
    auto f=turn.pausedFaces[0];
    check(f.leftJaw.x==33,"raw jaw displaced by unverified history");
    {
        auto held=tracker;
        auto one=turn.pausedFaces;
        held.analyze({scene,frame+1},w,h,rgb,one,{310,true});
        auto identity=one.at(0).track;
        auto two=turn.pausedFaces;
        held.analyze({scene,frame+2},w,h,rgb,two,{3500});
        check(identity>0 && identity==two.at(0).track,"same paused subject lost the edit on resume");
    }
    auto paused=sample({310,true},0,5);
    check(paused.at(33,87).dx==turn.at(33,87).dx,"pause advanced recovery");
    auto edited=sample({320,true,true},0,5);
    check(-edited.at(33,87).dx*w>3.f,"paused user adjustment did not use current limits");
    auto hint=sample({350,false,false,.8f},0,5);
    check(-hint.at(33,87).dx<-.5f*edited.at(33,87).dx && hint.at(55,70).skin>.9f,
          "future risk failed to cap only geometry");
    auto released=sample({365},0,5);
    check(-released.at(33,87).dx> -hint.at(33,87).dx &&
          -released.at(33,87).dx<-.8f*edited.at(33,87).dx,"abrupt release of future limit");
    auto hidden=sample({390},0,5,true);
    check(!hidden.at(48,52).dx && !hidden.at(85,52).dx,"occluded eye allowed geometry");
    auto reacquired=sample({405},0,5);
    check(!reacquired.at(48,52).dx,"eye reacquired at full strength");
    auto gap=sample({506},0,5);
    check(gap.tracks.at(0)!=reacquired.tracks.at(0) && !gap.at(33,87).dx,
          "long gap retained confirmed target and strength");
    Edits edit{};
    edit.target=gap.tracks[0];
    edit.count=1;
    edit.ops[0]={Tool::Move,1,.16f,0,.55f,1};
    auto paint=[&]{return RegionBuilder{}.build(gap.key,skin(),gap.pausedFaces,edit);};
    check(!paint().at(33,87).dx,"manual geometry bypassed reacquisition");
    edit.ops[0].tool=Tool::Protect;
    check(paint().at(33,87).skin<.01f,"safety limits disabled protection");
    auto correcting=gap.pausedFaces[0];
    correcting.gain.eyes=1;
    correcting.landmarks[1]=correcting.leftEye;
    auto eye=correcting.leftEye,cheek=correcting.leftJaw;
    edit.ops[0]={Tool::Correct,1,.15f,0,1,1};
    correctLandmarks(correcting,edit);
    check(correcting.leftEye.x>eye.x && correcting.leftJaw.x==cheek.x,
          "wide correction moved a different region beyond its local limit");
    MotionSample risk{535};
    for (unsigned t:{535,575,615,655,695}) sample({t});
    risk.ms=715;
    risk.eyeRisk=1;
    auto blinking=sample(risk);
    check(-blinking.at(48,52).dx<-.3f*steady.at(48,52).dx &&
          blinking.at(28,87).dx==steady.at(28,87).dx,"eye trend changed the jaw");
    MotionSample skipped{735};
    skipped.skipped=true;
    auto validated=sample(skipped);
    check(validated.tracks==blinking.tracks && !validated.pausedFaces[0].motion,
          "a presentation gap reused earlier coordinates");
    std::vector<Face> other{face()};
    std::fill(rgb.begin(),rgb.end(),static_cast<unsigned char>(125));
    skipped.ms=760;
    tracker.analyze({scene,++frame},w,h,rgb,other,skipped);
    check(other[0].track!=validated.tracks[0],"same-position replacement inherited edits across a gap");
    auto flat=other[0].track;
    skipped.ms=780;
    tracker.analyze({scene,++frame},w,h,rgb,other,skipped);
    check(other[0].track!=flat,"flat ambiguous texture was enough to resume a lost edit");
    tracker.reset();
    sample({810});
    sample({840});
    skipped.ms=890;
    auto returned=sample(skipped);
    check(!returned.at(28,87).dx && !returned.at(48,52).dx,
          "recovery time included an unconfirmed gap");
    check(sample({930}).at(28,87).dx<0,"successful recheck failed to resume confirmation");
    sample({970});
    check(!sample({990},0,0,false,true).at(55,70).skin,"untinted skin accepted");
    float recovered=sample({1010}).at(55,70).skin;
    check(recovered>0 && recovered<.5f,"skin jumped back without independent recovery");
}

void checkHairAndShade() {
    std::vector<unsigned char> rgb(3*w*h);
    auto paint=[&](int x,int y,int r,int g,int b) {
        auto i=3*(y*w+x);
        rgb[i]=static_cast<unsigned char>(r);
        rgb[i+1]=static_cast<unsigned char>(g);
        rgb[i+2]=static_cast<unsigned char>(b);
    };
    for (int y=0;y<int(h);++y) for (int x=0;x<int(w);++x) paint(x,y,100,78,81);
    // A dark brown lock passing just below the eye and across the inner cheek.
    for (int y=57;y<88;++y) for (int x=40;x<=44;++x) paint(x,y,52,39,41);
    // A slightly desaturated block in otherwise continuous cheek skin.
    for (int y=68;y<72;++y) for (int x=71;x<75;++x) paint(x,y,88,78,84);
    auto f=face();
    auto r=RegionBuilder{}.build({scene,1},localSkin(w,h,rgb,{f}),{f});
    check(r.at(42,60).skin<.03f && r.at(42,72).skin<.03f,"eye anchor or inner cheek painted a lock");
    check(r.at(72,70).skin>.75f && r.at(55,70).skin>.9f,"compression block cut a hole in skin");
    check(r.at(48,52).kind<0 && !r.at(48,52).skin,"eye protection disabled geometry");

    // Smooth falloff into shadow at both mandibular angles. A dark lock
    // just outside the visible cheek has similar relative chromaticity.
    for (int y=60;y<=100;++y) for (int x=10;x<=120;++x) {
        int side=std::abs(x-65);
        int v=side>=43 ? 29 : 92-std::max(0,side-27)*2;
        paint(x,y,v*13/10,v,v*103/100);
    }
    auto shaded=RegionBuilder{}.build({scene,1},localSkin(w,h,rgb,{f}),{f});
    for (unsigned x:{26u,104u})
        check(shaded.at(x,80).skin>.73f,"feather erased softly shaded outer cheek");
    for (unsigned x:{21u,109u})
        check(!shaded.at(x,80).skin,"expanded cheek crossed into hair");
    check(!shaded.at(48,52).skin && !shaded.at(58,90).skin,"cheek fill reached an eye or lip");
    for (int y=67;y<=94;++y) for (int x=30;x<=32;++x) paint(x,y,81,62,64);
    auto lock=RegionBuilder{}.build({scene,1},localSkin(w,h,rgb,{f}),{f});
    check(lock.at(31,75).skin<.12f,"a narrow dark ridge was mistaken for cheek shading");
}
}
int main() {
    try {
        checkUnverifiedTranslation();
        checkSceneEdge();
        checkClosingFaces();
        checkMotion();
        checkCheekContour();
        checkRegionalMotion();
        for (float angle:{0.f,.45f,1.57f,-1.57f})
            for (float sign:{-1.f,1.f}) checkProfile(angle,sign);
        checkHairAndShade();
        for (float angle:{0.f,.65f,1.57f,-1.57f,2.55f}) checkJaw(angle);
        auto m=skin();
        {
            // Sensor noise around the cheek threshold must not count an
            // entire new vote, even with valid eyes, nose and landmarks.
            auto jawAt=[&](float confidence) {
                auto fields=skin();
                fields.skin.assign(w*h,confidence);
                fields.skin[87*w+28]=fields.skin[87*w+102]=1.f;
                return currentLimits(face(),fields).jaw;
            };
            check(std::abs(jawAt(.6499f)-jawAt(.6501f))<.01f,"jaw strength jumped at a mask threshold");
            check(jawAt(.9f)>.99f && jawAt(.4f)<.3f,"jaw confidence bounds lost");
            auto shaded=skin();
            shaded.skin.assign(w*h,.9f);
            auto jawLine=[&](float confidence) {
                for (float inward:{0.f,.1f,.2f,.3f}) {
                    auto x=unsigned(std::lerp(102.f,65.f,inward)),y=unsigned(std::lerp(87.f,74.f,inward));
                    shaded.skin[y*w+x]=confidence;
                }
                return currentLimits(face(),shaded).jaw;
            };
            check(jawLine(.60f)>.85f,"narrow jaw shadow cancelled both sides of the face");
            check(!jawLine(0),"upper cheek overrode a covered jaw");
            // The inner two samples and both independent rows still agree.
            shaded.skin[84*w+94]=shaded.skin[83*w+90]=.95f;
            check(currentLimits(face(),shaded).jaw>.97f,"a narrow edge interrupted a supported cheek");
            // A moving smile crease can leave just two softer samples
            // across the jaw. Check its inner edge and the upper cheek.
            jawLine(0);
            shaded.skin[87*w+102]=.57f;
            shaded.skin[85*w+98]=.66f;
            check(currentLimits(face(),shaded).jaw>.95f,"moving cheek shadow pulsed an aligned jaw");
            shaded.skin[81*w+87]=0;
            check(currentLimits(face(),shaded).jaw<.8f,"missing inner cheek raised uncertain jaw gain");
            // The outer half of three adjacent rows lies in soft shadow.
            // The three inner samples on each row still see the cheek.
            auto sideLight=skin();
            sideLight.skin.assign(w*h,.9f);
            for(int y=78;y<=89;++y) for(int x=97;x<=104;++x)
                sideLight.skin[y*w+x]=.65f;
            check(currentLimits(face(),sideLight).jaw>.97f,
                  "soft outer shadow weakened a fully supported inner cheek");
            for(int y=78;y<=89;++y) for(int x=84;x<=96;++x)
                sideLight.skin[y*w+x]=.4f;
            check(currentLimits(face(),sideLight).jaw<.2f,
                  "soft outer shadow overrode a covered inner cheek");
            std::fill(shaded.skin.begin(),shaded.skin.end(),.6f);
            check(!jawLine(.6f),"weak cheek supported its own jaw");
        }
        RegionBuilder builder;
        auto r = builder.build({scene,1},m,{face()});
        auto hint=builder.searchCenter({scene,2},w,h);
        check(hint && hint->x==65 && hint->y==52 &&
              !builder.searchCenter({scene,3},w,h) &&
              !builder.searchCenter({{1,2},2},w,h) &&
              !builder.searchCenter({scene,2},w+1,h),"stale search centre across a discontinuity");
        check(r.at(55,70).skin > .8f, "cheek missing");
        check(r.at(210,130).skin < -.8f, "no separate body region");
        check(!r.at(50,73).skin && !r.at(44,52).skin && !r.at(65,90).skin, "accessory, eye or lip altered");
        check(!r.at(148,65).skin && !r.at(148,65).kind, "skin-like background altered");
        check(r.at(48,52).kind < 0 && r.at(48,52).dx<0, "eye enlargement must sample inward");
        check(r.at(28,87).kind>0 && r.at(28,87).dx<0 && r.at(102,87).dx>0, "jaw direction");
        // Measured on a face with 42 pixels between the eye centres.
        check(-r.at(48,52).dx*w > 1.2f && -r.at(48,52).dx*w < 1.5f, "eye adjustment range");
        check(-r.at(28,87).dx*w > 3.7f && r.at(102,87).dx*w > 3.7f, "jaw adjustment range");
        {
            auto edge=skin();
            edge.skin.assign(w*h,.99f);
            edge.skin[91*w+29]=0; // a one-cell interruption near the jaw
            auto shaped=RegionBuilder{}.build({scene,1},edge,{face()});
            check(!shaped.at(29,91).dx && shaped.at(29,82).dx<0,"jaw protection changed");
            for (unsigned y=66;y<110;++y) for (unsigned x=10;x<120;++x) {
                const auto& p=shaped.at(x,y);
                for (auto& q:{shaped.at(x+1,y),shaped.at(x,y+1)})
                    check(std::abs(p.dx-q.dx)*w<=.781f && std::abs(p.dy-q.dy)*h<=.781f,
                          "jaw displacement spike across a protection edge");
            }
        }
        check(!r.at(65,90).kind, "mouth warped");
        for (auto t : r.pixels)
            check(std::abs(t.dx)<=.035f && std::abs(t.dy)<=.035f, "deformation exceeded limit");
        auto empty=builder.build({scene,2},m,{});
        check(!builder.searchCenter({scene,3},w,h),"empty frame retained search centre");
        check(!empty.at(55,70).skin && !empty.at(48,52).kind, "no-face fallback tinted image");
        auto withMesh=[](float offset) {
            auto f=face(offset);
            f.landmarks.assign(meshPoints,f.nose);
            return f;
        };
        auto pair=builder.build({scene,3},m,{withMesh(0),withMesh(124)});
        check(pair.meshes.size()==2 && pair.meshes[1][1].x-pair.meshes[0][1].x==124,
              "multi-face mesh ownership");
        check(!builder.searchCenter({scene,4},w,h),"ambiguous multi-face hint");
        check(pair.at(55,70).skin > .8f && pair.at(179,70).skin > .8f, "second face lost");
        auto crowded=builder.build({scene,4},m,{withMesh(0),withMesh(32)});
        check(crowded.meshes.empty(),"ambiguous faces left a mesh");
        FaceTracker tracking;
        std::vector<unsigned char> sampleRgb(w*h*3,100);
        std::vector<Face> tracked{withMesh(0),withMesh(124)};
        tracking.match({scene,1},w,h,sampleRgb,tracked);
        const int id=tracked[0].track;
        check(id>0 && tracked[1].track!=id,"non-unique face tracks");
        FaceTracker fast{true};
        std::vector<Face> intervalFaces{withMesh(0)};
        fast.match({scene,1},w,h,sampleRgb,intervalFaces);
        check(intervalFaces[0].track>0 && intervalFaces[0].track!=id,"paused and background IDs collided");
        tracked={withMesh(122),withMesh(3)};
        tracking.match({scene,2},w,h,sampleRgb,tracked);
        check(tracked[1].track==id && tracked[0].track!=id,"tracking depended on detector order");
        Edits edits{};
        edits.target=id;
        edits.count=1;
        edits.ops[0]={Tool::Move,1,.12f,0,.5f,1};
        check(edits.valid(),"valid local stroke rejected");
        auto sculpt=RegionBuilder{}.build({scene,1},m,tracked,edits);
        check(sculpt.at(68,74).dx<-.008f && !sculpt.at(187,74).dx && !sculpt.at(2,2).dx,
              "local warp crossed target");
        edits.ops[0].tool=Tool::Protect;
        auto protectedFace=RegionBuilder{}.build({scene,1},m,tracked,edits);
        check(protectedFace.at(68,74).skin<.03f && protectedFace.at(187,74).skin>.8f,
              "manual skin exclusion crossed faces");
        edits.ops[1]=edits.ops[0];
        edits.ops[1].tool=Tool::Restore;
        edits.count=2;
        auto restored=RegionBuilder{}.build({scene,1},m,tracked,edits);
        check(restored.at(68,74).skin>.9f && !restored.at(68,90).skin,"restore exceeded skin bounds");
        edits.count=1;
        edits.ops[0].tool=Tool::Expand;
        auto expanded=RegionBuilder{}.build({scene,1},m,tracked,edits);
        edits.ops[0].tool=Tool::Contract;
        auto contracted=RegionBuilder{}.build({scene,1},m,tracked,edits);
        check(expanded.at(75,74).dx<0 && contracted.at(75,74).dx>0,"opposite radial tools");
        edits.ops[0].tool=Tool::Correct;
        correctLandmarks(tracked[1],edits);
        check(tracked[1].nose.x>72 && tracked[1].leftEye.x==47,"landmark correction moved distant feature");
        std::fill(sampleRgb.begin(),sampleRgb.end(),static_cast<unsigned char>(220));
        tracking.match({scene,3},w,h,sampleRgb,tracked);
        check(tracked[1].track!=id,"same-position cut retained edits");
        auto next=tracked[0].track;
        std::vector<Face> missing;
        tracking.match({scene,4},w,h,sampleRgb,missing);
        tracking.match({scene,5},w,h,sampleRgb,tracked);
        check(tracked[0].track!=next,"lost track revived");
        edits.ops[0].dx=std::numeric_limits<float>::quiet_NaN();
        check(!edits.valid(),"non-finite manual edits accepted");
        check(!crowded.at(48,52).kind && !crowded.at(80,52).kind, "overlap warped");
        auto profile=face(); profile.nose.x=89;
        check(!builder.build({scene,5},m,{profile}).at(48,52).kind, "profile warped");
        auto turns=[&](float yaw) {
            auto f=face();
            f.nose.x+=yaw*42;
            return RegionBuilder{}.build({scene,1},m,{f});
        };
        auto angled=turns(-.26f);
        check(-angled.at(48,52).dx*w>.75f && -angled.at(48,52).dx < -r.at(48,52).dx &&
              angled.at(102,87).dx*w>2.f, "moderate turn lost the eye or jaw");
        check(std::abs(turns(.239f).at(48,52).dx-turns(.241f).at(48,52).dx)*w < .06f &&
              turns(.34f).at(102,87).dx < turns(.26f).at(102,87).dx &&
              !turns(.43f).at(48,52).kind, "pose gating not gradual or unsafe on a profile");
        auto cropped=face();
        cropped.oval[1].y=-5;
        check(RegionBuilder{}.build({scene,1},m,{cropped}).at(55,70).skin>.8f,"clipped forehead lost face");
        cropped.oval[1].y=-200;
        check(!RegionBuilder{}.build({scene,1},m,{cropped}).at(55,70).skin,"unbounded oval accepted");
        auto invalid=face(); invalid.leftEye.x=std::numeric_limits<float>::quiet_NaN();
        check(!builder.build({scene,6},m,{invalid}).at(55,70).skin, "invalid landmark");
        auto tiny=face(); tiny.rightEye.x=50;
        check(!builder.build({scene,7},m,{tiny}).at(55,70).skin, "small face");
        auto distant=RegionBuilder{}.build({scene,1},m,{transform(.26f,0)});
        check(distant.at(130,66).skin>.5f &&
              std::none_of(distant.pixels.begin(),distant.pixels.end(),[](auto p){return p.kind!=0;}),
              "distant face needs skin protection without unreliable warp");
        auto tilted=RegionBuilder{}.build({scene,1},m,{transform(.65f,-1.02f)});
        check(std::any_of(tilted.pixels.begin(),tilted.pixels.end(),[](auto p){return p.dx && p.kind<0;}) &&
              std::any_of(tilted.pixels.begin(),tilted.pixels.end(),[](auto p){return p.dy && p.kind>0;}),
              "safe tilt lost landmark-aligned geometry");
        auto occluded=m;
        std::fill(occluded.face.begin(),occluded.face.end(),.46f);
        check(!builder.build({scene,8},occluded,{face()}).at(48,52).kind, "weak segmentation");
        builder.build({scene,9},m,{face()});
        auto jump=builder.build({scene,10},m,{face(18)});
        check(!jump.at(66,52).kind, "jumping landmarks warped");
        auto cut=builder.build({{1,2},1},m,{face()});
        check(cut.at(48,52).kind<0, "old epoch affected new scene");
        std::vector<unsigned char> rgb(w*h*3);
        for (unsigned i=0;i<w*h;++i) {
            rgb[i*3]=177; rgb[i*3+1]=125; rgb[i*3+2]=104;
        }
        {
            FaceTracker tracker(true);
            auto one=withMesh(0),two=withMesh(124);
            for (auto f:{&one,&two}) {
                const auto center=f->nose.x;
                f->oval.clear();
                for (int i=0;i<36;++i) {
                    const float a=i*3.14159265f/18;
                    f->oval.push_back({center+53*std::sin(a),65-58*std::cos(a)});
                }
            }
            MotionSample first{1000};
            first.automaticPortrait=first.measuredOpening=true;
            std::vector<Face> hits{one,two};
            tracker.analyze({scene,1},w,h,rgb,hits,first,true);
            check(hits[0].gain.jaw>.85f && hits[1].gain.jaw>.85f,
                "clean measured pair started at reduced strength");
            {
                FaceTracker delayed(true);
                auto late=first;
                late.measuredOpening=false;
                late.opening=true;
                std::vector<Face> lateHits{one,two};
                delayed.analyze({scene,3},w,h,rgb,lateHits,late,true);
                check(lateHits[0].gain.jaw>.85f && lateHits[1].gain.jaw>.85f,
                      "a measured lateHits arriving after the opening frame restarted from zero");
            }
            // A smaller or more distant neighbour on the right must not
            // cancel the left jaw, even if the lower edge lies farther
            // from the eye midpoint than the inter-person boundary.
            auto sideBySide=RegionBuilder{}.build({scene,1},localSkin(w,h,rgb,hits),hits);
            auto alone=RegionBuilder{}.build({scene,1},localSkin(w,h,rgb,{one}),{hits[0]});
            check(std::abs(alone.at(25,102).dx)>.01f &&
                  std::abs(sideBySide.at(25,102).dx)>=.94f*std::abs(alone.at(25,102).dx),
                  "a neighbour suppressed the opposite mandibular arc");
            auto a=hits[0].track,b=hits[1].track;
            {
                FaceTracker arriving(true);
                std::vector<Face> group{one};
                arriving.analyze({scene,1},w,h,rgb,group,first,true);
                group={one,two};
                MotionSample arrival{1017};arrival.automaticPortrait=true;
                arriving.analyze({scene,2},w,h,rgb,group,arrival,true);
                check(group[1].gain.cheeks[0]>0 && group[1].gain.cheeks[0]<.6f,
                      "a new separated face had to wait or jumped to full strength");
            }
            hits={two,one};
            MotionSample again{1017};again.automaticPortrait=true;
            tracker.analyze({scene,2},w,h,rgb,hits,again,true);
            check(hits[0].track==b && hits[1].track==a && hits[0].slim && hits[1].slim,
                 "independent contours lost after detector reordering");
            // An object covering one jaw cannot cancel the other jaw.
            auto hidden=rgb;
            for(unsigned y=73;y<101;++y) for(unsigned x=16;x<46;++x)
                std::fill_n(hidden.data()+3*(w*y+x),3,uint8_t(0));
            hits={one,two};
            again.ms+=17;
            auto masks=tracker.analyze({scene,3},w,h,hidden,hits,again,true);
            auto result=RegionBuilder{}.build({scene,3},masks,hits);
            check(!result.at(26,81).dx && result.at(104,81).dx>.003f && result.at(228,81).dx>.003f,
                "one obscured cheek cancelled a visible cheek or moved the obstruction");
        }
        auto local=localSkin(w,h,rgb,{face()});
        {
            // A cheek in a warm half-shadow loses blue much faster than
            // red. A continuous shadow can be skin, a dark fringe cannot.
            auto warm=rgb;
            for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
                auto p=warm.data()+3*(y*w+x);
                const bool dim=x<35 && y>=59;
                p[0]=dim?125:214; p[1]=dim?62:146; p[2]=dim?26:85;
                if (y<26) {p[0]=74; p[1]=34; p[2]=12;}
            }
            auto field=RegionBuilder{}.build({scene,1},localSkin(w,h,warm,{face()}),{face()});
            check(field.at(28,78).skin>.55f && !field.at(64,21).skin,"warm cheek shadow or fringe");
        }
        {
            // Only the visible side of an oblique mesh may be narrowed.
            auto oblique=face();
            oblique.nose={85,88};
            oblique.oval.clear();
            for (int i=0;i<36;++i) {
                float a=i*3.14159265f/18;
                oblique.oval.push_back({57+55*std::sin(a),65-58*std::cos(a)});
            }
            {
                // A dim near cheek and a highly foreshortened far orbit.
                // A narrow shadow must never authorize eye or jaw scaling.
                auto profileMesh=oblique;
                profileMesh.timed=true;
                profileMesh.nose={95,87};
                profileMesh.landmarks.assign(meshPoints,profileMesh.nose);
                for(auto& p:profileMesh.oval)p.x=49+1.12f*(p.x-57);
                check(profileMesh.usable(w,h),"invalid profile test mesh");
                auto dim=rgb;
                for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
                    auto p=dim.data()+3*(y*w+x);
                    int v=36+int((x+y*5)%11);
                    if(y<63 && y>40 && x>30 && x<56)v-=19;
                    if(y<56 && y>46 && x>38 && x<50)v+=26;
                    p[0]=uint8_t(v+17);p[1]=uint8_t(v);p[2]=uint8_t(v-9);
                    if(x>80 && y<=64)std::fill_n(p,3,uint8_t(9));
                }
                auto nearSide=currentLimits(profileMesh,localSkin(w,h,dim,{profileMesh}));
                check(nearSide.profile>.1f && !nearSide.jaw && !nearSide.eyes,
                      "dark profile with direct cheek evidence lost its local contour");
                auto lowerHidden=dim;
                for(unsigned y=77;y<112;++y)for(unsigned x=0;x<75;++x)
                    std::fill_n(lowerHidden.data()+3*(y*w+x),3,uint8_t(9));
                const auto upperMask=localSkin(w,h,lowerHidden,{profileMesh});
                auto upperMesh=profileMesh;
                upperMesh.limits=upperMesh.gain=currentLimits(upperMesh,upperMask);
                auto nearOnly=RegionBuilder{}.build({scene,1},upperMask,{upperMesh});
                check(nearOnly.at(9,70).dx<-.0001f && !nearOnly.at(14,95).dx &&
                      !nearOnly.at(42,51).dx && !nearOnly.at(101,88).dx,
                      "upper profile lost its own contour or pulled an occluded jaw");
                for(unsigned y=59;y<112;++y)for(unsigned x=0;x<67;++x)
                    std::fill_n(dim.data()+3*(y*w+x),3,uint8_t(9));
                check(!currentLimits(profileMesh,localSkin(w,h,dim,{profileMesh})).profile,
                      "profile continued through a covered cheek");
            }
            auto map=localSkin(w,h,rgb,{oblique});
            auto shape=RegionBuilder{}.build({scene,1},map,{oblique});
            check(shape.at(12,94).dx<-.003f && !shape.at(102,90).dx && !shape.at(46,52).dx,
                  "visible profile cheek lost or far side pulled");
            // A gradual turn has both bilateral and one-sided evidence.
            // Do not drop the visible side between the two pose ranges.
            auto turning=oblique;
            turning.nose.x=78.5f;
            auto turnMask=localSkin(w,h,rgb,{turning});
            auto transition=currentLimits(turning,turnMask);
            check(transition.profile>.63f && transition.jaw<.45f,
                  "supported near cheek collapsed midway through a turn");
            std::fill(turnMask.skin.begin(),turnMask.skin.end(),0.f);
            check(!currentLimits(turning,turnMask).profile,"turn enabled a hidden cheek");
            // A hair-thin shadow crossing two samples on an otherwise
            // visible cheek must not change the gain of the entire band.
            auto stipple=map;
            stipple.skin[69*w+16]=.59f;
            stipple.skin[71*w+26]=.59f;
            const auto clean=currentLimits(oblique,map).profile;
            check(clean>.8f && std::abs(currentLimits(oblique,stipple).profile-clean)<.03f,
                  "two unstable samples pulsed the whole visible cheek");
            for (int y=61;y<=81;++y) for (int x=0;x<55;++x)
                stipple.skin[y*w+x]=0;
            check(!currentLimits(oblique,stipple).profile,"missing upper cheek allowed profile slimming");

            // A contracted far outline clips the eye centre by less than
            // one texel. Its visible orbit must still support the opposite
            // cheek, without filling the mask or enabling an eye warp.
            auto clipped=oblique;
            for (auto& p:clipped.oval) p.x=std::min(p.x,86.3f);
            auto clippedMask=localSkin(w,h,rgb,{clipped});
            auto limits=currentLimits(clipped,clippedMask);
            check(!clippedMask.face[52*w+86] && !limits.eyes && !limits.jaw && limits.profile>.9f,
                  "a subpixel profile outline clipped a visible orbit");
            auto group=localSkin(w,h,rgb,{clipped,face(124)});
            check(currentLimits(clipped,group).profile>.9f,"peer erased verified orbit at the silhouette");
            {
                // The second person is still visible as the far eye of the
                // first leaves view. Only a textured near cheek may continue.
                auto image=rgb;
                for(int y=16;y<120;++y) for(int x=0;x<106;++x) {
                    int tone=((x*11+y*7+x*y*3)%33)-16;
                    for (int k=0;k<3;++k) image[3*(y*w+x)+k]=static_cast<unsigned char>(rgb[3*(y*w+x)+k]+tone);
                }
                auto turnedFace=oblique;
                turnedFace.landmarks.assign(meshPoints,turnedFace.nose);
                auto partner=withMesh(124);
                FaceTracker turnTracker(true);
                MotionSample moment{1000};
                moment.automaticPortrait=moment.measuredOpening=true;
                std::vector<Face> seedFaces{turnedFace,partner};
                turnTracker.analyze({scene,1},w,h,image,seedFaces,moment,true);
                auto verify=[&](std::vector<unsigned char> picture,bool skip,bool change) {
                    auto candidateTracker=turnTracker;
                    auto stamp=moment;
                    stamp.ms+=17;stamp.measuredOpening=false;stamp.skipped=skip;
                    FrameKey nextKey{change?Target{1,2}:scene,2};
                    std::vector<Face> remaining{partner};
                    auto seg=candidateTracker.analyze(nextKey,w,h,picture,remaining,stamp,true);
                    return RegionBuilder{}.build(nextKey,seg,remaining);
                };
                auto continued=verify(image,false,false);
                {
                    constexpr unsigned wide=384;
                    std::vector<unsigned char> groupImage(wide*h*3);
                    for(unsigned y=0;y<h;++y) {
                        std::copy_n(image.data()+3*y*w,3*w,groupImage.data()+3*y*wide);
                        std::copy_n(image.data()+3*(y*w+136),3*124,groupImage.data()+3*(y*wide+w));
                    }
                    FaceTracker groupTracker(true);
                    auto third=withMesh(248);
                    std::vector<Face> trio{turnedFace,partner,third};
                    groupTracker.analyze({scene,1},wide,h,groupImage,trio,moment,true);
                    auto stamp=moment;
                    stamp.ms+=17;stamp.measuredOpening=false;
                    std::vector<Face> peers{third,partner};
                    auto seg=groupTracker.analyze({scene,2},wide,h,groupImage,peers,stamp,true);
                    auto partial=RegionBuilder{}.build({scene,2},seg,peers);
                    check(seg.partialPair && partial.at(18,88).dx<-.0005f && !partial.at(44,52).dx &&
                          partial.tracks.size()==2,"a third face erased a verified turning cheek");
                    constexpr unsigned extended=452;
                    std::vector<unsigned char> turnImage(extended*h*3);
                    // Both outer faces turn away at once. Their shared
                    // neighbour is still independently measured.
                    for(unsigned y=0;y<h;++y) {
                        std::copy_n(image.data()+3*y*w,3*w,turnImage.data()+3*y*extended);
                        std::copy_n(image.data()+3*y*w,3*124,turnImage.data()+3*(y*extended+316));
                    }
                    auto right=turnedFace;
                    for(auto p:{&right.leftEye,&right.rightEye,&right.nose,&right.leftJaw,&right.rightJaw})p->x+=316;
                    for(auto& p:right.oval)p.x+=316;
                    for(auto& p:right.landmarks)p.x+=316;
                    for(auto& poly:right.protect)for(auto& p:poly)p.x+=316;
                    FaceTracker pairTracker(true);
                    trio={turnedFace,partner,right};
                    pairTracker.analyze({scene,1},extended,h,turnImage,trio,moment,true);
                    peers={partner};
                    auto visiblePair=pairTracker.analyze({scene,2},extended,h,turnImage,peers,stamp,true);
                    auto both=RegionBuilder{}.build({scene,2},visiblePair,peers);
                    check(visiblePair.cheeks.size()==2 && both.at(18,88).dx<-.0005f && both.at(334,88).dx<-.0005f &&
                          both.tracks.size()==1 && !both.at(360,52).dx,
                          "simultaneous turns lost one independent visible cheek");
                }
                check(continued.at(18,88).dx<-.001f && !continued.at(44,52).dx &&
                      !continued.at(94,88).dx && !continued.at(14,88).skin &&
                      continued.tracks.size()==1,"visible cheek lost or invented a second mesh");
                auto moved=image;
                for(int y=16;y<120;++y) for(int x=0;x<103;++x)
                    std::copy_n(&image[3*(y*w+x)],3,&moved[3*(y*w+x+3)]);
                const auto movedMap=verify(moved,false,false);
                check(movedMap.at(21,88).dx<continued.at(21,88).dx &&
                      !verify(rgb,false,false).at(14,88).dx,"unverified profile position or texture");
                // A transient loss of the far eye must not require a
                // second person to keep the visible side of this mesh.
                FaceTracker soloTracker(true);
                std::vector<Face> solo{turnedFace};
                soloTracker.analyze({scene,1},w,h,image,solo,moment,true);
                auto shadow=image;
                for(int y=37;y<65;++y)for(int x=72;x<101;++x)
                    std::fill_n(&shadow[3*(y*w+x)],3,uint8_t(0));
                solo={turnedFace};
                auto soloStamp=moment;
                soloStamp.ms+=17;soloStamp.measuredOpening=false;
                auto soloMask=soloTracker.analyze({scene,2},w,h,shadow,solo,soloStamp,true);
                check(!solo[0].limits.profile && !soloMask.cheeks.empty() &&
                      RegionBuilder{}.build({scene,2},soloMask,solo).at(18,88).dx<-.001f,
                      "one hidden eye removed a registered near cheek");
                auto occludedPatch=image;
                for(int y=60;y<109;++y)for(int x=0;x<42;++x)
                    std::fill_n(&occludedPatch[3*(y*w+x)],3,uint8_t(0));
                check(!verify(occludedPatch,false,false).at(14,88).dx &&
                      !verify(image,true,false).at(14,88).dx &&
                      !verify(image,false,true).at(14,88).dx,
                      "profile survived an obstruction, gap or seek");
            }
            auto shadowed=rgb;
            for (int y=46;y<=58;++y) for (int x=70;x<=101;++x)
                std::fill_n(shadowed.data()+3*(w*y+x),3,uint8_t(0));
            auto partial=currentLimits(clipped,localSkin(w,h,shadowed,{clipped,face(124)}));
            check(partial.profile>.9f && !partial.eyes && !partial.jaw,
                  "background outside the foreshortened orbit suppressed the near cheek");
            auto tip=clipped;
            tip.nose.x=89;
            auto projected=currentLimits(tip,localSkin(w,h,rgb,{tip,face(124)}));
            check(projected.profile>.3f && !projected.eyes && !projected.jaw,
                  "continuous skin between tip and profile lost the visible cheek");
            auto obstruction=rgb;
            std::fill_n(obstruction.data()+3*(w*88+88),3,uint8_t(0));
            check(!currentLimits(tip,localSkin(w,h,obstruction,{tip,face(124)})).profile,
                  "profile tip bridged an obstruction outside the mesh");
            auto cover=rgb;
            for (int y=35;y<=68;++y) for (int x=68;x<=103;++x)
                std::fill_n(cover.data()+3*(y*w+x),3,static_cast<unsigned char>(0));
            check(!currentLimits(clipped,localSkin(w,h,cover,{clipped})).profile,
                  "a covered far orbit enabled the opposite cheek");

            // A profile-only frame must also stabilize the cheek band.
            FaceTracker sideView;
            for (unsigned i=0;i<=10;++i) {
                std::vector<Face> detected{oblique};
                MotionSample time{1000+17*i};
                time.automaticPortrait=true;
                sideView.analyze({scene,i+1},w,h,rgb,detected,time,true);
                if (i==10) check(detected[0].gain.profile>.8f && !detected[0].gain.jaw && detected[0].slim,
                                 "profile-only fit lost contour stabilization");
            }
            map.face[88*w+85]=0;
            auto blocked=RegionBuilder{}.build({scene,1},map,{oblique});
            check(!blocked.at(12,94).dx,"covered nose still allowed profile narrowing");
        }
        {
            // Daylight reflected by a green canopy can put blue just
            // above red. A small change of white balance must not reset
            // the whole face when all five reference patches still agree.
            auto cool=rgb;
            for (int blue:{161,166,174,179}) {
                for (unsigned i=0;i<w*h;++i) {
                    cool[i*3]=168;cool[i*3+1]=138;cool[i*3+2]=static_cast<unsigned char>(blue);
                }
                auto limits=currentLimits(face(),localSkin(w,h,cool,{face()}));
                check(limits.skin>.9f && limits.eyes>.9f && limits.jaw>.9f,"cool daylight dropped a tracked face");
            }
        }
        {
            auto shadow=rgb;
            for (int y=73;y<=75;++y) for (int x=64;x<=66;++x) {
                auto p=shadow.data()+3*(y*w+x);
                p[0]=173;p[1]=86;p[2]=51;
            }
            auto limits=currentLimits(face(),localSkin(w,h,shadow,{face()}));
            check(limits.eyes>.9f && limits.jaw>.9f,"nose shadow disabled the eyes and jaw");
            // Directional light leaves the bridge clear but can darken
            // both nostrils and the sides of the tip together.
            for (int y=73;y<=79;++y) for (int x=59;x<=71;++x) {
                auto p=shadow.data()+3*(y*w+x);
                p[0]=173;p[1]=86;p[2]=51;
            }
            limits=currentLimits(face(),localSkin(w,h,shadow,{face()}));
            check(limits.eyes>.9f && limits.jaw>.9f,"visible bridge lost to lower nose shadow");
            for (int y=65;y<=83;++y) for(int x=56;x<=74;++x)
                std::fill_n(shadow.data()+3*(y*w+x),3,static_cast<unsigned char>(8));
            auto blocked=currentLimits(face(),localSkin(w,h,shadow,{face()}));
            check(!blocked.eyes && !blocked.jaw,"nose cover credited as a shadow");
        }
        auto occlusion=rgb;
        for (unsigned y=12;y<37;++y) for (unsigned x=35;x<94;++x) {
            auto i=(y*w+x)*3;
            // Same chromaticity as the cheek, too dark to be bare forehead.
            occlusion[i]=92; occlusion[i+1]=65; occlusion[i+2]=54;
        }
        auto hair=RegionBuilder{}.build({scene,1},localSkin(w,h,occlusion,{face()}),{face()});
        check(hair.at(65,26).skin<.05f && hair.at(55,70).skin>.9f,
              "dark fringe misclassified as skin");
        auto dark=rgb;
        for (auto& value:dark) value/=2;
        auto lowLight=RegionBuilder{}.build({scene,1},localSkin(w,h,dark,{face()}),{face()});
        check(lowLight.at(65,26).skin>.9f && lowLight.at(55,70).skin>.9f,
              "uniformly dark face mistaken for hair");
        auto limited=builder.build({scene,12},local,{face()});
        check(limited.at(55,70).skin>.8f && !limited.at(123,70).skin &&
            !limited.at(44,52).skin && !limited.at(65,90).skin, "local segmentation leaked");
        // One desaturated compression sample should not punch a hole with
        // an additional feather halo around it. A genuine occluder must stay clear.
        auto dim=rgb;
        for (unsigned i=0;i<w*h;++i) {
            dim[i*3]=94; dim[i*3+1]=76; dim[i*3+2]=79;
        }
        const auto fleck=(70*w+55)*3;
        dim[fleck]=87; dim[fleck+2]=84;
        auto shade=RegionBuilder{}.build({scene,1},localSkin(w,h,dim,{face()}),{face()});
        check(shade.at(55,70).skin>.8f && shade.at(56,70).skin>.8f, "chroma fleck broke dim cheek");
        dim[fleck]=dim[fleck+1]=dim[fleck+2]=13;
        check(!RegionBuilder{}.build({scene,1},localSkin(w,h,dim,{face()}),{face()}).at(55,70).skin,
              "dark occluder filled");
        for (unsigned y=67;y<80;++y) for (unsigned x=49;x<61;++x) {
            auto index=(y*w+x)*3;
            rgb[index]=30; rgb[index+1]=50; rgb[index+2]=200;
        }
        auto accessory=builder.build({scene,13},localSkin(w,h,rgb,{face()}),{face()});
        check(!accessory.at(55,70).skin,"local segmentation tinted accessory");
        for (unsigned y=34;y<67;++y) for (unsigned x=26;x<62;++x) {
            auto index=(y*w+x)*3;
            rgb[index]=8; rgb[index+1]=10; rgb[index+2]=11;
        }
        auto cover=builder.build({scene,14},localSkin(w,h,rgb,{face()}),{face()});
        check(!cover.at(48,52).kind && !cover.at(102,87).kind,"covered eye still warped face");
        std::fill(rgb.begin(),rgb.end(),static_cast<unsigned char>(128));
        auto gray=builder.build({scene,15},localSkin(w,h,rgb,{face()}),{face()});
        check(!gray.at(55,70).skin && !gray.at(48,52).kind,"no credible facial samples");
        std::cout << "Face, protection, overlap, pose, confidence and temporal gates passed\n";
        return 0;
    } catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
