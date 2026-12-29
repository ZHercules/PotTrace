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
// Slimming moves a continuous band around each measured cheek. A skin
// mask can have holes for shadows, hair and makeup; sampling that mask
// as geometry at the ear would amplify each hole under a second warp.
void slimContour(FaceRegions& m,const Face& f,Point mid,Point axis,float span,
                 const std::vector<unsigned char>& support,const Edits& edits,const std::vector<Face>& faces) {
    if (!(f.gain.jaw>0 || f.gain.profile>0 || f.gain.cheeks[0]>0 || f.gain.cheeks[1]>0)) return;
    if (f.slim) {
        span=length(f.slim->across);
        axis=f.slim->across*(1/span);
    }
    const Point down{-axis.y,axis.x};
    // A circular crop about the eyes erases the bottom of BOTH cheeks
    // when a neighbour appears. Split only the space between the faces,
    // in proportion to their scales. Keep both sides of the split neutral.
    const float tip=std::clamp(dot(f.chinAnchor()-mid,down)/span,1.26f,2.12f);
    struct Boundary { Point toward; float distance; };
    std::array<Boundary,maxFaces> boundaries{};
    unsigned count=0;
    for(auto& other:faces)if(&f!=&other){
        const auto delta=(other.leftEye+other.rightEye)*.5f-mid;
        const float gap=length(delta);
        if(gap<1)return;
        const float scale=length(f.rightEye-f.leftEye);
        const float split=gap*scale/(scale+length(other.rightEye-other.leftEye));
        boundaries[count++]={delta*(1/gap),split/span};
    }
    const int w=int(m.width),h=int(m.height);
    for (int side:{-1,1}) {
        const float profile=side*dot(f.nose-mid,axis)<0 ? f.gain.profile : 0;
        const float strength=std::max({profile,f.gain.jaw,f.gain.cheeks[side>0]});
        if (!strength) continue;
        const auto cheek=f.oval[side<0?27:9],jaw=f.oval[side<0?24:12];
        const auto outer=f.slim?(side<0?f.slim->left:f.slim->right):(cheek+jaw)*.5f-mid;
        // A foreshortened eye line can put the visible cheek well
        // beyond one eye span. Move the band to the measured contour.
        const float turn=smooth(.23f,.43f,-side*dot(f.nose-mid,axis)/span);
        const float width=std::clamp(side*dot(outer,axis)/span,.78f,1.26f+1.16f*turn);
        const float observedDepth=std::clamp(dot(outer,down)/span,.55f,.87f+.75f*turn);
        // Spread frontal contraction down the mandibular arc. On a turn
        // the shorter projected eye span is no longer a good depth ruler.
        const float depth=observedDepth+(1-turn)*(.405f+.70f*(.68f-observedDepth));
        const auto center=mid+axis*(side*width*span)+down*(depth*span);
        const float radius=1.32f*span;
        const int x0=std::max(0,int(center.x-radius)),x1=std::min(w,int(center.x+radius+1));
        const int y0=std::max(0,int(center.y-radius)),y1=std::min(h,int(center.y+radius+1));
        for (int y=y0;y<y1;++y) for (int x=x0;x<x1;++x) {
            const Point p{x+.5f,y+.5f};
            const auto d=(p-mid)*(1/span);
            const float u=side*dot(d,axis),v=dot(d,down);
            if (u<=.43f || u>=width+.68f || v<depth-.97f || v>std::max(2.12f,depth+.97f)) continue;
            const float arc=width-.35f*(1-turn)*smooth(.82f,1.62f,v);
            const float inner=smooth(.43f,std::max(.78f,arc),u);
            // Keep the peak on the cheek. A long, low-amplitude tail
            // reaches unrelated background even after bilinear filtering.
            const float outside=1-smooth(arc+.05f,arc+.60f+.08f*turn,u);
            // Ease into the lower jaw below the ear rather than pulling
            // the cheek hardest at its narrowest point. On a profile the
            // projected eye span shrinks, so retain the measured depth.
            const float along=v/tip;
            const float frontal=smooth(.18f,.73f,along)*(1-smooth(.76f,1.02f,along));
            const float turned=1-smooth(.06f,.97f,std::abs(v-depth));
            float band=inner*outside*(frontal+(turned-frontal)*turn);
            if (!band) continue;
            // Keep both eye channels and the mouth independent of slimming.
            const float eye=(u-.5f)*(u-.5f)+v*v;
            band*=smooth(.375f*.375f,.58f*.58f,eye);
            if(profile && f.limits.profileJaw<1)
                band*=1-(1-f.limits.profileJaw)*smooth(.08f,.46f,dot(p-cheek,down)/span);
            for(unsigned j=0;j<count;++j){
                const auto& b=boundaries[j];
                band*=smooth(.03f,.48f,b.distance-dot(d,b.toward));
            }
            band*=smooth(0,.35f*span,std::min({p.x,p.y,w-p.x,h-p.y}));
            auto i=y*w+x;
            auto& pixel=m.pixels[i];
            if (!band || pixel.kind<0) continue;
            // Manual brush composition bakes slider gains inside support.
            // The surrounding falloff must receive exactly the same gain.
            const float gain=edits.count && !support[i] ? edits.slim*.01f : 1.f;
            auto offset=axis*(side*(.106f+.055f*turn)*span*band*strength*gain);
            pixel.kind=1;
            pixel.dx=std::clamp(offset.x/w,-.035f,.035f);
            pixel.dy=std::clamp(offset.y/h,-.035f,.035f);
        }
    }
}
// Distances from the eye midpoint in the face's own coordinate system.
constexpr std::array<Point,5> skinAnchors{Point{-.55f,.38f},Point{.55f,.38f},Point{0,-.53f},
                                         Point{-.32f,.49f},Point{.32f,.49f}};
float cheekBand(float side,float down) {
    return smooth(.32f,.58f,std::abs(side))*smooth(.12f,.33f,down)*(1-smooth(1.12f,1.52f,down));
}
}
// Keep the editable landmark untouched. Require agreement from the
// adjacent contour before letting vertex 152 set the neck boundary.
Point Face::chinAnchor() const {
    if(oval.size()!=ovalIds.size())return {};
    const Point mid=(leftEye+rightEye)*.5f;
    const Point neighbors=(oval[17]+oval[19])*.5f;
    const auto span=length(rightEye-leftEye);
    Point tip=neighbors+(oval[18]-neighbors)*(1-smooth(.035f,.12f,length(oval[18]-neighbors)/std::max(1.f,span)));
    if(slim && length(slim->chin)>span && length(mid+slim->chin-tip)<.14f*span)
        tip=mid+slim->chin;
    return tip;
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
        // Background is already the minimum in both passes.
        if (!grid[i]) continue;
        if (!x || !y || x+1==w || y+1==h) grid[i]=0;
        else grid[i]=static_cast<unsigned char>(std::min<int>(grid[i],1+std::min(grid[i-1],grid[i-w])));
    }
    for (unsigned y=h-2;y>0;--y) for (unsigned x=w-2;x>0;--x) {
        auto i=y*w+x;
        if (!grid[i]) continue;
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
            // Cool daylight may lift blue to the level of red. In that
            // case require clear red/green separation as well as the
            // independent patch agreement below. Exclude grey and blue.
            const bool warm=r>b+5 && r>=g-4;
            const bool cool=r>=g+12 && b<=r+20 && b<=g+44;
            if (sum<95 || sum>724 || (strict && !warm && !cool)) return {};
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
        struct Orbit {
            int matches{},samples{},inFace{};
            bool visible() const {return matches*3>samples;}
            // Only a foreshortened far orbit can use the clipped ring.
            // Require skin on a quarter of the original ring as well.
            bool partial() const {
                return inFace*5>=samples*2 && inFace*5<=samples*4 &&
                    matches*3>inFace && matches*4>samples;
            }
        };
        auto orbit=[&](Point center) {
            Orbit ring;
            int outer=static_cast<int>(span*.34f);
            for (int y=-outer;y<=outer;++y) for (int x=-outer;x<=outer;++x) {
                float d=static_cast<float>(x*x+y*y)/(span*span);
                if (d<.035f || d>.115f) continue;
                int px=int(center.x)+x,py=int(center.y)+y;
                if (px<0 || py<0 || unsigned(px)>=w || unsigned(py)>=h) continue;
                auto index=py*w+px;
                ++ring.samples;
                if (!inside[index]) continue;
                ++ring.inFace;
                if (length(color(index)-reference)<.095f) ++ring.matches;
            }
            return ring;
        };
        const auto leftOrbit=orbit(f.leftEye),rightOrbit=orbit(f.rightEye);
        const bool bothEyes=leftOrbit.visible() && rightOrbit.visible();
        // Independent orbit checks can pass even when the projected
        // far eye falls one texel outside a foreshortened outline.
        // Keep this evidence separate from eye and skin pixel masks.
        const float yaw=dot(f.nose-mid,lateral);
        const bool partial=yaw>0 ? leftOrbit.visible() && rightOrbit.partial() : rightOrbit.visible() && leftOrbit.partial();
        if ((bothEyes || partial) && std::abs(yaw)>.36f) {
            const auto farEye=yaw>0?f.rightEye:f.leftEye;
            const auto nearEye=yaw>0?f.leftEye:f.rightEye;
            auto contains=[&](Point p) {
                return p.x>=0 && p.x<w && p.y>=0 && p.y<h && inside[unsigned(p.y)*w+unsigned(p.x)];
            };
            const Point inward=across*((yaw>0?-1.f:1.f)/span);
            const bool clipped=!contains(farEye) && (contains(farEye+inward) ||
                (span<20 && contains(farEye+inward*2.f)));
            // The projected tip can protrude from a profile oval. Check
            // actual colour all the way back to the inside of that oval.
            // A hole inside the mask or a covered nose is not a silhouette.
            auto supported=[&](Point p) {
                return p.x>=0 && p.y>=0 && p.x<w && p.y<h &&
                    length(color(unsigned(p.y)*w+unsigned(p.x))-reference)<.085f;
            };
            bool tip=false;
            if (!contains(f.nose) && supported(f.nose)) {
                const int steps=std::clamp(int(std::round(span*.27f)),2,4);
                for (int j=1;j<=steps;++j) {
                    auto p=f.nose+inward*float(j);
                    if (!supported(p)) break;
                    if (contains(p)) {tip=true;break;}
                }
            }
            if (contains(nearEye) && (contains(farEye) || clipped) && (clipped || tip || !bothEyes) &&
                (contains(f.nose) || tip)) masks.edges[masks.edgeCount++]={f.leftEye,f.rightEye,f.nose,tip};
        }
        // In a dark side view the eye ring and nose tip can lie in
        // shadow. Require the measured near orbit and two separate
        // strips of warm cheek inside this particular asymmetric oval.
        // This evidence cannot supply eyes, skin, or a bilateral warp.
        if (exposure>=30 && exposure<96 && std::abs(yaw)>.40f && std::abs(yaw)<1.03f &&
            f.oval.size()==ovalIds.size() && span>=13 && f.landmarks.size()==meshPoints) {
            const bool left=yaw>0;
            const float a=dot(mid-f.oval[28],lateral),b=dot(f.oval[8]-mid,lateral);
            const float nearSide=left?a:b,farSide=left?b:a;
            float low=255,high=0;
            const auto eye=left?f.leftEye:f.rightEye;
            for(int y=-3;y<=3;++y)for(int x=-3;x<=3;++x) {
                auto q=eye+across*(x*.075f)+down*(y*.075f);
                if(q.x<0 || q.x>=w || q.y<0 || q.y>=h)continue;
                const unsigned i=unsigned(q.y)*w+unsigned(q.x);
                if(!inside[i])continue;
                low=std::min(low,light(i));high=std::max(high,light(i));
            }
            float lower=0;
            float amount=smooth(.43f,.95f,nearSide-farSide)*smooth(8,20,high-low)*
                (1-smooth(2.72f,3.15f,nearSide))*smooth(13,18,span);
            for(int k:{25,27}) {
                auto edge=f.oval[left?k:36-k];
                int hits=0;
                for(int u=0;u<10;++u)for(int v=-2;v<=2;++v) {
                    auto q=edge+(f.nose-edge)*(.18f+.044f*u)+down*(v*.045f);
                    if(q.x<0 || q.x>=w || q.y<0 || q.y>=h)continue;
                    const unsigned i=unsigned(q.y)*w+unsigned(q.x);
                    if(!inside[i])continue;
                    const float r=rgb[i*3],g=rgb[i*3+1],b0=rgb[i*3+2],sum=r+g+b0;
                    if(sum>52 && r>b0+5 && r>g+1 && light(i)>.32f*exposure &&
                       length(Point{r/sum,b0/sum}-reference)<.102f)++hits;
                }
                if(k==25)lower=smooth(12,26,float(hits));
                else amount=std::min(amount,smooth(14,30,float(hits)));
            }
            if(amount>0) masks.shadows[masks.shadowCount++]={f.leftEye,f.rightEye,f.nose,(.36f+.18f*lower)*amount,lower};
        }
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
            float warmShadow=0;
            // Under warm side light the blue channel falls towards black
            // faster than red. Check hue and local continuity on the lower
            // cheek instead of widening the chroma gate for the whole face.
            if (exposure>0 && reference.x>.42f && reference.y<.245f &&
                i%w && i%w+1<w && i>=w && i+w<w*h) {
                const auto c=rgb.data()+i*3;
                const float red=float(c[0])-c[1],blue=float(c[1])-c[2];
                const float y=light(i),height=dot(pixel-mid,vertical);
                if (red>22 && blue>12 && height>.05f && y>.32f*exposure) {
                    float hue=red/(red+blue);
                    float contrast=0;
                    for (auto j:{i-1,i+1,i-w,i+w})
                        contrast=std::max(contrast,std::abs(light(j)-y));
                    warmShadow=smooth(.31f,.44f,y/exposure)*smooth(40,64,y)*
                        smooth(.05f,.28f,height)*(1-smooth(1.88f,2.35f,height))*
                        (1-smooth(.08f,.19f,std::abs(hue-.57f)))*(1-smooth(13,35,contrast));
                    confidence=std::max(confidence,.91f*warmShadow);
                }
            }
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
                    visible=std::max(visible,warmShadow);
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

float faceWarpScale(float eyeSpan) {
    return smooth(13,20,eyeSpan);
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
    auto noseVisible=[&] {
        if (reliable(f.nose)) return true;
        const int x=int(f.nose.x),y=int(f.nose.y);
        const int step=std::clamp(int(std::round(.08f*span)),2,5);
        const auto center=unsigned(y)*masks.width+x;
        if (masks.skin.empty() || center>=masks.face.size() || !(masks.face[center]>=.3f) ||
            x<step || y<step || x+step>=int(masks.width) || y+step>=int(masks.height)) return false;
        // A moving specular highlight or nostril can cross the exact tip.
        // Require surrounding support on this frame, never fill the mask.
        const Point acrossNose=axis*float(step),downNose{-acrossNose.y,acrossNose.x};
        int visible=0,bridge=0;
        for (int dy=-1;dy<=1;++dy) for (int dx=-1;dx<=1;++dx) {
            auto p=f.nose+acrossNose*float(dx)+downNose*float(dy);
            if ((dx || dy) && p.x>=0 && p.x<masks.width && p.y>=0 && p.y<masks.height && reliable(p)) {
                ++visible;
                if (dy<0) ++bridge;
            }
        }
        return visible>=6 || bridge==3;
    };
    // Both eyes and the nose are required for a facial warp. The skin
    // mask is independently verified, including on a severe profile.
    const bool nose=noseVisible();
    const bool visible=noseY>.14f && noseY<.94f && nose && reliable(f.leftEye) && reliable(f.rightEye);
    const float alignment=visible?smooth(.20f,.62f,axis.x)*(1-smooth(.19f,.41f,yaw)):0;
    const float pose=alignment*faceWarpScale(span);
    // A complete contour samples both cheeks independently. Scale its
    // displacement continuously from the minimum usable eye distance.
    // Sparse anchors and the eye channel retain their stricter size gate.
    const bool contour=f.oval.size()==ovalIds.size() && !masks.skin.empty();
    const float contourLimit=contour?alignment*smooth(10,20,span):0;
    std::array<float,2> cheeks{};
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
        unsigned side=0;
        for (auto anchor:{f.leftJaw,f.rightJaw}) {
            // A smile may put the entire sampling line on a shadow.
            // Require two independent rows of visible cheek above it
            // and residual support on the line itself. No pixel is filled.
            float valid=0,soft=0,nearby=0,upper=0;
            for (float inward:{0.f,.1f,.2f,.3f}) {
                auto p=anchor+(f.nose-anchor)*inward;
                const float c=coverage(p);
                valid+=smooth(.65f,.75f,c);
                soft+=smooth(.44f,.60f,c);
                nearby+=smooth(.65f,.75f,coverage(p-down*.07f));
                upper+=smooth(.65f,.75f,coverage(p-down*.14f));
            }
            const float corroborated=std::min(nearby,upper);
            // Check the inside of a moving smile crease. This can add
            // at most one vote, only with support on the original line
            // and both independent rows. A covered jaw stays at zero.
            const auto inner=anchor+(f.nose-anchor)*.4f;
            const float bridge=std::min(coverage(inner),coverage(inner-down*.07f));
            // A broad soft shadow can also cover the outer samples on
            // all three rows. Count the inner column only when it is
            // independently visible on all three and the jaw is intact.
            const float innerColumn=std::min(bridge,coverage(inner-down*.14f));
            const float extra=smooth(2.f,3.f,soft)*smooth(.65f,.75f,innerColumn);
            soft+=smooth(1.f,2.f,soft)*smooth(.65f,.75f,bridge);
            // Two strong samples can also straddle a hair boundary.
            // Require corroboration from each row above the jaw.
            valid=std::max({valid,std::min(soft,corroborated+extra),std::min(1.5f*valid,corroborated-1.f)});
            // A single dark sample can be a large part of the projected
            // jaw in a video thumbnail. Require a connected inner strip
            // on the current frame, plus support on the original row.
            if (f.timed && contour && span<36 && valid>0 && valid<3) {
                float strip=0;
                for (int k=1;k<=9;++k) {
                    const Point p=anchor+(f.nose-anchor)*(.041f*k);
                    strip+=std::min(smooth(.48f,.71f,coverage(p)),smooth(.48f,.71f,coverage(p-down*.09f)));
                }
                valid=std::max(valid,std::min(3.f,1.35f*strip)*smooth(.25f,1.25f,valid)*
                    smooth(.5f,2.f,corroborated)*smooth(1.5f,4.5f,strip));
            }
            const float support=smooth(0,3,valid);
            cheeks[side++]=std::min(contourLimit,support);
            jaw=std::min(jaw,support);
        }
    }
    // A profile cannot safely support eyes, a head scale or a symmetric
    // jaw warp. Require the actual asymmetric oval, both orbits, a visible
    // nose and two independently supported sections of the near cheek.
    float profile=0;
    if (yaw>.24f && yaw<.86f && skin && f.oval.size()==ovalIds.size() && !masks.skin.empty() &&
        noseY>.25f && noseY<1.18f &&
        ((nose && reliable(f.leftEye) && reliable(f.rightEye)) ||
         masks.profileEdge(f,!nose))) {
        const bool left=dot(f.nose-mid,axis)>0;
        const float a=-dot(f.oval[28]-mid,axis)/span,b=dot(f.oval[8]-mid,axis)/span;
        float nearWidth=left?a:b,farWidth=left?b:a;
        // Snapping the far rim to a sharp background edge must not
        // cancel the independently visible near cheek. Both fits must
        // still agree about which side is closer.
        const float delta=nearWidth-farWidth;
        const float measured=left?f.detectedAsymmetry:-f.detectedAsymmetry;
        const float asymmetry=std::max(delta,measured*smooth(.02f,.14f,delta));
        float evidence=1;
        for (int k:{25,27}) {
            auto edge=f.oval[left?k:36-k];
            // Integrate each strip separately. A moving shadow on a
            // single texel used to decide a quarter of one cheek's gain.
            const Point down{-across.y,across.x};
            float sum=0;
            for (int i=0;i<12;++i) {
                auto center=edge+(f.nose-edge)*(.18f+.035f*i);
                for (float offset:{-.05f,0.f,.05f}) {
                    auto p=center+down*offset;
                    if (p.x>=0 && p.y>=0 && p.x<masks.width && p.y<masks.height)
                        sum+=smooth(.60f,.80f,masks.skin[unsigned(p.y)*masks.width+unsigned(p.x)]);
                }
            }
            evidence=std::min(evidence,smooth(.25f,.75f,sum/36));
        }
        // The same visible cheek has support from both fits during
        // a turn. Cross the two pose ranges before applying the current
        // profile evidence, so the near side does not collapse at mid-yaw.
        const float turn=std::min(1.f,smooth(.24f,.42f,yaw)+jaw);
        // The visible contour retains its size as the projected eyes
        // approach each other. Bound its contribution to the size test.
        const float projected=span*std::clamp(.5f*(nearWidth+farWidth),1.f,1.32f);
        profile=.94f*evidence*turn*(1-smooth(.60f,.86f,yaw))*
            smooth(.30f,.66f,axis.x)*smooth(10,18,projected)*smooth(.14f,.43f,asymmetry)*
            (1-smooth(2.45f,2.9f,nearWidth))*(1-smooth(1.02f,1.18f,noseY));
    }
    float profileJaw=1;
    if (skin && contour && f.timed && f.landmarks.size()==meshPoints &&
        noseY>.24f && noseY<1.4f && axis.x>.66f) {
        auto same=[](Point a,Point b){return a.x==b.x && a.y==b.y;};
        for(unsigned i=0;i<masks.shadowCount;++i) {
            const auto& s=masks.shadows[i];
            if(same(s.left,f.leftEye) && same(s.right,f.rightEye) && same(s.nose,f.nose)) {
                const float visibleSide=s.strength*(1-smooth(1.16f,1.4f,noseY));
                if(visibleSide>profile) {
                    // Preserve independently supported lower contour.
                    profileJaw=std::max(s.lower,profile/visibleSide);
                    profile=visibleSide;
                }
            }
        }
    }
    return {skin,jaw,pose,profile,cheeks,profileJaw};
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
    // Leave zero coverage at +0.0f. Writing -0.0f here would turn
    // every blank block into a nonempty block in the replay cache.
    for (size_t i=0;i<result.pixels.size();++i) {
        if (masks.face[i]<.2f) {
            const float body=ramp(masks.body[i]);
            if (body>0) result.pixels[i].skin=-body;
        }
    }
    std::erase_if(faces,[=](const Face& f){return !f.usable(w,h);});
    if (faces.size()>maxFaces) {reset();return result;}
    std::vector<Anchors> current;
    for (auto& f:faces) {
        const auto mid=(f.leftEye+f.rightEye)*.5f;
        const float span=length(f.rightEye-f.leftEye);
        const auto axis=(f.rightEye-f.leftEye)*(1/span);
        float room=3.f;
        for (auto& other:faces) if (&f!=&other) {
            float separation=length((other.leftEye+other.rightEye)*.5f-mid);
            room=std::min(room,separation/(span+length(other.rightEye-other.leftEye)));
        }
        // Close faces never authorize a mesh or a feature adjustment.
        // A verified tracked contour can still move away from the
        // common boundary. Reject genuinely ambiguous centres entirely.
        const bool close=room<1.2f;
        if(close && (room<=.9f || !f.timed || !f.slim || edits.count || edits.target ||
                     f.oval.size()!=ovalIds.size() || masks.skin.empty()))continue;
        const bool outline=f.oval.size()==ovalIds.size() && !masks.skin.empty();
        const auto limits=currentLimits(f,masks);
        f.gain.eyes=std::min(f.gain.eyes,limits.eyes);
        f.gain.profile=std::min(f.timed?f.gain.profile:f.gain.jaw,limits.profile);
        f.gain.jaw=std::min(f.gain.jaw,limits.jaw);
        for (unsigned i=0;i<2;++i) f.gain.cheeks[i]=f.slim ? std::min(f.gain.cheeks[i],limits.cheeks[i]) : 0;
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
            if (jump>span*.18f) f.gain.jaw=f.gain.eyes=f.gain.profile=0;
            break;
        }
        if(close){
            f.gain.jaw=f.gain.profile=0;
            slimContour(result,f,mid,axis,span,{},edits,faces);
            continue;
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
            float eye=weight(fromEye,span*.375f);
            float jaw=outline?0.f:weight(fromJaw,span*.52f);
            if (eye==0 && (jaw==0 || !visible)) continue;
            const float gain=eye>0?f.gain.eyes:f.gain.jaw;
            if (!gain) continue;
            constexpr float eyePull=.38f, jawPull=.13f;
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
        if (outline) slimContour(result,f,mid,axis,span,support,edits,faces);
        else taperJaw(result,support,firstJaw,endJaw);
        result.tracks.push_back(f.track);
        if (f.landmarks.size()==meshPoints) {
            if (edits.count) refineRegions(result,f,support,edits);
            result.meshes.push_back(std::move(f.landmarks));
        }
    }
    for (const auto& c:masks.cheeks) {
        if (edits.count || edits.target || result.tracks.size()!=faces.size() || faces.empty()) break;
        // Generate a new compact inverse warp, flat at the boundary.
        // Never synthesize a face mask, identity or a far side.
        for (int y=std::max(0,int(c.center.y-c.radius));y<std::min(int(h),int(c.center.y+c.radius+1));++y)
            for (int x=std::max(0,int(c.center.x-c.radius));x<std::min(int(w),int(c.center.x+c.radius+1));++x) {
                const auto d=(Point{x+.5f,y+.5f}-c.center)*(1/c.radius);
                const float t=1-dot(d,d);
                auto& p=result.pixels[y*w+x];
                if (t<=0 || p.kind<0) continue;
                const float border=std::min({x+.5f,y+.5f,w-x-.5f,h-y-.5f});
                const auto offset=c.inward*(-c.amount*t*t*smooth(0,.35f*c.radius,border));
                // A direct profile may already carry the same displacement.
                // Take the stronger one instead of adding two deformations.
                if (p.kind>0 && length({p.dx*w,p.dy*h})>=length(offset)) continue;
                p.kind=1;
                p.dx=offset.x/w;
                p.dy=offset.y/h;
            }
    }
    prior_=std::move(current);
    if (edits.count) constrainSampling(result);
    return result;
}
}
