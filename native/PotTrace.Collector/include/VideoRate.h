#pragma once
#include <dshow.h>
#include <dvdmedia.h>
#include <cstring>

namespace pottrace {
// The MPEG formats embed the corresponding video header at offset zero.
// Only inspect the already negotiated type, never the compressed samples.
inline double videoRate(const AM_MEDIA_TYPE& type) noexcept {
    if(type.majortype!=MEDIATYPE_Video || !type.pbFormat)return 0;
    REFERENCE_TIME duration{};
    if(type.formattype==FORMAT_VideoInfo || type.formattype==FORMAT_MPEGVideo){
        if(type.cbFormat<sizeof(VIDEOINFOHEADER))return 0;
        std::memcpy(&duration,type.pbFormat+offsetof(VIDEOINFOHEADER,AvgTimePerFrame),sizeof(duration));
    }else if(type.formattype==FORMAT_VideoInfo2 || type.formattype==FORMAT_MPEG2Video){
        if(type.cbFormat<sizeof(VIDEOINFOHEADER2))return 0;
        std::memcpy(&duration,type.pbFormat+offsetof(VIDEOINFOHEADER2,AvgTimePerFrame),sizeof(duration));
    }
    return duration>0?10000000.0/double(duration):0;
}
}
