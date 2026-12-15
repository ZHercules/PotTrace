#pragma once
#include "FaceChannel.h"

namespace pottrace::beauty::preview {
// Beauty.hlsl samples input at output + displacement(output). Invert that
// mapping for each source landmark, in analysis pixels. Read the same packed
// map with linear clamp, including the shader's eye/jaw selector.
inline Point displayPoint(Point source,const Channel& c,unsigned w,unsigned h,Settings s) {
    if (!s.slim && !s.eyes) return source;
    Point p=source, best=source;
    float error=1e9f;
    for (int step=0;step<7;++step) {
        const float x=std::clamp(p.x-.5f,0.f,float(w-1));
        const float y=std::clamp(p.y-.5f,0.f,float(h-1));
        const auto x0=unsigned(x),y0=unsigned(y);
        const auto x1=std::min(x0+1,w-1),y1=std::min(y0+1,h-1);
        auto sample=[&](unsigned shift) {
            auto row=[&](unsigned iy) {
                float a=float((c.regions[iy*w+x0]>>shift)&255);
                float b=float((c.regions[iy*w+x1]>>shift)&255);
                return a+(b-a)*(x-x0);
            };
            float a=row(y0);
            return a+(row(y1)-a)*(y-y0);
        };
        float scale=(sample(8)<127.5f?s.eyes:s.slim)*(.01f*.035f/127.f);
        Point next{source.x-(sample(0)-128)*scale*w,source.y-(sample(24)-128)*scale*h};
        // Preserve the best fit if an abrupt mask boundary causes oscillation.
        float residual=std::abs(next.x-p.x)+std::abs(next.y-p.y);
        if (residual<error) {best=p;error=residual;}
        if (residual<.0001f) break;
        p=next;
    }
    return best;
}
}
