#include "MakeupMasks.h"
#include "ModelWorker.h"
#include "Retouch.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <fcntl.h>
#include <io.h>

using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;
namespace {
constexpr unsigned width=420,height=280;
constexpr Point origin{110,100};
constexpr float span=80;
constexpr int opening[]={78,191,80,81,82,13,312,311,310,415,308,324,318,402,317,14,87,178,88,95};
void check(bool good,const char* reason) {
    if (!good) throw std::runtime_error(reason);
}
Point point(float x,float y,Point center=origin,float scale=span,float angle=0) {
    return {center.x+scale*(x*std::cos(angle)-y*std::sin(angle)),
            center.y+scale*(x*std::sin(angle)+y*std::cos(angle))};
}
Face portrait(int id=1,Point center=origin,float scale=span,float angle=0) {
    auto at=[&](float x,float y){return point(x,y,center,scale,angle);};
    Face f{};
    f.track=id;
    f.leftEye=at(-.5f,0); f.rightEye=at(.5f,0);
    f.leftJaw=at(-.86f,.72f); f.rightJaw=at(.86f,.72f);
    f.nose=at(0,.5f);
    auto& mesh=f.landmarks;
    mesh.resize(meshPoints,center);
    for (int i=0;i<36;++i) {
        const float t=3.14159265f*i/18;
        f.oval.push_back(mesh[ovalIds[i]]=at(1.15f*std::sin(t),.24f-1.39f*std::cos(t)));
    }
    f.protect={ {at(-.84f,-.32f),at(.84f,-.32f),at(.84f,.09f),at(-.84f,.09f)}, {},
                {at(-.17f,.52f),at(.17f,.52f),at(.12f,.61f),at(-.12f,.61f)} };
    constexpr int outline[]={61,185,40,39,37,0,267,269,270,409,291,375,321,405,314,17,84,181,91,146};
    for (int i=0;i<20;++i) {
        const float t=3.14159265f*i/10;
        f.protect[1].push_back(mesh[outline[i]]=at(-.42f*std::cos(t),.89f-.16f*std::sin(t)));
        mesh[opening[i]]=at(-.35f*std::cos(t),.89f-.065f*std::sin(t));
    }
    constexpr int eyes[][16]={{33,246,161,160,159,158,157,173,133,155,154,153,145,144,163,7},
                              {263,466,388,387,386,385,384,398,362,382,381,380,374,373,390,249}};
    constexpr int brows[][10]={{70,63,105,66,107,55,65,52,53,46},{300,293,334,296,336,285,295,282,283,276}};
    for (int side=0;side<2;++side) {
        float sign=side?1.f:-1.f;
        for (int i=0;i<16;++i) {
            const float t=3.14159265f*i/8;
            mesh[eyes[side][i]]=at(sign*(.5f+.25f*std::cos(t)),-.075f*std::sin(t));
        }
        for (int i=0;i<5;++i) {
            mesh[brows[side][i]]=at(sign*(.81f-.15f*i),-.32f);
            mesh[brows[side][9-i]]=at(sign*(.81f-.15f*i),-.24f);
        }
    }
    return f;
}
struct Scene {
    std::vector<Face> faces;
    FaceRegions map;
    std::vector<unsigned char> rgb;
    explicit Scene(std::vector<Face> samples={portrait()}):faces(std::move(samples)),rgb(3*width*height) {
        Segmentation masks{width,height,std::vector<float>(width*height,1),std::vector<float>(width*height)};
        map=RegionBuilder{}.build({{1,1},1},masks,faces);
        for (unsigned i=0;i<width*height;++i) {
            rgb[i*3]=178; rgb[i*3+1]=119; rgb[i*3+2]=96;
        }
    }
    void paint(Point p,unsigned char r,unsigned char g,unsigned char b) {
        for (int y=int(p.y)-1;y<=int(p.y)+1;++y) for (int x=int(p.x)-1;x<=int(p.x)+1;++x) {
            const auto i=3*(y*width+x);
            rgb[i]=r; rgb[i+1]=g; rgb[i+2]=b;
        }
    }
    MakeupFrame render(MakeupLook look,int target=0) const {
        MakeupFrame frame;
        buildMakeup(frame,look,map,faces,rgb.data(),target);
        check(frame.valid() && frame.look==look,"invalid frame layout or stale look");
        return frame;
    }
};
MakeupLook only(unsigned layer,int style=0) {
    MakeupLook look{};
    look.layers[layer]={60,0x92213f,0,uint8_t(style),0,40,0};
    return look;
}
int sample(const MakeupFrame& frame,unsigned channel,Point p,unsigned person=0) {
    const auto& tile=channel<4?frame.lips[person]:frame.face[person];
    if (!tile.width) return 0;
    const float u=(p.x/width-tile.left)/(tile.right-tile.left);
    const float v=(p.y/height-tile.top)/(tile.bottom-tile.top);
    if (u<0 || v<0 || u>=1 || v>=1) return 0;
    auto index=tile.offset+unsigned(v*tile.height)*tile.width+unsigned(u*tile.width);
    if (channel>=8) index+=tile.width*tile.height;
    return int(frame.pixels.at(index)>>(8*(channel%4)))&255;
}
void yawedNose() {
    Scene scene;
    for (float sign:{-1.f,1.f}) {
        scene.faces[0].nose=point(.30f*sign,.50f);
        const auto contour=scene.render(only(5,0));
        auto shade=[&](float x){return sample(contour,8,point(sign*x,.315f));};
        // The bridge projects to .189 eye spans. Both ridges now lie on
        // the same side of the eye midpoint, with clear skin between them.
        check(shade(.049f)>240 && shade(.329f)>240 && !shade(.189f),"clipped turned nose contour");
        check(shade(0)>180 && std::abs(shade(-.002f)-shade(.002f))<32,"nose contour jumps at eye midpoint");
    }
    Scene shortBridge;
    shortBridge.faces[0].nose=point(0,.30f);
    const auto contour=shortBridge.render(only(5,0));
    check(sample(contour,8,point(.14f,.19f))>160 &&
          !sample(contour,8,point(.14f,.31f)) && !sample(contour,8,point(-.14f,.35f)),
          "short projected bridge spills over tip");
}
void lips() {
    Scene scene;
    auto look=only(0);
    auto result=scene.render(look);
    check(result.face[0].width==0 && result.pixels.size()==result.lips[0].width*result.lips[0].height,
          "lip-only allocated facial planes");
    check(sample(result,0,point(0,.78f))>220 && sample(result,0,point(0,1.f))>220,"lost upper or lower lip");
    check(!sample(result,0,point(0,.89f)) && !sample(result,0,point(0,.72f)) &&
          !sample(result,0,point(.43f,.89f)),"inside mouth or outside lip line");
    check(sample(result,1,point(0,.81f))>sample(result,1,point(0,.75f))+100 &&
          sample(result,1,point(0,.97f))>sample(result,1,point(0,1.03f))+100,"wrong lip thickness coordinate");
    check(sample(result,2,point(-.18f,.79f))<100 && sample(result,2,point(.18f,.79f))>155 &&
          sample(result,3,point(0,.78f))<110 && sample(result,3,point(0,1.f))>145,"lip UV orientation");
    look.layers[0]={-100,0x00e4af,0x2299aa,3,9,100,3};
    check(scene.render(look).pixels==result.pixels,"shader settings changed geometry");
    Scene openingNow;
    auto& talking=openingNow.faces.front();
    talking.observeMouth();
    for(int i:opening)talking.landmarks[i].y=point(0,.89f).y;
    auto protectedNow=openingNow.render(look);
    check(!sample(protectedNow,0,point(0,.86f)) && sample(protectedNow,0,point(0,.78f))>160,
          "filtered mesh covered a newly open mouth");
    Scene manual;
    auto& face=manual.faces.front();
    face.observeMouth();
    const auto measured=face.observedMouth->at(5);
    Edits adjust{1,1,{{Tool::Correct,13,.035f,0,.40f,1.f}}};
    correctLandmarks(face,adjust);
    check(face.observedMouth->at(5).x>measured.x &&
          face.observedMouth->at(5).x==face.landmarks[13].x && manual.render(look).pixels!=result.pixels,
          "manual correction did not update the lip exclusion");
    auto corrected=manual.render(look);
    adjust.ops[0].tool=Tool::Move;
    correctLandmarks(face,adjust);
    check(manual.render(look).pixels==corrected.pixels,"image warp applied to the lip twice");
    Scene closed;
    for (int i:opening) closed.faces[0].landmarks[i].y=point(0,.89f).y;
    auto seam=closed.render(look);
    check(sample(seam,0,point(0,.86f))>160 && sample(seam,0,point(0,.92f))>160,
          "closed mouth should keep both lip bands");
    // Move the seam above the outer arcs' midpoint. Check that traversing
    // this midpoint still yields a smooth gradient, including at the corners.
    for (int i:opening) closed.faces[0].landmarks[i].y=point(0,.84f).y;
    auto asymmetric=closed.render(look);
    for (float x:{0.f,-.37f,.37f}) {
        auto a=point(x,.886f),b=point(x,.894f);
        int v0=sample(asymmetric,3,a),v1=sample(asymmetric,3,b);
        check(sample(asymmetric,0,a)>160 && sample(asymmetric,0,b)>160 &&
              v1>=v0 && v1-v0<30,"lip gradient jumps away from the seam");
    }
    std::swap(closed.faces[0].protect[1][4],closed.faces[0].protect[1][16]);
    check(closed.render(look).empty(),"folded outer lip");
    Scene shiftedOpening;
    for (int i:opening) shiftedOpening.faces[0].landmarks[i].y+=.14f*span;
    check(shiftedOpening.render(look).empty(),"opening below lip line");
    constexpr Point shifted{210,100};
    Scene tilted({portrait(1,shifted,span,.58f)});
    auto turned=tilted.render(look);
    for (unsigned channel=1;channel<=3;++channel)
        check(std::abs(sample(turned,channel,point(.18f,.79f,shifted,span,.58f))-
                       sample(result,channel,point(.18f,.79f)))<15,"UV did not follow tilted mouth");
    scene.paint(point(0,.78f),242,238,226);
    scene.paint(point(.18f,.79f),7,7,6);
    scene.paint(point(0,1.f),68,34,51);
    auto covered=scene.render(look);
    check(!sample(covered,0,point(0,.78f)) && !sample(covered,0,point(.18f,.79f)) &&
          sample(covered,0,point(0,1.f))>150,"teeth, obstruction or dark lip");
    auto& mesh=scene.faces[0].landmarks;
    for (int i:opening) mesh[i]=point(0,.89f);
    check(scene.render(look).empty(),"degenerate inner lip");
    look.layers[1].amount=50;
    check(sample(scene.render(look),4,point(.55f,.42f))>180,"bad lip suppressed foundation");
    buildMakeup(result,{},scene.map,scene.faces,scene.rgb.data());
    check(result.empty() && !result.lips[0].width && result.pixels.empty(),"stale data on clear");
}
void people() {
    auto look=only(0);
    look.layers[1].amount=30;
    constexpr Point distant{318,73};
    Scene scene({portrait(),portrait(4,distant,14)});
    auto both=scene.render(look);
    check(both.lips[0].width>both.lips[1].width && both.lips[1].width>0 &&
          both.face[0].width>both.face[1].width && both.face[1].width>0,"small face lost or oversized");
    check(sample(both,0,point(0,.78f,distant,14),1)>60 && !sample(both,0,point(0,.89f,distant,14),1),
          "small lip lost or mouth painted");
    auto selected=scene.render(look,4);
    check(!selected.lips[0].width && !selected.face[0].width && selected.lips[1].width && selected.face[1].width &&
          scene.render(look,2).empty(),"target isolation");
    scene.faces[0].gain.eyes=0;
    scene.faces[1].gain.skin=0;
    check(scene.render(look,4).empty() && !scene.render(look,1).empty(),"skin or eye visibility gates");
    scene.faces[0].landmarks.clear();
    check(scene.render(look).empty(),"missing mesh");
    Scene overlap({portrait(),portrait(2,{182,100})});
    check(!sample(overlap.render(look,1),0,point(0,.78f)),"painted ambiguous selected lip");
    check(sample(overlap.render(look),0,point(-.34f,.84f))>0,"lost the unambiguous lip");
    overlap.faces[1]=portrait(2);
    check(overlap.render(look).empty(),"overlapping faces");
}
void local() {
    Scene scene;
    MakeupLook all{};
    for (auto& layer:all.layers) layer.amount=100;
    auto result=scene.render(all);
    for (Point p:{point(0,.78f),point(0,.89f),point(.5f,0),point(-.5f,-.27f),point(0,.56f),point(1.13f,1.1f)})
        for (unsigned channel=4;channel<=8;++channel)
            check(!sample(result,channel,p),"painted protected feature or background");
    check(!sample(result,4,point(.5f,-.15f)) && sample(result,6,point(.5f,-.15f))>80,
          "eyelid needs its own mask");
    check(sample(result,4,point(-.54f,.43f))>180 && sample(result,5,point(-.54f,.43f))>130,
          "cheek lost under foundation");
    check(sample(result,11,point(.5f,-.15f))>0 && sample(result,11,point(.55f,.4f))>0,
          "missing second-plane visibility");
    auto value=[&](unsigned layer,int style,float x,float y) {
        auto frame=scene.render(only(layer,style));
        auto p=point(x,y);
        for (unsigned other=1;other<=5;++other)
            if (layer!=other) check(!sample(frame,other+3,p),"unexpected sibling layer");
        return sample(frame,layer+3,p);
    };
    check(value(2,0,.54f,.43f)>value(2,3,.54f,.43f)+80 && value(2,1,0,.34f)>70 &&
          value(2,2,.8f,.3f)>value(2,0,.8f,.3f) && value(2,3,.5f,.21f)>value(2,0,.5f,.21f),
          "apple, sun, lift and under-eye blush placement");
    check(value(3,0,.37f,-.15f)>value(3,1,.37f,-.15f)+20 &&
          value(3,1,.66f,-.15f)>value(3,1,.37f,-.15f) &&
          value(3,2,.71f,-.15f)>value(3,2,.45f,-.15f)+50 &&
          value(3,3,.5f,.13f)>value(3,0,.5f,.13f)+60,"eyelid distributions");
    check(value(4,0,0,.32f)>70 && value(4,1,.72f,.25f)>70 && value(4,2,0,-.63f)>70 &&
          value(4,3,0,1.34f)>70 && value(4,4,.2f,.02f)>40,"highlight placement");
    check(value(5,0,.14f,.31f)>70 && value(5,1,.77f,.56f)>70 &&
          value(5,2,.75f,1.03f)>30,"contour placement");
    scene.paint(point(.5f,-.15f),21,20,20);
    check(!value(3,0,.5f,-.15f) && value(3,0,-.5f,-.15f)>80,"eyeglass or occlusion isolation");
    scene.faces[0].gain.eyes=0;
    check(!value(3,0,-.5f,-.15f) && value(2,0,.54f,.43f)>130,"lost cheek or unsafe eye");
    scene.faces[0].landmarks[13].y=std::numeric_limits<float>::quiet_NaN();
    check(scene.render(only(0)).empty(),"nonfinite lip");
    constexpr Point cheek{154.5f,133.5f};
    scene.map.pixels[unsigned(cheek.y)*width+unsigned(cheek.x)].skin=-1;
    auto blocked=scene.render(all);
    check(!sample(blocked,4,cheek) && !sample(blocked,5,cheek),"body or unsupported pixel");
    Scene obstruction;
    obstruction.map.pixels[162*width+110].skin=-1;
    obstruction.map.pixels[88*width+70].skin=-1;
    auto occluded=obstruction.render(all);
    check(!sample(occluded,0,{110.5f,162.5f}) && !sample(occluded,6,{70.5f,88.5f}),
          "body over mouth or lid");
}
// Optional model check. Use the same local 512x512 RGB fixture on stdin
// as BeautyModelTests. No model files are needed for the unit suite.
void model(const char* folder) {
    _setmode(_fileno(stdin),_O_BINARY);
    std::vector<unsigned char> rgb(512*512*3);
    check(bool(std::cin.read(reinterpret_cast<char*>(rgb.data()),rgb.size())),"missing portrait fixture");
    ModelWorker worker(folder,SkinMode::FaceOnly);
    constexpr FrameKey key{{19,1},1};
    check(worker.submit({key,512,512,rgb,true,{},false,true}),"portrait submission");
    auto map=worker.waitForResult(key,std::chrono::seconds(5));
    check(map && map->pausedFaces.size()==1,"missing portrait landmarks");
    constexpr unsigned styles[]{1,1,4,4,5,3};
    MakeupFrame frame;
    for (unsigned layer=0;layer<6;++layer) {
        for (unsigned style=0;style<styles[layer];++style) {
            auto look=only(layer,style);
            buildMakeup(frame,look,*map,map->pausedFaces,rgb.data());
            if (frame.empty()) std::cerr<<"No coverage on layer "<<layer<<", style "<<style<<'\n';
            check(frame.valid() && !frame.empty(),"empty real portrait mask");
        }
    }
    worker.reset();
    // Same distant portrait input as BeautyModelTests, now check the tight
    // lip tile survives even when the eye span falls below 15 pixels.
    constexpr unsigned w=384,h=216,size=152;
    std::vector<unsigned char> thumb(w*h*3,108);
    for (unsigned y=0;y<size;++y) for (unsigned x=0;x<size;++x)
        std::copy_n(rgb.data()+3*((y*512/size)*512+x*512/size),3,thumb.data()+3*((52+y)*w+x));
    check(worker.submit({key,w,h,thumb,true,{},false,true}),"distant portrait submission");
    auto distant=worker.waitForResult(key,std::chrono::seconds(5));
    check(distant && distant->pausedFaces.size()==1,"distant portrait landmarks");
    buildMakeup(frame,only(0),*distant,distant->pausedFaces,thumb.data());
    check(frame.valid() && !frame.empty(),"empty distant portrait lip");
}
}
int main(int argc,char** argv) {
    try {
        yawedNose(); lips(); people(); local();
        if (argc==2) model(argv[1]);
        std::cout<<"makeup masks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
