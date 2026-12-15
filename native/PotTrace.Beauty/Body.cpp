#include "Body.h"
#include <algorithm>
#include <cmath>

namespace pottrace::beauty {
namespace {
Point operator+(Point a,Point b){return {a.x+b.x,a.y+b.y};}
Point operator-(Point a,Point b){return {a.x-b.x,a.y-b.y};}
Point operator*(Point a,float t){return {a.x*t,a.y*t};}
float dot(Point a,Point b){return a.x*b.x+a.y*b.y;}
float length(Point d){return std::sqrt(dot(d,d));}
float ramp(float lo,float hi,float v) {
    float x=std::clamp((v-lo)/(hi-lo),0.f,1.f);
    return x*x*(3-2*x);
}
float skin(const unsigned char* c) {
    float r=c[0],g=c[1],b=c[2],y=(r+2*g+b)*.25f;
    float red=r-g,blue=r-b;
    return ramp(22,65,y)*(1-ramp(204,242,y))*ramp(2,15,red)*ramp(3,20,blue)*
           (1-ramp(68,105,red))*(1-ramp(94,143,blue))*(1-ramp(20,48,b-g));
}
struct Limb {
    Point start,axis;
    float len,radius;
    bool leg;
    Point lo,hi;
};
}
ShapeStatus applyShape(FaceRegions& m,const ShapeSettings& s,const std::vector<Face>& faces,
                const Pose& pose,const unsigned char* rgb) {
    const unsigned w=m.width,h=m.height;
    if (!s.active() || !s.valid() || !w || !h || m.pixels.size()!=size_t(w)*h || !rgb)
        return ShapeStatus::FaceOnly;
    // Apply geometry with a soft falloff either side of the silhouette.
    // A hard segmentation cut here would duplicate the original contour.
    auto move=[&](RegionPixel& v,Point p,Point amount) {
        float edge=ramp(0,.065f,std::min({p.x/w,1-p.x/w,p.y/h,1-p.y/h}));
        v.dx=std::clamp(v.dx+edge*amount.x/w,-.035f,.035f);
        v.dy=std::clamp(v.dy+edge*amount.y/h,-.035f,.035f);
    };
    auto head=[&](Point center,Point axis,float radius,bool face) {
        if (!(radius>=6 && radius<=std::max(w,h))) return;
        Point down{-axis.y,axis.x};
        float extent=radius*3.2f;
        for(int y=std::max(0,int(center.y-extent));y<std::min(int(h),int(center.y+extent+1));++y)
            for(int x=std::max(0,int(center.x-extent));x<std::min(int(w),int(center.x+extent+1));++x) {
                Point p{x+.5f,y+.5f};
                auto d=p-center;
                float u=dot(d,axis)/radius,v=dot(d,down)/radius;
                auto shift=Point{};
                if (face && s.smallFace) {
                    float band=1-ramp(.65f,1.58f,std::sqrt(u*u+.73f*v*v));
                    band*=1-ramp(.92f,1.45f,v);
                    // Pull cheeks and chin inward, with a gentler response
                    // at the centre so the eyes keep their proportions.
                    shift=(d-down*(.3f*dot(d,down)))*(s.smallFace*.0015f*band*ramp(.12f,.79f,std::abs(u)+.5f*std::abs(v)));
                }
                if (s.smallHead) {
                    auto fromHead=d+down*(radius*.28f);
                    float z=(v+.28f)*.82f;
                    float band=(1-ramp(1.18f,2.28f,std::sqrt(u*u+z*z)))*(1-ramp(1.f,1.8f,v));
                    shift=shift+fromHead*(s.smallHead*.00155f*band);
                }
                move(m.pixels[y*w+x],p,shift);
            }
    };
    if (s.smallHead || s.smallFace) for (const auto& f:faces) {
        Point across=f.rightEye-f.leftEye,mid=(f.leftEye+f.rightEye)*.5f;
        float span=length(across);
        if (!(span>=10) || f.oval.size()<3) continue;
        auto axis=across*(1/span);
        float lo=0,hi=0;
        for (auto p:f.oval) {
            float u=dot(p-mid,axis);
            lo=std::min(lo,u);hi=std::max(hi,u);
        }
        float radius=std::clamp((hi-lo)*.5f,.82f*span,1.75f*span);
        auto center=mid+axis*((hi+lo)*.5f)+Point{-axis.y,axis.x}*(radius*.32f);
        bool overlap=false;
        for (auto& other:faces)
            if (&other!=&f && length((other.leftEye+other.rightEye)*.5f-mid)<2*radius) overlap=true;
        if (!overlap) head(center,axis,radius,true);
    }
    if (!s.body() && !(s.smallHead && faces.empty())) return ShapeStatus::FaceOnly;
    if (pose.mask.size()!=w*h || faces.size()>1) return ShapeStatus::NoPose;
    auto ok=[&](int i) {
        const auto& j=pose.joints[i];
        return j.confidence>=.60f && j.p.x>=0 && j.p.y>=0 && j.p.x<w && j.p.y<h;
    };
    auto joint=[&](int i){return pose.joints[i].p;};
    if (!ok(11) || !ok(12)) return ShapeStatus::NoPose;
    Point shoulders=(joint(11)+joint(12))*.5f;
    float width=length(joint(12)-joint(11));
    if (!(width>=9 && width<.85f*std::max(w,h))) return ShapeStatus::NoPose;
    // A distant head can be too small for the 468-point detector.
    if (s.smallHead && faces.empty() && ok(0) && (ok(7)||ok(8))) {
        Point ears=ok(7)&&ok(8)?(joint(7)+joint(8))*.5f:joint(ok(7)?7:8);
        Point center=(ears+joint(0))*.5f;
        auto down=shoulders-center;
        float d=length(down);
        if (d>.2f*width && d<1.5f*width)
            head(center,{down.y/d,-down.x/d},std::clamp(.53f*d,.22f*width,.45f*width),false);
    }
    if (!s.body()) return ShapeStatus::Applied;
    bool hips=ok(23)&&ok(24);
    Point pelvis=hips?(joint(23)+joint(24))*.5f:shoulders;
    float torso=length(pelvis-shoulders);
    hips=hips && torso>.4f*width && torso<3.5f*width;
    Point down=hips?(pelvis-shoulders)*(1/torso):Point{0,1};
    Point lateral{down.y,-down.x};
    float hipWidth=hips?length(joint(24)-joint(23)):0;
    std::vector<Limb> limbs;
    limbs.reserve(8);
    // Rasterize only the spans touched by each capsule or by the torso.
    // A full 384 x 216 scan would test most of the background eight times.
    struct Span {unsigned first,last;};
    std::vector<Span> rows(h,Span{w,0});
    auto include=[&](Point lo,Point hi) {
        auto clip=[](float v,unsigned bound){return unsigned(std::clamp(v,0.f,float(bound)));};
        auto x0=clip(lo.x,w),x1=clip(hi.x+1,w),end=clip(hi.y+1,h);
        for (auto y=clip(lo.y,h);y<end;++y) {
            rows[y].first=std::min(rows[y].first,x0);
            rows[y].last=std::max(rows[y].last,x1);
        }
    };
    if (hips && (s.waist || s.smooth || s.white)) {
        auto a=shoulders-down*(.18f*torso),b=pelvis+down*(.26f*torso);
        float r=1.91f*std::max(.56f*width,.68f*hipWidth);
        include({std::min(a.x,b.x)-r,std::min(a.y,b.y)-r},{std::max(a.x,b.x)+r,std::max(a.y,b.y)+r});
    }
    auto add=[&](int a,int b,float radius,bool leg) {
        if (!ok(a) || !ok(b)) return;
        if (!s.smooth && !s.white && !(leg && (s.thinLeg || s.legLength))) return;
        Point d=joint(b)-joint(a);
        float len=length(d);
        if (len<5 || len>=width*2.4f) return;
        float r=2.2f*radius*width;
        Point lo{std::min(joint(a).x,joint(b).x)-r,std::min(joint(a).y,joint(b).y)-r};
        Point hi{std::max(joint(a).x,joint(b).x)+r,std::max(joint(a).y,joint(b).y)+r};
        include(lo,hi);
        limbs.push_back({joint(a),d*(1/len),len,radius*width,leg,lo,hi});
    };
    for (int i:{0,1}) {
        add(11+i,13+i,.17f,false);add(13+i,15+i,.135f,false);
        if (hips) {add(23+i,25+i,.235f,true);add(25+i,27+i,.17f,true);}
    }
    float reach=0;
    const bool crossed=hips && ok(27) && ok(28) &&
        (joint(27).x-joint(28).x)*(joint(23).x-joint(24).x)<=0;
    if (hips && ok(25)&&ok(26)&&ok(27)&&ok(28) && down.y>.72f &&
        !crossed) {
        for (int i:{0,1}) {
            float knee=dot(joint(25+i)-pelvis,down),foot=dot(joint(27+i)-pelvis,down);
            if (knee<.08f*width || foot-knee<.12f*width) {reach=0;break;}
            reach=std::max(reach,foot);
        }
    }
    for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
        unsigned i=y*w+x;
        auto& v=m.pixels[i];
        Point p{x+.5f,y+.5f},relative=p-shoulders;
        float t=dot(relative,down),side=dot(relative,lateral);
        if (t<-.28f*width) continue;
        float waist=0,support=0,legWeight=0;
        Point leg{},shift{};
        if (hips && t>=-.18f*torso && t<=1.26f*torso) {
            float at=t/torso;
            float radius=.56f*width+(.68f*hipWidth-.56f*width)*std::clamp(at,0.f,1.f);
            float u=std::abs(side)/std::max(radius,.25f*width);
            waist=ramp(-.04f,.43f,at)*(1-ramp(.83f,1.26f,at))*(1-ramp(.89f,1.91f,u));
            support=ramp(-.18f,.04f,at)*(1-ramp(.98f,1.17f,at))*(1-ramp(.9f,1.18f,u));
            shift=lateral*(side*.00195f*s.waist*waist);
        }
        for (auto& l:limbs) {
            if (p.x<l.lo.x || p.x>l.hi.x || p.y<l.lo.y || p.y>l.hi.y) continue;
            auto d=p-l.start;
            float along=dot(d,l.axis);
            auto normal=d-l.axis*std::clamp(along,0.f,l.len);
            float dist=length(normal)/l.radius;
            if (dist>=2.2f) continue;
            support=std::max(support,1-ramp(.82f,1.22f,dist));
            if (!l.leg) continue;
            float weight=(1-ramp(.72f,2.2f,dist));
            // Blend at the knee rather than adding two narrowing fields.
            auto perpendicular=d-l.axis*along;
            leg=leg+perpendicular*weight;
            legWeight+=weight;
        }
        if (!crossed && legWeight>0) shift=shift+leg*(.0025f*s.thinLeg/std::max(1.f,legWeight));
        if (reach>0 && s.legLength) {
            float z=(t-torso)/reach;
            float band=ramp(-.26f,.68f,z)*(1-ramp(.9f,1.22f,z))*std::min(1.f,legWeight);
            shift=shift-down*(std::min(.032f*h,.074f*reach)*s.legLength*.01f*band);
        }
        if (shift.x || shift.y) move(v,p,shift);
        if (!(s.smooth || s.white) || !support || v.skin!=0 || !(pose.mask[i]>.55f)) continue;
        // Segmentation alone includes clothes. Restrict the colour pass
        // to plausible exposed skin and exclude the head and neck.
        if (t<.05f*width && std::abs(side)<.42f*width) continue;
        float confidence=support*ramp(.55f,.91f,pose.mask[i])*skin(rgb+3*i);
        if (confidence>0) v.skin=-confidence;
    }
    if (s.legLength && !reach) return ShapeStatus::NoLegs;
    if (s.thinLeg && (crossed || std::none_of(limbs.begin(),limbs.end(),[](auto& l){return l.leg;})))
        return ShapeStatus::NoLegs;
    if (s.waist && !hips) return ShapeStatus::NoPose;
    return ShapeStatus::Applied;
}
}
