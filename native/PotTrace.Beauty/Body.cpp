#include "Body.h"
#include "ContourLimit.h"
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
// Consecutive cross-sections of the current torso, measured independently
// on either side. Never fit a curve through a missing section or reach out
// to another limb beyond the first gap in the foreground.
struct WaistOutline {
    static constexpr int steps=16;
    struct Section { float radius{},confidence{}; };
    Section edge[2][steps+1]{};
    template<class Coverage>
    void fit(Point origin,Point down,Point lateral,float torso,float width,Coverage coverage) {
        for (int half:{0,1}) {
            float raw[steps+1]{};
            const Point axis=lateral*(half?1.f:-1.f);
            for (int k=0;k<=steps;++k) {
                auto p=origin+down*(k*torso/steps);
                float prior=coverage(p);
                if (prior<.7f) continue;
                for (int r=1;r<=.78f*width;++r) {
                    float at=coverage(p+axis*float(r));
                    if (at<.5f) {
                        float radius=r-1+(prior-.5f)/(prior-at);
                        if (radius>.24f*width) raw[k]=radius;
                        break;
                    }
                    prior=at;
                }
            }
            for (int k=1;k<steps;++k) {
                if (!raw[k]) continue;
                float total=0,weight=0;
                for (int j=std::max(0,k-2);j<=std::min(steps,k+2);++j) {
                    if (!raw[j] || !raw[(k+j)/2]) continue;
                    float v=(3-std::abs(j-k))*(1-ramp(.06f,.20f,std::abs(raw[k]-raw[j])/width));
                    total+=raw[j]*v;weight+=v;
                }
                edge[half][k]={total/weight,ramp(4.f,7.f,weight)};
            }
        }
    }
    float falloff(float along,float side,float width,float local) const {
        if (!(along>0 && along<1)) return local;
        float row=along*steps;
        auto pair=edge[side>0]+int(row);
        float t=row-int(row);
        float a=pair[0].confidence*(1-t),b=pair[1].confidence*t;
        if (!(a+b>0)) return local;
        float radius=(pair[0].radius*a+pair[1].radius*b)/(a+b);
        float distance=(std::abs(side)-radius)/width;
        // Preserve coverage at the clothing edge. Blend back to the
        // per-pixel protection inside the torso and beyond the soft band.
        float blend=(a+b)*ramp(-.23f,-.12f,distance)*(1-ramp(.20f,.29f,distance));
        return std::lerp(local,1-ramp(.02f,.25f,distance),blend);
    }
};
}
bool BodyGrid::capture(const Pose& pose,unsigned w,unsigned h) {
    bits.fill(0);
    visible=0;
    joints={};
    if (!w || !h || w>extent || h>extent || pose.mask.size()!=size_t(w)*h) return false;
    for (auto id:{11,12,23,24}) {
        const auto& j=pose.joints[id];
        if (!(j.confidence>=.6f && j.confidence<=1 && j.p.x>=0 && j.p.x<w && j.p.y>=0 && j.p.y<h))
            return false;
    }
    unsigned total=0;
    for (unsigned i=0;i<w*h;++i) {
        if (!(pose.mask[i]>.5f && pose.mask[i]<=1)) continue;
        bits[i/64]|=uint64_t(1)<<(i%64);
        ++total;
    }
    if (total<128) {bits.fill(0);return false;}
    for (int id:{0,11,12,13,14,15,16,23,24,25,26,27,28}) {
        const auto& [p,confidence]=pose.joints[id];
        if (!(confidence>=.60f && confidence<=1 && p.x>=0 && p.y>=0 && p.x<w && p.y<h &&
              covers(unsigned(p.x),unsigned(p.y),w,h))) continue;
        visible|=uint64_t(1)<<id;
        joints[id]=p;
    }
    return true;
}
void BodyGrid::relax(Point& a,Point& b) {
    auto share=[](float& left,float& right) {
        if (left*right<=0) return;
        const float limit=contourStep*.5f;
        const float transfer=.16f*((left-right)-std::clamp(left-right,-limit,limit));
        left-=transfer;
        right+=transfer;
    };
    share(a.x,b.x);
    share(a.y,b.y);
}
void BodyContour::clear() {
    if (!width) return;
    SecureZeroMemory(previous.data(),previous.size()*sizeof(Point));
    SecureZeroMemory(tiles.data(),tiles.size());
    width=height=0;
}
void BodyContour::stabilize(std::vector<Point>& field,const unsigned char* rgb,unsigned w,unsigned h) {
    if (!rgb || !w || !h || field.size()!=size_t(w)*h) {clear();return;}
    const bool linked=width==w && height==h;
    if (!linked) {
        clear();
        previous.resize(field.size());
        tiles.resize(size_t((w+3)/4)*((h+3)/4));
        width=w;height=h;
    }
    // Compare against a fixed local reference, so slow motion eventually
    // leaves the dead band even when adjacent pictures are nearly equal.
    auto settle=[](float current,float prior) {
        if (!current || current*prior<0) return current;
        // A noisy boundary may gain and lose support on alternate frames.
        // Withdraw immediately, but reintroduce it gradually on still tiles.
        constexpr float step=.16f;
        if (std::abs(current)>std::abs(prior)+step)
            return prior+std::copysign(step,current);
        if (!prior) return current;
        const float distance=std::abs(current-prior);
        if (distance<=step) return prior;
        // Limit a transient reduction only when the same signed component
        // is still supported in a static tile. Never hold a disappearing edge.
        const float blend=std::min({.8f*distance,.22f*std::abs(current),.40f});
        return current+std::copysign(blend,prior-current);
    };
    size_t tile=0;
    for (unsigned y=0;y<h;y+=4) for (unsigned x=0;x<w;x+=4,++tile) {
        const auto right=std::min(x+4,w),bottom=std::min(y+4,h);
        unsigned sum=0;
        for (auto v=y;v<bottom;++v) for (auto u=x;u<right;++u) {
            auto p=rgb+3*(v*w+u);
            sum+=p[0]+2*p[1]+p[2];
        }
        const auto mean=static_cast<unsigned char>(sum/(4*(right-x)*(bottom-y)));
        if (!linked || std::abs(int(mean)-tiles[tile])>4) {tiles[tile]=mean;continue;}
        for (auto v=y;v<bottom;++v) for (auto u=x;u<right;++u) {
            auto& p=field[v*w+u];
            if (!p.x && !p.y) continue;
            const auto old=previous[v*w+u];
            p={settle(p.x,old.x),settle(p.y,old.y)};
        }
    }
    previous=field;
}
ShapeStatus applyShape(FaceRegions& m,const ShapeSettings& s,const std::vector<Face>& faces,
                const Pose& pose,const unsigned char* rgb,BodyMotion* motion,MotionSample sample,BodyContour* contour) {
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
    // Fractional landmark drift must not switch the entire silhouette
    // between two adjacent mask samples. Keep hard visibility checks above
    // and below on the original mask.
    auto coverage=[&](Point p) {
        float x=p.x-.5f,y=p.y-.5f;
        const float left=std::floor(x),top=std::floor(y);
        auto row=[&](float v) {
            return std::lerp(mask({left,v}),mask({left+1,v}),x-left);
        };
        return std::lerp(row(top),row(top+1),y-top);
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
        const bool lost=m.key.frame && (m.key.frame==last.key.frame+2 ||
            (m.key.frame>last.key.frame+2 && m.key.frame<=last.key.frame+5 &&
             sample.ms>last.ms && sample.ms-last.ms<=40 && localDifference<27*7 &&
             std::min(texture,priorTexture)>=27*5));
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
    const float tilt=hips?std::clamp(dot(joint(23)-joint(24),down),-.4f*torso,.4f*torso):0.f;
    // Follow the line through the two hips. Beyond either hip the line
    // stays at that joint's depth, including on a wide stance.
    auto hipDepth=[&](float side) {
        return std::abs(hipOrder)>.1f*width ?
            torso+tilt*std::clamp(side/hipOrder,-.5f,.5f) : torso;
    };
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
    WaistOutline outline;
    if (waistGain && s.waist) outline.fit(shoulders,down,lateral,torso,drawWidth,coverage);
    float legs=hips && !crossed ? confidence({11,12,23,24,25,26}):0;
    if (legs && (mask(joint(25))<=.45f || mask(joint(26))<=.45f)) legs=0;
    float separation=std::abs(dot(joint(25)-joint(26),lateral))/width;
    if (ok(27) && ok(28)) separation=std::min(separation,std::abs(dot(joint(27)-joint(28),lateral))/width);
    float apart=ramp(.06f,.30f,separation);
    float slimGain=geometry(&BodyMotion::slim,legs,legError,apart);
    float tallGain=geometry(&BodyMotion::length,reach?std::min(legs,confidence({27,28})):0,legError,apart);
    float skinGain=motion?motion->skin.update(sample,ramp(.60f,.75f,confidence({11,12})),true,true):1.f;
    // Keep body motion separate from skin, facial edits and texture data.
    // All offsets here are in analysis pixels, including on portrait video.
    std::vector<Point> offsets;
    if (s.waist || s.thinLeg || s.legLength) offsets.resize(size_t(w)*h);
    for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
        unsigned i=y*w+x;
        auto& v=m.pixels[i];
        Point p{x+.5f,y+.5f},relative=p-shoulders;
        float t=dot(relative,down),side=dot(relative,lateral);
        if (t<-.28f*width) continue;
        float waist=0,support=0,legWeight=0;
        const float depth=hips?hipDepth(side):1.f;
        const float join=hips?ramp(.78f,1.03f,t/depth):0.f;
        float nearest=2.2f;
        Point inwardLeg{};
        Point leg{},shift{};
        if (hips && t>=-.18f*torso && t<=1.26f*torso) {
            float at=t/torso;
            float radius=.56f*drawWidth+(.68f*drawHip-.56f*drawWidth)*std::clamp(at,0.f,1.f);
            float u=std::abs(side)/std::max(radius,.25f*drawWidth);
            waist=ramp(-.04f,.43f,at)*(1-ramp(.70f,1.f,t/depth))*(1-ramp(.89f,1.91f,u));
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
            if (dist<nearest) {nearest=dist;inwardLeg=normal*(-1.f);}
            float weight=(1-ramp(.72f,2.2f,dist));
            // Blend at the knee rather than adding two narrowing fields.
            auto perpendicular=d-l.axis*along;
            leg=leg+perpendicular*weight;
            legWeight+=weight;
        }
        if (legWeight>0) shift=shift+leg*(.0025f*s.thinLeg*slimGain*join/std::max(1.f,legWeight));
        if (reach>0 && s.legLength && tallGain) {
            float z=(t-torso)/reach;
            float band=ramp(-.26f,.68f,z)*(1-ramp(.9f,1.22f,z))*std::min(1.f,legWeight);
            shift=shift-down*(std::min(.032f*h,.074f*drawReach)*s.legLength*.01f*band*tallGain*join);
        }
        if (!offsets.empty() && (shift.x || shift.y)) {
            float fade=1;
            if (!(pose.mask[i]>.90f)) {
                // Keep a soft band across the current silhouette, then
                // stop before pulling a second edge out of the background.
                auto inward=lateral*((side>0?-1.f:1.f)*std::max(2.f,.11f*width));
                float adjacent=std::max(coverage(p+inward),coverage(p-inward));
                fade=ramp(.08f,.90f,std::max({mask(p),adjacent*.85f,
                    .48f*coverage(p+inward*2),.48f*coverage(p-inward*2)}));
                // A hard 40% cutoff made tiny changes in coverage switch
                // edge suppression completely on and off between frames.
                if (x && x+1<w && y && y+1<h && mask(p)<.65f) {
                    auto contrast=[&](unsigned step) {
                        return std::abs(rgb[(i-step)*3+1]-rgb[(i+step)*3+1]);
                    };
                    float edge=ramp(36,96,float(std::max(contrast(1),contrast(w))));
                    fade*=1-.9f*edge*(1-ramp(.25f,.65f,mask(p)));
                }
                // For a bent or horizontal thigh the torso normal can run
                // along the clothing seam. Check toward the actual bone
                // and soften only the band with current interior support.
                if (join && nearest<1.85f && (s.thinLeg || s.legLength)) {
                    const float inside=std::min(coverage(p+inwardLeg),coverage(p+inwardLeg*.72f));
                    const float outside=coverage(p-inwardLeg*.45f);
                    const float band=ramp(.65f,.95f,inside)*(1-ramp(.2f,.7f,outside));
                    fade=std::max(fade,join*band*(1-ramp(.95f,1.85f,nearest)));
                }
            }
            if (waistGain && s.waist && waist) fade=outline.falloff(t/torso,side,drawWidth,fade);
            offsets[i]=shift*fade;
        }
        if (!(s.smooth || s.white) || !support || v.skin!=0 || !(pose.mask[i]>.55f)) continue;
        // Segmentation alone includes clothes. Restrict the colour pass
        // to plausible exposed skin and exclude the head and neck.
        if (t<.05f*width && std::abs(side)<.42f*width) continue;
        float visible=support*ramp(.55f,.91f,pose.mask[i])*skin(rgb+3*i);
        if (visible>0) v.skin=-visible*skinGain;
    }
    if (!offsets.empty()) {
        if (contour) {
            if (!elapsed || sample.skipped || (s.waist && sample.waistRisk>.05f) ||
                torsoError>.05f || ((s.thinLeg || s.legLength) && (legError>.05f || sample.legRisk>.05f)) ||
                (s.waist && waistGain<.9f) ||
                (s.thinLeg && slimGain<.9f) || (s.legLength && tallGain<.9f)) contour->clear();
            else contour->stabilize(offsets,rgb,w,h);
        }
        // Each cell is split along the down-right diagonal. Exchange only
        // between supported vertices, never across a gap or sign change.
        BodyGrid grid;
        const bool supported=grid.capture(pose,w,h);
        Point requested{},peak{};
        for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
            const auto i=y*w+x;
            auto& p=offsets[i];
            if (!p.x && !p.y) continue;
            requested.x+=std::abs(p.x); requested.y+=std::abs(p.y);
            peak.x=std::max(peak.x,std::abs(p.x));
            peak.y=std::max(peak.y,std::abs(p.y));
            if (!supported || !grid.covers(x,y,w,h)) continue;
            if (x && grid.covers(x-1,y,w,h)) BodyGrid::relax(p,offsets[i-1]);
            if (y && grid.covers(x,y-1,w,h)) BodyGrid::relax(p,offsets[i-w]);
            if (x && y && grid.covers(x-1,y-1,w,h)) BodyGrid::relax(p,offsets[i-w-1]);
        }
        // Limit a second envelope with the same slope, direction, holes
        // and peak as the request. A convex blend can then return the
        // strength lost at the edge without creating a new discontinuity.
        std::vector<Point> upper(offsets.size());
        auto limit=[](Point& a,Point b) {
            a.x=limitOffset(a.x,b.x,contourStep);
            a.y=limitOffset(a.y,b.y,contourStep);
        };
        for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
            auto i=y*w+x;
            auto& p=offsets[i];
            if (!p.x && !p.y) continue;
            auto& u=upper[i];
            // Fully supported torso vertices already have the requested
            // gain. Leg loss must never boost the centre of the waist.
            const auto delta=Point{x+.5f,y+.5f}-shoulders;
            const auto depth=hipDepth(dot(delta,lateral));
            const float reserve=hips && (s.thinLeg || s.legLength) ?
                ramp(.96f,1.15f,dot(delta,down)/depth) : 0.f;
            const float scale=supported?1.f+reserve:1.f;
            u={std::clamp(p.x*scale,-peak.x,peak.x),std::clamp(p.y*scale,-peak.y,peak.y)};
            if (x) {limit(p,offsets[i-1]);limit(u,upper[i-1]);}
            if (y) {limit(p,offsets[i-w]);limit(u,upper[i-w]);}
        }
        Point base{},room{};
        for (unsigned y=h;y-->0;) for (unsigned x=rows[y].last;x-->rows[y].first;) {
            auto i=y*w+x;
            auto& p=offsets[i];
            if (!p.x && !p.y) continue;
            auto& u=upper[i];
            if (x+1<w) {limit(p,offsets[i+1]);limit(u,upper[i+1]);}
            if (y+1<h) {limit(p,offsets[i+w]);limit(u,upper[i+w]);}
            base.x+=std::abs(p.x); base.y+=std::abs(p.y);
            room.x+=std::abs(u.x-p.x); room.y+=std::abs(u.y-p.y);
        }
        auto portion=[](float goal,float amount,float extra) {
            return extra>.001f?std::clamp((goal-amount)/extra,0.f,1.f):0.f;
        };
        const float kx=portion(requested.x,base.x,room.x),ky=portion(requested.y,base.y,room.y);
        for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
            auto i=y*w+x;
            auto p=offsets[i],u=upper[i];
            if (p.x || p.y) move(m.pixels[i],{x+.5f,y+.5f},
                {p.x+(u.x-p.x)*kx,p.y+(u.y-p.y)*ky});
        }
    }
    if ((s.legLength && !reach) || ((s.legLength || s.thinLeg) && !legs)) return finish(ShapeStatus::NoLegs);
    if (s.waist && !hips) return finish(ShapeStatus::NoPose);
    return finish(ShapeStatus::Applied);
}
}
