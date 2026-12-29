#include "FaceChannel.h"
#include "Recompose.h"
#include "PotReserve.h"
#include <cstdio>
using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;
#define CHECK(test) do { if(!(test)) { std::fprintf(stderr,"%d: %s\n",__LINE__,#test);return 1;} } while(false)
int main(){
    auto wire=std::make_unique<MakeupChannel>();
    wire->magic=0x31554D50; wire->version=1; wire->length=256; wire->panel=7;
    wire->worker=8;
    CHECK(wire->matches(7) && !wire->matches(8));
    auto& a=wire->current;
    a.revision=4;
    a.look.layers[0]={-100,0x987654,0x6789ab,3,9,100,3};
    a.enabled=1;
    MakeupLook look;
    CHECK(wire->snapshot(4,look) && look==a.look && look.mask()==1);
    wire->prior=a;
    a.revision=-5;
    CHECK(wire->snapshot(4,look) && !wire->snapshot(5,look));
    a.revision=5;
    a.look.layers[0].finish=10;
    CHECK(!wire->snapshot(5,look));
    a.look.layers[0].finish=8;
    a.enabled=0;
    CHECK(!wire->snapshot(5,look));
    a.enabled=1;
    CHECK(wire->snapshot(5,look));
    for(auto& layer:look.layers){
        auto saved=layer;
        layer.amount=INT_MIN;CHECK(!look.valid());
        layer=saved;layer.strength=101;CHECK(!look.valid());
        layer=saved;layer.style=255;CHECK(!look.valid());
        layer=saved;layer.color=0xff000000;CHECK(!look.valid());
        layer=saved;
    }
    const LONG64 neutral=(5LL<<revisionShift)+neutralLook;
    CHECK(lightingOnly(neutral,{},{},{}));
    CHECK(!lightingOnly(neutral,{},{},look));
    MakeupFrame frame,copy;
    frame.look=look;
    frame.lips[0]={.4f,.3f,.5f,.6f,4,2,0};
    frame.pixels.assign(8,0x203040ff);
    auto& out=wire->result;
    CHECK(out.write(9,5,frame));
    CHECK(!out.read(8,5,copy) && !out.read(9,4,copy));
    CHECK(out.read(9,5,copy) && copy.pixels==frame.pixels && copy.look==look);
    out.layout.lips[0].offset=UINT_MAX;
    CHECK(!out.read(9,5,copy) && copy.empty());
    frame.lips[0].height=1;
    frame.pixels.resize(4);
    CHECK(out.write(10,6,frame) && out.data[3] && !out.data[4] && !out.data[7]);
    out.clear();
    CHECK(out.count==0 && out.data[7]==0);
    frame.lips[0].left=NAN;
    CHECK(!out.write(9,5,frame));
    frame.lips[0].left=.4f;
    frame.lips[0].width=257;
    CHECK(!frame.valid());
    frame.lips[0].width=4;
    using namespace pottrace::beauty::potqueue;
    const auto hd=layout(1920,1080,60);
    CHECK(hd.goal==120 && hd.bytes<=fullLimit && !hd.paintFull(64*MiB));
    CHECK(hd.paintFull(hd.paintPool-1024) && !hd.paintFull(0));
    CHECK(!needsDraw(hd,60,60,3,700) && needsDraw(hd,60,60,3,700,hd.paintPool));
    CHECK(!needsDraw(hd,60,hd.goal+1,3,700,hd.paintPool));
    uint32_t mixed[4]={0x80808080u,0x80808080u,0x80808080u,0x80808080u};
    CHECK(!bounds(mixed,2,2,1920,1080,true).bytes());
    CHECK(bounds(mixed,2,2,1920,1080).bytes());
    Crop area=withMakeup(bounds(mixed,2,2,1920,1080,true),frame,1920,1080);
    CHECK(area.left>0 && area.left<=768 && area.right>=960 && area.right<1920);
    CHECK(area.top>0 && area.top<=324 && area.bottom>=648 && area.bottom<1080);
    CHECK(withMakeup({0,1,15,16},frame,1920,1080).top==1);
    frame.reset();
    CHECK(!withMakeup({},frame,1920,1080).bytes());
    CHECK(sizeof(ShapeSettings)==132 && offsetof(Channel,shape)==15768);
}
