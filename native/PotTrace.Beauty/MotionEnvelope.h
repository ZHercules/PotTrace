#pragma once
#include "FaceRegions.h"
#include "ContourLimit.h"
#include <windows.h>
#include <vector>

namespace pottrace::beauty {
// One accepted thumbnail, never a rendered picture. Re-register the
// displacement on the current texture before filtering it. A verified
// gap has a finite lifetime, independent of the detector's next result.
class MotionEnvelope {
    struct Sample {
        int y,red,blue;
        explicit Sample(const unsigned char* p):
            y((p[0]+2*p[1]+p[2])/4),red(p[0]-p[1]),blue(p[2]-p[1]) {}
    };
    struct Cell {
        float dx{},dy{};
        uint16_t age{};
        unsigned char luma{};
        short red{},blue{};
    };
    std::vector<Cell> last,next;
    FrameKey key{};
    unsigned width{},height{};
    uint64_t stamp{};
    static constexpr int block=12;
    struct Match {int offset{};float weight{};bool textured{};};
    // Sample sixteen points per active block. Penalize implausible
    // jumps on repeating patterns. Reject a cut, obstruction or flat
    // replacement even where a single pixel happens to agree.
    Match find(int x,int y,int w,int h,const unsigned char* rgb) const {
        x=std::min(x,w-block);y=std::min(y,h-block);
        int index[16],light[16];
        int lo=255,hi=0,n=0;
        for(int j=1;j<block;j+=3)for(int i=1;i<block;i+=3) {
            const int k=(y+j)*w+x+i;
            const int l=Sample(rgb+3*k).y;
            index[n]=k;light[n++]=l;
            lo=std::min(lo,l);hi=std::max(hi,l);
        }
        const bool texture=hi-lo>=14;
        int offset=0,best=16*19;
        auto tryAt=[&](int dx,int dy) {
            const int d=dy*w+dx;
            int cost=2*(dx*dx+dy*dy);
            for(int i=0;i<16 && cost<best;++i)
                cost+=std::abs(light[i]-last[index[i]+d].luma);
            if(cost<best){best=cost;offset=d;}
        };
        tryAt(0,0);
        if(texture && best>16)
            for(int j=std::max(-5,-y);j<=std::min(5,h-y-block);++j)
                for(int i=std::max(-5,-x);i<=std::min(5,w-x-block);++i)tryAt(i,j);
        return {offset,std::clamp((16*17-best)/(16.f*11),0.f,1.f),texture && best<=16*11};
    }
    // Restore the spatial slope bound at block boundaries without
    // expanding a contour or modifying the independent eye field.
    void limit(FaceRegions& m,bool jaw,bool body) {
        const float step=jaw?jawStep:contourStep;
        const float sx=step/width,sy=step/height;
        auto bound=[&](Cell& p,const Cell& q) {
            // Enter a zero-displacement boundary at a shallow angle.
            // Propagate the reduced slope before rounding the ridge.
            const float x=body?std::min(sx,.4f*sx+std::abs(q.dx)):sx;
            const float y=body?std::min(sy,.4f*sy+std::abs(q.dy)):sy;
            p.dx=limitOffset(p.dx,q.dx,x);
            p.dy=limitOffset(p.dy,q.dy,y);
        };
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            unsigned i=y*width+x;
            auto& p=next[i];
            if(!p.dx && !p.dy)continue;
            if(x)bound(p,next[i-1]);
            if(y)bound(p,next[i-width]);
        }
        for(unsigned y=height;y-->0;)for(unsigned x=width;x-->0;) {
            unsigned i=y*width+x;
            auto& p=next[i];
            auto& out=m.pixels[i];
            if(out.kind<0 || (!p.dx && !p.dy && !out.dx && !out.dy))continue;
            if(x+1<width)bound(p,next[i+1]);
            if(y+1<height)bound(p,next[i+width]);
            out.dx=p.dx;out.dy=p.dy;
            if(jaw && (p.dx || p.dy))out.kind=1;
        }
    }
public:
    ~MotionEnvelope(){clear();}
    void clear() {
        if(!width)return;
        for(auto* v:{&last,&next})if(!v->empty())SecureZeroMemory(v->data(),v->size()*sizeof(Cell));
        width=height=0;stamp=0;key={};
    }
    void apply(FaceRegions& m,const unsigned char* rgb,uint64_t ms,bool jaw,bool bridge,bool body=false) {
        if(!rgb || m.width<block || m.height<block || m.pixels.size()!=size_t(m.width)*m.height) {
            clear();return;
        }
        const bool link=width==m.width && height==m.height && key.target==m.key.target &&
            key.frame+1==m.key.frame && ms>stamp && ms-stamp<=48;
        if(width!=m.width || height!=m.height)clear();
        width=m.width;height=m.height;
        const unsigned dt=link?unsigned(ms-stamp):0;
        const float keep=48.f/(48+dt);
        const int w=int(width),h=int(height);
        next.resize(m.pixels.size());
        for(int y=0;y<h;y+=block)for(int x=0;x<w;x+=block) {
            int endX=std::min(x+block,w),endY=std::min(y+block,h);
            bool active=false;
            if(link)for(int j=std::max(0,y-5);!active && j<std::min(h,endY+5);++j)
                for(int i=std::max(0,x-5);i<std::min(w,endX+5);++i){
                    const auto& a=last[j*w+i];
                    if(a.dx || a.dy){active=true;break;}
                }
            const auto flow=active?find(x,y,w,h,rgb):Match{};
            for(int j=y;j<endY;++j)for(int i=x;i<endX;++i) {
                const int k=j*w+i;
                const Sample color(rgb+3*k);
                auto& p=next[k];
                p={0,0,0,static_cast<unsigned char>(color.y),short(color.red),short(color.blue)};
                const auto& raw=m.pixels[k];
                if(raw.kind<0)continue;
                p.dx=raw.dx;p.dy=raw.dy;
                if(!flow.weight)continue;
                const auto& q=last[k+flow.offset];
                const int error=std::abs(p.luma-q.luma)+
                    (std::abs(p.red-q.red)+std::abs(p.blue-q.blue))/2;
                const float local=flow.weight*std::clamp((36-error)/23.f,0.f,1.f);
                if(!local)continue;
                if(p.dx || p.dy) {
                    if(p.dx*q.dx+p.dy*q.dy<0)continue;
                    float mix=keep*local;
                    // A weaker detection on the same visible edge can
                    // otherwise cause a short contraction/release pulse.
                    // Do not strengthen a predicted or displaced edge.
                    if(flow.textured && !q.age && p.dx*q.dx+p.dy*q.dy>0 &&
                       p.dx*p.dx+p.dy*p.dy<q.dx*q.dx+q.dy*q.dy) {
                        const float confidence=std::clamp((local-.20f)/.35f,0.f,1.f);
                        mix=std::max(mix,128.f/(128+dt)*confidence);
                    }
                    p.dx+=(q.dx-p.dx)*mix;
                    p.dy+=(q.dy-p.dy)*mix;
                } else if(bridge && flow.textured && (q.dx || q.dy)) {
                    // Only a nearly stationary, still textured match can
                    // bridge half a second. Moving edges fade sooner.
                    const unsigned life=flow.offset?150:150+unsigned(350*local);
                    if(q.age+dt>=life)continue;
                    p.age=uint16_t(q.age+dt);
                    // A new detector fit cannot extend an unrelated
                    // missing pixel. Only direct support resets its age.
                    const float fade=local*float(life-p.age)/(life-q.age);
                    p.dx=q.dx*fade;p.dy=q.dy*fade;
                }
            }
        }
        if(link || body)limit(m,jaw,body);
        // Adjacent blocks can choose different flow vectors. Round the
        // final body field only for display. Keeping the unsmoothed history
        // avoids progressively shrinking a stationary silhouette.
        if(body) for(unsigned y=1;y+1<height;++y)for(unsigned x=1;x+1<width;++x) {
            const unsigned i=y*width+x;
            const auto& p=next[i];
            if(!p.dx && !p.dy)continue;
            auto filter=[&](float Cell::* component,float step) {
                const float center=p.*component;
                if(!center)return 0.f;
                auto row=[&](unsigned j) {
                    return next[j-1].*component+2.f*(next[j].*component)+next[j+1].*component;
                };
                const float value=(row(i-width)+2.f*row(i)+row(i+width))*(1.f/16.f);
                const float sign=center>0?1.f:-1.f;
                // Even after averaging, the first supported vertex can
                // consume at most half a step beside a pinned hole.
                const float cap=std::abs(center)+.1f*step;
                return sign*std::clamp(value*sign,0.f,cap);
            };
            m.pixels[i].dx=filter(&Cell::dx,contourStep/width);
            m.pixels[i].dy=filter(&Cell::dy,contourStep/height);
        }
        last.swap(next);stamp=ms;key=m.key;
    }
};
}
