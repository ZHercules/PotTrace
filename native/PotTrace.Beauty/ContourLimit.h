#pragma once
#include <algorithm>

namespace pottrace::beauty {
// Attenuation only. A zero at a protected edge must remain zero. When
// signs differ, each side can consume at most half the available slope.
inline constexpr float contourStep=.40f;
// Use the existing inverse-sampling margin in both directions on
// the narrower jaw support.
inline constexpr float jawStep=.78f;
inline float limitOffset(float value,float neighbor,float step) {
    if (!value) return 0;
    if (value*neighbor<0) return std::clamp(value,-step*.5f,step*.5f);
    return value>0 ? std::min(value,neighbor+step) : std::max(value,neighbor-step);
}
}
