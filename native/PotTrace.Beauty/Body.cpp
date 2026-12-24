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
                const Pose& pose,const unsigned char* rgb,BodyMotion* motion,MotionSample sample) {
    const unsigned w=m.width,h=m.height;
    if (!s.active() || !s.valid() || !w || !h || m.pixels.size()!=size_t(w)*h || !rgb) {
        if (motion) *motion={};
        return ShapeStatus::FaceOnly;
    }
    // Apply geometry with a soft falloff either side of the silhouette.
    // A hard segmentation cut here would duplicate the original contour.
    auto move=[&](RegionPixel& v,Point p,Point amount) {
        float edge=ramp(0,.065f,std::min({p.x/w,1-p.x/w,p.y/h,1-p.y/h}));
        v.dx=std::clamp(v.dx+edge*amount.x/w,-.035f,.035f);
        v.dy=std::clamp(v.dy+edge*amount.y/h,-.035f,.035f);
    };
    auto head=[&](Point center,Point axis,float radius,bool face,float gain) {
        if (!(radius>=6 && radius<=std::max(w,h)) || !gain) return;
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
                move(m.pixels[y*w+x],p,shift*gain);
            }
    };
    if ((s.smallHead || s.smallFace) && faces.size()<=maxFaces) for (const auto& f:faces) {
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
        for (auto& other:faces) {
            if (&other==&f) continue;
            const float separation=length((other.leftEye+other.rightEye)*.5f-mid);
            if (separation<std::max(2*radius,1.2f*(span+length(other.rightEye-other.leftEye)))) overlap=true;
        }
        if (!overlap) head(center,axis,radius,true,f.gain.jaw);
    }
    auto finish=[&](ShapeStatus status) {
        if (s.smallHead || s.smallFace || s.thinLeg || s.legLength || s.waist) constrainSampling(m);
        if (motion && (status==ShapeStatus::NoPose || status==ShapeStatus::FaceOnly)) *motion={};
        return status;
    };
    if (!s.body() && !(s.smallHead && faces.empty())) return finish(ShapeStatus::FaceOnly);
    if (pose.mask.size()!=w*h || faces.size()>1) return finish(ShapeStatus::NoPose);
    auto ok=[&](int i) {
        const auto& j=pose.joints[i];
        return j.confidence>=.60f && j.confidence<=1 && j.p.x>=0 && j.p.y>=0 && j.p.x<w && j.p.y<h;
    };
    auto joint=[&](int i){return pose.joints[i].p;};
    if (!ok(11) || !ok(12)) return finish(ShapeStatus::NoPose);
    Point shoulders=(joint(11)+joint(12))*.5f;
    float width=length(joint(12)-joint(11));
    if (!(width>=9 && width<.85f*std::max(w,h))) return finish(ShapeStatus::NoPose);
    auto mask=[&](Point p) {
        if (!(p.x>=0 && p.x<w && p.y>=0 && p.y<h)) return 0.f;
        auto v=pose.mask[unsigned(p.y)*w+unsigned(p.x)];
        return v>=0 && v<=1 ? v : 0.f;
    };
    auto confidence=[&](std::initializer_list<int> ids) {
        float value=1;
        for (auto id:ids) {
            if (!ok(id)) return 0.f;
            value=std::min(value,pose.joints[id].confidence);
        }
        return value;
    };
    // Match only one subject across adjacent observations. The prior
    // skeleton measures residuals, never a source of drawing coordinates.
    float torsoError=0,legError=0,headError=0;
    unsigned elapsed=0;
    if (motion) {
        auto& last=*motion;
        Point axis=joint(12)-joint(11),vertical{-axis.y,axis.x};
        if (ok(23) && ok(24) && dot(vertical,joint(23)+joint(24)-shoulders*2)<0)
            vertical=vertical*(-1.f);
        std::array<unsigned char,27> colors{},localColors{};
        int difference=0,localDifference=0,texture=0,priorTexture=0,low=255,high=0;
        for (unsigned i=0;i<9;++i) {
            auto p=shoulders+axis*((i%3-1.f)*.24f)+vertical*((i/3+.2f)*.21f);
            auto x=unsigned(std::clamp(p.x,0.f,float(w-1))),y=unsigned(std::clamp(p.y,0.f,float(h-1)));
            // Single-pixel colors alias on patterned clothing as the fit
            // moves by fractions of an analysis pixel. A small low-pass
            // sample provides independent support on adjacent frames only.
            int sum[3]{};
            for (int v=-2;v<=2;++v) for (int u=-2;u<=2;++u) {
                auto xx=std::clamp(int(x)+u,0,int(w)-1),yy=std::clamp(int(y)+v,0,int(h)-1);
                int weight=(std::abs(u)==2?1:2)*(std::abs(v)==2?1:2);
                for (unsigned c=0;c<3;++c) sum[c]+=weight*rgb[3*(yy*w+xx)+c];
            }
            for (unsigned c=0;c<3;++c) {
                colors[3*i+c]=rgb[3*(y*w+x)+c];
                localColors[3*i+c]=uint8_t((sum[c]+32)/64);
                difference+=std::abs(colors[3*i+c]-last.colors[3*i+c]);
                localDifference+=std::abs(localColors[3*i+c]-last.localColors[3*i+c]);
                texture+=std::abs(colors[3*i+c]-localColors[3*i+c]);
                priorTexture+=std::abs(last.colors[3*i+c]-last.localColors[3*i+c]);
            }
            int light=(colors[3*i]+2*colors[3*i+1]+colors[3*i+2])/4;
            low=std::min(light,low);high=std::max(light,high);
        }
        auto old=[&](int id){return last.joints[id].p;};
        Point translation=shoulders-(old(11)+old(12))*.5f;
        float oldWidth=length(old(12)-old(11));
        const bool lost=m.key.frame && m.key.frame==last.key.frame+2;
        const bool gap=lost || sample.skipped;
        // The host reuses a key only for the very same verified paused
        // thumbnail. Redrawing the mesh must not age its strength.
        const bool redraw=sample.paused && m.key==last.key && !gap && sample.ms>=last.ms;
        if (redraw) sample.ms=last.ms;
        bool same=m.key.frame && last.width==w && last.height==h && last.key.target==m.key.target &&
            (lost || m.key.frame==last.key.frame+1 || redraw) &&
            sample.follows(last.ms) && length(translation)<.7f*width &&
            std::max(width,oldWidth)<1.32f*std::min(width,oldWidth) &&
            dot(axis,old(12)-old(11))>.85f*width*oldWidth;
        if (gap && ((lost && sample.skipped) || high-low<14 || difference>27*10 ||
            !ok(23) || !ok(24) || last.joints[23].confidence<.7f || last.joints[24].confidence<.7f))
            same=false;
        sample.skipped=gap;
        if (!same) last={};
        else {
            auto change=[&](int a,int b) {
                if (!ok(a) || !ok(b) || last.joints[a].confidence<.60f || last.joints[b].confidence<.60f)
                    return 0.f;
                Point bone=joint(b)-joint(a);
                return length(bone-(old(b)-old(a)))/std::max(.25f*width,length(bone));
            };
            torsoError=std::max({change(11,12),change(11,23),change(12,24),change(23,24)});
            legError=std::max({change(23,25),change(24,26),change(25,27),change(26,28)});
            headError=std::max({change(11,0),change(12,0),change(7,8)});
            // The gap check above always uses the original point colors.
            // On adjacent frames both neighborhoods must retain texture.
            // A uniform replacement with the same mean color fails here.
            if (difference>=27*32 && (gap || localDifference>=27*14 || torsoError>.18f ||
                std::min(texture,priorTexture)<27*8 ||
                confidence({11,12,23,24})<.70f || last.joints[11].confidence<.70f ||
                last.joints[12].confidence<.70f || last.joints[23].confidence<.70f ||
                last.joints[24].confidence<.70f)) last={};
            if (gap && std::max({legError,headError,torsoError})>.1f) last={};
        }
        if (last.ms && !gap && !sample.paused) elapsed=unsigned(sample.ms-last.ms);
        // Two crossing silhouettes may briefly yield just one usable
        // motion field. Ease only the common limit, never preserve a pose
        // or extend the lifetime of an unverified region.
        if(!sample.paused) {
            const float common=std::min(sample.waistRisk,sample.legRisk);
            last.sharedRisk=std::max(common,gap?0.f:last.sharedRisk-elapsed/420.f);
            sample.waistRisk=std::max(sample.waistRisk,last.sharedRisk);
            sample.legRisk=std::max(sample.legRisk,last.sharedRisk);
        }
        last.key=m.key;last.width=w;last.height=h;last.ms=sample.ms;
        last.joints=pose.joints;last.colors=colors;last.localColors=localColors;
    }
    auto geometry=[&](MotionStrength BodyMotion::* group,float quality,float error,float upper=1.f) {
        float cap=std::min(upper,ramp(.60f,.75f,quality));
        if (!motion) return cap;
        float local=group==&BodyMotion::waist?sample.waistRisk:
                    group==&BodyMotion::head?sample.faceRisk:sample.legRisk;
        if (!sample.paused) cap=std::min({cap,trendLimit(sample.bodyRisk),trendLimit(local),
                                          residualLimit(error,.05f,.18f)});
        return (motion->*group).update(sample,cap,quality>=.70f);
    };
    // A distant head can be too small for the 468-point detector.
    bool headValid=false;
    if (s.smallHead && faces.empty() && ok(0) && (ok(7)||ok(8))) {
        Point ears=ok(7)&&ok(8)?(joint(7)+joint(8))*.5f:joint(ok(7)?7:8);
        Point center=(ears+joint(0))*.5f;
        auto down=shoulders-center;
        float d=length(down);
        if (d>.2f*width && d<1.5f*width && mask(center)>.55f) {
            headValid=true;
            auto quality=std::min(confidence({0,11,12}),std::max(confidence({7}),confidence({8})));
            head(center,{down.y/d,-down.x/d},std::clamp(.53f*d,.22f*width,.45f*width),false,
                 geometry(&BodyMotion::head,quality,headError));
        }
    }
    if (motion && !headValid) motion->head={};
    if (!s.body()) return finish(ShapeStatus::Applied);
    bool hips=ok(23)&&ok(24);
    Point pelvis=hips?(joint(23)+joint(24))*.5f:shoulders;
    float torso=length(pelvis-shoulders);
    hips=hips && torso>.4f*width && torso<3.5f*width;
    Point down=hips?(pelvis-shoulders)*(1/torso):Point{0,1};
    Point lateral{down.y,-down.x};
    float hipWidth=hips?length(joint(24)-joint(23)):0;
    // A detector can oscillate in scale during a rigid pan. Damp only
    // small size changes. Centers, directions, visibility, overlap tests
    // and current-frame support always come from the current measurement.
    auto dimension=[&](float value,float BodyMotion::* member,float residual) {
        if (!motion) return value;
        float& prior=motion->*member;
        if (elapsed && prior>0 && value>0) {
            float drift=std::abs(prior-value)/value;
            float keep=(1-ramp(.025f,.075f,drift))*(1-ramp(.035f,.085f,residual));
            value+=(prior-value)*keep*(105.f/(105.f+elapsed));
        }
        return prior=value;
    };
    const float drawWidth=dimension(width,&BodyMotion::shoulderWidth,torsoError);
    const float drawHip=dimension(hipWidth,&BodyMotion::hipWidth,torsoError);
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
        float r=1.91f*std::max(.56f*drawWidth,.68f*drawHip);
        include({std::min(a.x,b.x)-r,std::min(a.y,b.y)-r},{std::max(a.x,b.x)+r,std::max(a.y,b.y)+r});
    }
    auto add=[&](int a,int b,float radius,bool leg) {
        if (!ok(a) || !ok(b)) return;
        if (!s.smooth && !s.white && !(leg && (s.thinLeg || s.legLength))) return;
        Point d=joint(b)-joint(a);
        float len=length(d);
        if (len<5 || len>=width*2.4f) return;
        float limbWidth=leg?drawWidth:width;
        float r=2.2f*radius*limbWidth;
        Point lo{std::min(joint(a).x,joint(b).x)-r,std::min(joint(a).y,joint(b).y)-r};
        Point hi{std::max(joint(a).x,joint(b).x)+r,std::max(joint(a).y,joint(b).y)+r};
        include(lo,hi);
        limbs.push_back({joint(a),d*(1/len),len,radius*limbWidth,leg,lo,hi});
    };
    for (int i:{0,1}) {
        add(11+i,13+i,.17f,false);add(13+i,15+i,.135f,false);
        if (hips) {add(23+i,25+i,.235f,true);add(25+i,27+i,.17f,true);}
    }
    float reach=0;
    const float hipOrder=dot(joint(23)-joint(24),lateral);
    auto crossedAt=[&](int i) {
        return ok(i) && ok(i+1) && dot(joint(i)-joint(i+1),lateral)*hipOrder<=0;
    };
    const bool crossed=hips && (crossedAt(25) || crossedAt(27));
    if (hips && ok(25)&&ok(26)&&ok(27)&&ok(28) && down.y>.72f &&
        !crossed) {
        for (int i:{0,1}) {
            float knee=dot(joint(25+i)-pelvis,down),foot=dot(joint(27+i)-pelvis,down);
            if (knee<.08f*width || foot-knee<.12f*width ||
                length(joint(25+i)-joint(23+i))>=2.4f*width ||
                length(joint(27+i)-joint(25+i))>=2.4f*width) {reach=0;break;}
            reach=std::max(reach,foot);
        }
    }
    const float drawReach=dimension(reach,&BodyMotion::reach,legError);
    float waistSupport=hips?mask((shoulders+pelvis)*.5f):0;
    if (hips) for (float side:{-1.f,1.f})
        waistSupport=std::min(waistSupport,mask((shoulders+pelvis)*.5f+lateral*(side*.21f*width)));
    float facing=std::min(ramp(.10f,.38f,std::abs(hipOrder)/width),
                          ramp(.32f,.75f,std::abs(dot(joint(12)-joint(11),lateral))/width));
    const float waistGain=geometry(&BodyMotion::waist,hips?confidence({11,12,23,24}):0,torsoError,
                                   std::min(facing,ramp(.50f,.87f,waistSupport)));
    float legs=hips && !crossed ? confidence({11,12,23,24,25,26}):0;
    if (legs && (mask(joint(25))<=.45f || mask(joint(26))<=.45f)) legs=0;
    float separation=std::abs(dot(joint(25)-joint(26),lateral))/width;
    if (ok(27) && ok(28)) separation=std::min(separation,std::abs(dot(joint(27)-joint(28),lateral))/width);
    float apart=ramp(.06f,.30f,separation);
    float slimGain=geometry(&BodyMotion::slim,legs,legError,apart);
    float tallGain=geometry(&BodyMotion::length,reach?std::min(legs,confidence({27,28})):0,legError,apart);
    float skinGain=motion?motion->skin.update(sample,ramp(.60f,.75f,confidence({11,12})),true,true):1.f;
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
            float radius=.56f*drawWidth+(.68f*drawHip-.56f*drawWidth)*std::clamp(at,0.f,1.f);
            float u=std::abs(side)/std::max(radius,.25f*drawWidth);
            waist=ramp(-.04f,.43f,at)*(1-ramp(.83f,1.26f,at))*(1-ramp(.89f,1.91f,u));
            support=ramp(-.18f,.04f,at)*(1-ramp(.98f,1.17f,at))*(1-ramp(.9f,1.18f,u));
            shift=lateral*(side*.00195f*s.waist*waist*waistGain);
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
        if (legWeight>0) shift=shift+leg*(.0025f*s.thinLeg*slimGain/std::max(1.f,legWeight));
        if (reach>0 && s.legLength && tallGain) {
            float z=(t-torso)/reach;
            float band=ramp(-.26f,.68f,z)*(1-ramp(.9f,1.22f,z))*std::min(1.f,legWeight);
            shift=shift-down*(std::min(.032f*h,.074f*drawReach)*s.legLength*.01f*band*tallGain);
        }
        if (shift.x || shift.y) {
            float fade=1;
            if (!(pose.mask[i]>.90f)) {
                // Keep a soft band across the current silhouette, then
                // stop before pulling a second edge out of the background.
                auto inward=lateral*((side>0?-1.f:1.f)*std::max(2.f,.11f*width));
                float adjacent=std::max(mask(p+inward),mask(p-inward));
                fade=ramp(.08f,.90f,std::max({mask(p),adjacent*.85f,
                    .48f*mask(p+inward*2),.48f*mask(p-inward*2)}));
                // A hard 40% cutoff made tiny changes in coverage switch
                // edge suppression completely on and off between frames.
                if (x && x+1<w && y && y+1<h && mask(p)<.65f) {
                    auto contrast=[&](unsigned step) {
                        return std::abs(rgb[(i-step)*3+1]-rgb[(i+step)*3+1]);
                    };
                    float edge=ramp(36,96,float(std::max(contrast(1),contrast(w))));
                    fade*=1-.9f*edge*(1-ramp(.25f,.65f,mask(p)));
                }
            }
            move(v,p,shift*fade);
        }
        if (!(s.smooth || s.white) || !support || v.skin!=0 || !(pose.mask[i]>.55f)) continue;
        // Segmentation alone includes clothes. Restrict the colour pass
        // to plausible exposed skin and exclude the head and neck.
        if (t<.05f*width && std::abs(side)<.42f*width) continue;
        float visible=support*ramp(.55f,.91f,pose.mask[i])*skin(rgb+3*i);
        if (visible>0) v.skin=-visible*skinGain;
    }
    if ((s.legLength && !reach) || ((s.legLength || s.thinLeg) && !legs)) return finish(ShapeStatus::NoLegs);
    if (s.waist && !hips) return finish(ShapeStatus::NoPose);
    return finish(ShapeStatus::Applied);
}
}
