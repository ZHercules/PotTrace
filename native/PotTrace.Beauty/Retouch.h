#pragma once
#include "FaceRegions.h"
#include <array>

namespace pottrace::beauty {
enum class Tool : int { Move, Expand, Contract, Correct, Protect, Restore };
struct Stroke {
    Tool tool;
    int index;
    float dx,dy,radius,strength;
    bool operator==(const Stroke&) const = default;
};
constexpr int maxStrokes=24;
// Vectors and radii use the interocular distance, in the face's local axes.
struct Edits {
    int target=0,count=0;
    Stroke ops[maxStrokes]{};
    int slim=0,eyes=0;
    bool valid() const;
    bool operator==(const Edits&) const = default;
};
class FaceTracker {
    struct Track {
        int id;
        Point center,across;
        float span;
        std::array<unsigned char,75> colors;
        JawOffsets jaw{};
        Face fit{}; // before contour refinement and manual strokes
        std::optional<std::array<unsigned char,33>> detail{};
    };
    std::vector<Track> prior;
    std::array<unsigned char,192> scene{};
    int serial=0;
    FrameKey last{};
    unsigned width=0,height=0;
public:
    void reset();
    void match(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,std::vector<Face>& faces);
    void keep(const std::vector<int>& accepted);
};
void correctLandmarks(Face& f,const Edits& edits);
void refineRegions(FaceRegions& map,const Face& f,const std::vector<unsigned char>& support,const Edits& edits);
}
