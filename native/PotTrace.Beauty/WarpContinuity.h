#pragma once
// Motion guides contain only small patches of decoded luma. Never mix video
// pixels, move a mask, or generate a deformation without current support.
#include <windows.h>
#include "ContourLimit.h"
#include <emmintrin.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace pottrace::beauty::warp {
inline constexpr int columns=16,rows=9,side=40,tiles=columns*rows;
struct Guide {
    unsigned width{},height{};
    std::vector<uint8_t> patches;
    void clear() {
        if(!patches.empty())SecureZeroMemory(patches.data(),patches.size());
        width=height=0;
    }
    ~Guide(){clear();}
    void capture(const uint8_t* src,unsigned w,unsigned h,unsigned pitch,bool rgb=false) {
        if(!src || w<side || h<side || pitch<(rgb?3u:1u)*w){clear();return;}
        width=w;height=h;
        patches.resize(tiles*side*side);
        auto dst=patches.data();
        for(unsigned j=0;j<rows;++j)for(unsigned i=0;i<columns;++i) {
            const auto x=std::clamp((2*i+1)*w/(columns*2),side/2u,w-side/2)-side/2;
            const auto y=std::clamp((2*j+1)*h/(rows*2),side/2u,h-side/2)-side/2;
            for(int r=0;r<side;++r) {
                auto p=src+size_t(y+r)*pitch+x*(rgb?3:1);
                if(!rgb)std::memcpy(dst,p,side);
                else for(int k=0;k<side;++k)dst[k]=uint8_t((p[3*k]+2*p[3*k+1]+p[3*k+2])/4);
                dst+=side;
            }
        }
    }
    const uint8_t* center(unsigned t) const {
        return patches.data()+side*side*t+(side-16)/2*(side+1);
    }
};
struct Flow { float x{},y{},confidence{}; };
inline int distance(const uint8_t* a,const uint8_t* b) {
    __m128i sum=_mm_setzero_si128();
    for(int y=0;y<16;y+=2) {
        auto row=[y](const uint8_t* p){return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p+side*y));};
        sum=_mm_add_epi64(sum,_mm_sad_epu8(row(a),row(b)));
    }
    return _mm_cvtsi128_si32(sum)+_mm_cvtsi128_si32(_mm_srli_si128(sum,8));
}

// Find the offset into the other picture. Vote across textured patches so
// smooth skin and clothing can follow a pan, but require local agreement too.
using Field=std::array<Flow,tiles>;
inline Field match(const Guide& from,const Guide& to) {
    Field result{};
    if(!from.width || from.width!=to.width || from.height!=to.height)return result;
    constexpr int radius=(side-16)/2,diameter=2*radius+1;
    std::array<int,diameter*diameter> votes{};
    const int r=std::clamp(int(from.width/140),4,radius);
    int peak=0,dx=0,dy=0;
    for(unsigned t=0;t<tiles;++t) {
        auto p=from.center(t),q=to.center(t);
        if(distance(p,p+1)+distance(p,p+side)<384)continue;
        int x=dx,y=dy,cost=distance(p,q+x+y*side);
        for(int v=-r;cost && v<=r;++v)for(int u=-r;cost && u<=r;++u) {
            int d=distance(p,q+u+v*side);
            if(d<cost){cost=d;x=u;y=v;}
        }
        if(cost>=128*10)continue;
        auto b=q+x+y*side;
        auto refine=[&](int d) {
            if(!cost)return 0.f;
            const int a=distance(p,b-d)-cost,c=distance(p,b+d)-cost;
            return (a+c)>0?.5f*(a-c)/(a+c):0.f;
        };
        float fx=float(x),fy=float(y);
        if(std::abs(x)<r)fx+=refine(1);
        if(std::abs(y)<r)fy+=refine(side);
        result[t]={fx,fy,1-cost/(128.f*10)};
        const auto n=++votes[(radius+y)*diameter+radius+x];
        if(n>peak){peak=n;dx=x;dy=y;}
    }
    if(peak>=tiles/6)for(unsigned t=0;t<tiles;++t) {
        auto& m=result[t];
        const auto err=distance(from.center(t),to.center(t)+dx+dy*side);
        if(!err || (!m.confidence && err<128*3))m={float(dx),float(dy),1-err/(128.f*4)};
    }
    return result;
}

struct Sampling {
    int ix,iy;
    float fx,fy;
    Sampling(float x,float y):ix(int(std::floor(x))),iy(int(std::floor(y))),fx(x-ix),fy(y-iy){}
    bool residual(std::span<const uint32_t> field,unsigned w,unsigned h,unsigned x,unsigned y,
                  uint32_t pixel,float& du,float& dv) const {
        // Negative offsets wrap outside the unsigned bounds.
        if(x+ix>=w-1 || y+iy>=h-1)return false;
        const auto p=field.data()+(y+iy)*w+(x+ix);
        // Never mix eye and jaw gains or reverse the current displacement.
        if(((p[0]^pixel)|(p[1]^pixel)|(p[w]^pixel)|(p[w+1]^pixel))&0x8000u)return false;
        auto blend=[&](unsigned shift) {
            auto read=[&](unsigned n){return float(int((p[n]>>shift)&255)-128);};
            float a=read(0),b=read(1),c=read(w),d=read(w+1);
            return (a+(b-a)*fx)*(1-fy)+(c+(d-c)*fx)*fy;
        };
        float u=float(int(pixel&255)-128),v=float(int(pixel>>24)-128);
        float a=blend(0),b=blend(24);
        if(a*u+b*v<=0)return false;
        du=a-u;dv=b-v;
        return std::abs(du)+std::abs(dv)<=6+.45f*(std::abs(u)+std::abs(v));
    }
};

struct State {
    Guide previous;
    std::vector<uint32_t> history,next;
    unsigned width{},height{};
    int support{};
    uint64_t last{},ms{};
    ~State(){clear();}
    void clear() {
        previous.clear();
        for(auto* p:{&history,&next})if(!p->empty())SecureZeroMemory(p->data(),p->size()*sizeof(uint32_t));
        width=height=0;
    }
    static float confidence(Flow back,Flow first,Flow second,size_t count) {
        if(!count)return .36f*back.confidence;
        float q=std::min(back.confidence,first.confidence);
        float error=std::abs(first.x+back.x)+std::abs(first.y+back.y);
        if(count>1) {
            q=std::min(q,second.confidence);
            error=std::max(error,std::abs(second.x-first.x)+std::abs(second.y-first.y));
        }
        // Integer pixel motion naturally alternates between adjacent steps.
        return (count>1?.60f:.48f)*q*std::clamp(1-(error-2)*.32f,0.f,1.f);
    }
    // Optional, local to one rendering job. Only decoded texture is
    // inspected here. The face/pose worker still owns the current map.
    struct Motion {
        const State* owner;
        uint64_t prior;
        const Guide* current;
        std::span<const Guide> future;
        Field back,first,second;
    };
    Motion measure(const Guide& now,std::span<const Guide> ahead) const {
        return {this,last,&now,ahead,match(now,previous),
            !ahead.empty()?match(now,ahead[0]):Field{},
            ahead.size()>1?match(ahead[0],ahead[1]):Field{}};
    }
    unsigned apply(const Guide& now,std::span<const Guide> ahead,std::span<uint32_t> map,
                   unsigned w,unsigned h,uint64_t serial,uint64_t time,bool preserve=false,
                   std::span<const uint32_t> following={},int currentSupport=0,const Motion* prepared=nullptr,bool decoded60=false) {
        if(!now.width || map.empty() || map.size()!=size_t(w)*h){clear();return 0;}
        const bool link=!preserve && support==currentSupport && width==w && height==h && serial==last+1 && time>=ms && time-ms<=100 &&
            now.width==previous.width && now.height==previous.height;
        Motion local;
        if(link && (!prepared || prepared->owner!=this || prepared->prior!=last || prepared->current!=&now ||
                    prepared->future.data()!=ahead.data() || prepared->future.size()!=ahead.size())){
            local=measure(now,ahead);
            prepared=&local;
        }
        const bool symmetric=!ahead.empty() && following.size()==map.size();
        const bool highRate=decoded60 && link && time-ms>=15 && time-ms<=19 && !symmetric;
        // Keep the detector field, not the output. One temporal step has
        // bounded influence even on a long pan or alternating subpixel motion.
        next.assign(map.begin(),map.end());
        const int limitX=int(std::ceil(.78f*127/(.035f*w)));
        const int limitY=int(std::ceil(.78f*127/(.035f*h)));
        const float step=currentSupport?contourStep:jawStep;
        const int edgeX=int(std::ceil(step*127/(.035f*w)));
        const int edgeY=int(std::ceil(step*127/(.035f*h)));
        unsigned changed=0;
        for(unsigned j=0,t=0;link && j<rows;++j)for(unsigned i=0;i<columns;++i,++t) {
            const auto& back=prepared->back;
            const auto& first=prepared->first;
            float k=confidence(back[t],first[t],prepared->second[t],ahead.size());
            if(!k)continue;
            // A stable pan can have zero, one or two decoded guides left
            // at 60 Hz. For a confident match, use one common midpoint
            // across all three depths. Weak or conflicting flows still fade.
            const bool aligned=highRate && back[t].confidence>=.65f && k>=.30f;
            Sampling prior(back[t].x*w/now.width,back[t].y*h/now.height);
            Sampling later(first[t].x*w/now.width,first[t].y*h/now.height);
            for(unsigned y=j*h/rows;y<(j+1)*h/rows;++y)for(unsigned x=i*w/columns;x<(i+1)*w/columns;++x) {
                const unsigned at=y*w+x;
                uint32_t pixel=map[at];
                if((pixel&0xff0000ffu)==0x80000080u)continue;
                float du,dv;
                if(!prior.residual(history,w,h,x,y,pixel,du,dv))continue;
                if(symmetric) {
                    // Center the estimate at this frame, so a linear
                    // motion-compensated change in shape has zero lag.
                    float u,v;
                    if(!later.residual(following,w,h,x,y,pixel,u,v))continue;
                    du=(du+u)*.5f;dv=(dv+v)*.5f;
                }
                // Preserve constrainSampling's monotone texture coordinates.
                // Left/up already have their final values; right/down will
                // enforce the same bound when they in turn are visited.
                auto bound=[&](unsigned shift,unsigned stride,unsigned pos,unsigned extent,int limit,float delta) {
                    auto read=[&](unsigned n){return int((map[n]>>shift)&255);};
                    const int raw=read(at);
                    // A +/-1 correction rounded relative to each raw
                    // sample swaps the two contours forever. Round their
                    // common midpoint in absolute coordinates instead.
                    // Only do this for small, well-aligned residuals.
                    int value=((aligned && std::abs(delta)<=6.f) || (k>=.42f && std::abs(delta)<=3.f)) ?
                        int(std::floor(raw+.5f*delta+.5f)) : raw+int(std::lround(k*delta));
                    // A correction on one axis must not bring the other
                    // back from neutral or move it through zero.
                    if(raw==128)value=128;
                    else value=raw>128?std::max(128,value):std::min(128,value);
                    if(pos)value=std::max(value,std::min(raw,read(at-stride)-limit));
                    if(pos+1<extent)value=std::min(value,std::max(raw,read(at+stride)+limit));
                    // The packed map may already contain a gently tapered
                    // body or jaw edge. Tile motion must not introduce a new spike
                    // on either axis, even across a tile boundary.
                    if ((currentSupport || (pixel&0xff00u)==0xff00u) && value!=raw) {
                        const int gap=shift?edgeY:edgeX;
                        auto respect=[&](unsigned n){
                            const int other=read(n);
                            value=std::clamp(value,std::min(raw,other-gap),std::max(raw,other+gap));
                        };
                        if(x)respect(at-1);
                        if(x+1<w)respect(at+1);
                        if(y)respect(at-w);
                        if(y+1<h)respect(at+w);
                    }
                    return unsigned(value)<<shift;
                };
                const auto packed=(pixel&0x00ffff00u)|bound(0,1,x,w,limitX,du)|bound(24,w,y,h,limitY,dv);
                changed+=packed!=pixel;
                map[at]=packed;
            }
        }
        previous=now;
        history.swap(next);
        width=w;height=h;last=serial;ms=time;support=currentSupport;
        return changed;
    }
};
}
