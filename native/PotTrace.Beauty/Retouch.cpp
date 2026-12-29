#include "Retouch.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <limits>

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
    if (best>.5f && best<=14 && (second-best>=.35f || square(shift-runner)<=2)) {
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
        float residual=std::sqrt(square(error))/span;
        if (residual>=.10f) return;
        float t=std::clamp((residual-.03f)/.07f,0.f,1.f);
        p=p+error*((rigid?1.f:.88f)*(1-t*t*(3-2*t)));
    };
    auto contour=[&](Polygon& now,const Polygon& old) {
        if (now.size()!=old.size()) return;
        for (size_t i=0;i<now.size();++i) blend(now[i],old[i]);
    };
    if(!f.observedMouth)f.observeMouth();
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
        slim<-100 || slim>100 || eyes<-100 || eyes>100) return false;
    for (int i=0;i<count;++i) {
        const auto& o=ops[i];
        if (o.tool<Tool::Move || o.tool>Tool::Restore || unsigned(o.index)>=meshPoints ||
            !(std::abs(o.dx)<=1 && std::abs(o.dy)<=1 && o.radius>=.15f && o.radius<=1 &&
              o.strength>=0 && o.strength<=1)) return false;
    }
    return true;
}

void SlimFit::follow(const SlimFit& prior,unsigned elapsed) {
    if (!elapsed || elapsed>75) return;
    const float span=std::sqrt(square(across));
    if (!(span>=10) || square(prior.across-across)>=.01f*span*span) return;
    // A measured scale change or a newly revealed cheek must take over
    // immediately. For small errors use the same time constant at 30/60 Hz.
    const float retain=std::exp(-float(elapsed)/85.f);
    auto damp=[&](Point& current,Point last,float low,float high) {
        auto d=last-current;
        float distance=std::sqrt(square(d))/span;
        float t=std::clamp((distance-low)/(high-low),0.f,1.f);
        current=current+d*(retain*(1-t*t*(3-2*t)));
    };
    damp(across,prior.across,.055f,.10f);
    damp(left,prior.left,.13f,.26f);
    damp(right,prior.right,.13f,.26f);
    damp(chin,prior.chin,.055f,.14f);
}

bool FaceTracker::Turn::locate(unsigned w,unsigned h,const std::vector<unsigned char>& rgb,bool seed) {
    constexpr int half=side/2;
    const int cx=int(cheek.center.x),cy=int(cheek.center.y);
    auto inside=[&](int x,int y) {
        return x>=half && y>=half && x+half<int(w) && y+half<int(h);
    };
    if (!inside(cx,cy)) return false;
    Point shift{};
    if (!seed) {
        const int range=std::clamp(int(.25f*cheek.radius),3,6);
        float best=256;
        auto score=[&](int x,int y) {
            if (!inside(x,y)) return 256.f;
            int error=0;
            for (int j=0;j<side;++j) for (int i=0;i<side;++i) {
                const int diff=luma(&rgb[3*((y+j-half)*w+x+i-half)])-light[j*side+i];
                error+=std::abs(diff);
            }
            return float(error)/light.size();
        };
        for (int y=-range;y<=range;++y) for (int x=-range;x<=range;++x) {
            const float cost=score(cx+x,cy+y)+.14f*(x*x+y*y);
            if (cost<best) {best=cost;shift={float(x),float(y)};}
        }
        if (best>12) return false;
        cheek.center=cheek.center+shift;
    }
    Point tint{};
    int low=255,high=0,contrast=0;
    for (int j=0;j<side;++j) for (int i=0;i<side;++i) {
        const auto p=&rgb[3*((int(cheek.center.y)+j-half)*w+int(cheek.center.x)+i-half)];
        const int v=luma(p);
        low=std::min(low,v);
        high=std::max(high,v);
        if (i) contrast+=std::abs(v-light[j*side+i-1]);
        if (j) contrast+=std::abs(v-light[(j-1)*side+i]);
        light[j*side+i]=static_cast<unsigned char>(v);
        tint=tint+Point{float(p[0]-p[1]),float(p[2]-p[1])};
    }
    tint=tint*(1.f/light.size());
    if (seed) chroma=tint;
    return high-low>=18 && contrast>=3*side*side && tint.x>=6 && tint.y<=4 &&
        tint.x>=.5f*chroma.x && square(tint-chroma)<18*18;
}

void FaceTracker::followTurn(Segmentation& masks,const std::vector<Face>& faces,
                             const std::vector<unsigned char>& rgb,MotionSample sample,bool measured) {
    auto candidates=std::move(turns);
    turns.clear();
    if (!sample.automaticPortrait || sample.skipped || sample.paused || faces.size()!=prior.size()) return;
    auto retain=[&](Turn& turn) {
        const float remaining=float(3000-(sample.ms-turn.start));
        auto patch=turn.cheek;
        patch.amount*=std::min(1.f,remaining/180.f);
        masks.cheeks.push_back(patch);
        turns.push_back(turn);
    };
    if (faces.size()>maxFaces) return;
    for (size_t i=0;i<faces.size();++i) {
        const auto& f=faces[i];
        const auto& t=prior[i];
        if (!t.id || f.oval.size()!=ovalIds.size() || f.landmarks.size()!=meshPoints ||
            f.limits.profileJaw<.85f) continue;
        int partnerId=0;
        float nearest=std::numeric_limits<float>::max();
        for (const auto& partner:prior) {
            if (&partner==&t) continue;
            const float separation=1.4f*(t.span+partner.span);
            const float distance=square(t.center-partner.center);
            if (!partner.id || distance<separation*separation) {partnerId=0;break;}
            if (distance<nearest) {nearest=distance;partnerId=partner.id;}
        }
        if (faces.size()>1 && !partnerId) continue;
        const auto nose=f.nose-t.center;
        const float yaw=(nose.x*t.across.x+nose.y*t.across.y)/(t.span*t.span);
        if (std::abs(yaw)<.16f) continue;
        const bool left=yaw>0;
        const auto inward=t.across*((left?1.f:-1.f)/t.span);
        if (std::abs(yaw)<.24f) {
            // A marginal change in projected nose position is common on
            // a turn. Only continue an existing patch on a foreshortened
            // oval, never start a profile from a small nose offset.
            const auto nearEdge=t.center-f.oval[left?28:8];
            const auto farEdge=f.oval[left?8:28]-t.center;
            const auto diff=nearEdge-farEdge;
            if (diff.x*inward.x+diff.y*inward.y<.52f*t.span) continue;
        }
        const auto edge=(f.oval[left?25:11]+f.oval[left?24:12])*.5f;
        const auto center=edge+inward*(.24f*t.span);
        auto matches=[&](const Turn& turn) {
            return !sceneChanged && (turn.owner==t.id || (faces.size()==2 && turn.partner==partnerId)) &&
                sample.ms>=turn.start && sample.ms-turn.start<3000 && square(turn.cheek.inward-inward)<.16f;
        };
        if (measured && f.limits.profile>=.06f) {
            const float contourWidth=std::sqrt(square(f.oval[8]-f.oval[28]));
            const float radius=std::clamp(.40f*contourWidth,.80f*t.span,1.25f*t.span);
            const float amount=std::min(.055f*radius,.18f*t.span*f.limits.profile);
            Turn turn{t.id,partnerId,sample.ms,{center,inward,radius,amount}};
            if (turn.locate(width,height,rgb,true)) {
                const bool continuing=std::any_of(candidates.begin(),candidates.end(),[&](const Turn& other) {
                    return matches(other) && square(other.cheek.center-center)<.36f*radius*radius;
                });
                if (continuing || sample.opening || f.gain.profile>0) retain(turn);
                else turns.push_back(turn);
                continue;
            }
        }
        // The last foreshortened detection may still have two orbits
        // but no usable jaw. Recheck this patch on that frame too.
        for (auto& turn:candidates) {
            const auto& c=turn.cheek;
            if (matches(turn) && turn.locate(width,height,rgb,false) &&
                square(c.center-center)<.49f*c.radius*c.radius) {
                turn.owner=t.id;
                turn.partner=partnerId;
                retain(turn);
                break;
            }
        }
    }
    if (!faces.empty() && faces.size()<maxFaces && !sceneChanged) {
        for (auto& turn:candidates) {
            const auto& c=turn.cheek;
            if (!turn.partner || sample.ms<turn.start || sample.ms-turn.start>=3000 ||
                std::none_of(prior.begin(),prior.end(),[&](const Track& p){return p.id==turn.partner;}) ||
                !turn.locate(width,height,rgb,false)) continue;
            // The same neighbour must still be present. Reject a returning
            // owner or any other face entering the supported patch.
            if (std::any_of(prior.begin(),prior.end(),[&](const Track& p) {
                const float safe=c.radius+2.1f*p.span;
                return !p.id || p.id==turn.owner || square(c.center-p.center)<safe*safe;
            })) continue;
            // Several neighbours may turn at once. A retained patch
            // must be disjoint from all already verified cheeks.
            if (turns.size()>=maxFaces || std::any_of(turns.begin(),turns.end(),[&](const Turn& other) {
                const float spacing=c.radius+other.cheek.radius;
                return other.owner==turn.owner || square(c.center-other.cheek.center)<spacing*spacing;
            })) continue;
            masks.partialPair=true;
            retain(turn);
        }
    }
}

void FaceTracker::reset() {
    turns.clear();
    prior.clear();scene={};last={};
    previous.reset();
    gap=false;
    // Do not recycle a token while the panel can still hold its strokes.
}
void FaceTracker::missed(FrameKey key) {
    turns.clear();
    if (gap || !previous || key.target!=last.target || key.frame!=last.frame+1) {
        reset();
        return;
    }
    gap=true;
    last=key;
}
void FaceTracker::keep(const std::vector<int>& accepted) {
    std::erase_if(prior,[&](const Track& t){
        return std::find(accepted.begin(),accepted.end(),t.id)==accepted.end();
    });
}
void FaceTracker::match(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                        std::vector<Face>& faces) {
    sceneChanged=false;
    for (auto& f:faces) {f.track=0;f.motion.reset();f.slim.reset();f.gain={};f.limits={};f.timed=false;}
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
    // A few thin, high-contrast edges can dominate a sparse grid during a crossing.
    for (unsigned y=0;y<sceneEdge;++y) for (unsigned x=0;x<sceneEdge;++x)
        sample({(x+.5f)*w/sceneEdge,(y+.5f)*h/sceneEdge},next.data()+3*(y*sceneEdge+x));
    if (difference(scene,next)>32) {
        sceneChanged=!prior.empty() && !gap;
        prior.clear();
    }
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
        t.rawNose=f.nose;
        t.rawLeft=f.leftJaw;
        t.rawRight=f.rightJaw;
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
                const auto motion=translation(p.center,p.across,p.colors,t.center-p.center,t.span,profile,w,h,rgb);
                // A resource gap needs independent texture evidence in
                // addition to mutual uniqueness, scale and patch colour.
                if (gap) {
                    auto now=detail(faces[i],{},w,h,rgb);
                    if (!motion || !now || !p.detail || difference(*now,*p.detail)>11 ||
                        difference(p.colors,t.colors)>16 || square(t.center-p.center-motion->shift)>.01f*t.span*t.span) {
                        t.id=0;
                        break;
                    }
                }
                t.skin=p.skin;t.jawGain=p.jawGain;t.eyeGain=p.eyeGain;t.profileGain=p.profileGain;
                t.linked=true;
                t.cheeks=p.cheeks;
                auto& f=faces[i];
                // Measure on the original detector anchors, before applying
                // either the registered translation or contour corrections.
                const auto shift=motion?motion->shift:t.center-p.center;
                const auto residual=[&](Point a,Point b) {return std::sqrt(square(a+shift-b))/t.span;};
                const float rollScale=std::sqrt(square(p.across-t.across))/t.span;
                const float orbit=std::max(residual(p.center-p.across*.5f,f.leftEye),
                                           residual(p.center+p.across*.5f,f.rightEye));
                const float eyes=std::max(rollScale,orbit);
                const float jaw=std::max({eyes,residual(p.rawLeft,t.rawLeft),residual(p.rawRight,t.rawRight),
                    residual(p.rawNose,t.rawNose)});
                auto cap=[&](float r,float floor) {
                    if (r>.18f || (!motion && square(shift)>.18f*.18f*t.span*t.span)) return 0.f;
                    return residualLimit(r,floor,.10f);
                };
                // At video scale, a one-texel disagreement on each cheek
                // can be a large fraction of the eye span. Discount only
                // that noise when both orbits agree on the current motion.
                // Visibility, cuts and the upper rejection limit are unchanged.
                // Opposite subpixel errors add up in the eye span, so
                // check each eye against the image before judging scale.
                const float aligned=!gap && (motion || square(shift)<.01f*t.span*t.span)
                    ?std::clamp((.05f-orbit)/.02f,0.f,1.f):0.f;
                f.gain.eyes=cap(eyes,.03f+aligned*std::min(.025f,.75f/t.span));
                f.gain.jaw=cap(jaw,.03f+aligned*std::min(.03f,1.25f/t.span));
                // With an established contour and coherently moving eyes,
                // a correction of two analysis pixels need not shrink both
                // cheeks. Still reject large, unregistered or hidden fits.
                if (!gap && motion && p.slim && orbit<.064f && rollScale<.08f &&
                    jaw<.15f && f.gain.jaw>0) {
                    const float noise=std::min(.095f,2.25f/t.span);
                    f.gain.jaw=std::max(f.gain.jaw,residualLimit(jaw,noise,.15f));
                }
                if (gap || (previous && previous->paused)) continue;
                // The far jaw can move considerably on a turn. A small
                // residual on the registered, visible side is independent
                // evidence, provided the full fit passed its hard veto.
                if (motion && f.gain.jaw>0 && p.slim) {
                    const bool left=offset.x*t.across.x+offset.y*t.across.y>0;
                    const float side=left?residual(p.rawLeft,t.rawLeft):residual(p.rawRight,t.rawRight);
                    t.profileMotion=cap(std::max(side,orbit),.055f);
                }
                t.slim=p.slim;
                // A previously hidden mesh has no interior landmarks to
                // translate. Keep the track, start with one complete fit.
                if (f.landmarks.size()>p.fit.landmarks.size()) continue;
                if (motion && jaw<.10f) {
                    auto error=[&](Point a,Point b) {return square(a+motion->shift-b);};
                    const float worst=std::max({error(p.fit.leftEye,f.leftEye),error(p.fit.rightEye,f.rightEye),
                        error(p.fit.nose,f.nose),error(p.fit.leftJaw,f.leftJaw),error(p.fit.rightJaw,f.rightJaw),
                        square(p.across-t.across)});
                    if (worst>=.01f*t.span*t.span) continue;
                    if (worst<.0009f*t.span*t.span) t.jaw=p.jaw;
                    bool fractional=std::round(motion->shift.x)!=motion->shift.x ||
                                    std::round(motion->shift.y)!=motion->shift.y;
                    if (p.detail && motion->error<=(fractional?3.5f:1.5f)) {
                        auto currentDetail=detail(p.fit,motion->shift,w,h,rgb);
                        rigid=currentDetail && sameDetail(*p.detail,*currentDetail,fractional);
                        // Compare to the start of the rigid run so gradual
                        // changes cannot accumulate under a frozen mouth.
                        if (rigid) t.detail=p.detail;
                    }
                    stabilize(faces[i],p.fit,motion->shift,t.span,rigid);
                }
            }
        }
        if (!t.id && serial<limit) t.id=++serial;
        t.fit=faces[i];
        if (!t.detail) t.detail=detail(t.fit,{},w,h,rgb);
        faces[i].track=t.id;
        refineJaw(faces[i],w,h,rgb,std::sqrt(square(t.fit.rightEye-t.fit.leftEye)),t.jaw,rigid);
    }
    prior=std::move(current);
    gap=false;
}

Segmentation FaceTracker::analyze(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                                  std::vector<Face>& faces,MotionSample sample,bool measured) {
    // A verified hold may not redraw for seconds. The host resets the
    // epoch on a seek. Recheck current identity without carrying geometry.
    if (!previous || (!previous->paused && !sample.follows(previous->ms))) reset();
    else if (previous->paused && !sample.follows(previous->ms)) gap=true;
    if (sample.skipped) {
        if (gap) reset();
        else gap=true;
    }
    sample.skipped=gap;
    const auto elapsed=previous && sample.follows(previous->ms)?unsigned(sample.ms-previous->ms):0;
    const bool firstFit=!previous && (sample.opening || faces.size()>=2);
    match(key,w,h,rgb,faces);
    previous=sample;
    auto masks=localSkin(w,h,rgb,faces);
    for (size_t i=0;i<faces.size();++i) {
        auto& f=faces[i];
        f.timed=true;
        f.limits=currentLimits(f,masks);
        if (!f.track || i>=prior.size()) {
            f.gain=f.limits={0,0,0};
            continue;
        }
        auto& state=prior[i];
        // An independently measured, unobscured face after a cut has
        // no predecessor. Start on this shot's limits without the usual
        // reacquisition ramp. A tracked estimate cannot establish a cut.
        const bool firstPortrait=(sample.measuredOpening || firstFit) && !sample.skipped;
        if (sample.automaticPortrait && measured && (sceneChanged || firstPortrait) &&
            !sample.skipped && !sample.paused && f.landmarks.size()==meshPoints && f.limits.skin>=.9f) {
            if (f.limits.jaw>=.9f && f.limits.eyes>=.9f) {
                state.jawGain.startMeasured(sample.ms,f.limits.jaw);
                state.skin.startMeasured(sample.ms,f.limits.skin);
                state.eyeGain.startMeasured(sample.ms,f.limits.eyes);
            }
            // Test visibility independently of the size attenuation. Never
            // give a smaller face the displacement of a close-up, or let a
            // profile authorize the far cheek, eyes or head.
            const float scale=faceWarpScale(std::sqrt(square(f.rightEye-f.leftEye)));
            if ((scale>=.45f || (firstPortrait && scale>0)) && scale<1 &&
                f.limits.eyes>=.95f*scale && f.limits.jaw>=.95f*scale)
                state.jawGain.startMeasured(sample.ms,f.limits.jaw);
            for (unsigned j=0;j<2;++j)
                if (f.limits.cheeks[j]>0) state.cheeks[j].startMeasured(sample.ms,f.limits.cheeks[j]);
            if ((f.limits.profile>=.75f || (firstPortrait && f.limits.profile>0)) && !masks.profileEdge(f))
                state.profileGain.startMeasured(sample.ms,f.limits.profile);
        }
        const bool allowHint=!sample.paused && faces.size()==1;
        auto jawCap=allowHint?trendLimit(sample.faceRisk):1.f;
        auto eyeCap=allowHint?trendLimit(sample.eyeRisk):1.f;
        // At a close approach keep the conservative limit for eyes and
        // global edits. Automatic cheek displacement has a separate spatial
        // ownership test, so only a genuinely ambiguous pair fades globally.
        auto contourCap=jawCap;
        if(!sample.paused && faces.size()>1) {
            for(const auto& other:prior) {
                if(&other==&state)continue;
                const float separation=std::sqrt(square(other.center-state.center))/(other.span+state.span);
                const float t=std::clamp((separation-1.2f)/.32f,0.f,1.f);
                const float cap=t*t*(3-2*t);
                jawCap=std::min(jawCap,cap);
                eyeCap=std::min(eyeCap,cap);
                const float c=std::clamp((separation-.9f)/.3f,0.f,1.f);
                contourCap=std::min(contourCap,c*c*(3-2*c));
            }
        }
        const auto upper=sample.paused && sample.adjusted ? f.limits : f.gain;
        f.gain.skin=state.skin.update(sample,f.limits.skin,true,true);
        float motionCap=sample.paused && sample.adjusted?1.f:f.gain.jaw;
        if (sample.automaticPortrait && measured && state.slim && !sample.skipped &&
            !sample.paused && state.linked && f.limits.skin>.9f && f.limits.eyes>.7f &&
            f.limits.jaw>0 && f.gain.eyes>0 && motionCap>0)
            motionCap=state.jawGain.limitChange(motionCap,elapsed);
        const auto profileMotion=sample.automaticPortrait?std::max(state.profileMotion,motionCap):motionCap;
        const auto profileCap=std::min({profileMotion,f.limits.profile,jawCap});
        // Re-arm only the newly visible regions. They must have their
        // own current measurement, clear of any approaching neighbour.
        if (!sceneChanged && !firstPortrait && elapsed && measured && (state.linked || faces.size()>1) &&
            sample.automaticPortrait && !sample.skipped && !sample.paused &&
            jawCap>=.90f && f.landmarks.size()==meshPoints && f.limits.skin>=.9f) {
            for (unsigned j=0;j<2;++j) if (!state.cheeks[j].active() && f.limits.cheeks[j]>.12f)
                state.cheeks[j].startMeasured(sample.ms,std::min(.32f,f.limits.cheeks[j]));
            if (!state.jawGain.active() && f.limits.jaw>.12f && f.limits.eyes>.12f)
                state.jawGain.startMeasured(sample.ms,std::min(.32f,f.limits.jaw));
            if (!state.profileGain.active() && profileCap>.12f && !masks.profileEdge(f))
                state.profileGain.startMeasured(sample.ms,std::min(.32f,profileCap));
        }
        if (measured && sample.automaticPortrait && !sample.skipped && !sample.paused &&
            faces.size()>=2 && state.slim && !state.profileGain.active() && profileCap>0 && !masks.profileEdge(f))
            state.profileGain.startMeasured(sample.ms,std::min(profileCap,.36f));
        f.gain.profile=state.profileGain.update(sample,profileCap);
        f.gain.jaw=state.jawGain.update(sample,std::min({motionCap,f.limits.jaw,jawCap}));
        f.gain.eyes=state.eyeGain.update(sample,std::min({upper.eyes,f.limits.eyes,eyeCap}));
        const bool automatic=sample.automaticPortrait && !sample.paused && !sample.skipped &&
            f.oval.size()==ovalIds.size();
        if (automatic) {
            for (unsigned j=0;j<2;++j)
                f.gain.cheeks[j]=state.cheeks[j].update(sample,std::min({motionCap,f.limits.cheeks[j],contourCap}));
        } else state.cheeks={};
        if (automatic && (f.gain.jaw>0 || f.gain.profile>0 || f.gain.cheeks[0]>0 || f.gain.cheeks[1]>0)) {
            const Point mid=(f.leftEye+f.rightEye)*.5f;
            auto cheek=[&](int i,int j){return (f.oval[i]+f.oval[j])*.5f-mid;};
            SlimFit fit{f.rightEye-f.leftEye,cheek(27,24),cheek(9,12),f.chinAnchor()-mid};
            if (state.slim) fit.follow(*state.slim,elapsed);
            state.slim=f.slim=fit;
        } else state.slim.reset();
    }
    followTurn(masks,faces,rgb,sample,measured);
    return masks;
}

namespace {
auto brushLimits(const Face& f) {
    const float radius2=.34f*.34f*square(f.rightEye-f.leftEye);
    return [left=f.leftEye,right=f.rightEye,gain=f.gain,radius2](Point p) {
        return std::min(square(p-left),square(p-right))<radius2?gain.eyes:gain.jaw;
    };
}
}

void correctLandmarks(Face& f,const Edits& edits) {
    if (!edits.count || edits.target!=f.track || f.landmarks.size()!=meshPoints || !edits.valid()) return;
    Point across=f.rightEye-f.leftEye;
    float span=std::sqrt(square(across));
    if (!(span>=10)) return;
    auto strength=brushLimits(f);
    for (int i=0;i<edits.count;++i) {
        auto op=edits.ops[i];
        if (op.tool!=Tool::Correct) continue;
        const auto center=f.landmarks[op.index],shift=drag(across,op);
        const float gain=strength(center);
        auto move=[&](Point& p) {p=p+shift*(std::min(gain,strength(p))*weight(p-center,op.radius*span));};
        for (auto& p:f.landmarks) move(p);
        if(f.observedMouth)for(auto& p:*f.observedMouth)move(p);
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
    auto strength=brushLimits(f);
    for (int n=0;n<edits.count;++n) {
        auto op=edits.ops[n];
        if (op.tool==Tool::Correct) continue;
        auto center=f.landmarks[op.index];
        if (!(center.x>=0 && center.x<w && center.y>=0 && center.y<h)) continue;
        float radius=span*op.radius;
        auto shift=drag(across,op);
        const float gain=strength(center);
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
                offset=offset*std::min(gain,strength(center+delta));
                Point composed=limit(Point{p.dx*w,p.dy*h}+offset,std::min(.24f*span,(support[i]-1)*.65f));
                p.dx=std::clamp(composed.x/w,-.035f,.035f);
                p.dy=std::clamp(composed.y/h,-.035f,.035f);
                p.kind=1;
            }
    }
}
}
