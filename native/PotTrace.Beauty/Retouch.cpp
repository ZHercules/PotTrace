#include "Retouch.h"
#include <algorithm>
#include <cmath>
#include <climits>

namespace pottrace::beauty {
namespace {
Point operator+(Point a,Point b) {return {a.x+b.x,a.y+b.y};}
Point operator-(Point a,Point b) {return {a.x-b.x,a.y-b.y};}
Point operator*(Point a,float k) {return {a.x*k,a.y*k};}
float square(Point p) {return p.x*p.x+p.y*p.y;}
Point limit(Point p,float maxLen) {
    float len2=square(p);
    return len2>maxLen*maxLen?p*(maxLen/std::sqrt(len2)):p;
}
Point drag(Point across,Stroke op) {
    auto d=limit({op.dx,op.dy},std::min(.22f,op.radius*.34f));
    return (across*d.x+Point{-across.y,across.x}*d.y)*op.strength;
}
float weight(Point delta,float radius) {
    float t=std::max(0.f,1-square(delta)/(radius*radius));
    return t*t;
}
template<size_t N>
float difference(const std::array<unsigned char,N>& a,const std::array<unsigned char,N>& b) {
    int sum=0;
    for (size_t i=0;i<N;++i) sum+=std::abs(a[i]-b[i]);
    return float(sum)/N;
}

Point patchPoint(Point mid,Point across,unsigned i) {
    Point down{-across.y,across.x};
    return mid+across*((i%5-2.f)*.3f)+down*((i/5-1.f)*.32f);
}
// Verify that features outside the search patch agree with the same
// displacement. Store only sparse luminance samples for one observation.
using Detail=std::array<unsigned char,33>;
int luma(const unsigned char* p) {return (p[0]+2*p[1]+p[2])/4;}
float interpolatedLight(Point p,unsigned w,const std::vector<unsigned char>& rgb) {
    unsigned x=unsigned(p.x),y=unsigned(p.y);
    auto row=[&](unsigned j) {
        auto a=&rgb[3*(j*w+x)];
        return luma(a)+(p.x-x)*(luma(a+3)-luma(a));
    };
    float top=row(y);
    return top+(p.y-y)*(row(y+1)-top);
}
std::optional<Detail> detail(const Face& face,Point shift,unsigned w,unsigned h,
                             const std::vector<unsigned char>& rgb) {
    if (face.protect.size()!=3 || face.oval.empty()) return {};
    Detail result{};
    unsigned count=0;
    auto add=[&](Point p) {
        p=p+shift-Point{.5f,.5f};
        if (!(p.x>=0 && p.y>=0 && p.x<w-1 && p.y<h-1)) return false;
        result[count++]=static_cast<unsigned char>(interpolatedLight(p,w,rgb)+.5f);
        return true;
    };
    for (const auto& poly:face.protect) {
        if (poly.empty()) return {};
        Point center{};
        for (auto p:poly) center=center+p;
        if (!add(center*(1.f/poly.size()))) return {};
        for (unsigned i=0;i<6;++i)
            if (!add(poly[i*poly.size()/6])) return {};
    }
    for (unsigned i=0;i<12;++i)
        if (!add(face.oval[i*face.oval.size()/12]*.85f+face.nose*.15f)) return {};
    return result;
}
bool sameDetail(const Detail& prior,const Detail& current,bool fractional) {
    auto range=std::minmax_element(prior.begin(),prior.end());
    // Half-pixel resampling blurs individual highlights, especially on
    // small faces. Still reject a local expression or a new occlusion.
    if (*range.second-*range.first<14 || difference(prior,current)>(fractional?3.5f:1.5f)) return false;
    for (size_t i=0;i<prior.size();++i)
        if (std::abs(prior[i]-current[i])>(fractional?15:6)) return false;
    return true;
}
struct Motion {Point shift;float error;};
// Register the 25 existing colour samples against the current thumbnail.
// Only search near an independently matched detection. Flat or ambiguous
// patches provide no motion estimate. No previous image is needed.
std::optional<Motion> translation(Point mid,Point across,const std::array<unsigned char,75>& colors,
                                 Point estimate,float span,bool profile,unsigned w,unsigned h,
                                 const std::vector<unsigned char>& rgb) {
    struct Sample { int x,y,light; };
    std::array<Sample,25> samples{};
    int low=255,high=0;
    for (unsigned i=0;i<samples.size();++i) {
        auto p=patchPoint(mid,across,i);
        int value=luma(&colors[i*3]);
        low=std::min(low,value);high=std::max(high,value);
        samples[i]={int(p.x),int(p.y),value};
    }
    if (high-low<14) return {};
    const int radius=profile?std::clamp(int(std::ceil(span*.28f)),4,8):
                             std::clamp(int(std::ceil(span*.11f)),2,5);
    float best=256,second=256;
    Point shift{},runner{};
    auto consider=[&](Point candidate,float score) {
        if (score<best) {
            second=best; runner=shift;
            best=score; shift=candidate;
        } else if (score<second) {
            second=score; runner=candidate;
        }
    };
    for (int y=-radius;y<=radius;++y) for (int x=-radius;x<=radius;++x) {
        int dx=int(std::round(estimate.x))+x,dy=int(std::round(estimate.y))+y;
        int error=0,n=0;
        for (auto p:samples) {
            if (unsigned(p.x)>=w || unsigned(p.y)>=h ||
                unsigned(p.x+dx)>=w || unsigned(p.y+dy)>=h) continue;
            int delta=luma(&rgb[3*((p.y+dy)*w+(p.x+dx))])-p.light;
            error+=std::min(32,std::abs(delta));++n;
        }
        if (n<20) continue;
        consider({float(dx),float(dy)},float(error)/n);
    }
    // A slow pan often has two equally good adjacent integer matches.
    // Refine that peak only. Never resolve two distant peaks by guessing.
    if (profile && best>.5f && best<=14 && (second-best>=.35f || square(shift-runner)<=2)) {
        const auto coarse=shift;
        for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x) {
            if (!x && !y) continue;
            auto displacement=coarse+Point{.5f*x,.5f*y};
            float error=0;
            int n=0;
            for (auto p:samples) {
                if (unsigned(p.x)>=w || unsigned(p.y)>=h) continue;
                auto q=Point{float(p.x),float(p.y)}+displacement;
                if (q.x<0 || q.y<0 || q.x>=w-1 || q.y>=h-1) continue;
                error+=std::min(32.f,std::abs(interpolatedLight(q,w,rgb)-p.light));
                ++n;
            }
            if (n>=20) consider(displacement,error/n);
        }
    }
    if (best>8 || second-best<.35f || square(shift)>.25f*span*span) return {};
    return Motion{shift,best};
}

void stabilize(Face& f,const Face& last,Point shift,float span,bool rigid) {
    // Keep genuine local motion (blinks, a smile, head turns) responsive.
    // Move the previous estimate with the image before filtering residuals.
    auto blend=[=](Point& p,Point prior) {
        auto error=prior+shift-p;
        if (rigid) {p=prior+shift;return;}
        float t=std::clamp((square(error)/(span*span)-.0016f)/.016f,0.f,1.f);
        p=p+error*(.78f*(1-t)*(1-t));
    };
    auto contour=[&](Polygon& now,const Polygon& old) {
        if (now.size()!=old.size()) return;
        for (size_t i=0;i<now.size();++i) blend(now[i],old[i]);
    };
    contour(f.oval,last.oval);
    contour(f.landmarks,last.landmarks);
    if (f.protect.size()==last.protect.size())
        for (size_t i=0;i<f.protect.size();++i) contour(f.protect[i],last.protect[i]);
    blend(f.leftEye,last.leftEye);blend(f.rightEye,last.rightEye);
    blend(f.leftJaw,last.leftJaw);blend(f.rightJaw,last.rightJaw);
    blend(f.nose,last.nose);
    f.motion=shift;
}
}

bool Edits::valid() const {
    if (count<0 || count>maxStrokes || target<0 || (count && !target) ||
        slim<0 || slim>100 || eyes<0 || eyes>100) return false;
    for (int i=0;i<count;++i) {
        const auto& o=ops[i];
        if (o.tool<Tool::Move || o.tool>Tool::Restore || unsigned(o.index)>=meshPoints ||
            !(std::abs(o.dx)<=1 && std::abs(o.dy)<=1 && o.radius>=.15f && o.radius<=1 &&
              o.strength>=0 && o.strength<=1)) return false;
    }
    return true;
}

void FaceTracker::reset() {
    prior.clear();scene={};last={};
    // Do not recycle a token while the panel can still hold its strokes.
}
void FaceTracker::keep(const std::vector<int>& accepted) {
    std::erase_if(prior,[&](const Track& t){
        return std::find(accepted.begin(),accepted.end(),t.id)==accepted.end();
    });
}
void FaceTracker::match(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                        std::vector<Face>& faces) {
    for (auto& f:faces) {f.track=0;f.motion.reset();}
    if (faces.empty() || faces.size()>maxFaces || !w || !h || rgb.size()!=size_t(w)*h*3) {reset();return;}
    if (key.target!=last.target || key.frame!=last.frame+1 || width!=w || height!=h) reset();
    width=w;height=h;last=key;
    // A compact scene change check plus a face-aligned 5x5 color patch.
    // These samples only survive until the next analysis, never for reacquisition.
    auto sample=[&](Point p,unsigned char* out) {
        unsigned x=unsigned(std::clamp(p.x,0.f,float(w-1))),y=unsigned(std::clamp(p.y,0.f,float(h-1)));
        std::copy_n(rgb.data()+3*(y*w+x),3,out);
    };
    decltype(scene) next{};
    for (unsigned i=0;i<64;++i) sample({(i%8+.5f)*w/8,(i/8+.5f)*h/8},next.data()+3*i);
    if (difference(scene,next)>32) prior.clear();
    scene=next;
    std::vector<Track> current;
    for (const auto& f:faces) {
        Point across=f.rightEye-f.leftEye,mid=(f.leftEye+f.rightEye)*.5f;
        float span=std::sqrt(square(across));
        if (!(span>=10 && span<=std::max(w,h) && mid.x>=0 && mid.x<w && mid.y>=0 && mid.y<h)) {
            reset();return;
        }
        Track t{0,mid,across,span,{}};
        for (unsigned i=0;i<25;++i)
            sample(patchPoint(mid,across,i),t.colors.data()+3*i);
        current.push_back(t);
    }
    // Require a unique match in both directions. A detector reorder is fine,
    // a crossing or a jump must not transfer the previous person's adjustments.
    auto matches=[](const Track& a,const Track& b) {
        float d=std::min(a.span,b.span);
        return std::max(a.span,b.span)<1.32f*d && square(a.center-b.center)<.49f*d*d &&
               square(a.across*(1/a.span)-b.across*(1/b.span))<.18f && difference(a.colors,b.colors)<32;
    };
    for (size_t i=0;i<current.size();++i) {
        auto& t=current[i];
        for (const auto& p:prior) if (matches(t,p)) {
            if (t.id || std::count_if(current.begin(),current.end(),[&](auto& q){return matches(q,p);})!=1) {
                t.id=0;break;
            }
            t.id=p.id;
        }
        const auto offset=faces[i].nose-t.center;
        const bool profile=std::abs(offset.x*t.across.x+offset.y*t.across.y)>.36f*t.span*t.span;
        bool rigid=false;
        if (t.id) {
            for (const auto& p:prior) if (p.id==t.id) {
                // A previously hidden mesh has no interior landmarks to
                // translate. Keep the track, start with one complete fit.
                if (faces[i].landmarks.size()>p.fit.landmarks.size()) continue;
                t.jaw=p.jaw;
                if (auto motion=translation(p.center,p.across,p.colors,t.center-p.center,t.span,profile,w,h,rgb)) {
                    bool fractional=std::round(motion->shift.x)!=motion->shift.x ||
                                    std::round(motion->shift.y)!=motion->shift.y;
                    if (profile && p.detail && motion->error<=(fractional?3.5f:1.5f) &&
                        square(p.fit.nose+motion->shift-faces[i].nose)<.25f*t.span*t.span) {
                        auto currentDetail=detail(p.fit,motion->shift,w,h,rgb);
                        rigid=currentDetail && sameDetail(*p.detail,*currentDetail,fractional);
                        // Compare to the start of the rigid run so gradual
                        // changes cannot accumulate under a frozen mouth.
                        if (rigid) t.detail=p.detail;
                    }
                    stabilize(faces[i],p.fit,motion->shift,t.span,rigid);
                }
            }
        } else if (serial<INT_MAX) t.id=++serial;
        t.fit=faces[i];
        if (profile && !t.detail) t.detail=detail(t.fit,{},w,h,rgb);
        faces[i].track=t.id;
        refineJaw(faces[i],w,h,rgb,std::sqrt(square(t.fit.rightEye-t.fit.leftEye)),t.jaw,rigid);
    }
    prior=std::move(current);
}

void correctLandmarks(Face& f,const Edits& edits) {
    if (!edits.count || edits.target!=f.track || f.landmarks.size()!=meshPoints || !edits.valid()) return;
    Point across=f.rightEye-f.leftEye;
    float span=std::sqrt(square(across));
    if (!(span>=10)) return;
    for (int i=0;i<edits.count;++i) {
        auto op=edits.ops[i];
        if (op.tool!=Tool::Correct) continue;
        const auto center=f.landmarks[op.index],shift=drag(across,op);
        auto move=[&](Point& p) {p=p+shift*weight(p-center,op.radius*span);};
        for (auto& p:f.landmarks) move(p);
        for (auto& p:f.oval) move(p);
        for (auto& poly:f.protect) for (auto& p:poly) move(p);
        for (auto p:{&f.leftEye,&f.rightEye,&f.leftJaw,&f.rightJaw,&f.nose}) move(*p);
    }
}

void refineRegions(FaceRegions& map,const Face& f,const std::vector<unsigned char>& support,const Edits& edits) {
    if (!edits.valid()) return;
    const auto w=map.width,h=map.height;
    // Bake slider gains into the existing displacement before adding a brush.
    // The renderer uses unit gains for the whole composed map, including peers.
    for (unsigned i=0;i<w*h;++i) if (support[i]) {
        auto& p=map.pixels[i];
        float gain=(p.kind<0?edits.eyes:edits.slim)*.01f;
        p.dx*=gain;p.dy*=gain;
    }
    if (f.track!=edits.target) return;
    std::vector<float> originalSkin;
    if (std::any_of(edits.ops,edits.ops+edits.count,[](auto& op){return op.tool==Tool::Restore;})) {
        originalSkin.reserve(map.pixels.size());
        for (auto p:map.pixels) originalSkin.push_back(p.skin);
    }
    const Point across=f.rightEye-f.leftEye;
    float span=std::sqrt(square(across));
    for (int n=0;n<edits.count;++n) {
        auto op=edits.ops[n];
        if (op.tool==Tool::Correct) continue;
        auto center=f.landmarks[op.index];
        if (!(center.x>=0 && center.x<w && center.y>=0 && center.y<h)) continue;
        float radius=span*op.radius;
        auto shift=drag(across,op);
        auto start=[](float v){return unsigned(std::max(0.f,v));};
        for (unsigned y=start(center.y-radius);y<h && y<=center.y+radius;++y)
            for (unsigned x=start(center.x-radius);x<w && x<=center.x+radius;++x) {
                auto i=y*w+x;
                if (support[i]<2) continue;
                auto& p=map.pixels[i];
                Point delta=Point{x+.5f,y+.5f}-center;
                auto falloff=weight(delta,radius);
                if (!falloff) continue;
                if (op.tool==Tool::Protect || op.tool==Tool::Restore) {
                    // Restore only to the original skin confidence. Never paint
                    // over protected eyes, hair, lips or outside the face.
                    if (op.tool==Tool::Protect) p.skin*=1-falloff*op.strength;
                    else p.skin+=(originalSkin[i]-p.skin)*falloff*op.strength;
                    continue;
                }
                Point offset=op.tool==Tool::Move ? shift*(-falloff) :
                    delta*((op.tool==Tool::Expand?-.45f:.45f)*falloff*op.strength);
                Point composed=limit(Point{p.dx*w,p.dy*h}+offset,std::min(.24f*span,(support[i]-1)*.65f));
                p.dx=std::clamp(composed.x/w,-.035f,.035f);
                p.dy=std::clamp(composed.y/h,-.035f,.035f);
                p.kind=1;
            }
    }
}
}
