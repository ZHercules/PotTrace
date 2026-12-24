#include "DecodedRender.h"
#include <iostream>
using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;
using namespace pottrace::beauty::prerender;
#define CHECK(x) do{if(!(x)){std::cerr<<#x<<" line "<<__LINE__<<'\n';return 1;}}while(0)
int main(){
    constexpr unsigned w=640,h=360;
    std::vector<uint8_t> frame(w*h*3/2,128),result;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)frame[y*w+x]=uint8_t(20+x%201);
    auto original=frame;
    DecodedRender renderer;
    CHECK(renderer.initialize(w,h,D3D_DRIVER_TYPE_WARP));
    auto c=std::make_unique<Channel>();
    CHECK(!renderer.prepareIdentical(*c,384));
    CHECK(renderer.prepare(frame,*c));
    CHECK(c->width==384 && c->height==216 && c->rgb[0]<c->rgb[150]);
    std::fill_n(c->regions,c->width*c->height,pack({}));
    Settings settings{0,0,0,true,false,0,0};
    CHECK(renderer.finish(*c,settings,result,std::chrono::seconds(2)));
    CHECK(result==original && frame==original);
    CHECK(renderer.prepare(frame,*c));
    std::fill_n(c->regions,c->width*c->height,pack({0,1,.02f,0}));
    settings.slim=settings.eyes=100;
    CHECK(renderer.finish(*c,settings,result,std::chrono::seconds(2)));
    CHECK(result!=original && original==frame && result[130*w+60]>frame[130*w+60]);
    const auto rgb=c->rgb[150];
    c->rgb[150]=0;
    CHECK(!renderer.prepareIdentical(*c,256));
    CHECK(renderer.prepareIdentical(*c,384) && c->rgb[150]==rgb);
    std::fill_n(c->regions,c->width*c->height,pack({}));
    CHECK(renderer.finish(*c,settings,result,std::chrono::seconds(2)) && result==original);
    CHECK(!renderer.prepare({},*c));
    CHECK(!renderer.prepareIdentical(*c,384));
    DecodedRender full;
    CHECK(full.initialize(w,h,D3D_DRIVER_TYPE_WARP,6,true));
    std::fill_n(frame.begin(),w*h,uint8_t(16));
    CHECK(full.prepare(frame,*c) && c->rgb[0]==16);
    std::fill_n(c->regions,c->width*c->height,pack({}));
    CHECK(full.finish(*c,settings,result,std::chrono::seconds(2)) && result==frame);
    return 0;
}
