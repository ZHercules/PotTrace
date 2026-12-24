#include "FaceRegions.h"
#include "ContourLimit.h"
#include "Retouch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace pottrace::beauty {
namespace {
// Bound the automatic jaw field before composing brush edits. The eye
// channel has its own slider, so it cannot support a jaw displacement.
void taperJaw(FaceRegions& m,const std::vector<unsigned char>& support,unsigned first,unsigned end) {
    if (first>=end) return;
    const auto w=m.width,h=m.height;
    const float sx=jawStep/w,sy=jawStep/h;
    auto limit=[&](RegionPixel& p,const RegionPixel& other) {
        p.dx=limitOffset(p.dx,other.kind>0?other.dx:0.f,sx);
        p.dy=limitOffset(p.dy,other.kind>0?other.dy:0.f,sy);
    };
    for (unsigned i=first;i<end;++i) {
        auto& p=m.pixels[i];
        if (!support[i] || p.kind<=0) continue;
        if (i%w) limit(p,m.pixels[i-1]);
        if (i>=w) limit(p,m.pixels[i-w]);
    }
    for (unsigned i=end;i-->first;) {
        auto& p=m.pixels[i];
        if (!support[i] || p.kind<=0) continue;
        if (i%w+1<w) limit(p,m.pixels[i+1]);
        if (i+w<w*h) limit(p,m.pixels[i+w]);
    }
}
Point operator+(Point a, Point b) {return {a.x+b.x,a.y+b.y};}
Point operator-(Point a, Point b) {return {a.x-b.x,a.y-b.y};}
Point operator*(Point p, float k) {return {p.x*k,p.y*k};}
float dot(Point a, Point b) {return a.x*b.x+a.y*b.y;}
float length(Point p) {return std::sqrt(dot(p,p));}
float smooth(float lo,float hi,float value) {
    const auto t=std::clamp((value-lo)/(hi-lo),0.f,1.f);
    return t*t*(3-2*t);
}
float ramp(float x) {
    if (!std::isfinite(x) || x>1) return 0;
    return smooth(.65f,.90f,x);
}
// Distances from the eye midpoint in the face's own coordinate system.
constexpr std::array<Point,5> skinAnchors{Point{-.55f,.38f},Point{.55f,.38f},Point{0,-.53f},
                                         Point{-.32f,.49f},Point{.32f,.49f}};
float cheekBand(float side,float down) {
    return smooth(.32f,.58f,std::abs(side))*smooth(.12f,.33f,down)*(1-smooth(1.12f,1.52f,down));
}
}
bool Face::usable(unsigned w,unsigned h) const {
    const Face& f=*this;
    auto inside=[=](Point p){return p.x>=0 && p.x<w && p.y>=0 && p.y<h;};
    for (auto p : {f.leftEye,f.rightEye,f.leftJaw,f.rightJaw,f.nose}) if (!inside(p)) return false;
    auto usable=[&](const Polygon& poly) {
        return poly.size()>=3 && poly.size()<=128 && std::all_of(poly.begin(),poly.end(),inside);
    };
    const float distance=length(f.rightEye-f.leftEye);
    // A tight shot may crop the outer contour. Never extrapolate the
    // actual anchors or the protected features outside the frame.
    const float margin=.35f*distance;
    auto nearFrame=[=](Point p) {
        return p.x>=-margin && p.y>=-margin && p.x<w+margin && p.y<h+margin;
    };
    // Use the available analysis pixels. A wide frame must not invalidate a
    // usable mesh just because there is more background around it.
    return distance>=10 && length(f.rightJaw-f.leftJaw)>distance &&
        f.oval.size()>=3 && f.oval.size()<=128 && std::all_of(f.oval.begin(),f.oval.end(),nearFrame) &&
        f.protect.size()>=3 && std::all_of(f.protect.begin(),f.protect.end(),usable);
}
namespace {
// Scanline fill on the reduced analysis grid. Zero pixels remain immutable
// during the inward feather, including holes for eyes, brows and lips.
void fill(std::vector<unsigned char>& grid, unsigned w, unsigned h, const Polygon& p, unsigned char value) {
    std::vector<float> crosses;
    for (unsigned y=0;y<h;++y) {
        crosses.clear();
        const float row=static_cast<float>(y)+.5f;
        Point a=p.back();
        for (Point b:p) {
            if ((a.y>row)!=(b.y>row)) crosses.push_back(a.x+(b.x-a.x)*(row-a.y)/(b.y-a.y));
            a=b;
        }
        std::sort(crosses.begin(),crosses.end());
        for (size_t i=1;i<crosses.size();i+=2)
            for (unsigned x=static_cast<unsigned>(std::max(0.f,crosses[i-1]+.5f)); x<w && x+.5f<crosses[i]; ++x)
                grid[y*w+x]=value;
    }
}
void feather(std::vector<unsigned char>& grid, unsigned w, unsigned h) {
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        auto i=y*w+x;
        if (!x || !y || x+1==w || y+1==h) grid[i]=0;
        else grid[i]=static_cast<unsigned char>(std::min<int>(grid[i],1+std::min(grid[i-1],grid[i-w])));
    }
    for (unsigned y=h-2;y>0;--y) for (unsigned x=w-2;x>0;--x) {
        auto i=y*w+x;
        grid[i]=static_cast<unsigned char>(std::min<int>(grid[i],1+std::min(grid[i+1],grid[i+w])));
    }
}
}

Segmentation localSkin(unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                       const std::vector<Face>& faces) {
    if (w<4 || h<4 || w>640 || h>640 || rgb.size()!=w*h*3)
        throw std::invalid_argument("invalid local analysis image");
    Segmentation masks{w,h,std::vector<float>(w*h),std::vector<float>(w*h),std::vector<float>(w*h)};
    if (faces.size()>maxFaces) return masks;
    for (const auto& f:faces) {
        if (!f.usable(w,h)) continue;
        const Point mid=(f.leftEye+f.rightEye)*.5f;
        const Point across=f.rightEye-f.leftEye;
        const Point down{-across.y,across.x};
        const float span=length(across);
        auto color=[&](unsigned i,bool strict=true)->Point {
            float r=rgb[i*3],g=rgb[i*3+1],b=rgb[i*3+2];
            float sum=r+g+b;
            if (sum<95 || sum>724 || (strict && (r<=b+5 || r<g-4))) return {};
            return {r/sum,b/sum};
        };
        // Estimate chromaticity independently for each current mesh. Sample
        // both cheeks and the forehead. Require multiple agreeing patches.
        std::array<Point,5> anchors{};
        std::array<float,5> cheekLight{};
        auto light=[&](unsigned i) {
            return .2126f*rgb[i*3]+.7152f*rgb[i*3+1]+.0722f*rgb[i*3+2];
        };
        unsigned count=0;
        const int radius=std::max(1,int(span*.056f));
        for (Point delta:skinAnchors) {
            const auto center=mid+across*delta.x+down*delta.y;
            int good=0;
            Point mean{};
            float brightness=0;
            for (int y=int(center.y)-radius;y<=int(center.y)+radius;++y)
                for (int x=int(center.x)-radius;x<=int(center.x)+radius;++x) {
                    if (x<0 || y<0 || unsigned(x)>=w || unsigned(y)>=h) continue;
                    auto c=color(y*w+x);
                    if (c.x>0) {mean=mean+c; brightness+=light(y*w+x); ++good;}
                }
            if (good>(2*radius+1)*(2*radius+1)/2) {
                if (delta.y>0) cheekLight[count]=brightness/good;
                anchors[count++]=mean*(1.f/good);
            }
        }
        if (count<3) continue;
        unsigned agree=0;
        Point reference{};
        for (unsigned i=0;i<count;++i) {
            Point sum{};
            unsigned n=0;
            for (unsigned j=0;j<count;++j) if (length(anchors[i]-anchors[j])<.062f) {
                sum=sum+anchors[j];++n;
            }
            if (n>agree) {agree=n; reference=sum*(1.f/n);}
        }
        if (agree<3) continue;
        // Never use the forehead as its own illumination reference. Brown
        // hair can have almost the same normalized red/blue ratios as skin.
        unsigned cheeks=0;
        for (unsigned i=0;i<count;++i)
            if (cheekLight[i]>0 && length(anchors[i]-reference)<.062f)
                cheekLight[cheeks++]=cheekLight[i];
        std::sort(cheekLight.begin(),cheekLight.begin()+cheeks);
        const float exposure=cheeks>=2 ? .5f*(cheekLight[(cheeks-1)/2]+cheekLight[cheeks/2]) : 0;
        const auto lateral=across*(1/dot(across,across));
        const auto vertical=down*(1/dot(across,across));
        std::vector<unsigned char> inside(w*h);
        fill(inside,w,h,f.oval,1);
        auto visibleEye=[&](Point center) {
            // A dark pupil is expected, a wholly occluded orbit is not.
            int matches=0, samples=0;
            int outer=static_cast<int>(span*.34f);
            for (int y=-outer;y<=outer;++y) for (int x=-outer;x<=outer;++x) {
                float d=static_cast<float>(x*x+y*y)/(span*span);
                if (d<.035f || d>.115f) continue;
                int px=int(center.x)+x,py=int(center.y)+y;
                if (px<0 || py<0 || unsigned(px)>=w || unsigned(py)>=h) continue;
                auto index=py*w+px;
                if (inside[index] && length(color(index)-reference)<.095f) ++matches;
                ++samples;
            }
            return samples>0 && matches*3>samples;
        };
        const bool bothEyes=visibleEye(f.leftEye) && visibleEye(f.rightEye);
        const unsigned reach=std::clamp(unsigned(std::ceil(span*.08f)),2u,4u);
        for (unsigned i=0;i<w*h;++i) {
            if (!inside[i]) continue;
            Point pixel{(i%w)+.5f,(i/w)+.5f};
            float distance=length(color(i)-reference);
            // A single quantized chroma value used to erase a whole patch
            // after feathering. Require agreement from the current mesh;
            // never interpolate through hair, accessories or a hard edge.
            if (distance>.05f && i%w>0 && i%w+1<w && i>=w && i+w<w*h &&
                length(color(i,false)-reference)<.085f) {
                Point sum{};
                unsigned n=0;
                for (unsigned j:{i-1,i+1,i-w,i+w}) {
                    if (!inside[j] || std::abs(int(rgb[i*3+1])-int(rgb[j*3+1]))>18) continue;
                    auto c=color(j);
                    if (length(c-reference)<.055f) {sum=sum+c; ++n;}
                }
                const auto loose=color(i,false);
                if (n>=3) distance=length((sum+loose)*(1.f/(n+1))-reference);
                // Block compression can weaken just the red channel over
                // several texels. Require matching skin on opposite sides
                // and a continuous luminance path before bridging the gap.
                else if (loose.x>loose.y && length(loose-reference)<.044f &&
                         i%w>=reach && i%w+reach<w && i/w>=reach && i/w+reach<h) {
                    auto connected=[&](unsigned step) {
                        for (unsigned j=1;j<=reach;++j) for (auto tap:{i-j*step,i+j*step})
                            if (!inside[tap] || std::abs(light(i)-light(tap))>9 ||
                                length(color(tap,false)-reference)>.052f) return false;
                        return length(color(i-reach*step)-reference)<.05f &&
                               length(color(i+reach*step)-reference)<.05f;
                    };
                    if (connected(1) || connected(w)) distance=length(loose-reference);
                }
            }
            float confidence=std::clamp(1.15f-5.f*distance,0.f,1.f);
            if (exposure>0 && confidence>.65f) {
                // Relative to the eye line, including when the head rolls.
                // Preserve natural cheek shadows and uniformly dim faces.
                const float dy=dot(pixel-mid,vertical),dx=dot(pixel-mid,lateral);
                const float fringe=smooth(.14f,.41f,-dy);
                const float temple=smooth(.50f,.84f,std::abs(dx));
                const float area=std::max(fringe,temple);
                if (i%w>0 && i%w+1<w && i>=w && i+w<w*h) {
                    const float local=(4*light(i)+light(i-1)+light(i+1)+light(i-w)+light(i+w))*.125f;
                    // Side locks can run well below the temple and across a
                    // cheek. Use a lower cutoff there to retain soft shadows.
                    float visible=smooth(.535f+.075f*area,.69f+.18f*area,local/exposure);
                    // A cheek can darken smoothly toward the jaw. Recover only
                    // coherent skin; reject dark lines between brighter pixels
                    // and abrupt transitions into the hair or background.
                    float cheek=cheekBand(dx,dy)*(1-smooth(.026f,.055f,distance));
                    if (cheek>0 && visible<1 && i%w>=reach && i%w+reach<w &&
                        i>=reach*w && i+reach*w<w*h) {
                        float center=light(i);
                        float ridge=0,gradient=0;
                        for (unsigned step:{1u,w}) {
                            float left=light(i-step),right=light(i+step);
                            gradient=std::max({gradient,std::abs(left-center),std::abs(right-center)});
                            unsigned along=step==w?1u:w;
                            if (std::max(light(i-along),light(i+along))>center+.045f*exposure) continue;
                            for (unsigned j=2;j<=reach;++j)
                                ridge=std::max(ridge,std::min(light(i-j*step),light(i+j*step))-center);
                        }
                        float gain=cheek*(1-smooth(.06f,.12f,ridge/exposure))*
                                   (1-smooth(.10f,.21f,gradient/exposure));
                        visible+=gain*(std::max(visible,smooth(.535f,.69f,local/exposure))-visible);
                        visible*=1-cheek*smooth(.065f,.115f,ridge/exposure);
                    }
                    confidence=std::min(confidence,.65f+.25f*visible);
                }
            }
            masks.skin[i]=confidence;
            // A dark pupil still needs warp support. Never promote that
            // support to skin, or extend it down into the cheek.
            const float side=std::abs(dot(pixel-mid,lateral))-.5f;
            const float height=dot(pixel-mid,vertical);
            if (side*side+3*height*height<.23f*.23f)
                confidence=bothEyes?1.f:0.f;
            masks.face[i]=confidence;
        }
    }
    return masks;
}

FaceStrength currentLimits(const Face& f,const Segmentation& masks) {
    if (!f.usable(masks.width,masks.height)) return {0,0,0};
    const Point mid=(f.leftEye+f.rightEye)*.5f;
    const Point across=f.rightEye-f.leftEye;
    const float span=length(across);
    const Point axis=across*(1/span);
    const float noseY=dot(f.nose-mid,{-axis.y,axis.x})/span;
    const float yaw=std::abs(dot(f.nose-mid,axis))/span;
    auto reliable=[&](Point p) {
        auto i=unsigned(p.y)*masks.width+unsigned(p.x);
        return i<masks.face.size() && masks.face[i]>=.7f;
    };
    // Both eyes and the nose are required for a facial warp. The skin
    // mask is independently verified, including on a severe profile.
    float pose=smooth(.20f,.62f,axis.x)*(1-smooth(.19f,.41f,yaw))*smooth(13,20,span);
    if (!(noseY>.14f && noseY<.94f && reliable(f.nose) && reliable(f.leftEye) && reliable(f.rightEye)))
        pose=0;
    float jaw=pose,skin=1;
    if (!masks.skin.empty()) {
        // A mesh can remain visible while the skin pass has no usable
        // samples. Re-arm its own recovery only on current facial colour.
        const Point down{-across.y,across.x};
        auto coverage=[&](Point p) {
            if (!(p.x>=0 && p.x<masks.width && p.y>=0 && p.y<masks.height)) return 0.f;
            auto i=unsigned(p.y)*masks.width+unsigned(p.x);
            if(i>=masks.skin.size() || !(masks.skin[i]>=0 && masks.skin[i]<=1))return 0.f;
            return masks.skin[i];
        };
        skin=0;
        for (Point p:skinAnchors)
            if (coverage(mid+across*p.x+down*p.y)>.65f) skin=1;
        // Inspect several points just inside either cheek. A single
        // outlier at the outline cannot cancel the other effects.
        for (auto anchor:{f.leftJaw,f.rightJaw}) {
            // Approaching the confidence threshold must not add an entire
            // vote in one frame. Never give credit below the visibility gate.
            float valid=0;
            for (float inward:{0.f,.1f,.2f,.3f}) {
                auto p=anchor+(f.nose-anchor)*inward;
                valid+=smooth(.65f,.75f,coverage(p));
            }
            jaw=std::min(jaw,smooth(0,3,valid));
        }
    }
    return {skin,jaw,pose};
}

// Bound adjacent inverse sample coordinates after combining the fields.
// Shrink toward zero only, so a protected or unsupported pixel stays fixed.
// Opposing displacements share one step. A small margin absorbs quantization.
void constrainSampling(FaceRegions& m) {
    const auto w=m.width,h=m.height;
    auto limit=[](float& a,float& b,float step) {
        if (a-b<=step) return;
        if (a<=0) b=a-step;
        else if (b>=0) a=b+step;
        else {
            a=std::min(a,.5f*step);
            b=std::max(b,-.5f*step);
        }
    };
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        auto i=y*w+x;
        if (x) limit(m.pixels[i-1].dx,m.pixels[i].dx,.78f/w);
        if (y) limit(m.pixels[i-w].dy,m.pixels[i].dy,.78f/h);
    }
    for (unsigned y=h;y-->0;) for (unsigned x=w;x-->0;) {
        auto i=y*w+x;
        if (x) limit(m.pixels[i-1].dx,m.pixels[i].dx,.78f/w);
        if (y) limit(m.pixels[i-w].dy,m.pixels[i].dy,.78f/h);
    }
}

void RegionBuilder::reset() {
    prior_.clear();
    last_={};
    width_=height_=0;
}
std::optional<Point> RegionBuilder::searchCenter(FrameKey key,unsigned w,unsigned h) const {
    if (key.target!=last_.target || key.frame!=last_.frame+1 || w!=width_ || h!=height_ ||
        prior_.size()!=1) return {};
    const auto& a=prior_.front();
    return (a.left+a.right)*.5f;
}
int RegionBuilder::searchTurn(FrameKey key,unsigned w,unsigned h) const {
    if (!searchCenter(key,w,h)) return 0;
    auto axis=prior_.front().right-prior_.front().left;
    if (std::abs(axis.y)<std::max(18.f,std::abs(axis.x))) return 0;
    return axis.y>0?1:-1;
}
FaceRegions RegionBuilder::build(FrameKey key, const Segmentation& masks, std::vector<Face> faces) {
    return build(key,masks,std::move(faces),{});
}
FaceRegions RegionBuilder::build(FrameKey key, const Segmentation& masks, std::vector<Face> faces,const Edits& edits) {
    const unsigned w=masks.width, h=masks.height;
    if (w<4 || h<4 || w>640 || h>640 || masks.face.size()!=w*h || masks.body.size()!=w*h ||
        (!masks.skin.empty() && masks.skin.size()!=w*h) ||
        !key.target.instance || !key.target.epoch || !key.frame) {
        reset();
        throw std::invalid_argument("invalid analysis grid or frame");
    }
    if (key.target!=last_.target || key.frame!=last_.frame+1 || w!=width_ || h!=height_) reset();
    last_=key; width_=w; height_=h;
    FaceRegions result{key,w,h,std::vector<RegionPixel>(w*h)};
    for (size_t i=0;i<result.pixels.size();++i)
        if (masks.face[i]<.2f) result.pixels[i].skin=-ramp(masks.body[i]);
    std::erase_if(faces,[=](const Face& f){return !f.usable(w,h);});
    if (faces.size()>maxFaces) {reset();return result;}
    std::vector<Anchors> current;
    for (auto& f:faces) {
        const auto mid=(f.leftEye+f.rightEye)*.5f;
        const float span=length(f.rightEye-f.leftEye);
        const auto axis=(f.rightEye-f.leftEye)*(1/span);
        bool overlap=false;
        for (auto& other:faces) {
            if (&f!=&other && length((other.leftEye+other.rightEye)*.5f-mid) <
                1.2f*(span+length(other.rightEye-other.leftEye))) overlap=true;
        }
        // Suppress both regions when there is no unambiguous ownership.
        if (overlap) continue;
        const auto limits=currentLimits(f,masks);
        f.gain.eyes=std::min(f.gain.eyes,limits.eyes);
        f.gain.jaw=std::min(f.gain.jaw,limits.jaw);
        // The tracker has already registered any verified translation.
        // A large unverified jump still vetoes displacement.
        for (const auto& prev:prior_) {
            if (f.timed) break; // already checked against the raw observation
            if (prev.track!=f.track) continue;
            const auto delta=length(mid-(prev.left+prev.right)*.5f);
            if (delta>span*1.5f) continue;
            const auto shift=f.motion.value_or(Point{});
            const float jump=std::max({length(prev.left+shift-f.leftEye),length(prev.right+shift-f.rightEye),
                                       length(prev.jawL+shift-f.leftJaw),length(prev.jawR+shift-f.rightJaw)});
            if (jump>span*.18f) f.gain.jaw=f.gain.eyes=0;
            break;
        }
        current.push_back({f.leftEye,f.rightEye,f.leftJaw,f.rightJaw,f.track});
        std::vector<unsigned char> support(w*h);
        fill(support,w,h,f.oval,255);
        for (unsigned i=0;i<w*h;++i) {
            if (support[i]) result.pixels[i].skin=0;
            if (!ramp(masks.face[i])) support[i]=0;
        }
        auto skin=support;
        if (!masks.skin.empty()) for (unsigned i=0;i<w*h;++i)
            if (!ramp(masks.skin[i])) skin[i]=0;
        for (auto& poly:f.protect) fill(skin,w,h,poly,0);
        feather(skin,w,h);
        feather(support,w,h);
        const float border=std::max(std::clamp(span*.14f,1.5f,2.f),span*.09f);
        unsigned firstJaw=w*h,endJaw=0;
        for (unsigned i=0;i<w*h;++i) {
            if (!support[i]) continue;
            auto& out=result.pixels[i];
            const float confidence=ramp(masks.face[i]);
            const float skinConfidence=masks.skin.empty()?confidence:ramp(masks.skin[i]);
            // A second full-width fade used to remove most of the narrow
            // strip between the protective lip polygon and the side lock.
            // A zero hole always remains zero, including in manual edits.
            float cheek=0;
            if (!masks.skin.empty() && skin[i] && skin[i]<=border+1) {
                Point relative=Point{(i%w)+.5f,(i/w)+.5f}-mid;
                cheek=cheekBand(dot(relative,axis)/span,dot(relative,{-axis.y,axis.x})/span);
            }
            const float visible=skinConfidence*std::clamp((skin[i]-1.f+.44f*cheek)/(border*(1-.48f*cheek)),0.f,1.f);
            out.skin=visible*f.gain.skin;
            if (!f.gain.eyes && !f.gain.jaw) continue;
            const Point p{(i%w)+.5f,(i/w)+.5f};
            const auto left=dot(p-mid,axis)<0;
            Point fromEye=p-(left?f.leftEye:f.rightEye);
            Point fromJaw=p-(left?f.leftJaw:f.rightJaw);
            // Inverse sampling leaves the outside of each support disk fixed.
            auto weight=[](Point v, float radius) {
                float t=std::max(0.f,1-dot(v,v)/(radius*radius));
                return t*t;
            };
            float eye=weight(fromEye,span*.34f);
            float jaw=weight(fromJaw,span*.52f);
            if (eye==0 && (jaw==0 || !visible)) continue;
            const float gain=eye>0?f.gain.eyes:f.gain.jaw;
            if (!gain) continue;
            constexpr float eyePull=.36f, jawPull=.10f;
            auto offset=eye>0 ? fromEye*(-eyePull*eye) : axis*((left?-jawPull:jawPull)*span*jaw*visible);
            float safe=std::clamp((support[i]-1.f)/(border+length(offset)),0.f,1.f);
            offset=offset*(confidence*safe*gain);
            out.kind=eye>0?-1.f:1.f;
            if (out.kind>0) {
                firstJaw=std::min(firstJaw,i);
                endJaw=i+1;
            }
            out.dx=std::clamp(offset.x/w,-.035f,.035f);
            out.dy=std::clamp(offset.y/h,-.035f,.035f);
        }
        taperJaw(result,support,firstJaw,endJaw);
        result.tracks.push_back(f.track);
        if (f.landmarks.size()==meshPoints) {
            if (edits.count) refineRegions(result,f,support,edits);
            result.meshes.push_back(std::move(f.landmarks));
        }
    }
    prior_=std::move(current);
    if (edits.count) constrainSampling(result);
    return result;
}
}
