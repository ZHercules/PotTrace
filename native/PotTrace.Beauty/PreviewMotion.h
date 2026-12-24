#pragma once
#include "../PotTrace.Bridge/include/MotionSource.h"
#include "../PotTrace.Mpv/Surface.h"
#include "FaceChannel.h"

namespace pottrace::beauty::preview {
#ifdef POTTRACE_MPV
constexpr bool isPot=false;
#else
constexpr bool isPot=true;
#endif

}
