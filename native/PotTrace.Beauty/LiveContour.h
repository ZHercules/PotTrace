#pragma once
#include "FaceChannel.h"
#include "MotionEnvelope.h"
#include <utility>

// A very short bridge while the live pass owns the render lease. Never
// store a full-size source or a rendered frame. One successful live fit
// can support only the immediately following, texture-verified contour.
namespace pottrace::beauty::preview {
class LiveContour {
    FrameKey key{};
    uint64_t at{};
    unsigned w{},h{};
    bool confirmed{},adjacent{};
    std::vector<unsigned char> rgb;
    MotionEnvelope motion;
    std::vector<uint32_t> result;
    size_t active{};
    static void wipe(auto& data){
        if(!data.empty())SecureZeroMemory(data.data(),data.size()*sizeof(data[0]));
    }
public:
    ~LiveContour(){wipe(rgb);wipe(result);}
    void capture(FrameKey frame,uint64_t ms,unsigned width,unsigned height,const unsigned char* input) {
        adjacent=confirmed && frame.target==key.target && frame.frame==key.frame+1 &&
            width==w && height==h && ms>at && ms-at<=48;
        confirmed=false;
        key=frame;at=ms;w=width;h=height;
        wipe(rgb);
        rgb.assign(input,input+3*size_t(w)*h);
    }
    void confirm(const uint32_t* packed) {
        motion.clear();
        FaceRegions map{key,w,h,std::vector<RegionPixel>(size_t(w)*h)};
        active=0;
        auto unpack=[](uint32_t v){return (int(v&255)-128)*(.035f/127);};
        for(size_t i=0;i<map.pixels.size();++i){
            const auto p=packed[i];
            if(!(p&0x8000) || (p&0xff0000ff)==0x80000080)continue;
            map.pixels[i]={0.f,1.f,unpack(p),unpack(p>>24)};
            ++active;
        }
        if(active)motion.apply(map,rgb.data(),at,true,false);
        confirmed=active!=0;
        wipe(rgb);wipe(map.pixels);
    }
    const uint32_t* recover() {
        if(!std::exchange(adjacent,false))return nullptr;
        FaceRegions map{key,w,h,std::vector<RegionPixel>(size_t(w)*h)};
        motion.apply(map,rgb.data(),at,true,true);
        result.resize(map.pixels.size());
        size_t supported=0;
        for(size_t i=0;i<result.size();++i){
            result[i]=pack(map.pixels[i]);
            supported+=(result[i]&0xff0000ff)!=0x80000080;
        }
        wipe(rgb);wipe(map.pixels);
        // Reject a weak or isolated fragment even after local registration.
        return supported*3>=active?result.data():nullptr;
    }
};
}
