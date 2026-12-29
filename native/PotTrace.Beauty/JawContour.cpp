#include "FaceRegions.h"
#include <algorithm>
#include <cmath>

namespace pottrace::beauty {
namespace {
constexpr int reach=22;
constexpr int profileReach=32;
Point operator+(Point a,Point b) {return {a.x+b.x,a.y+b.y};}
Point operator-(Point a,Point b) {return {a.x-b.x,a.y-b.y};}
Point operator*(Point a,float t) {return {a.x*t,a.y*t};}
float dot(Point a,Point b) {return a.x*b.x+a.y*b.y;}

struct Sample {
    float light,red;
    bool plausible() const {return light>30 && light<242 && red>3;}
};

struct Image {
    unsigned w,h;
    const std::vector<unsigned char>& rgb;

    Sample at(Point p) const {
        p.x-=.5f; p.y-=.5f;
        if (!(p.x>=0 && p.y>=0 && p.x<w-1 && p.y<h-1)) return {-1,0};
        unsigned x=unsigned(p.x),y=unsigned(p.y);
        auto channel=[&](unsigned c) {
            auto row=[&](unsigned j) {
                auto start=3*(w*j+x)+c;
                float a=rgb[start];
                return a+(rgb[start+3]-a)*(p.x-x);
            };
            float a=row(y);
            return a+(row(y+1)-a)*(p.y-y);
        };
        float r=channel(0),g=channel(1),b=channel(2);
        return {(r+2*g+b)*.25f,r-b};
    }

    // A profile projects the far cheek behind the nose and lip. Search
    // beyond those features for a persistent transition to the background.
    // At the chin the boundary can instead be a shallow shadow with warm
    // skin on BOTH sides. A plain neck or the start of a shirt is not one.
    std::optional<float> silhouette(Point p,Point normal,int limit,bool chin) const {
        std::array<Sample,profileReach+8> samples{};
        auto line=samples.data()+3;
        for (int k=-3;k<=limit+4;++k) line[k]=at(p+normal*float(k));
        if (line[0].light<0) return {};
        std::optional<float> hit;
        float best=0;
        bool skinInside=false;
        for (int k=0;k<=limit;++k) {
            auto a=line[k-1],b=line[k],c=line[k+1],d=line[k+2],e=line[k+3];
            if (e.light<0) break;
            if (chin && k>=2 && a.plausible() && b.plausible() && d.plausible() &&
                b.light<=a.light && b.light<=c.light && line[k-2].plausible()) {
                float dip=std::min(line[k-2].light-b.light,std::max(c.light,d.light)-b.light);
                if (dip>=8 && std::abs(line[k-2].red-d.red)<32 &&
                    std::abs(line[k-2].light-d.light)<40) {
                    float score=std::min(38.f,dip)+.25f*k;
                    if (score>best) {best=score;hit=float(k);}
                }
            }
            if (k>0 && a.light<27 && b.light<27) break;
            bool warm=a.plausible() && b.plausible();
            skinInside|=warm;
            float step=b.light-c.light;
            float sign=step>0?1.f:-1.f;
            float slope=step*sign;
            float before=(a.light-b.light)*sign,after=(c.light-d.light)*sign;
            float contrast=((a.light+b.light)*.5f-(d.light+e.light)*.5f)*sign;
            float tail=std::abs(d.light-e.light);
            if (slope<9 || slope<std::max(before,after)*.8f || tail>slope*.65f ||
                contrast<27 || (b.light-e.light)*sign<contrast*.54f) continue;
            // Reflections can wash out skin colour at the rim. Require
            // skin farther in and a strong, sustained drop behind it.
            if (!warm && (chin || !skinInside || step<20 || contrast<50 ||
                          d.light>70 || e.light>70 || line[k+4].light<0 || line[k+4].light>70)) continue;
            // A rising edge to a bright collar is not the underside of
            // the jaw. Never jump past a dark foreground obstruction.
            if (chin && step<0) continue;
            if (k>0 && line[k-2].light<27) continue;
            float score=slope+.28f*contrast-tail;
            if (score>best) {
                best=score;
                before=std::max(0.f,before);after=std::max(0.f,after);
                hit=k+.5f+(after-before)/(slope+before+after);
            }
            if (step>0 && d.light<48) break;
        }
        return hit;
    }

    // Positions are signed along the outward normal. A shallow chin shadow
    // often has a second, sharper fall just before the neck levels off.
    std::optional<float> boundary(Point p,Point normal,int inward,int outward) const {
        std::array<Sample,2*reach+7> samples{};
        auto line=samples.data()+reach+2;
        for (int k=-inward-2;k<=outward+4;++k) line[k]=at(p+normal*float(k));
        if (line[0].light<0) return {};

        // On a cheek covered by dark hair the strongest individual step
        // can jump between strands. Locate the half-contrast crossing of
        // the entire transition, provided the dark side stays dark.
        if (inward>=4 && line[0].light<46 && line[1].light>=0) {
            float outside=(line[-1].light+line[0].light+line[1].light)/3;
            float inside=0;
            for (int k=-inward-1;k<=-3;++k) {
                if (line[k-1].plausible() && line[k].plausible())
                    inside=std::max(inside,(line[k-1].light+line[k].light)*.5f);
            }
            float mid=(inside+outside)*.5f;
            if (inside-outside>=37 && line[1].light<mid && line[0].light<mid) {
                for (int k=-1;k>=-inward;--k) {
                    if (line[k].light<mid) continue;
                    if (line[k].plausible() && line[k-1].plausible() && line[k-1].light>=mid &&
                        line[k-2].light-line[k+2].light>(inside-outside)*.42f)
                        return k+(line[k].light-mid)/(line[k].light-line[k+1].light);
                    break;
                }
            }
        }

        std::optional<float> best;
        float score=0;
        for (int k=-inward;k<=outward;++k) {
            auto a=line[k-1],b=line[k],c=line[k+1],d=line[k+2],e=line[k+3],f=line[k+4];
            if (c.light<0 || f.light<0) break;
            if (k>=0 && !b.plausible()) break;
            if (!a.plausible() || !b.plausible()) continue;

            float step=b.light-c.light;
            float direction=step<0?-1.f:1.f;
            float slope=std::abs(step);
            float plateau=(d.light+e.light+f.light)/3;
            float contrast=((a.light+b.light)*.5f-plateau)*direction;
            float next=(c.light-d.light)*direction;
            float prev=(a.light-b.light)*direction;
            // A broad lighting ramp is not a contour. Prefer a localized
            // slope followed by a stable exterior, even for a soft edge.
            float tail=std::abs(d.light-f.light)*.5f;
            float lead=(line[k-2].light-a.light)*direction;
            bool settled=tail<slope*.75f && (b.light-f.light)*direction>contrast*.48f;
            bool edge=slope>=5 && contrast>=15 && slope+next>=8 &&
                      slope>=std::max(prev,next)*.78f && settled &&
                      (lead+prev<1.68f*slope || slope>=13);
            // Deep contraction is reserved for an occlusion that persists
            // to the predicted outline. Don't pull toward a lip or a dimple.
            if (k<-2 && (contrast<30 || (b.light-line[0].light)*direction<contrast*.48f))
                edge=false;
            if (edge) {
                float before=std::max(0.f,prev),after=std::max(0.f,next);
                float position=k+.5f+(after-before)/(slope+before+after);
                float quality=slope+.18f*contrast-tail-.30f*std::abs(position);
                // If the model still lies on skin, a shadow inside the
                // cheek is a weaker candidate than its outer boundary.
                if (position<0 && step>0 && line[0].light>45) quality+=position*5;
                if (quality>score) {best=position; score=quality;}
            }
            // Do not follow skin on the other side of an intervening lock.
            if (k>=0 && step>18 && next<slope) break;
        }
        return best;
    }

    // After a verified translation, check the old edge at its predicted
    // location in this image. A subpixel shift may soften a narrow shadow
    // enough to miss the stricter acquisition threshold.
    bool confirms(Point p,Point normal,float spacing,bool chin) const {
        Point tangent{-normal.y,normal.x};
        int support=0;
        for (int k=-1;k<=1;++k) {
            auto q=p+tangent*(k*spacing);
            auto a=at(q-normal*2.f),b=at(q),c=at(q+normal*2.f);
            if (a.light<0 || b.light<0 || c.light<0) continue;
            if (!a.plausible() && (chin || a.light-c.light<45 || c.light>70)) continue;
            bool edge=a.light-c.light>=15 && b.light>=c.light-4;
            if (edge) {++support;continue;}
            if (!chin || !c.plausible()) continue;
            // Offsets at the end of a run are deliberately tapered.
            // Check the nearby valley as well as the exact prediction.
            float low=b.light;
            for (int j=2;j<=8;++j) {
                auto next=at(q+normal*float(j));
                if (!next.plausible() || std::abs(a.red-next.red)>=32) break;
                if (std::min(a.light,next.light)-low>=4) {++support;break;}
                if (j<=4) low=std::min(low,next.light);
            }
        }
        return support>=2;
    }
};

constexpr unsigned first=6, last=30; // include two extra points on a turned cheek
using Outline=std::array<Point,ovalIds.size()>;

float length(Point p) {return std::sqrt(dot(p,p));}

// Move the neighboring rows of the editable mesh with the silhouette.
// Linear falloff reaches zero before an eye, lip or nose anchor. Moving only
// the outer row would turn the cheek triangles inside out under a lock.
void fitMesh(Face& face,const Outline& shifts,const JawOffsets& depths,float yaw,float profile) {
    if (face.landmarks.size()!=meshPoints) return;
    // First interior neighbours of oval[6..15] and their mirror in the
    // canonical 468-point topology. A turned lip or nose can project to
    // exactly the same position as this row, without belonging to it.
    constexpr std::array<unsigned,11> right{368,264,447,366,401,435,367,364,394,395,369};
    constexpr std::array<unsigned,11> left{139,34,227,137,177,215,138,135,169,170,140};
    const auto& inner=yaw>=0?right:left;
    for (unsigned id=0;id<meshPoints;++id) {
        auto& p=face.landmarks[id];
        // These same vertices are reused for protection and identity matching.
        bool fixed=false;
        for (const auto& poly:face.protect)
            for (auto q:poly) if (q.x==p.x && q.y==p.y) fixed=true;
        if (fixed || (p.x==face.nose.x && p.y==face.nose.y)) continue;
        float best=1e9f,along=0;
        unsigned nearest=0;
        for (unsigned i=first-1;i<=last;++i) {
            auto a=face.oval[i],edge=face.oval[i+1]-a;
            float t=std::clamp(dot(p-a,edge)/std::max(.001f,dot(edge,edge)),0.f,1.f);
            auto delta=p-(a+edge*t);
            float square=dot(delta,delta);
            if (square>=best) continue;
            best=square;
            nearest=i;
            along=t;
        }
        float distance=std::sqrt(best);
        auto weight=[&](unsigned j) {
            if (depths[j]<=0) return 0.f;
            float fade=std::max(0.f,1-distance/depths[j]);
            if (profile<=0 || (int(j)-18)*(yaw>=0?1:-1)>-3) return fade;
            auto shift=shifts[j];
            float sq=dot(shift,shift);
            if (sq<.001f) return fade;
            float follow=0;
            if (std::find(inner.begin(),inner.end(),id)!=inner.end()) {
                // Some of the far cheek already extends beyond its
                // projected rim. Only use the remaining visible space.
                float room=1-dot(p-face.oval[j],shift)/sq;
                follow=std::min(fade,.55f)*std::clamp(room,0.f,1.f);
            }
            return fade+profile*(follow-fade);
        };
        p=p+shifts[nearest]*((1-along)*weight(nearest))+shifts[nearest+1]*(along*weight(nearest+1));
    }
}
}

void refineJaw(Face& face,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
               float span,JawOffsets& history,bool rigid) {
    const auto previous=history;
    history={};
    face.detectedAsymmetry=0;
    if (face.oval.size()!=ovalIds.size() || !(span>=12 && span<=640) ||
        w<4 || h<4 || rgb.size()!=size_t(w)*h*3) return;
    const Point eyes=(face.leftEye+face.rightEye)*.5f;
    const float yaw=dot(face.nose-eyes,face.rightEye-face.leftEye)/(span*span);
    const float faceWidth=length(face.oval[8]-face.oval[28]);
    const float profile=std::clamp((std::abs(yaw)-.36f)/.24f,0.f,1.f);
    if (span<15 && !(profile>.5f && faceWidth>=26)) return;
    const Image image{w,h,rgb};
    std::array<std::optional<float>,ovalIds.size()> measured{};
    JawOffsets depths{},limits{};
    Outline normals{},shifts{};
    const Point center=(face.oval[0]+face.oval[18])*.5f;
    const Point cheekCenter=(face.oval[8]+face.oval[28])*.5f;
    const float spacing=std::clamp(span*.045f,1.f,4.f);
    const float tolerance=std::max(1.6f,span*.065f);
    for (unsigned i=first;i<=last;++i) {
        const int position=(int(i)-18)*(yaw>=0?1:-1);
        bool turned=profile>0 && position<=6;
        if (!turned && (i<8 || i>28 || span<15)) continue;
        auto p=face.oval[i],delta=face.oval[i+1]-face.oval[i-1];
        float len=length(delta);
        if (!(len>=2)) continue;
        auto tangent=delta*(1/len);
        Point normal{tangent.y,-tangent.x};
        // On a profile both the forehead and chin project toward the
        // visible nose. Their midpoint can be outside the projected jaw.
        auto origin=turned && position<=-3?cheekCenter:center;
        if (!(dot(p-origin,normal)>.28f*span)) continue;
        normals[i]=normal;
        float depth=.68f*span;
        for (const auto& poly:face.protect)
            for (auto q:poly) depth=std::min(depth,length(q-p));
        depths[i]=depth;
        // The central chin has little space below the lips. The flanks
        // may instead be hidden by hair well inside the projected mesh.
        float side=std::min(1.f,std::abs(int(i)-18)*.16f);
        float inward=std::min({float(reach),depth*.76f,span*(.10f+.39f*side)});
        float outward=std::min(float(reach),span*(.30f-.15f*side));
        limits[i]=outward;
        if (turned) {
            // Scale the search by visible width when the apparent eye
            // spacing collapses. Use the existing fit without a consensus.
            bool chin=position>=-2;
            float radius=std::min({float(profileReach),faceWidth*(chin?.28f:.39f),span*.97f});
            radius=std::max(outward,outward+profile*(radius-outward));
            // An interpolated point between two verified edges needs
            // the same range as those edges.
            limits[i]=radius;
            std::array<float,5> hits{};
            int found=0;
            for (int k=-2;k<=2;++k) {
                auto hit=image.silhouette(p+tangent*(spacing*k),normal,int(std::ceil(radius)),chin);
                if (hit) hits[found++]=*hit;
            }
            if (found>=3) {
                std::sort(hits.begin(),hits.begin()+found);
                float median=hits[found/2];
                int agree=0;
                for (int k=0;k<found;++k) if (std::abs(hits[k]-median)<=tolerance*1.5f) ++agree;
                if (agree>=3) {
                    measured[i]=std::min(radius,median);
                    continue;
                }
            }
            if (position<=-3 && profile>.5f) continue;
        }
        std::array<float,3> rays{};
        int n=0;
        for (int k=-1;k<=1;++k) {
            auto hit=image.boundary(p+tangent*(spacing*k),normal,
                                    int(std::ceil(inward)),int(std::ceil(outward)));
            if (hit) rays[n++]=*hit;
        }
        if (n<2) continue;
        std::sort(rays.begin(),rays.begin()+n);
        float pos=n==3?rays[1]:(rays[0]+rays[1])*.5f;
        if (std::min(rays[1]-rays[0],rays[n-1]-rays[n-2])>tolerance*(1+.7f*side)) continue;
        // A dark near-side lock followed by a brighter background can
        // look like a second edge. Do not extend through the lock.
        if (profile>.5f && position>6 && pos>0) {
            auto inside=image.at(p),rim=image.at(p+normal*pos),outside=image.at(p+normal*(pos+2));
            if (rim.light<inside.light-9 && outside.light>rim.light+20) continue;
        }
        measured[i]=std::clamp(pos,-inward,outward);
    }
    // Bridge at most two weak samples along an otherwise continuous lock
    // of hair. Both ends need independent support in this same frame.
    for (unsigned i=first+1;i+4<=last;++i) {
        if (measured[i+1] || measured[i+2] || !depths[i+1] || !depths[i+2]) continue;
        if (!measured[i-1] || !measured[i] || !measured[i+3] || !measured[i+4]) continue;
        float a=*measured[i],b=*measured[i+3];
        if (a>=0 || b>=0 || std::abs(a-b)>.72f*length(face.oval[i+3]-face.oval[i]) ||
            std::abs(*measured[i-1]-a)>span*.16f || std::abs(*measured[i+4]-b)>span*.16f) continue;
        measured[i+1]=(2*a+b)/3;
        measured[i+2]=(a+2*b)/3;
    }
    const auto raw=measured;
    for (unsigned i=first+1;i<last;++i) {
        auto a=raw[i-1],b=raw[i+1];
        if (!a || !b || !depths[i]) continue;
        float width=length(face.oval[i+1]-face.oval[i-1]);
        if (std::abs(*a-*b)>std::max(tolerance*1.6f,width*.72f)) continue;
        float mid=(*a+*b)*.5f;
        // Limit bends on a foreshortened cheek. Where offsets change
        // sign, preserve the measured crossing between the two sides.
        float bend=std::min(tolerance*.55f,width*.085f);
        if (raw[i] && (*a)*(*b)<0 && *raw[i]>=std::min(*a,*b)-bend &&
            *raw[i]<=std::max(*a,*b)+bend) continue;
        measured[i]=std::clamp(raw[i].value_or(mid),mid-bend,mid+bend);
    }
    for (unsigned i=first;i<=last;++i) {
        if (rigid && profile>0 && previous[i]>0 && limits[i]>0 &&
            image.confirms(face.oval[i]+normals[i]*(previous[i]*span),normals[i],spacing,
                           (int(i)-18)*(yaw>=0?1:-1)>=-2)) {
            history[i]=std::min(previous[i],limits[i]/span);
            continue;
        }
        if (!measured[i]) continue;
        float distance=*measured[i],sum=0;
        int count=0;
        for (unsigned k:{i-1,i+1}) {
            if (!measured[k] || std::abs(*measured[k]-distance)>std::max(3.f,.21f*span)) continue;
            sum+=*measured[k];++count;
        }
        if (!count) continue;
        distance=.76f*distance+.24f*sum/count;
        float past=previous[i]*span;
        if (face.motion && past && std::abs(past-distance)<tolerance*1.8f)
            distance+=.64f*(past-distance);
        else if (past*distance>0 && std::abs(distance)>.45f && std::abs(past-distance)<tolerance)
            distance+=std::clamp((past-distance)*.35f,-.4f,.4f);
        history[i]=std::clamp(distance,-depths[i]*.76f,limits[i])/span;
    }
    // Limit abrupt bends at the end of a supported run. Missing observations
    // stay on the model rather than inheriting an edge from an earlier frame.
    auto limit=[&](unsigned i,unsigned j) {
        float delta=length(face.oval[i]-face.oval[j])*.70f/span;
        float bound=std::abs(history[j])+delta;
        history[i]=std::clamp(history[i],-bound,bound);
    };
    for (unsigned i=first;i<=last;++i) limit(i,i-1);
    for (unsigned i=last;i>=first;--i) limit(i,i+1);
    if (history==JawOffsets{}) return;
    for (unsigned i=first;i<=last;++i) shifts[i]=normals[i]*(history[i]*span);
    fitMesh(face,shifts,depths,yaw,profile);
    if (profile>0)
        face.detectedAsymmetry=2*dot(eyes-cheekCenter,face.rightEye-face.leftEye)/(span*span);
    for (unsigned i=first;i<=last;++i) {
        face.oval[i]=face.oval[i]+shifts[i];
        if (face.landmarks.size()==meshPoints) face.landmarks[ovalIds[i]]=face.oval[i];
    }
}
}
