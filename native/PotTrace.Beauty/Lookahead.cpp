#include "Lookahead.h"
#include <algorithm>
#include <climits>
#include <cmath>

namespace pottrace::beauty::lookahead {
namespace {
using Luma=decltype(Frame::luma);
void reduce(Luma& out,unsigned w,unsigned h,const unsigned char* rgb) {
    for (unsigned y=0;y<rows;++y) {
        const unsigned y0=y*h/rows,y1=(y+1)*h/rows;
        for (unsigned x=0;x<columns;++x) {
            const unsigned x0=x*w/columns,x1=(x+1)*w/columns;
            unsigned sum=0;
            for (unsigned i=y0;i<y1;++i) {
                auto p=rgb+3*(w*i+x0);
                for (unsigned j=x0;j<x1;++j,p+=3)
                    sum+=54*p[0]+183*p[1]+19*p[2];
            }
            out[y*columns+x]=static_cast<unsigned char>((sum/((x1-x0)*(y1-y0))+128)>>8);
        }
    }
}

// Compare 2x2 luminance blocks and the horizontal and vertical gradients of
// those blocks. Omit the outer edge and subtitle band on both paths.
float distance(const Luma& a,const Luma& b) {
    auto difference=[&](int i) {
        return a[i]+a[i+1]+a[i+columns]+a[i+columns+1]-
               b[i]-b[i+1]-b[i+columns]-b[i+columns+1];
    };
    int error=0,n=0;
    for (int y=4;y<58;y+=2) for (int x=4;x<122;x+=2) {
        const int i=y*columns+x,d=difference(i);
        error+=2*std::abs(d)+std::abs(d-difference(i+2))+std::abs(d-difference(i+2*columns));
        ++n;
    }
    return float(error)/(16*n);
}

struct Flow {int x{},y{}; bool valid{};};
int patchError(const Luma& a,const Luma& b,int i,int j) {
    int total=0;
    for (int y=-2*columns;y<=2*columns;y+=columns)
        for (int x=y-2;x<=y+2;++x) total+=std::abs(a[i+x]-b[j+x]);
    return total;
}
Flow search(const Luma& a,const Luma& b,int i) {
    int best=INT_MAX,second=INT_MAX;
    Flow flow{};
    for (int y=-4;y<=4;++y) for (int x=-4;x<=4;++x) {
        int cost=patchError(a,b,i,i+y*columns+x);
        if (cost<best) {second=best; best=cost; flow={x,y,true};}
        else second=std::min(second,cost);
    }
    if (best>25*13 || second<best+25*2) return {};
    return flow;
}

// Track texture, never reuse the coordinates provided by the previous
// detection as new positions. Require a current-frame check and round trip.
Flow track(const Luma& current,const Luma& anchor,const Luma& future,Point p) {
    if (!(p.x>=11 && p.x<columns-11 && p.y>=11 && p.y<rows-10)) return {};
    int i=int(p.y)*columns+int(p.x);
    if (patchError(current,anchor,i,i)>25*10) return {};
    auto motion=search(anchor,future,i);
    if (!motion.valid) return {};
    auto back=search(future,anchor,i+motion.x+motion.y*columns);
    if (!back.valid || back.x!=-motion.x || back.y!=-motion.y) return {};
    return motion;
}

// Only a sustained differential movement can restrict a region. Pure
// translation and an isolated bad sample leave its strength unchanged.
struct Trend {
    float prior{},risk{};
    int dx{},dy{};
    void add(Flow a,Flow b,float scale) {
        if (!a.valid || !b.valid || !(scale>=5)) {prior=0; return;}
        const int x=b.x-a.x,y=b.y-a.y;
        const float residual=std::sqrt(float(x*x+y*y))/scale;
        const float value=std::clamp((residual-.035f)/.12f,0.f,1.f);
        if (dx*x+dy*y>0) risk=std::max(risk,std::min(prior,value));
        prior=value;
        dx=x;
        dy=y;
    }
};

// A covered patch can no longer yield a reliable displacement. Require
// strong replacement on two consecutive future observations, with the
// opposite side of this subject still locked. A weak/ambiguous match by
// itself is never evidence of an occlusion.
struct Loss {
    bool prior{};
    float risk{};
    void add(const Luma& anchor,const Luma& next,Point p,Flow here,Flow other) {
        bool lost=false;
        if(!here.valid && other.valid && p.x>=11 && p.x<columns-11 && p.y>=11 && p.y<rows-10) {
            const int at=int(p.y)*columns+int(p.x);
            const int moved=at+other.x+other.y*columns;
            int best=INT_MAX;
            for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)
                best=std::min(best,patchError(anchor,next,at,moved+x+y*columns));
            lost=best>25*23;
        }
        if(lost && prior)risk=.58f;
        prior=lost;
    }
};

// An advancing obstruction can erase all usable landmarks at once. Look
// for two adjoining bands of newly uniform columns, replaced in order
// toward the subject. A stationary edge or a one-frame flash is insufficient.
float advancingCover(const Luma& a,const Luma& b,const Luma& c,Point center,float scale) {
    if (!(center.x>0 && center.x<columns && center.y>0 && center.y<rows && scale>=5))return 0;
    const int radius=int(std::min(scale,18.f));
    const int top=std::max(3,int(center.y)-radius),bottom=std::min(rows-4,int(center.y)+radius);
    if(bottom-top<8)return 0;
    auto replaced=[&](int x,const Luma& from,const Luma& to) {
        int low=255,high=0,error=0;
        for(int y=top;y<bottom;y++) {
            int i=y*columns+x,v=to[i];
            low=std::min(low,v);
            high=std::max(high,v);
            if(high-low>12)return false;
            error+=std::abs(from[i]-v);
        }
        return error>20*(bottom-top);
    };
    float risk=0;
    for(int side:{-1,1}) {
        int first=0,second=0,boundary=0;
        for(int d=4*radius;d>=-radius;--d) {
            int x=int(center.x)+side*d;
            if(x<2 || x>=columns-2)continue;
            if(replaced(x,a,b) && replaced(x,a,c)) {
                ++first;second=0;boundary=d;
            } else if(first>=3 && replaced(x,b,c)) {
                if(++second>=3) {
                    // Fade over three measured steps toward the contour.
                    // The shorter band bounds speed if a strip widens.
                    const float travel=3.f*std::min(first,second);
                    risk=std::max(risk,std::clamp(1.f-(boundary-1-.6f*scale)/travel,0.f,1.f));
                }
            } else first=second=0;
        }
    }
    return risk;
}

// During a crossing, a second person may emerge beside the torso before
// the pose detector can resolve both. Require opposing movement over a
// substantial horizontal extent on two future images. Never infer a pose.
float opposingMotion(const Luma& a,const Luma& b,const Luma& c,Point center,float scale) {
    if(!(center.x>0 && center.x<columns && center.y>0 && center.y<rows && scale>=5))return 0;
    const int radius=int(std::min(scale,18.f));
    const int top=std::max(4,int(center.y)-2*radius),bottom=std::min(rows-5,int(center.y)+radius);
    if(bottom-top<8)return 0;
    const int start=std::max(6,int(center.x)-5*radius),end=std::min(columns-7,int(center.x)+5*radius);
    // Reject a stationary torso before searching the two wide flanks.
    // This is the same lower bound on support used by direction() below.
    const int lo=std::max(start,int(center.x)-radius),hi=std::min(end,int(center.x)+radius);
    std::array<int,columns> delta{};
    for(int y=top;y<bottom;++y)for(int x=lo-2;x<=hi+2;++x)
        delta[x]+=std::abs(a[y*columns+x]-b[y*columns+x]);
    const int minChange=4*(bottom-top);
    int active=0;
    for(int x=lo;x<=hi;++x)
        active+=delta[x-2]+delta[x-1]+delta[x]+delta[x+1]+delta[x+2]>minChange;
    if(active<radius/2 || b==c)return 0;
    // Reuse column sums over overlapping five-column strips. A sparse
    // stride would alias against moving high-contrast edges.
    using Costs=std::array<std::array<int,9>,columns+1>;
    auto costs=[&](const Luma& next) {
        Costs prefix{};
        for(int x=start-2;x<=end+2;++x) {
            prefix[x+1]=prefix[x];
            for(int y=top;y<bottom;++y)for(int dx=-4;dx<=4;++dx)
                prefix[x+1][dx+4]+=std::abs(a[y*columns+x]-next[y*columns+x+dx]);
        }
        return prefix;
    };
    const auto nearCosts=costs(b),farCosts=costs(c);
    auto direction=[&](int x,const Costs& prefix) {
        int best=INT_MAX,shift=0,still=0;
        for(int dx=-4;dx<=4;++dx) {
            int error=prefix[x+3][dx+4]-prefix[x-2][dx+4];
            if(!dx)still=error;
            if(error<best){best=error;shift=dx;}
        }
        return still>minChange && best*5<still*4 && best<85*(bottom-top)?shift:0;
    };
    int left=0,right=0,core=0;
    for(int x=start;x<=end;++x) {
        const int dx=direction(x,nearCosts);
        if(!dx)continue;
        const int later=direction(x,farCosts);
        if(dx*later<=0 || std::abs(later)<std::abs(dx))continue;
        if(std::abs(x-int(center.x))<=radius)core+=dx>0?1:-1;
        if(dx>0)++right;
        else ++left;
    }
    if(std::abs(core)<radius/2)return 0;
    return std::clamp(std::min(left,right)/scale-.65f,0.f,.9f);
}

Result estimate(const Luma& current,std::span<const Frame> samples,const Regions& r,
                unsigned width,unsigned height,int64_t ahead,size_t step=1,bool decoded=false) {
    const auto& anchor=samples[0];
    auto project=[&](Point p) {return Point{p.x*columns/width,p.y*rows/height};};
    auto span=[&](Point a,Point b) {
        const auto p=project(a),q=project(b);
        return std::hypot(p.x-q.x,p.y-q.y);
    };
    const float eyes=span(r.leftEye,r.rightEye);
    const float shoulders=span(r.leftShoulder,r.rightShoulder);
    Trend jawL,jawR,eye,waistL,waistR,legL,legR,shinL,shinR;
    Loss cheekL,cheekR,hipLeft,hipRight,kneeLeft,kneeRight;
    const Luma* first=nullptr;
    bool scanned=false;
    float faceCover=0,bodyCover=0;
    for (size_t i=1;i<samples.size();++i) {
        const auto& next=samples[i];
        if (next.mediaUs-anchor.mediaUs>ahead || next.mediaUs-samples[i-1].mediaUs>45000 ||
            distance(samples[i-1].luma,next.luma)>21) break;
        // Test every pair for cuts, even between motion probes. At high
        // rates estimate differential movement at about 40-60 Hz, while
        // current-frame detection and rendering still run for every input.
        if(i%step && i+1<samples.size())continue;
        if(decoded && !scanned && next.mediaUs-anchor.mediaUs<=85000) {
            if(!first)first=&next.luma;
            else {
                if(r.leftEye.x>0 && r.rightEye.x>0)
                    faceCover=advancingCover(current,*first,next.luma,project(r.nose),eyes);
                if(r.leftShoulder.x>0 && r.rightShoulder.x>0 && r.leftHip.x>0 && r.rightHip.x>0) {
                    auto mid=project({(r.leftShoulder.x+r.rightShoulder.x)*.5f,
                                      (r.leftShoulder.y+r.rightShoulder.y+r.leftHip.y+r.rightHip.y)*.25f});
                    bodyCover=std::max(advancingCover(current,*first,next.luma,mid,shoulders),
                                       opposingMotion(current,*first,next.luma,mid,shoulders));
                }
                scanned=true;
            }
        }
        auto probe=[&](Point p) {return track(current,anchor.luma,next.luma,project(p));};
        auto checkLoss=[&](Loss& loss,Point p,Flow here,Flow other) {
            if(decoded && next.mediaUs-anchor.mediaUs<=85000)
                loss.add(current,next.luma,project(p),here,other);
        };
        if (eyes>=5) {
            const auto l=probe(r.leftEye),right=probe(r.rightEye),nose=probe(r.nose);
            eye.add(l,right,eyes);
            auto reference=l.valid && right.valid ? nose : Flow{};
            const auto leftJaw=probe(r.leftJaw),rightJaw=probe(r.rightJaw);
            jawL.add(reference,leftJaw,eyes);
            jawR.add(reference,rightJaw,eyes);
            checkLoss(cheekL,r.leftJaw,leftJaw,right);
            checkLoss(cheekR,r.rightJaw,rightJaw,l);
        }
        if (shoulders>=5) {
            const auto hipL=probe(r.leftHip),hipR=probe(r.rightHip);
            waistL.add(probe(r.leftShoulder),hipL,shoulders);
            waistR.add(probe(r.rightShoulder),hipR,shoulders);
            const auto kneeL=probe(r.leftKnee),kneeR=probe(r.rightKnee);
            checkLoss(hipLeft,r.leftHip,hipL,hipR);
            checkLoss(hipRight,r.rightHip,hipR,hipL);
            checkLoss(kneeLeft,r.leftKnee,kneeL,kneeR);
            checkLoss(kneeRight,r.rightKnee,kneeR,kneeL);
            legL.add(hipL,kneeL,span(r.leftHip,r.leftKnee));
            legR.add(hipR,kneeR,span(r.rightHip,r.rightKnee));
            shinL.add(kneeL,probe(r.leftAnkle),span(r.leftKnee,r.leftAnkle));
            shinR.add(kneeR,probe(r.rightAnkle),span(r.rightKnee,r.rightAnkle));
        }
    }
    return {true,std::max({jawL.risk,jawR.risk,cheekL.risk,cheekR.risk,faceCover}),std::max(eye.risk,faceCover),
        std::max({waistL.risk,waistR.risk,hipLeft.risk,hipRight.risk,bodyCover}),
        std::max({legL.risk,legR.risk,shinL.risk,shinR.risk,kneeLeft.risk,kneeRight.risk,bodyCover}),anchor.mediaUs};
}
}
Result decodedTrend(std::span<const Frame> frames,const Regions& regions,unsigned width,unsigned height) {
    if (frames.size()<3 || frames.size()>maxDecodedFrames || !width || !height || !frames.front().epoch) return {};
    for (size_t i=1;i<frames.size();++i)
        if (frames[i].epoch!=frames.front().epoch || frames[i].mediaUs<=frames[i-1].mediaUs) return {};
    // With only two future probes, a repeated anchor cannot establish
    // two independent deviations. Keep verifying and rendering the actual
    // current picture. Longer windows may still contain later movement.
    if(frames.size()==3 && (frames[0].luma==frames[1].luma || frames[0].luma==frames[2].luma))
        return {true,0,0,0,0,frames[0].mediaUs};
    return estimate(frames.front().luma,frames,regions,width,height,150000+maxDecodedFrames,
                    std::max<size_t>(1,(frames.size()-1)/6),true);
}
bool Clock::valid() const {
    return epoch && mediaUs>=0 && mediaUs<=INT64_MAX/10 && rate>=.5 && rate<=2.;
}
Result Matcher::check(Clock clock,unsigned width,unsigned height,const unsigned char* rgb,
                      const Regions& regions,std::span<const Frame> frames,int horizonMs) {
    auto reject=[&] { *this={}; return Result{}; };
#ifdef POTTRACE_LOOKAHEAD_TEST
    // Offline sweep only. No additional frames are requested or retained by players.
    constexpr size_t limit=48;
    constexpr int longest=500;
#else
    constexpr size_t limit=maxFrames;
    constexpr int longest=100;
#endif
    if (!clock.valid() || !rgb || width<columns || width>384 || height<rows || height>384 ||
        std::abs(int(width*9)-int(height*16))>16 || frames.size()<3 || frames.size()>limit ||
        horizonMs<1 || horizonMs>longest) return reject();
    Luma current;
    reduce(current,width,height,rgb);
    float best=256,second=256;
    size_t index=0;
    for (size_t i=0;i<frames.size();++i) {
        const auto& f=frames[i];
        if (f.epoch!=clock.epoch || f.mediaUs<0 || f.mediaUs>INT64_MAX/10 ||
            (i && f.mediaUs<=frames[i-1].mediaUs)) return reject();
        if (std::abs(f.mediaUs-clock.mediaUs)>145000) continue;
        const float score=distance(current,f.luma);
        if (score<best) {second=best; best=score; index=i;}
        else second=std::min(second,score);
    }
    // Both neighbors must exist. Never infer a unique frame when the queue
    // has not yet covered the corresponding time or there is a sample gap.
    if (!index || index+1>=frames.size() || best>8 || second<best*1.12f+.55f) return reject();
    const auto pts=frames[index].mediaUs;
    if (pts-frames[index-1].mediaUs>45000 || frames[index+1].mediaUs-pts>45000 ||
        std::abs(pts-clock.mediaUs)>100000) return reject();
    const double offset=double(pts-clock.mediaUs);
    // A 60 Hz swap chain may present the same uniquely identified 24/30 fps
    // frame several times. Do not count it as evidence or lose existing lock.
    if (clock.epoch==previous_.epoch && clock.rate==previous_.rate &&
        pts==previousPts_ && clock.mediaUs>=previous_.mediaUs &&
        clock.mediaUs-previous_.mediaUs<frames[index+1].mediaUs-pts) return {};
    if (previous_.epoch!=clock.epoch || previous_.rate!=clock.rate ||
        clock.mediaUs<=previous_.mediaUs || pts<=previousPts_ ||
        pts-previousPts_>int64_t(100000*clock.rate) || std::abs(offset-offset_)>12000) {
        offset_=offset;
        matches_=0;
    }
    offset_+=(offset-offset_)*.25;
    previous_=clock;
    previousPts_=pts;
    matches_=std::min(3u,matches_+1);
    if (matches_<3) return {};
    return estimate(current,frames.subspan(index),regions,width,height,int64_t(horizonMs*1000*clock.rate));
}
}
