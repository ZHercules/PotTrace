#pragma once
#include "BeautyFrame.h"
#include "MotionStrength.h"
#include <array>
#include <optional>
#include <vector>

namespace pottrace::beauty {
struct FrameKey {
    Target target;
    uint64_t frame;
    bool operator==(const FrameKey&) const = default;
};
struct Point {
    float x, y;
};
using Polygon = std::vector<Point>;
inline constexpr unsigned meshPoints=468, maxFaces=4;
// Canonical clockwise outline. Index 18 is the chin, landmark 152.
inline constexpr std::array<int,36> ovalIds{10,338,297,332,284,251,389,356,454,323,361,288,397,365,379,378,400,
    377,152,148,176,149,150,136,172,58,132,93,234,127,162,21,54,103,67,109};
struct FaceStrength {
    float skin=1,jaw=1,eyes=1;
};
struct Face {
    Polygon oval;
    std::vector<Polygon> protect;
    Point leftEye, rightEye, leftJaw, rightJaw, nose;
    Polygon landmarks;
    int track=0;
    // Verified translation from the previous observation of this track.
    std::optional<Point> motion;
    FaceStrength gain{},limits{};
    bool timed=false;
    void usePausedLimits() {gain=limits;}
    bool usable(unsigned w,unsigned h) const;
};
struct Segmentation {
    unsigned width, height;
    std::vector<float> face, body;
    // Local skin confidence before pupil support is added for eye warping.
    // Semantic segmentation supplies a single confidence for both.
    std::vector<float> skin;
};
FaceStrength currentLimits(const Face& f,const Segmentation& masks);
// Signed displacement in interocular distances, indexed like Face::oval.
using JawOffsets=std::array<float,ovalIds.size()>;
void refineJaw(Face& face, unsigned w, unsigned h, const std::vector<unsigned char>& rgb,
               float span, JawOffsets& history, bool rigid=false);
Segmentation localSkin(unsigned w, unsigned h, const std::vector<unsigned char>& rgb,
                       const std::vector<Face>& faces);
// Signed skin weight separates face (+) and opt-in body (-). Negative kind
// selects eyes, positive selects jaw. Offsets are inverse, normalized UVs.
struct RegionPixel {
    float skin, kind, dx, dy;
};
struct FaceRegions {
    FrameKey key;
    unsigned width, height;
    std::vector<RegionPixel> pixels;
    std::vector<Polygon> meshes;
    std::vector<int> tracks;
    // Host-local unedited fit for one held frame, never published to the panel.
    std::vector<Face> pausedFaces;
    const RegionPixel& at(unsigned x, unsigned y) const { return pixels.at(y*width+x); }
};
struct Edits;
void constrainSampling(FaceRegions& map);
class RegionBuilder {
public:
    FaceRegions build(FrameKey key, const Segmentation& masks, std::vector<Face> faces);
    FaceRegions build(FrameKey key, const Segmentation& masks, std::vector<Face> faces,const Edits& edits);
    // A search hint only. The model must still find a face in this frame.
    std::optional<Point> searchCenter(FrameKey key,unsigned w,unsigned h) const;
    int searchTurn(FrameKey key,unsigned w,unsigned h) const;
    void reset();
private:
    // Only a few anchors survive to the next consecutive frame.
    struct Anchors { Point left, right, jawL, jawR; int track; };
    std::vector<Anchors> prior_;
    FrameKey last_{};
    unsigned width_ = 0, height_ = 0;
};
}
