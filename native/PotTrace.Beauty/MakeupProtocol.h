#pragma once
#include <windows.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pottrace::beauty::preview {
// Shared byte order with Studio. IDs are local to each layer, in order:
// lipstick, foundation, blush, eye shadow, highlight, contour.
struct MakeupLayer {
    int32_t amount{};
    uint32_t color{},second{}; // sRGB 00RRGGBB
    uint8_t style{},finish{},strength{},flags{};
    bool operator==(const MakeupLayer&) const=default;
};
struct MakeupLook {
    MakeupLayer layers[6]{};
    bool operator==(const MakeupLook&) const=default;
    unsigned mask() const {
        unsigned bits=0;
        for(unsigned i=0;i<6;i++)if(layers[i].amount)bits|=1u<<i;
        return bits;
    }
    bool active() const {return mask()!=0;}
    bool sameRegions(const MakeupLook& other) const {
        if(mask()!=other.mask())return false;
        // Lip gradients are evaluated in the shader. The other local
        // distributions change the CPU tiles, but never the detector.
        for(unsigned i=2;i<6;i++)
            if(layers[i].amount && layers[i].style!=other.layers[i].style)return false;
        return true;
    }
    bool valid() const {
        constexpr unsigned styles[]={5,5,4,4,5,3},finishes[]={10,10,4,5,4,2};
        for(unsigned i=0;i<6;i++){
            const auto& l=layers[i];
            if(l.amount<-100 || l.amount>100 || (l.color|l.second)>0xffffff ||
               l.style>=styles[i] || l.finish>=finishes[i] || l.strength>100 || l.flags>(i?0:3))return false;
        }
        return true;
    }
};
static_assert(sizeof(MakeupLayer)==16 && offsetof(MakeupLayer,style)==12 && sizeof(MakeupLook)==96);

struct MakeupTile {
    float left{},top{},right{},bottom{};
    unsigned width{},height{},offset{};
    bool valid(size_t count,bool lip) const {
        if(!width || !height)return !width && !height && !offset;
        return width<=256 && height<=(lip?128u:256u) && left>=0 && top>=0 &&
            left<right && top<bottom && right<=1 && bottom<=1 &&
            offset<=count && width*height*(lip?1u:2u)<=count-offset;
    }
};
struct MakeupLayout {
    MakeupLook look{};
    MakeupTile lips[4]{},face[4]{};
    static constexpr size_t limit=4*(256*128+2*256*256);
    bool valid(size_t count) const {
        if(count>limit || !look.valid())return false;
        for(unsigned i=0;i<4;i++)
            if(!lips[i].valid(count,true) || !face[i].valid(count,false))return false;
        return true;
    }
};
struct MakeupFrame : MakeupLayout {
    std::vector<uint32_t> pixels;
    bool unavailable{}; // local allocation failure, never serialized
    MakeupFrame()=default;
    MakeupFrame(const MakeupFrame&)=delete;
    MakeupFrame& operator=(const MakeupFrame&)=delete;
    MakeupFrame(MakeupFrame&&) noexcept=default;
    MakeupFrame& operator=(MakeupFrame&& other) noexcept {
        if(this!=&other) {
            reset();
            static_cast<MakeupLayout&>(*this)=other;
            pixels=std::move(other.pixels);
            unavailable=other.unavailable;
        }
        return *this;
    }
    void reset() {
        if(!pixels.empty())SecureZeroMemory(pixels.data(),pixels.size()*sizeof(uint32_t));
        pixels.clear();
        unavailable=false;
        static_cast<MakeupLayout&>(*this)={};
    }
    ~MakeupFrame(){reset();}
    bool valid() const {return MakeupLayout::valid(pixels.size());}
    bool empty() const {return pixels.empty() || !look.active();}
};
}
