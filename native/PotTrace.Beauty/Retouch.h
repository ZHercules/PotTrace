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
        Point rawNose{},rawLeft{},rawRight{};
        MotionStrength skin{},jawGain{},eyeGain{};
    };
    std::vector<Track> prior;
    static constexpr unsigned sceneEdge=32;
    std::array<unsigned char,sceneEdge*sceneEdge*3> scene{};
    // A panel can hold strokes across transitions between background
    // detection and a full paused fit. Never reuse the other tracker's ID.
    int serial=0;
    int limit=INT_MAX/2;
    FrameKey last{};
    unsigned width=0,height=0;
    std::optional<MotionSample> previous;
    bool gap=false;
public:
    FaceTracker()=default;
    explicit FaceTracker(bool continuous) {
        if (continuous) {serial=INT_MAX/2;limit=INT_MAX-1;}
    }
    void reset();
    void match(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,std::vector<Face>& faces);
    Segmentation analyze(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                         std::vector<Face>& faces,MotionSample sample);
    void missed(FrameKey key);
    void keep(const std::vector<int>& accepted);
};
void correctLandmarks(Face& f,const Edits& edits);
void refineRegions(FaceRegions& map,const Face& f,const std::vector<unsigned char>& support,const Edits& edits);
}
