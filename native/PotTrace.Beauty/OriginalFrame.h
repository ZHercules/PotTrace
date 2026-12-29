#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include <memory>

namespace pottrace::beauty::potqueue {
// Private, lossless copy of a D3D11 BGRA8 readback. Store a uniform
// alpha once. Keep BGRA verbatim if even one alpha sample differs.
// SSE2 is part of the x64 baseline. Ignore row padding, never pixels.
class OriginalFrame {
    std::unique_ptr<BYTE[]> data;
    unsigned width{},height{},stride{};
    BYTE alpha{};
    void allocate(unsigned pitch,unsigned rows) {
        if(stride!=pitch || height!=rows) {
            if(data)SecureZeroMemory(data.get(),bytes());
            data=std::make_unique_for_overwrite<BYTE[]>(size_t(pitch)*rows);
            stride=pitch;
            height=rows;
        }
    }
    static __m128i load(const BYTE* p) {
        return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
    }
    static void store(BYTE* p,__m128i v) {
        _mm_storeu_si128(reinterpret_cast<__m128i*>(p),v);
    }
    // Each 16-pixel group uses three registers. The last four pixels'
    // B/G/R bytes occupy the alpha lanes of the first three registers.
    // Match directly against that layout, without a second full frame.
    template<bool reading>
    bool process(const BYTE* raw,unsigned pitch) const {
        const auto rgb=_mm_set1_epi32(0x00ffffff);
        const auto opacity=_mm_slli_epi32(_mm_set1_epi32(alpha),24);
        for(unsigned y=0;y<height;++y) {
            const BYTE* src=raw+y*pitch;
            BYTE* packed=data.get()+y*stride;
            auto errors=_mm_setzero_si128();
            unsigned x=0;
            for(;x+16<=width;x+=16,src+=64,packed+=48) {
                const auto a=load(src),b=load(src+16),c=load(src+32),d=load(src+48);
                const auto diff=_mm_or_si128(_mm_or_si128(_mm_xor_si128(a,opacity),_mm_xor_si128(b,opacity)),
                                             _mm_or_si128(_mm_xor_si128(c,opacity),_mm_xor_si128(d,opacity)));
                errors=_mm_or_si128(errors,_mm_andnot_si128(rgb,diff));
                const auto r0=_mm_or_si128(_mm_and_si128(a,rgb),_mm_slli_epi32(d,24));
                const auto r1=_mm_or_si128(_mm_and_si128(b,rgb),_mm_andnot_si128(rgb,_mm_slli_epi32(d,16)));
                const auto r2=_mm_or_si128(_mm_and_si128(c,rgb),_mm_andnot_si128(rgb,_mm_slli_epi32(d,8)));
                if constexpr(reading) {
                    errors=_mm_or_si128(errors,_mm_xor_si128(r0,load(packed)));
                    errors=_mm_or_si128(errors,_mm_xor_si128(r1,load(packed+16)));
                    errors=_mm_or_si128(errors,_mm_xor_si128(r2,load(packed+32)));
                } else {
                    store(packed,r0);store(packed+16,r1);store(packed+32,r2);
                }
            }
            if(_mm_movemask_epi8(_mm_cmpeq_epi8(errors,_mm_setzero_si128()))!=0xffff)return false;
            for(;x<width;++x,src+=4,packed+=3) {
                if(src[3]!=alpha)return false;
                if constexpr(reading) {
                    if(std::memcmp(packed,src,3))return false;
                } else std::memcpy(packed,src,3);
            }
        }
        return true;
    }
public:
    ~OriginalFrame(){if(data)SecureZeroMemory(data.get(),bytes());}
    bool empty() const {return !data;}
    size_t bytes() const {return size_t(stride)*height;}
    void swap(OriginalFrame& other) noexcept {
        data.swap(other.data);
        std::swap(width,other.width);std::swap(height,other.height);
        std::swap(alpha,other.alpha);std::swap(stride,other.stride);
    }
    void capture(const BYTE* raw,unsigned pitch,unsigned w,unsigned h) {
        width=w;alpha=raw[3];
        allocate(3*w,h);
        if(process<false>(raw,pitch))return;
        allocate(4*w,h);
        for(unsigned y=0;y<h;++y)std::memcpy(data.get()+stride*y,raw+pitch*y,stride);
    }
    bool matches(const BYTE* raw,unsigned pitch,unsigned w,unsigned h) const {
        if(!data || w!=width || h!=height || pitch<4*w)return false;
        if(stride==3*w)return process<true>(raw,pitch);
        for(unsigned y=0;y<h;++y)
            if(std::memcmp(raw+y*pitch,data.get()+stride*y,stride))return false;
        return true;
    }
    // Patch extraction only needs one scanline at a time.
    const BYTE* row(unsigned y,BYTE* scratch) const {
        const auto* src=data.get()+y*stride;
        if(stride==4*width)return src;
        const auto rgb=_mm_set1_epi32(0x00ffffff);
        const auto opacity=_mm_slli_epi32(_mm_set1_epi32(alpha),24);
        auto* p=scratch;
        unsigned x=0;
        for(;x+16<=width;x+=16,src+=48,p+=64) {
            const auto a=load(src),b=load(src+16),c=load(src+32);
            store(p,_mm_or_si128(_mm_and_si128(a,rgb),opacity));
            store(p+16,_mm_or_si128(_mm_and_si128(b,rgb),opacity));
            store(p+32,_mm_or_si128(_mm_and_si128(c,rgb),opacity));
            const auto bg=_mm_or_si128(_mm_srli_epi32(a,24),_mm_srli_epi32(_mm_andnot_si128(rgb,b),16));
            store(p+48,_mm_or_si128(opacity,_mm_or_si128(bg,_mm_srli_epi32(_mm_andnot_si128(rgb,c),8))));
        }
        for(;x<width;++x,p+=4,src+=3) {
            std::memcpy(p,src,3);p[3]=alpha;
        }
        return scratch;
    }
};
}
