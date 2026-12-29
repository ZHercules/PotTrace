#pragma once
#include "FaceRegions.h"
#include "MakeupProtocol.h"
#include <span>

namespace pottrace::beauty::preview {
// The map, stabilized landmarks and RGB must refer to the same unwarped
// analysis grid. Tile indices follow faces, including when selecting a track.
void buildMakeup(MakeupFrame& out,const MakeupLook& look,const FaceRegions& map,
                 std::span<const Face> faces,const unsigned char* rgb,int target=0);
}
