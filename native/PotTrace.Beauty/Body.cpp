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
    const float warm=ramp(16,38,g-b)*(1-ramp(72,105,red));
    return ramp(22,65,y)*(1-ramp(211,246,y))*ramp(2,15,red)*ramp(3,20,blue)*
           (1-ramp(68,105,red))*(1-ramp(94+32*warm,143+20*warm,blue))*(1-ramp(20,48,b-g));
}
struct Limb {
    Point start,axis;
    float len,radius;
    bool leg,skinOnly,upperArm;
    Point lo,hi;
};
// Signed inverse sampling, in the measured eye frame. The oval controls
// follow the silhouette. Feature radii follow the current eye distance.
struct FaceSculpt {
    const Face& f;
    const ShapeSettings& s;
    Point axis,down;
    float span;
    Point chin,mouth;
    Polygon lipOpening;
    FaceSculpt(const Face& face,const ShapeSettings& settings,Point right,float distance):
        f(face),s(settings),axis(right),down{-right.y,right.x},span(distance),
        chin(f.oval[f.oval.size()/2]),
        mouth(f.landmarks.size()==meshPoints?(f.landmarks[61]+f.landmarks[291])*.5f:(f.nose+chin)*.5f) {
        if (s.lipstick && f.landmarks.size()==meshPoints)
            for (auto id:{78,191,80,81,82,13,312,311,310,415,308,324,318,402,317,14,87,178,88,95})
                lipOpening.push_back(f.landmarks[id]);
    }
    float band(Point delta,float rx,float ry) const {
        const float x=dot(delta,axis)/(rx*span),y=dot(delta,down)/(ry*span);
        return 1-ramp(.04f,1.f,x*x+y*y);
    }
    bool inside(Point p,const Polygon& poly) const {
        bool in=false;
        Point a=poly.back();
        for (auto b:poly) {
            if ((a.y>p.y)!=(b.y>p.y) && p.x<a.x+(b.x-a.x)*(p.y-a.y)/(b.y-a.y)) in=!in;
            a=b;
        }
        return in;
    }
    Point visibleJaw(Point p) const {
        if (!f.gain.profile || f.oval.size()!=ovalIds.size()) return {};
        float weight=std::max(0.f,f.gain.profile-f.gain.jaw);
        const bool left=dot(f.nose-(f.leftEye+f.rightEye)*.5f,axis)>0;
        const auto cheek=f.oval[left?27:9]*.4f+f.oval[left?28:8]*.6f;
        const auto jaw=f.oval[left?24:12];
        weight*=1-(1-f.limits.profileJaw)*ramp(.08f,.46f,dot(p-f.oval[left?27:9],down)/span);
        const float side=left?-1.f:1.f;
        const float narrow=(s.narrow+.71f*s.smallFace)*band(p-cheek,1.29f,1.17f);
        const float lower=s.jaw*band(p-jaw,.91f,.80f);
        return (axis*(side*(.0021f*narrow+.0012f*lower))+down*(.0013f*lower))*(weight*span);
    }
    Point apply(Point p,RegionPixel& pixel,const unsigned char* rgb) const {
        if (f.landmarks.size()!=meshPoints || f.oval.size()!=ovalIds.size()) return {};
        auto& mesh=f.landmarks;
        const auto mid=(f.leftEye+f.rightEye)*.5f;
        const float x=dot(p-mid,axis)/span;
        const bool right=x>=0;
        const float side=right?1.f:-1.f;
        auto eye=right?f.rightEye:f.leftEye;
        auto cheek=f.oval[right?9:27], jaw=f.oval[right?12:24];
        auto brow=mesh[right?334:105];
        // Ear roots sit just outside the two lateral mesh vertices.
        auto ear=f.oval[right?8:28]+axis*(side*.09f*span);
        float inward=0,up=0;
        if (s.narrow) inward+=s.narrow*band(p-cheek,.72f,1.18f)*.00135f;
        if (s.cheek) inward+=s.cheek*band(p-cheek,.49f,.43f)*.0015f;
        if (s.jaw) inward+=s.jaw*band(p-jaw,.55f,.50f)*.0016f;
        if (s.vFace) inward+=s.vFace*band(p-(jaw+chin)*.5f,.54f,.58f)*.0019f;
        if (s.shortFace) up+=s.shortFace*band(p-(mouth+chin)*.5f,1.25f,.97f)*.00165f;
        if (s.chin) up-=s.chin*band(p-chin,.64f,.49f)*.00155f;
        Point shift=axis*(side*span*inward*ramp(0,.32f,std::abs(x)))+down*(span*up);
        if (s.nose) shift=shift+axis*(dot(p-f.nose,axis)*.0038f*s.nose*band(p-f.nose,.44f,.52f));
        if (s.mouth) shift=shift+(p-mouth)*(-.0028f*s.mouth*band(p-mouth,.72f,.37f));
        if (s.ears) shift=shift+(p-ear)*(-.0035f*s.ears*band(p-ear,.35f,.58f));
        if (s.brows) shift=shift+down*(span*.0012f*s.brows*band(p-brow,.48f,.24f));
        if (s.makeup()) {
            float color=.68f*s.blush*band(p-(eye+down*(.38f*span)),.45f,.34f)*pixel.skin;
            if (s.shadow) color+=.52f*s.shadow*band(p-(eye+brow)*.5f,.33f,.135f)*f.gain.eyes;
            if (s.lipstick && f.protect.size()>1 && !f.protect[1].empty() &&
                band(p-mouth,.75f,.58f) && inside(p,f.protect[1]) && !inside(p,lipOpening)) {
                // Reject teeth, the mouth opening and deep shadows.
                color+=s.lipstick*ramp(3,24,float(rgb[0])-rgb[1])*ramp(24,68,float(rgb[0]))*f.gain.skin;
            }
            if (color) pixel.kind=std::clamp(color*.01f,-1.f,1.f);
        }
        return shift;
    }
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
void PoseRegistration::clear() {
    SecureZeroMemory(patches.data(),sizeof(patches));
    width=height=0;
}

void PoseRegistration::align(Pose& pose,unsigned w,unsigned h,const unsigned char* rgb) {
    pose.matchedTorso=false;
    unsigned shoulders=0,hips=0;
    const auto& a=pose.joints[11];
    const auto& b=pose.joints[12];
    const float span=length(b.p-a.p);
    if (!rgb || !w || !h || w>384 || h>384 || pose.mask.size()!=size_t(w)*h ||
        !(a.confidence>=.6f && b.confidence>=.6f && span>=9 && span<std::max(w,h))) {
        clear();return;
    }
    if (width!=w || height!=h) {clear();width=w;height=h;}
    const int range=std::clamp(int(.12f*span+.5f),2,4);
    auto light=[&](int x,int y) {
        const auto c=rgb+3*(y*w+x);
        return (c[0]+2*c[1]+c[2])/4;
    };
    for (unsigned i=0;i<patches.size();++i) {
        auto& patch=patches[i];
        auto& joint=pose.joints[i];
        auto& p=joint.p;
        const int step=patch.step?patch.step:std::clamp(int(span/30),1,3);
        const int margin=4*step+range;
        if (!(joint.confidence>=.6f && joint.confidence<=1 && p.x>=margin && p.y>=margin &&
              p.x<int(w)-margin && p.y<int(h)-margin)) {patch={};continue;}
        // Search around this frame's observation, never the previous
        // screen location. Compare against a fixed patch so repeated
        // subpixel errors cannot walk the anchor into the background.
        if (patch.step && length(p-patch.joint)<.8f*span) {
            int best=INT_MAX,second=INT_MAX;
            Point fit{},runnerUp{};
            for (int y=int(p.y)-range;y<=int(p.y)+range;++y)
                for (int x=int(p.x)-range;x<=int(p.x)+range;++x) {
                    if (!(pose.mask[y*w+x]>.45f)) continue;
                    int error=0,k=0;
                    for (int v=-4;v<=4 && error<second;++v)
                        for (int u=-4;u<=4;++u)
                            error+=std::abs(light(x+u*step,y+v*step)-patch.light[k++]);
                    if (error>=second) continue;
                    Point candidate{x+patch.fraction.x,y+patch.fraction.y};
                    if (error<best) {
                        second=best;runnerUp=fit;
                        best=error;fit=candidate;
                    } else {second=error;runnerUp=candidate;}
                }
            // A fractional pan can tie two adjacent samples. Verify their
            // interpolated patch before accepting an otherwise ambiguous fit.
            if (best<=81*14 && second<best+81*2 && length(runnerUp-fit)<1.1f) {
                int error=0,k=0;
                for (int v=-4;v<=4;++v) for (int u=-4;u<=4;++u) {
                    const int first=light(int(fit.x)+u*step,int(fit.y)+v*step);
                    const int other=light(int(runnerUp.x)+u*step,int(runnerUp.y)+v*step);
                    error+=std::abs((first+other)/2-patch.light[k++]);
                }
                if (error+40<best) {best=error;fit=(fit+runnerUp)*.5f;second=INT_MAX;}
            }
            if (best<=81*12 && second>=best+81*2 && length(fit-p)<=range+.5f) {
                p=patch.joint=fit;
                if (joint.confidence>=.70f) {
                    if (i==11 || i==12) ++shoulders;
                    if (i==23 || i==24) ++hips;
                }
                continue;
            }
        }
        patch={};
        if (joint.confidence<.7f || !(pose.mask[int(p.y)*w+int(p.x)]>.55f)) continue;
        int lo=255,hi=0,k=0;
        for (int v=-4;v<=4;++v) for (int u=-4;u<=4;++u) {
            int value=light(int(p.x)+u*step,int(p.y)+v*step);
            lo=std::min(lo,value);hi=std::max(hi,value);
            patch.light[k++]=static_cast<unsigned char>(value);
        }
        if (hi-lo>=28) {
            patch.step=step;patch.joint=p;
            patch.fraction={p.x-std::floor(p.x),p.y-std::floor(p.y)};
        }
    }
    pose.matchedTorso=shoulders && shoulders+hips>=2;
}

bool BodyGrid::capture(const Pose& pose,unsigned w,unsigned h) {
    bits.fill(0);
    visible=0;
    joints={};
    if (!w || !h || w>extent || h>extent || pose.mask.size()!=size_t(w)*h) return false;
    // A seated or cropped subject may still have a reliable shoulder
    // and arm mesh. Only the lower strips require a visible pelvis.
    for (auto id:{11,12}) {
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
    for (unsigned id=0;id<pose.joints.size();++id) {
        const auto& [p,confidence]=pose.joints[id];
        if (!(confidence>=.60f && confidence<=1 && p.x>=0 && p.y>=0 && p.x<w && p.y<h &&
              covers(unsigned(p.x),unsigned(p.y),w,h))) continue;
        visible|=uint64_t(1)<<id;
        joints[id]=p;
    }
    if (has(11) && has(12)) return true;
    bits.fill(0);
    visible=0;
    return false;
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
        const int difference=std::abs(int(mean)-tiles[tile]);
        if (!linked || difference>=10) {tiles[tile]=mean;continue;}
        // Fade out the stabilizer across a moving tile. A binary decision
        // at four luma levels made neighbouring silhouette vertices pop.
        const float moving=ramp(4,10,float(difference));
        for (auto v=y;v<bottom;++v) for (auto u=x;u<right;++u) {
            auto& p=field[v*w+u];
            if (!p.x && !p.y) continue;
            const auto old=previous[v*w+u];
            p={std::lerp(settle(p.x,old.x),p.x,moving),std::lerp(settle(p.y,old.y),p.y,moving)};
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
    auto move=[&](RegionPixel& v,Point p,Point amount,bool face=false) {
        float edge=ramp(0,.065f,std::min({p.x/w,1-p.x/w,p.y/h,1-p.y/h}));
        auto bound=[face](float delta) {
            // Keep unit slope through ordinary adjustments. At high
            // combined strengths, reach the UV limit with zero slope.
            constexpr float limit=.035f, knee=.021f;
            if (!face) return std::clamp(delta,-limit,limit);
            if (std::abs(delta)<=knee) return delta;
            float t=std::min(1.f,(std::abs(delta)-knee)/(2*(limit-knee)));
            return std::copysign(knee+(limit-knee)*t*(2-t),delta);
        };
        v.dx=bound(v.dx+edge*amount.x/w);
        v.dy=bound(v.dy+edge*amount.y/h);
    };
    auto head=[&](Point center,Point axis,float radius,const FaceSculpt* face,float gain) {
        const bool profile=face && face->f.gain.profile>gain && (s.smallFace || s.narrow || s.jaw);
        const bool sculpt=face && s.sculpt() && (gain || s.makeup());
        // A hidden lower cheek need not disable a separately measured
        // forehead. Neither the jaw nor the occluded side gets its gain.
        const bool upper=s.smallHead && face && face->f.slim && face->f.gain.eyes>0 &&
            face->f.limits.eyes>0 && (face->f.gain.cheeks[0] || face->f.gain.cheeks[1]);
        if (!(radius>=6 && radius<=std::max(w,h)) || (!gain && !upper && !profile && !(face && s.makeup()))) return;
        Point down{-axis.y,axis.x};
        // Clip only the head component. A tilted shoulder line has its
        // own normal, independent of the roll of the eyes or the head.
        Point normal=down;
        float room=1.18f*radius,blend=.56f*radius;
        // Use the measured jaw depth instead of assuming that the
        // bottom of the head is a fixed multiple of its width.
        float tip=0,middle=0,centralRoom=room;
        if(s.smallHead && face && gain>0 && face->f.oval.size()==ovalIds.size()){
            const auto chin=face->f.chinAnchor()-center;
            const float depth=dot(chin,down)/radius;
            const float offset=dot(chin,axis)/radius;
            if(depth>.64f && depth<2.f && std::abs(offset)<.8f){
                tip=depth;middle=offset;
                centralRoom=(tip+.46f)*radius;
            }
        }
        const auto& left=pose.joints[11];
        const auto& right=pose.joints[12];
        if (s.smallHead && faces.size()<=1 && left.confidence>=.6f && right.confidence>=.6f &&
            left.confidence<=1 && right.confidence<=1 && pose.mask.size()==size_t(w)*h) {
            auto span=right.p-left.p;
            float width=length(span);
            if (width>=9 && width<.85f*std::max(w,h)) {
                auto side=span*(1/width);
                Point toward{-side.y,side.x};
                auto gap=(left.p+right.p)*.5f-center;
                if (dot(toward,down)<0) toward=toward*(-1.f);
                const float distance=dot(gap,toward);
                if (distance>.18f*width && distance<1.6f*width && std::abs(dot(gap,side))<.85f*width) {
                    normal=toward;
                    room=std::min(room,distance-std::min(.28f*width,.46f*distance));
                    blend=std::min(blend,.62f*room);
                    centralRoom=std::min(centralRoom,distance-std::min(.18f*width,.26f*distance));
                }
            }
        }
        float extent=radius*(s.smallHead?3.2f:2.2f);
        for(int y=std::max(0,int(center.y-extent));y<std::min(int(h),int(center.y+extent+1));++y)
            for(int x=std::max(0,int(center.x-extent));x<std::min(int(w),int(center.x+extent+1));++x) {
                Point p{x+.5f,y+.5f};
                auto d=p-center;
                float u=dot(d,axis)/radius,v=dot(d,down)/radius;
                auto shift=Point{};
                if (face && s.smallFace) {
                    const float radial=std::sqrt(u*u+.73f*v*v);
                    float band=1-ramp(.65f,1.58f,radial);
                    band*=1-ramp(.92f,1.45f,v);
                    // Keep the centre nearly affine. A diamond-shaped
                    // falloff would kink the cheek across either axis
                    // and stretch the eye corners on negative settings.
                    band*=.5f+.5f*ramp(.30f,.92f,radial);
                    shift=(d-down*(.3f*dot(d,down)))*(s.smallFace*.00185f*band);
                }
                if (sculpt && std::abs(u)<2 && std::abs(v)<2)
                    shift=shift+face->apply(p,m.pixels[y*w+x],rgb+3*(y*w+x));
                shift=shift*gain;
                if (s.smallHead) {
                    auto fromHead=d+down*(radius*.28f);
                    // Only the central jaw may use additional clearance.
                    // Preserve the stricter shoulder plane at the sides.
                    const float central=tip?1-ramp(.42f,1.f,std::abs(u-middle)):0;
                    const float available=room+central*(centralRoom-room)-dot(d,normal);
                    const float z=(v+.28f)*.82f-(tip?std::max(0.f,.82f-.87f/tip)*std::max(0.f,v):0);
                    float band=1-ramp(1.18f,2.28f,std::sqrt(u*u+z*z));
                    if(tip){
                        band*=1-ramp(tip-.40f,tip+.46f,v);
                        band*=ramp(0,blend,available);
                    } else band*=(1-ramp(1.f,1.8f,v))*ramp(0,blend,available);
                    // A pose-only head has no chin contour. Move its pivot
                    // closer to the jaw and ease out the lower part before
                    // the shirt, especially on a turned head.
                    if(!face) {
                        fromHead=d-down*(radius*.08f);
                        band*=1.f-.48f*ramp(.12f,.82f,v);
                    }
                    auto delta=fromHead*(s.smallHead*.00185f*band);
                    // The inverse sample must stay on the head side too.
                    float depth=dot(delta,normal);
                    if (depth>available && depth>0) delta=delta*(std::max(0.f,available)/depth);
                    // A shadow at the lower jaw should not resize the
                    // forehead. Only the upper head can use the independent
                    // orbital fit, and only with two currently visible cheeks.
                    float cranialGain=gain;
                    if (upper) {
                        const float support=std::min(face->f.limits.eyes,face->f.gain.eyes);
                        const bool bilateral=face->f.gain.cheeks[0] && face->f.gain.cheeks[1];
                        const float extentY=bilateral?.72f:-.08f;
                        cranialGain+=std::max(0.f,support-gain)*(1-ramp(bilateral?-.15f:-.58f,extentY,v));
                    }
                    shift=shift+delta*cranialGain;
                }
                if (profile) shift=shift+face->visibleJaw(p);
                auto& pixel=m.pixels[y*w+x];
                // The limiter still applies to existing eye and jaw offsets.
                if (shift.x || shift.y || pixel.dx || pixel.dy) move(pixel,p,shift,face!=nullptr);
            }
    };
    // As a distant face resolves, transfer only the scale-dependent
    // part of small-head to its mesh. Never compensate for occlusion.
    float poseHead=faces.empty()?1.f:0.f;
    if ((s.smallHead || s.face()) && faces.size()<=maxFaces) for (const auto& f:faces) {
        Point across=f.rightEye-f.leftEye,mid=(f.leftEye+f.rightEye)*.5f;
        float span=length(across);
        if (s.smallHead && faces.size()==1) {
            const float scale=faceWarpScale(span);
            if (scale==0 || f.gain.jaw>0)
                poseHead=1-std::max(scale,f.gain.jaw);
            else if (sample.automaticPortrait && !sample.paused && f.timed && !f.gain.eyes &&
                     (f.gain.profile>0 || (f.limits.skin>0 && std::abs(dot(f.nose-mid,across))>.42f*span*span)) &&
                     pose.joints[0].confidence>=.84f &&
                     pose.joints[7].confidence>=.8f && pose.joints[8].confidence>=.8f)
                poseHead=1.f;
        }
        if (!(span>=10) || f.oval.size()<3) continue;
        auto axis=across*(1/span);
        float lo=0,hi=0;
        std::array<float,ovalIds.size()> projected{};
        const bool dense=f.oval.size()==projected.size();
        for (size_t i=0;i<f.oval.size();++i) {
            float u=dot(f.oval[i]-mid,axis);
            lo=std::min(lo,u);hi=std::max(hi,u);
            if (dense) projected[i]=u;
        }
        const float overlapRadius=std::clamp((hi-lo)*.5f,.82f*span,1.75f*span);
        // A local contour correction near the ear should not resize
        // the entire head. Require three points near each projected
        // extreme. Keep the full extent for the multi-person veto.
        if (dense) {
            std::sort(projected.begin(),projected.end());
            lo=std::max(lo,projected[2]-.02f*span);
            hi=std::min(hi,projected[projected.size()-3]+.02f*span);
        }
        float radius=std::clamp((hi-lo)*.5f,.82f*span,1.75f*span);
        if (f.slim) {
            const float scale=length(f.slim->across)/span;
            if (std::abs(scale-1)<.09f) radius*=scale;
        }
        auto center=mid+axis*((hi+lo)*.5f)+Point{-axis.y,axis.x}*(radius*.32f);
        bool overlap=false;
        for (auto& other:faces) {
            if (&other==&f) continue;
            const float separation=length((other.leftEye+other.rightEye)*.5f-mid);
            if (separation<std::max(2*overlapRadius,1.2f*(span+length(other.rightEye-other.leftEye)))) overlap=true;
        }
        FaceSculpt sculpt(f,s,axis,span);
        if (!overlap) head(center,axis,radius,&sculpt,f.gain.jaw);
    }
    auto finish=[&](ShapeStatus status) {
        if (s.smallHead || s.face() || s.geometry()) constrainSampling(m);
        return status;
    };
    // Invalidate the whole fit only before a torso is associated. A
    // partial result can report NoPose for one requested region while
    // other regions still have independent, current-frame support.
    auto reject=[&](ShapeStatus status) {
        if (motion) *motion={};
        return finish(status);
    };
    if (!s.body() && !(s.smallHead && poseHead)) return reject(ShapeStatus::FaceOnly);
    if (pose.mask.size()!=w*h || faces.size()>1) return reject(ShapeStatus::NoPose);
    auto ok=[&](int i) {
        const auto& j=pose.joints[i];
        return j.confidence>=.60f && j.confidence<=1 && j.p.x>=0 && j.p.y>=0 && j.p.x<w && j.p.y<h;
    };
    auto joint=[&](int i){return pose.joints[i].p;};
    const bool paired=ok(11) && ok(12);
    Point shoulders=paired?(joint(11)+joint(12))*.5f:Point{};
    float width=paired?length(joint(12)-joint(11)):0.f;
    if (width>=.85f*std::max(w,h)) return reject(ShapeStatus::NoPose);
    auto mask=[&](Point p) {
        if (!(p.x>=0 && p.x<w && p.y>=0 && p.y<h)) return 0.f;
        auto v=pose.mask[unsigned(p.y)*w+unsigned(p.x)];
        return v>=0 && v<=1 ? v : 0.f;
    };
    // Associate the independent face and pose detections before applying
    // any body deformation, even when each detector reports one subject.
    if (faces.size()==1 && ok(0)) {
        const auto& f=faces.front();
        float span=length(f.rightEye-f.leftEye);
        if (length(f.nose-joint(0))>std::max(.32f*width,.95f*span)) return reject(ShapeStatus::NoPose);
    }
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
    // Overlapping shoulders can exchange left/right labels on a turn.
    // Confirm a visible fragment in its own frame of reference. A missing
    // observation invalidates it. Never draw at an old point or mask.
    auto fragment=[&](unsigned index,Point center,float& len) {
        if (!motion || !sample.automaticPortrait || sample.paused) return 1.f;
        auto& old=motion->fragments[index];
        // Only re-use the gain after a brief lapse, never the missing
        // coordinates. The current endpoints and strip must pass again.
        const bool recovery=index<8 && old.strength>.45f && m.key.frame==old.key.frame+2 &&
            sample.ms-old.ms<=42 && length(center-old.center)<.23f*len &&
            std::abs(old.length-len)<.16f*len;
        const bool follows=old.count && old.key.target==m.key.target && (m.key.frame==old.key.frame+1 || recovery) &&
            sample.follows(old.ms) && sample.ms>old.ms && !sample.skipped &&
            length(center-old.center)<.48f*len && std::abs(old.length-len)<.32f*len;
        unsigned count=follows?std::min(3u,old.count+1):1u;
        float gain=0;
        if (follows) {
            const float dt=float(sample.ms-old.ms);
            if (count>=3) gain=recovery?.72f*old.strength:std::min(1.f,old.strength+dt/100.f);
            if (std::abs(len-old.length)<.20f*len) len+=(old.length-len)*(95.f/(95.f+dt));
        }
        old={m.key,sample.ms,center,len,gain,count};
        return gain;
    };
    // A cropped limb has its own scale. Do not infer a pelvis, a second
    // shoulder or a missing endpoint. Require a continuous strip of the
    // current mask, including the interior between two visible joints.
    auto segment=[&](int a,int b,bool leg,float portion) {
        const int strength=leg?s.thinLeg:s.thinArm;
        const float certainty=confidence({a,b});
        if ((!strength && !s.skin()) || certainty<.60f || (!faces.empty() && !ok(0))) return false;
        const unsigned id=leg?a-19:a-11;
        const bool establishedLimb=motion && sample.automaticPortrait && !sample.paused &&
            motion->fragments[id].strength>0 && motion->fragments[id].key.target==m.key.target &&
            motion->fragments[id].key.frame+1==m.key.frame && sample.follows(motion->fragments[id].ms);
        if (certainty<.75f && !establishedLimb) return false;
        const auto start=joint(a),delta=joint(b)-start;
        const float len=length(delta);
        if (len<9 || len>.54f*std::max(w,h)) return false;
        // A pair can cross even when the pelvis is out of frame. Refuse
        // the shared segment instead of narrowing the same pixels twice.
        const int other=(a%2)?1:-1;
        if (confidence({a+other,b+other})>=.60f) {
            const auto across=start-joint(a+other),end=joint(b)-joint(b+other);
            if (dot(across,end)<=0 || length(across+end)<.46f*len) return false;
        }
        // With an occluded end, use only the longest continuous
        // foreground run. Both joints are still measured. Never span
        // a hole or add two short runs on opposite sides of an object.
        const int steps=std::max(12,int(std::ceil(len)));
        int first=0,last=0,begin=0;
        for(int k=0;k<=steps;++k) {
            if(coverage(start+delta*(float(k)/steps))<.62f)begin=k+1;
            else if(k-begin>last-first){first=begin;last=k;}
        }
        if(last-first<std::max(8, int(std::ceil(.56f*steps))))return false;
        const float lo=float(first)/steps,hi=float(last)/steps;
        float scale=len;
        const float confirmed=fragment(id,start+delta*.5f,scale)*
            (.60f+.40f*ramp(.60f,.78f,certainty))*ramp(.42f,.84f,hi-lo);
        if (!confirmed || portion<=0) return false;
        const float radius=scale*(leg?(a<25?.24f:.17f):(a<13?.22f:.18f));
        const auto axis=delta*(1/len);
        const float gain=sample.paused?1.f:std::min(trendLimit(sample.bodyRisk),
            trendLimit(leg?sample.legRisk:sample.waistRisk));
        const float band=1.85f*radius;
        const int x0=std::max(0,int(std::min(start.x,joint(b).x)-band));
        const int x1=std::min(int(w),int(std::max(start.x,joint(b).x)+band+1));
        const int y0=std::max(0,int(std::min(start.y,joint(b).y)-band));
        const int y1=std::min(int(h),int(std::max(start.y,joint(b).y)+band+1));
        for (int y=y0;y<y1;++y) for(int x=x0;x<x1;++x) {
            const Point p{x+.5f,y+.5f},d=p-start;
            const float t=(dot(d,axis)/len-lo)/(hi-lo);
            if (t<=0 || t>=1) continue;
            const Point side{-axis.y,axis.x};
            const Point normal=side*dot(d,side);
            const float dist=length(normal)/radius;
            if (dist>=1.85f) continue;
            const auto i=y*w+x;
            auto& v=m.pixels[i];
            const float local=ramp(0,.3f,t)*(1-ramp(.8f,1.f,t))*(1-ramp(.76f,1.85f,dist));
            const float inside=ramp(.48f,.90f,coverage(p-normal*.56f));
            if (strength && inside) move(v,p,normal*(strength*.0024f*local*inside*gain*confirmed*portion));
            if (s.skin() && !v.skin && dist<1.18f)
                v.skin=-confirmed*local*ramp(.55f,.91f,mask(p))*skin(rgb+3*i);
        }
        return true;
    };
    auto isolatedLimbs=[&](bool leg,float portion=1.f) {
        bool found=false;
        for(int i:{0,1}) {
            int start=(leg?23:11)+i;
            found|=segment(start,start+2,leg,portion);
            found|=segment(start+2,start+4,leg,portion);
        }
        return found;
    };
    // A forearm can exit the bottom of the frame before the elbow.
    // Start from a measured wrist and hand. Follow both mask edges
    // down to the crop, never the model's projected off-screen elbow.
    auto croppedArm=[&](int side) {
        const int wrist=15+side;
        if(!s.thinArm || !sample.automaticPortrait || sample.paused || sample.skipped || !motion ||
            ok(13+side) || !paired || width<28 || confidence({wrist,11,12})<.72f ||
            confidence({17+side,19+side})<.6f)return false;
        const auto start=joint(wrist);
        const Point fingers=(joint(17+side)+joint(19+side))*.5f;
        const int top=int(start.y);
        const int rows=int(h)-top;
        if(rows<13 || rows>width || start.y-fingers.y<.06f*width ||
           std::abs(start.x-shoulders.x)<.40f*width || start.y<shoulders.y)return false;
        const int reach=std::max(6,int(.32f*width));
        struct Strip {float center,radius;};
        std::vector<Strip> spans;
        spans.reserve(rows);
        int mid=int(start.x);
        bool exposed=false;
        float radius=0;
        for(int y=top;y<int(h);++y) {
            // If a sleeve and torso share a single mask, the wrist
            // still needs a distinct, connected strip of visible skin.
            auto foreground=[&](int x) {
                if(mask({float(x),float(y)})<=.55f)return false;
                return !exposed || skin(rgb+3*(y*w+x))>.065f;
            };
            if(!foreground(mid))break;
            int l=mid,r=mid;
            while(l>mid-reach && foreground(l-1))--l;
            while(r<mid+reach && foreground(r+1))++r;
            float half=.5f*(r-l+1);
            if(!exposed && (l==mid-reach || r==mid+reach || half>.27f*width)) {
                exposed=true;
                --y;
                continue;
            }
            if(l<1 || r>=int(w)-1 || half<.055f*width || half>.27f*width ||
               l==mid-reach || r==mid+reach || std::abs(l+r-2*mid)>(y==top?.24f:.13f)*width)break;
            mid=(l+r+1)/2;
            spans.push_back({.5f*(l+r+1),half});
            radius+=half;
        }
        const int visible=int(spans.size());
        if(visible<12 || visible<.58f*rows)return false;
        radius/=visible;
        if(visible<1.18f*radius)return false;
        float size=radius*2;
        const auto amount=fragment(9+side,start,size)*trendLimit(sample.waistRisk);
        if(!amount)return false;
        for(int row=0;row<visible;++row) {
            const auto [center,half]=spans[row];
            const float reachX=.5f*half+.25f*size;
            const float end=visible==rows?1.f:ramp(0,.3f,float(visible-1-row)/visible);
            const float taper=ramp(0,.42f,float(row)/visible)*end;
            for(int x=std::max(0,int(center-1.6f*reachX));x<int(w) && x<center+1.6f*reachX;++x) {
                float dx=x+.5f-center;
                float k=taper*(1-ramp(.75f,1.6f,std::abs(dx)/reachX))*amount;
                move(m.pixels[(top+row)*w+x],{x+.5f,top+row+.5f},{dx*k*.0018f*s.thinArm,0});
            }
        }
        return true;
    };
    const bool croppedLeft=croppedArm(0),croppedRight=croppedArm(1);
    // Ear-to-shoulder depth remains measurable in profile when the
    // projected shoulder width collapses. A rear head needs both ears
    // and no competing face. Never infer eyes or a jaw from this fit.
    const bool bothEars=(faces.empty() || poseHead==1.f) && confidence({7,8,11,12})>=.78f;
    const bool rear=faces.empty() && bothEars && !ok(0);
    const bool cranial=paired && (rear || (ok(0) && (ok(7)||ok(8))));
    const Point ears=ok(7)&&ok(8)?(joint(7)+joint(8))*.5f:joint(ok(7)?7:8);
    // The projected nose jumps in and out of a side silhouette. Let the
    // better supported ears locate the centre as the nose disappears.
    const float noseWeight=bothEars?.5f*ramp(.62f,.99f,confidence({0})): .5f;
    const Point skull=rear?ears:ears+(joint(0)-ears)*noseWeight;
    const auto neckVector=shoulders-skull;
    const float headDepth=cranial?length(neckVector):0.f;
    const bool localOnly=!s.torso() && !s.manual() && !s.neck && !s.shoulders && !s.legLength && !s.thinLeg;
    const bool headFit=cranial && headDepth>=13 && headDepth<.42f*std::max(w,h) &&
        confidence({11,12})>=.8f && coverage(skull)>.7f && coverage(skull+neckVector*.45f)>.7f &&
        (bothEars || (confidence({0})>=.75f && std::max(confidence({7}),confidence({8}))>=.75f));
    const bool profile=headFit && headDepth>width;
    float measuredDepth=headDepth;
    const float established=headFit && (s.smallHead || s.thinArm)?fragment(8,skull,measuredDepth):0.f;
    if (width<9 || (profile && localOnly)) {
        if (contour) contour->clear();
        if (motion && motion->ms) {
            auto fragments=motion->fragments;
            *motion={};
            motion->fragments=fragments;
        }
        const bool canHead=profile && poseHead && s.smallHead && !sample.skipped;
        if (canHead) {
            const float gain=established*poseHead*trendLimit(sample.faceRisk);
            head(skull,{neckVector.y/headDepth,-neckVector.x/headDepth},measuredDepth*.53f,nullptr,gain);
        }
        const bool arm=isolatedLimbs(false) || croppedLeft || croppedRight;
        const bool leg=isolatedLimbs(true);
        if (s.torso() || s.neck || s.shoulders || s.manual() || (s.thinArm && !arm) ||
            (s.smallHead && poseHead && !canHead) || (!arm && !leg && !canHead))
            return finish(ShapeStatus::NoPose);
        return finish(s.legLength || (s.thinLeg && !leg)?ShapeStatus::NoLegs:ShapeStatus::Applied);
    }
    // Match only one subject across adjacent observations. The prior
    // skeleton measures residuals, never a source of drawing coordinates.
    float torsoError=0,legError=0,headError=0;
    unsigned elapsed=0;
    if (motion) {
        auto& last=*motion;
        Point axis=joint(12)-joint(11),vertical{-axis.y,axis.x};
        if (ok(23) && ok(24) && dot(vertical,joint(23)+joint(24)-shoulders*2)<0)
            vertical=vertical*(-1.f);
        std::array<unsigned char,27> colors{},localColors{},wideColors{};
        int difference=0,localDifference=0,wideDifference=0,texture=0,priorTexture=0,low=255,high=0;
        const int radius=std::clamp(int(width*.12f+.5f),3,8);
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
            // Coarse stripes can move the entire 5x5 sample across an edge.
            // Check their mean at the scale of the shoulder separation too.
            int wide[3]{};
            for (int v=-radius;v<radius;++v) for (int u=-radius;u<radius;++u) {
                auto xx=std::clamp(int(x)+u,0,int(w)-1),yy=std::clamp(int(y)+v,0,int(h)-1);
                for (unsigned c=0;c<3;++c) wide[c]+=rgb[3*(yy*w+xx)+c];
            }
            const int area=4*radius*radius;
            for (unsigned c=0;c<3;++c) {
                colors[3*i+c]=rgb[3*(y*w+x)+c];
                wideColors[3*i+c]=uint8_t((wide[c]+area/2)/area);
                wideDifference+=std::abs(wideColors[3*i+c]-last.wideColors[3*i+c]);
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
        // A late detector can drop one or two fits without dropping a
        // single presentation. Reuse only the scalar gains when fresh
        // textured joint matches and shirt colour confirm the same body.
        const bool reacquired=pose.matchedTorso && sample.automaticPortrait && !sample.skipped &&
            !sample.paused && last.key.frame && m.key.frame>=last.key.frame+2 &&
            m.key.frame<=last.key.frame+3 && sample.ms>last.ms && sample.ms-last.ms<=52 &&
            confidence({11,12,23,24})>=.70f && localDifference<27*10 && wideDifference<27*8;
        const bool lost=last.key.frame && m.key.frame && (reacquired || m.key.frame==last.key.frame+2 ||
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
        // A single missed Present can move point samples across clothing
        // edges. Only a separately verified current image can use local
        // colour agreement instead. It cannot also skip a detector fit.
        const bool verifiedGap=sample.skipped && !lost && pose.verified && sample.ms>last.ms &&
            sample.ms-last.ms<=50 && localDifference<27*7 && std::min(texture,priorTexture)>=27*5;
        if (gap && ((lost && sample.skipped) || (!reacquired && (high-low<14 || (!verifiedGap && difference>27*10))) ||
            !ok(23) || !ok(24) || last.joints[23].confidence<.7f || last.joints[24].confidence<.7f))
            same=false;
        sample.skipped=gap;
        auto clearTorso=[&] {
            auto fragments=last.fragments;
            last={};
            last.fragments=fragments;
        };
        if (!same) clearTorso();
        else {
            auto change=[&](int a,int b) {
                if (!ok(a) || !ok(b) || last.joints[a].confidence<.60f || last.joints[b].confidence<.60f)
                    return 0.f;
                Point bone=joint(b)-joint(a);
                return length(bone-(old(b)-old(a)))/std::max(.25f*width,length(bone));
            };
            torsoError=std::max({change(11,12),change(11,23),change(12,24),change(23,24)});
            legError=std::max({change(23,25),change(24,26),change(25,27),change(26,28)});
            // The projected ear span can be just a few pixels in profile.
            // Measure the head against the shoulder frame, with a pixel
            // tolerance for landmark quantization rather than the ear span.
            auto drift=[&](int id) {
                if (!ok(id) || last.joints[id].confidence<.60f) return 0.f;
                return std::max(0.f,length(joint(id)-old(id)-translation)-1.25f)/width;
            };
            headError=std::max({drift(0),drift(7),drift(8)});
            // Both neighborhoods must retain texture and reliable joints.
            // A uniform replacement with the same mean color fails here.
            // A turn already attenuates the warp through residualLimit.
            // Do not also restart its confirmation on a moving shirt edge.
            const bool stableFabric=!gap && width>=30 && torsoError<=.14f && wideDifference<27*14;
            if (difference>=27*32 && ((gap && !verifiedGap) || (localDifference>=27*14 && !stableFabric) || torsoError>.18f ||
                std::min(texture,priorTexture)<27*8 ||
                confidence({11,12,23,24})<.70f || last.joints[11].confidence<.70f ||
                last.joints[12].confidence<.70f || last.joints[23].confidence<.70f ||
                last.joints[24].confidence<.70f)) clearTorso();
            if (gap && std::max({legError,headError,torsoError})>.1f) clearTorso();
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
        last.joints=pose.joints;last.colors=colors;last.localColors=localColors;last.wideColors=wideColors;
    }
    auto geometry=[&](MotionStrength BodyMotion::* group,float quality,float error,float upper=1.f) {
        float cap=std::min(upper,ramp(.60f,.75f,quality));
        if (!motion) return cap;
        float local=(group==&BodyMotion::waist || group==&BodyMotion::upper)?sample.waistRisk:
                    group==&BodyMotion::head?sample.faceRisk:sample.legRisk;
        if (!sample.paused) {
            // A one-pixel correction on each hip otherwise changes the
            // strength of the whole torso. Allow for grid precision only
            // on consecutive, fully supported detections.
            const float reliability=ramp(.80f,.90f,quality)*ramp(.85f,.95f,upper);
            const float noise=elapsed?reliability*std::min(.03f,1.6f/width):0.f;
            cap=std::min({cap,trendLimit(sample.bodyRisk),trendLimit(local),
                          residualLimit(error,.05f+noise,.18f)});
        }
        // The first usable pose can arrive after the opening thumbnail.
        // Only seed a directly supported region, never an uncertain limb.
        const bool upperBody=group==&BodyMotion::head || group==&BodyMotion::upper;
        const bool reentry=!elapsed && established>=.95f && upperBody;
        const bool recovering=upperBody && sample.opening && !pose.verified && (motion->*group).confirming();
        const bool first=!elapsed && (sample.measuredOpening || sample.opening);
        if (sample.automaticPortrait && !sample.skipped && quality>=.85f &&
            (((first || recovering) && cap>=.95f) || (reentry && cap>.35f)))
            (motion->*group).startMeasured(sample.ms,cap);
        return (motion->*group).update(sample,cap,quality>=.70f);
    };
    // A distant head can be too small for the 468-point detector.
    bool headValid=false;
    if (poseHead && cranial) {
        if (headDepth>.2f*width && headDepth<1.5f*width && mask(skull)>.55f &&
            (!rear || (coverage(skull+neckVector*.4f)>.66f && length(joint(7)-joint(8))>.08f*width))) {
            headValid=true;
            auto quality=bothEars?confidence({7,8,11,12}):
                std::min(confidence({0,11,12}),std::max(confidence({7}),confidence({8})));
            const float gain=geometry(&BodyMotion::head,quality,headError);
            float radius=std::clamp(.53f*measuredDepth,.22f*width,.45f*width);
            if (motion) {
                auto& old=motion->headRadius;
                if (elapsed && old>0 && headError<.08f && std::abs(old-radius)<.18f*radius)
                    radius+=(old-radius)*(94.f/(94.f+elapsed));
                old=radius;
            }
            if (s.smallHead) head(skull,{neckVector.y/headDepth,-neckVector.x/headDepth},radius,nullptr,gain*poseHead);
        }
    }
    if (motion && !headValid) {motion->head={};motion->headRadius=0;}
    if (!s.body()) return finish(headValid?ShapeStatus::Applied:ShapeStatus::NoPose);
    bool hips=ok(23)&&ok(24);
    Point pelvis=hips?(joint(23)+joint(24))*.5f:shoulders;
    float torso=length(pelvis-shoulders);
    hips=hips && torso>.4f*width && torso<3.5f*width;
    auto shoulderAxis=(joint(12)-joint(11))*(1/width);
    Point down=hips?(pelvis-shoulders)*(1/torso):Point{-shoulderAxis.y,shoulderAxis.x};
    if (!hips && (ok(0)?dot(down,shoulders-joint(0))<0:down.y<0)) down=down*(-1.f);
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
    if (hips && (s.torso() || s.skin())) {
        auto a=shoulders-down*(.18f*torso),b=pelvis+down*(.26f*torso);
        float r=1.91f*std::max(.56f*drawWidth,.68f*drawHip);
        include({std::min(a.x,b.x)-r,std::min(a.y,b.y)-r},{std::max(a.x,b.x)+r,std::max(a.y,b.y)+r});
    }
    auto includeDisk=[&](Point center,float radius) {
        Point d{radius,radius};
        include(center-d,center+d);
    };
    if (s.skin() || s.shoulders || s.neck || s.thinArm) includeDisk(shoulders,1.05f*width);
    auto add=[&](int a,int b,float radius,bool leg,bool skinOnly=false) {
        if (!ok(a) || !ok(b)) return;
        if (!s.skin() && !(leg?(s.thinLeg || s.legLength):s.thinArm)) return;
        if (!leg && (mask(joint(b))<.45f || coverage((joint(a)+joint(b))*.5f)<.45f)) return;
        Point d=joint(b)-joint(a);
        float len=length(d);
        if (len<5 || len>=width*2.4f) return;
        float limbWidth=drawWidth;
        float r=2.2f*radius*limbWidth;
        Point lo{std::min(joint(a).x,joint(b).x)-r,std::min(joint(a).y,joint(b).y)-r};
        Point hi{std::max(joint(a).x,joint(b).x)+r,std::max(joint(a).y,joint(b).y)+r};
        include(lo,hi);
        limbs.push_back({joint(a),d*(1/len),len,radius*limbWidth,leg,skinOnly,a==11 || a==12,lo,hi});
    };
    for (int i:{0,1}) {
        add(11+i,13+i,.17f,false);add(13+i,15+i,.135f,false);
        if (hips) {add(23+i,25+i,.235f,true);add(25+i,27+i,.17f,true);}
        if (s.skin()) {
            add(15+i,19+i,.12f,false,true);
            if (hips) add(27+i,31+i,.12f,true,true);
        }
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
    // A manual brush follows torso coordinates, not a fixed screen pixel.
    // Zero is the waist. Negative Y travels up to the shoulder line.
    const auto [center,brushRadius]=BodyBrush::place(s,shoulders,pelvis,width);
    const bool brush=s.manual() && hips && coverage(center)>.55f;
    if (brush) includeDisk(center,brushRadius);
    float waistSupport=hips?mask((shoulders+pelvis)*.5f):0;
    if (hips) for (float side:{-1.f,1.f})
        waistSupport=std::min(waistSupport,mask((shoulders+pelvis)*.5f+lateral*(side*.21f*width)));
    float facing=std::min(ramp(.10f,.38f,std::abs(hipOrder)/width),
                          ramp(.32f,.75f,std::abs(dot(joint(12)-joint(11),lateral))/width));
    const float waistGain=geometry(&BodyMotion::waist,hips?confidence({11,12,23,24}):0,torsoError,
                                   std::min(facing,ramp(.50f,.87f,waistSupport)));
    WaistOutline outline;
    if (waistGain && s.torso()) outline.fit(shoulders,down,lateral,torso,drawWidth,coverage);
    float legs=hips && !crossed ? confidence({11,12,23,24,25,26}):0;
    if (legs && (mask(joint(25))<=.45f || mask(joint(26))<=.45f)) legs=0;
    float separation=std::abs(dot(joint(25)-joint(26),lateral))/width;
    if (ok(27) && ok(28)) separation=std::min(separation,std::abs(dot(joint(27)-joint(28),lateral))/width);
    float apart=ramp(.06f,.30f,separation);
    float slimGain=geometry(&BodyMotion::slim,legs,legError,apart);
    float tallGain=geometry(&BodyMotion::length,reach?std::min(legs,confidence({27,28})):0,legError,apart);
    float skinGain=motion?motion->skin.update(sample,ramp(.60f,.75f,confidence({11,12})),true,true):1.f;
    const float upperGain=geometry(&BodyMotion::upper,confidence({11,12}),torsoError,
        ramp(.40f,.85f,coverage(shoulders)));
    const bool hasNeck=ok(0) && mask(joint(0))>.5f && dot(shoulders-joint(0),down)>.24f*width &&
                       dot(shoulders-joint(0),down)<1.4f*width;
    // In a cropped portrait the elbow can be outside the frame. Fit
    // only a short, continuous run of exposed skin on the measured
    // shoulder silhouette. Never extend the inferred edge to a forearm.
    float shoulderEdge[2]{};
    if (s.thinArm && !hips && hasNeck && faces.size()==1 && width>=32) {
        for (int j:{0,1}) {
            const float sign=j?1.f:-1.f;
            int armSide=dot(joint(11)-shoulders,lateral)*sign>0 ? 0 : 1;
            if (ok(13+armSide) || (armSide?croppedRight:croppedLeft)) continue;
            float sum=0,lo=width,hi=0;
            auto exposed=[&](Point p) {
                if (mask(p)<.74f) return 0.f;
                const auto color=rgb+3*(unsigned(p.y)*w+unsigned(p.x));
                return skin(color)*ramp(56,115,float(color[1]));
            };
            int count=0;
            for (int k=-3;k<=2;++k) {
                const auto base=shoulders+down*(k*.066f*width);
                const auto outward=lateral*sign;
                if (coverage(base+outward*(.29f*width))<.7f) continue;
                for (float r=.30f*width;r<.81f*width;r+=1) {
                    auto edge=base+outward*r;
                    const auto outside=edge+outward*(.045f*width);
                    // A crop is not evidence of a silhouette. Both sides
                    // of the transition must be visible in this frame.
                    if (outside.x<.5f || outside.y<.5f || outside.x>w-.5f || outside.y>h-.5f) break;
                    if (coverage(edge)>.5f && (exposed(edge)>.25f || exposed(outside)>.2f)) continue;
                    if (r>.39f*width && exposed(edge-outward*(.092f*width))>.52f &&
                        exposed(edge-outward*(.16f*width))>.52f &&
                        (coverage(outside)<.28f || exposed(outside)<.14f)) {
                        sum+=r;lo=std::min(lo,r);hi=std::max(hi,r);++count;
                    }
                    break;
                }
            }
            if (count>=4 && hi-lo<.32f*width) shoulderEdge[j]=sum/count;
        }
    }
    // A briefly exposed shoulder is not a confirmed arm. Give each
    // inferred side its own confirmation, independent of torso age.
    // Always discard a missing edge before applying any deformation.
    float edgeGain[2]{upperGain,upperGain};
    if (motion) for (int j:{0,1}) {
        float local=motion->armEdge[j].update(sample,shoulderEdge[j]?1.f:0.f);
        edgeGain[j]=std::min(upperGain,local);
        if (!edgeGain[j]) shoulderEdge[j]=0;
    }
    // Stop before the measured chin. Do not fill protected facial holes.
    float chinDepth=hasNeck?std::min(-.12f*width,dot(joint(0)-shoulders,down)+.27f*width):0;
    if (faces.size()==1 && !faces.front().oval.empty())
        chinDepth=dot(faces.front().oval[faces.front().oval.size()/2]-shoulders,down);
    // Keep body motion separate from skin, facial edits and texture data.
    // All offsets here are in analysis pixels, including on portrait video.
    std::vector<Point> offsets;
    if (s.geometry()) offsets.resize(size_t(w)*h);
    for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
        unsigned i=y*w+x;
        auto& v=m.pixels[i];
        Point p{x+.5f,y+.5f},relative=p-shoulders;
        float t=dot(relative,down),side=dot(relative,lateral);
        float support=0,legWeight=0,armWeight=0,lengthWeight=0;
        const float depth=hips?hipDepth(side):1.f;
        const float join=hips?ramp(.78f,1.03f,t/depth):0.f;
        float nearest=2.2f,armDistance=2.2f;
        Point inwardLeg{},inwardArm{};
        Point leg{},arm{},shift{};
        const float horizontal=std::abs(side)/width;
        if (s.shoulders || (s.neck && hasNeck)) {
            const float shoulderBand=(1-ramp(.55f,1.01f,horizontal))*(1-ramp(.06f,.48f,std::abs(t)/width));
            // Expand at the shoulder caps. Keep the narrow throat fixed
            // and join the upper chest gradually below the clavicle.
            const float cap=ramp(.12f,.44f,horizontal);
            const float shoulder=std::lerp(cap,1.f,ramp(0,.32f,t/width))*
                                 ramp(-.32f,-.03f,t/width);
            shift=lateral*(-side*.002f*s.shoulders*shoulderBand*upperGain*shoulder);
            if (s.neck && hasNeck) {
                // Taper the vertical motion before it reaches the upper
                // arm. The chin, shoulder and arm have different axes.
                float neck=ramp(std::clamp(chinDepth,-.30f*width,-.10f*width),.12f*width,t)*
                           (1-ramp(.12f,.56f,t/width))*(1-ramp(.22f,.61f,horizontal));
                shift=shift-down*(width*.00124f*s.neck*neck*shoulderBand*upperGain);
            }
        }
        if (s.skin()) {
            float upper=ramp(-.17f,.02f,t/width)*(1-ramp(.31f,.52f,t/width))*(1-ramp(.48f,.68f,horizontal));
            float throat=ramp(chinDepth,chinDepth+.08f*width,t)*(1-ramp(.12f,.29f,horizontal));
            support=std::max(upper,throat*(1-ramp(.14f,.36f,t/width)));
        }
        if (hips && t>=-.18f*torso && t<=1.26f*torso) {
            float at=t/torso;
            float radius=.56f*drawWidth+(.68f*drawHip-.56f*drawWidth)*std::clamp(at,0.f,1.f);
            float u=std::abs(side)/std::max(radius,.25f*drawWidth);
            float edge=1-ramp(.89f,1.91f,u);
            float waist=ramp(.10f,.45f,at)*(1-ramp(.67f,.98f,t/depth));
            float trunk=ramp(-.16f,.13f,at)*(1-ramp(.93f,1.24f,t/depth));
            float hip=1-ramp(.05f,.29f,std::abs(t/depth-1));
            support=std::max(support,ramp(-.18f,.04f,at)*(1-ramp(.98f,1.17f,at))*(1-ramp(.9f,1.18f,u)));
            float scale=.00245f*s.waist*waist+.0019f*s.slimBody*trunk-.00215f*s.hips*hip;
            shift=shift+lateral*(side*scale*edge*waistGain);
            if (s.bust) {
                auto delta=relative-down*(.285f*torso)-lateral*(std::copysign(.226f*drawWidth,side));
                auto band=(1-ramp(.08f,.32f,length(delta)/drawWidth))*ramp(0,.10f,horizontal);
                shift=shift-delta*(.0034f*s.bust*band*waistGain);
            }
        }
        if (brush) {
            auto delta=p-center;
            float band=1-ramp(.08f,1.f,length(delta)/brushRadius);
            auto drag=(lateral*float(s.pushX)+down*float(s.pushY))*(brushRadius*.004f);
            shift=shift-(drag+delta*(.0048f*s.expand))*(band*waistGain);
        }
        for (auto& l:limbs) {
            if (p.x<l.lo.x || p.x>l.hi.x || p.y<l.lo.y || p.y>l.hi.y) continue;
            auto d=p-l.start;
            float along=dot(d,l.axis);
            auto normal=d-l.axis*std::clamp(along,0.f,l.len);
            float dist=length(normal)/l.radius;
            if (dist>=2.2f) continue;
            support=std::max(support,1-ramp(.82f,1.22f,dist));
            if (l.skinOnly) continue;
            if (!l.leg) {
                float local=(1-ramp(.7f,2.1f,dist))*ramp(.24f,.46f,horizontal);
                // Anchor the upper arm at its own shoulder joint. Fade
                // along the bone so a moving sleeve or a mask boundary
                // cannot tug the shoulder cap or the collar with the arm.
                if (l.upperArm) local*=ramp(.16f,.64f,along/l.len);
                if (!local) continue;
                if (dist<armDistance) {armDistance=dist;inwardArm=normal*(-1.f);}
                // Keep the overlap normalized at the elbow. Reduce the
                // shoulder-side displacement without enlarging its footprint.
                arm=arm+(d-l.axis*along)*(local*(l.upperArm?.71f:.86f));
                armWeight+=local;
                continue;
            }
            if (dist<nearest) {nearest=dist;inwardLeg=normal*(-1.f);}
            float weight=(1-ramp(.72f,2.2f,dist));
            // Blend at the knee rather than adding two narrowing fields.
            auto perpendicular=d-l.axis*along;
            leg=leg+perpendicular*weight;
            legWeight+=weight;
            // Vertical extension should follow the standing portion of a
            // bent leg. A near-horizontal thigh must not pull the scenery
            // above the knee down by the full shin displacement.
            if(s.legLength)
                lengthWeight+=weight*(.28f+.72f*ramp(.22f,.78f,dot(l.axis,down)));
        }
        if (const float radius=shoulderEdge[side>0];radius && !armWeight) {
            const float across=1-ramp(.08f,.32f,std::abs(std::abs(side)-radius)/width);
            const float along=ramp(-.39f,-.08f,t/width)*(1-ramp(.19f,.58f,t/width));
            const float amount=(side>0?1.f:-1.f)*width*.00062f*s.thinArm;
            shift=shift+lateral*(amount*across*along*edgeGain[side>0]);
        }
        if (armWeight>0) shift=shift+arm*(.0034f*s.thinArm*upperGain/std::max(1.f,armWeight));
        if (legWeight>0) shift=shift+leg*(.003f*s.thinLeg*slimGain*join/std::max(1.f,legWeight));
        if (reach>0 && s.legLength && tallGain) {
            float z=(t-torso)/reach;
            float band=ramp(-.26f,.68f,z)*(1-ramp(.9f,1.22f,z))*std::min(1.f,lengthWeight);
            shift=shift-down*(std::min(.034f*h,.092f*drawReach)*s.legLength*.01f*band*tallGain*join);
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
                // The torso normal runs along an outstretched arm.
                // Check across the limb instead. Both interior samples
                // must support this arm, with background on the far side
                // of the edge. Do not promote a hole in the silhouette.
                if (armWeight>0 && s.thinArm && armDistance<1.8f && horizontal>.48f) {
                    const float inside=std::min(coverage(p+inwardArm),coverage(p+inwardArm*.68f));
                    const float outside=coverage(p-inwardArm*.55f);
                    const float band=ramp(.58f,.9f,inside)*(1-ramp(.24f,.75f,outside));
                    fade=std::max(fade,band*(1-ramp(.93f,1.8f,armDistance))*ramp(.48f,.68f,horizontal));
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
            if (waistGain && s.torso()) fade=outline.falloff(t/torso,side,drawWidth,fade);
            offsets[i]=shift*fade;
        }
        if (!s.skin() || !support || v.skin!=0 || !(pose.mask[i]>.55f)) continue;
        if (t<chinDepth && horizontal<.42f) continue;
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
            // Do not compensate strength lost inside a leg by increasing
            // motion in the feathered background outside it.
            const float scale=supported?1.f+reserve*ramp(.15f,.80f,pose.mask[i]):1.f;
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
        // Relax sharp ridges left by the two directional slope sweeps.
        // Reuse the envelope as scratch. Never carry a vector into a
        // protected hole or across a reversal, even on the second pass.
        auto roundEdge=[](float a,float b,float center,float d,float e) {
            if (!center) return 0.f;
            const float smoothed=(a+e+4.f*(b+d)+6.f*center)*(1.f/16.f);
            float cap=std::abs(center)*1.08f;
            if (!b || !d) cap=std::min(cap,contourStep*.54f);
            return center>0 ? std::clamp(smoothed,0.f,cap) : std::clamp(smoothed,-cap,0.f);
        };
        auto smooth=[&](const std::vector<Point>& src,unsigned i,unsigned step) {
            auto a=src[i-2*step],b=src[i-step],c=src[i],d=src[i+step],e=src[i+2*step];
            return Point{roundEdge(a.x,b.x,c.x,d.x,e.x),roundEdge(a.y,b.y,c.y,d.y,e.y)};
        };
        for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
            const auto i=y*w+x;
            auto& p=offsets[i];
            p.x+=(upper[i].x-p.x)*kx;
            p.y+=(upper[i].y-p.y)*ky;
        }
        for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
            const auto i=y*w+x;
            const auto p=offsets[i];
            upper[i]=(x>=2 && x+2<w && (p.x || p.y))?smooth(offsets,i,1):p;
        }
        for (unsigned y=0;y<h;++y) for (unsigned x=rows[y].first;x<rows[y].last;++x) {
            const auto i=y*w+x;
            if (!upper[i].x && !upper[i].y) continue;
            auto p=y>=2 && y+2<h?smooth(upper,i,w):upper[i];
            move(m.pixels[i],{x+.5f,y+.5f},p);
        }
    }
    // Confirm each visible bone even while the bilateral fit is good.
    // A hidden far knee cannot reset the near shin. Blend during
    // reacquisition, without ever adding two full leg deformations.
    const bool partialOnly=!legs && (!hips || !ok(25) || !ok(26));
    const bool parallelFit=motion && sample.automaticPortrait && !sample.paused &&
        s.thinLeg && (!hips || !ok(25) || !ok(26) || separation>.22f);
    const bool partialLeg=!crossed && (partialOnly || parallelFit) &&
        isolatedLimbs(true,partialOnly?1.f:1-ramp(.0f,.85f,slimGain));
    if ((s.legLength && (!reach || !legs)) || (s.thinLeg && !legs && !partialLeg)) return finish(ShapeStatus::NoLegs);
    if (s.manual() && hips && !brush) return finish(ShapeStatus::OutsideBrush);
    if (((s.torso() || s.manual()) && !hips) || (s.neck && !hasNeck) ||
        (s.thinArm && !ok(13) && !ok(14) && !croppedLeft && !croppedRight && !shoulderEdge[0] && !shoulderEdge[1])) return finish(ShapeStatus::NoPose);
    return finish(ShapeStatus::Applied);
}
}
