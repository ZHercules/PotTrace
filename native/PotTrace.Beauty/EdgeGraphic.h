#pragma once
#include <algorithm>

namespace pottrace::beauty {
// Changes within an existing small, monochrome display at the upper
// edge (for example a scoreboard) are poor evidence of a scene cut.
// Both observations must independently establish the same rectangle.
// This exception is only for background probes, never subject evidence.
struct EdgeGraphic {
    int left{},top{},right{},bottom{};
    bool operator==(const EdgeGraphic&) const=default;
    bool contains(int x,int y) const {
        return bottom && x>=left && x<right && y>=top && y<bottom;
    }
    static EdgeGraphic detect(const unsigned char* rgb,int w,int h) {
        int x0=w,x1=-1,y0=h,y1=-1;
        for(int y=0;y<h/12;++y)for(int x=0;x<w;++x) {
            const auto c=rgb+3*(y*w+x);
            if(c[1]<190 || c[0]<190 || c[2]<190)continue;
            x0=std::min(x0,x);x1=std::max(x1,x);
            y0=std::min(y0,y);y1=std::max(y1,y);
        }
        const int dx=x1-x0+1,dy=y1-y0+1;
        if(dy<4 || dx<3*dy || dx>w/3 || x0<2 || x1+2>=w)return {};
        int whites=0,blacks=0;
        for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x) {
            const auto c=rgb+3*(y*w+x);
            auto [dark,bright]=std::minmax({c[0],c[1],c[2]});
            if(bright-dark>24)return {};
            whites+=dark>=190;
            blacks+=bright<=64;
        }
        const int size=dx*dy;
        if(std::min(whites,blacks)*5<size || (blacks+whites)*4<3*size)return {};
        return {x0-1,std::max(0,y0-1),x1+2,y1+2};
    }
    bool unchanged(const unsigned char* rgb,int w,int h) const {
        return bottom && detect(rgb,w,h)==*this;
    }
};
}
