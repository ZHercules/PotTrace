#include "Body.h"
#include "FaceChannel.h"
#include <iostream>
#include <chrono>
#include <fcntl.h>
#include <io.h>

using namespace pottrace::beauty;
namespace {
void check(bool ok,const char* msg) {if (!ok) throw std::runtime_error(msg);}
void synthetic() {
    constexpr unsigned w=180,h=240;
    std::vector<unsigned char> rgb(w*h*3);
    Pose pose{};
    pose.mask.resize(w*h);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        auto i=y*w+x;
        rgb[i*3]=166;rgb[i*3+1]=118;rgb[i*3+2]=94;
        if (x>=57 && x<=123 && y>=8 && y<=218) pose.mask[i]=1;
    }
    for (int side:{0,1}) {
        float s=side?1.f:-1.f;
        pose.joints[7+side]={{90+18*s,32},1};
        pose.joints[11+side]={{90+27*s,65},1};
        pose.joints[23+side]={{90+16*s,122},1};
        pose.joints[25+side]={{90+16*s,166},1};
        pose.joints[27+side]={{90+16*s,213},1};
    }
    pose.joints[0]={{90,33},1};
    Face face{};
    face.leftEye={81,29};face.rightEye={99,29};face.nose={90,35};
    face.oval={{90,10},{110,30},{90,54},{70,30}};
    auto build=[&](ShapeSettings s) {
        FaceRegions m{};m.width=w;m.height=h;m.pixels.resize(w*h);
        m.pixels[30*w+95].skin=.83f;
        applyShape(m,s,{face},pose,rgb.data());
        for(auto p:m.pixels) check(std::abs(p.dx)<=.0351f && std::abs(p.dy)<=.0351f,"unsafe displacement");
        check(!m.at(0,0).dx && !m.at(0,0).dy && !m.at(0,0).skin,"corner affected");
        return m;
    };
    check(!ShapeSettings{0,0,0,101}.valid() && !ShapeSettings{-1}.valid(),"control bounds");
    auto compact=build({100});
    check(compact.at(105,33).dx>0 && compact.at(74,33).dx<0 && !compact.at(90,65).dy,"small face");
    auto head=build({0,100});
    check(head.at(107,32).dx>0 && head.at(90,20).dy<0 && !head.at(105,100).dx,"head");
    auto waist=build({0,0,100});
    check(waist.at(108,94).dx>0 && waist.at(72,94).dx<0 && !waist.at(78,32).dx,"waist");
    auto legs=build({0,0,0,100});
    check(legs.at(69,167).dx<0 && legs.at(79,167).dx>0 && !legs.at(110,90).dx,"legs");
    auto tall=build({0,0,0,0,100});
    check(tall.at(106,179).dy<0 && !tall.at(90,52).dy,"long legs");
    auto skin=build({0,0,0,0,0,100,100});
    check(skin.at(105,155).skin<-.3f && skin.at(95,30).skin==.83f && !skin.at(5,155).skin,"body mask");
    check((preview::pack(skin.at(105,155))&0xffff00)>0x008000,"packed body");
    pose.joints[27].confidence=.15f;
    check(!build({0,0,0,0,100}).at(106,179).dy,"lengthened occluded ankles");
    pose.joints[27].confidence=1;
    std::swap(pose.joints[27],pose.joints[28]);
    check(!build({0,0,0,0,100}).at(106,179).dy,"lengthened crossed legs");
    check(!build({0,0,0,100}).at(69,167).dx,"narrowed crossed legs");
    std::swap(pose.joints[27],pose.joints[28]);
    auto hole=155*w+105;
    pose.mask[hole]=.1f;
    check(!build({0,0,0,0,0,100,100}).pixels[hole].skin,"painted outside silhouette");
    pose.mask[hole]=1;
    rgb[3*hole]=rgb[3*hole+1]=rgb[3*hole+2]=130;
    check(!build({0,0,0,0,0,100,100}).pixels[hole].skin,"painted neutral clothing");
    for(auto& p:pose.joints) p.confidence=0;
    auto missing=build({0,0,100,100,100,100,100});
    for(auto p:missing.pixels) check(!p.dx && !p.dy && p.skin>=0,"stale pose");
    std::cout<<"Body masks, pose gates and inverse sampling passed\n";
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        synthetic();
        if(argc==1) return 0;
        _setmode(_fileno(stdin),_O_BINARY);
        constexpr unsigned w=384,h=216;
        std::vector<unsigned char> rgb(w*h*3);
        check(fread(rgb.data(),1,rgb.size(),stdin)==rgb.size(),"missing test frame");
        PoseModel model(argv[1]);
        for(int i=0;i<8;++i) {
            auto start=std::chrono::steady_clock::now();
            auto p=model.detect(w,h,rgb.data());
            std::cout<<"Pose ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<"\n";
            check(p.mask.size()==w*h && p.joints[11].confidence>.5f && p.joints[23].confidence>.5f,"pose detection");
            FaceRegions map{};map.width=w;map.height=h;map.pixels.resize(w*h);
            start=std::chrono::steady_clock::now();
            auto state=applyShape(map,{0,80,80,80,80,80,80},{},p,rgb.data());
            int bodySkin=0,warped=0;
            for (auto v:map.pixels) {
                auto packed=preview::pack(v);
                if ((packed&0xff0000ff)!=0x80000080u) ++warped;
                if (v.skin<0) ++bodySkin;
            }
            std::cout<<"Shape and pack ms="<<std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-start).count()<<" skin="<<bodySkin<<" warped="<<warped<<"\n";
            check(state==ShapeStatus::Applied && bodySkin>100 && warped>500,"body processing missing");
            if (!i) for(int j:{0,7,8,11,12,23,24,25,26,27,28})
                std::cout<<j<<" "<<p.joints[j].p.x<<","<<p.joints[j].p.y<<" "<<p.joints[j].confidence<<"\n";
        }
        std::fill(rgb.begin(),rgb.end(),static_cast<unsigned char>(110));
        check(model.detect(w,h,rgb.data()).mask.empty(),"held a stale pose");
    } catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
