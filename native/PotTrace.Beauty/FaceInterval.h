#pragma once
#include "FaceRegions.h"
#include "EdgeGraphic.h"
#include <algorithm>
#include <cmath>

namespace pottrace::beauty {
// A single detector observation can seed a short, independently checked
// translation. No verification ever updates the reference or its expiry.
class FaceInterval {
    static constexpr int radius=8;
    static constexpr unsigned anchors=7;
    struct Probe {
        int index;
        int16_t light,gx,gy,red,blue,raw;
    };
    struct Patch {std::array<Probe,121> points;};
    std::vector<Patch> patches;
    std::vector<Probe> scene;
    Face fit{};
    EdgeGraphic graphic;
    int width{},height{};
    uint64_t observed{};
    mutable uint64_t last{};
    static int luma(const unsigned char* p) {return (p[0]+2*p[1]+p[2])/4;}
    Probe probe(int k,const unsigned char* rgb) const {
        const auto* c=rgb+3*k;
        return {k,int16_t(luma(c)),int16_t(luma(c+3)-luma(c-3)),int16_t(luma(c+3*width)-luma(c-3*width)),
                int16_t(c[0]-c[1]),int16_t(c[2]-c[1]),int16_t(luma(c))};
    }
    Probe feature(int k,const unsigned char* rgb) const {
        // Match on the original luminance. Verify local colour and
        // gradients on a binomial footprint to tolerate spatial aliasing
        // when a sharp eye edge crosses the reduced thumbnail's pixel grid.
        const auto* c=rgb+3*k;
        auto row=[&](int i) {
            return c[i-3]+2*c[i]+c[i+3];
        };
        auto channel=[&](int i) {
            return (row(i-3*width)+2*row(i)+row(i+3*width))/16;
        };
        int r=channel(0),g=channel(1),b=channel(2);
        int a=luma(c-3*width-3),d=luma(c-3*width+3),e=luma(c+3*width-3),f=luma(c+3*width+3);
        int gx=(d+f-a-e+2*(luma(c+3)-luma(c-3)))/4;
        int gy=(e+f-a-d+2*(luma(c+3*width)-luma(c-3*width)))/4;
        return {k,int16_t((r+2*g+b)/4),int16_t(gx),int16_t(gy),int16_t(r-g),int16_t(b-g),int16_t(luma(c))};
    }
    static int cost(const Patch& patch,const unsigned char* rgb,int delta) {
        int sum=0;
        for (unsigned i=0;i<patch.points.size();i+=4) {
            const auto& p=patch.points[i];
            sum+=std::abs(p.raw-luma(rgb+3*(p.index+delta)));
        }
        return sum;
    }
    template<class T> static void wipe(std::vector<T>& data) {
        if (!data.empty()) SecureZeroMemory(data.data(),data.size()*sizeof(T));
        data.clear();
    }
public:
    ~FaceInterval() {clear();}
    void clear() {
        last=observed=0;
        graphic={};
        wipe(patches);wipe(scene);
        wipe(fit.oval);wipe(fit.landmarks);
        if(fit.observedMouth)fit.observedMouth->fill({});
        for (auto& poly:fit.protect) wipe(poly);
        fit={};
    }
    void remember(unsigned w,unsigned h,const unsigned char* rgb,const Face& detection,uint64_t ms) {
        clear();
        if (!ms || !rgb || w<48 || h<48 || w>384 || h>384 || !detection.usable(w,h)) return;
        width=int(w);height=int(h);
        const auto& f=detection;
        auto chin=f.oval[f.oval.size()/2];
        Point mouth{.5f*(chin.x+f.nose.x),.5f*(chin.y+f.nose.y)};
        // Register on the eyes, nose, inner cheeks, mouth and chin. Check
        // the extra silhouette patches independently of the search, so a
        // moving hand or background cannot steer the whole face.
        auto outline=[&](size_t i){return f.oval[(f.oval.size()*i+18)/36];};
        patches.reserve(anchors+3);
        for (auto p:{f.leftEye,f.rightEye,f.nose,f.leftJaw,f.rightJaw,mouth,chin,
                     outline(10),outline(26),f.oval.front()}) {
            constexpr int margin=radius+6;
            if (!(p.x>=margin && p.y>=margin && p.x<width-margin && p.y<height-margin)) return;
            auto& patch=patches.emplace_back();
            int i=0;
            for (int y=-5;y<=5;++y) for (int x=-5;x<=5;++x)
                patch.points[i++]=feature((int(p.y)+y)*width+int(p.x)+x,rgb);
        }
        for (int y=2;y<height-1;y+=5) for (int x=2;x<width-1;x+=5)
            scene.push_back(probe(y*width+x,rgb));
        graphic=EdgeGraphic::detect(rgb,width,height);
        for(const auto& p:f.oval)
            if(!(p.y>=graphic.bottom+radius+6))graphic={};
        fit=f;
        fit.track=0;fit.motion.reset();fit.timed=false;fit.gain={};fit.limits={};
        last=observed=ms;
    }
    std::optional<Face> verify(unsigned w,unsigned h,const unsigned char* rgb,uint64_t ms) const {
        auto prior=last;
        last=0;
        if (!prior || !rgb || w!=unsigned(width) || h!=unsigned(height) ||
            ms<=prior || ms-observed>50) return {};
        // Find an unambiguous peak. Adjacent integer peaks often describe
        // one fractional translation, so check competitors outside its cell.
        constexpr int side=2*radius+1;
        std::array<int,side*side> scores{};
        int best=INT_MAX,dx=0,dy=0;
        for (int y=-radius;y<=radius;++y) for (int x=-radius;x<=radius;++x) {
            int sum=0;
            for (unsigned i=0;i<anchors;++i) sum+=cost(patches[i],rgb,y*width+x);
            scores[(y+radius)*side+x+radius]=sum;
            if (sum<best) {best=sum;dx=x;dy=y;}
        }
        constexpr int samples=int(anchors)*31;
        if (best>samples*18) return {};
        for (int y=-radius;y<=radius;++y) for (int x=-radius;x<=radius;++x)
            if ((std::abs(x-dx)>1 || std::abs(y-dy)>1) &&
                scores[(y+radius)*side+x+radius]<best+samples*2) return {};
        const int delta=dy*width+dx;
        // Symmetric spatial derivatives put the comparison midway between
        // the two pixel grids. Solve the two-axis least squares translation.
        float xx=0,xy=0,yy=0,xt=0,yt=0;
        for (unsigned i=0;i<anchors;++i) for (const auto& p:patches[i].points) {
            auto q=feature(p.index+delta,rgb);
            float x=(p.gx+q.gx)*.25f,y=(p.gy+q.gy)*.25f,t=float(p.light-q.light);
            xx+=x*x;xy+=x*y;yy+=y*y;xt+=x*t;yt+=y*t;
        }
        float det=xx*yy-xy*xy;
        if (det<1e7f) return {};
        float fx=(xt*yy-yt*xy)/det,fy=(yt*xx-xt*xy)/det;
        if (std::abs(fx)>.85f || std::abs(fy)>.85f) return {};
        auto residual=[&](const Probe& p,const Probe& q) {
            float light=std::abs(p.light-q.light-.25f*(fx*(p.gx+q.gx)+fy*(p.gy+q.gy)));
            return std::max({light,.5f*std::abs(p.red-q.red),.5f*std::abs(p.blue-q.blue)});
        };
        for (const auto& patch:patches) {
            float total=0;
            int errors=0,energy=0;
            for (const auto& p:patch.points) {
                auto q=feature(p.index+delta,rgb);
                auto diff=residual(p,q);
                if (diff>42 || (diff>18 && ++errors>6)) return {};
                total+=diff;
                energy+=std::abs(p.gx)+std::abs(p.gy);
            }
            if (total>121*8 || energy<121*5) return {};
        }
        // Allow either a pan or a stationary background. Check for a cut
        // or a new subject outside the face as well as local occlusions.
        unsigned errors=0;
        float total=0;
        const bool fixed=graphic.unchanged(rgb,width,height);
        for (const auto& p:scene) {
            if(fixed && graphic.contains(p.index%width,p.index/width))continue;
            int x=p.index%width+dx,y=p.index/width+dy;
            auto stationary=probe(p.index,rgb);
            float diff=float(std::max({std::abs(p.light-stationary.light),std::abs(p.red-stationary.red)/2,
                                       std::abs(p.blue-stationary.blue)/2}));
            if (x>0 && x<width-1 && y>0 && y<height-1) {
                diff=std::min(diff,residual(p,probe(p.index+delta,rgb)));
                // Hard edges need not land on the same side of a sample
                // after fractional motion. Check the enclosing cell only.
                if (diff>16) {
                    int sx=fx>0?1:-1,sy=fy>0?width:-width;
                    for (int step:{sx,sy,sx+sy}) {
                        auto c=rgb+3*(p.index+delta+step);
                        diff=std::min(diff,float(std::max({std::abs(p.light-luma(c)),
                            std::abs(p.red-c[0]+c[1])/2,std::abs(p.blue-c[2]+c[1])/2})));
                    }
                }
            }
            if (diff>54 && ++errors>4) return {};
            total+=diff;
        }
        if (total>5*scene.size()) return {};
        auto result=fit;
        auto shift=[&](Point& p){p.x+=dx+fx;p.y+=dy+fy;};
        for (auto p:{&result.leftEye,&result.rightEye,&result.nose,&result.leftJaw,&result.rightJaw}) shift(*p);
        for (auto& p:result.oval) shift(p);
        for (auto& p:result.landmarks) shift(p);
        if(result.observedMouth)for(auto& p:*result.observedMouth)shift(p);
        for (auto& poly:result.protect) for (auto& p:poly) shift(p);
        if (!result.usable(w,h)) return {};
        last=ms;
        return result;
    }
};

// Share the detector timestamp, never the displacement. Partial results
// can affect a verified cheek, but cannot establish a single-person pose.
class FaceIntervals {
    std::array<FaceInterval,maxFaces> members;
    size_t count{};
public:
    void clear() {
        for(size_t i=0;i<count;++i) members[i].clear();
        count=0;
    }
    size_t size() const {return count;}
    void remember(unsigned w,unsigned h,const unsigned char* rgb,const std::vector<Face>& faces,uint64_t ms) {
        clear();
        if(faces.size()>members.size())return;
        for(const auto& f:faces) members[count++].remember(w,h,rgb,f,ms);
    }
    std::vector<Face> verify(unsigned w,unsigned h,const unsigned char* rgb,uint64_t ms) const {
        std::vector<Face> hits;
        for(size_t i=0;i<count;++i)
            if(auto hit=members[i].verify(w,h,rgb,ms)) hits.push_back(std::move(*hit));
        return hits;
    }
};
}
