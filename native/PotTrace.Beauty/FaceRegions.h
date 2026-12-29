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
    // One visible cheek on a turned face. Never enables a bilateral warp.
    float profile=0;
    // Automatic contour only. Other tools still need the bilateral fit.
    std::array<float,2> cheeks{};
    float profileJaw=1; // Lower edge can be hidden on a dim profile.
};
// Relative to the current eye midpoint so translation
// never lags behind a pan. Neither skin visibility nor landmarks use it.
struct SlimFit {
    Point across,left,right;
    Point chin{};
    void follow(const SlimFit& prior,unsigned elapsed);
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
    std::optional<SlimFit> slim;
    // Signed difference between projected cheek widths before snapping
    // the oval to the current silhouette, measured in eye spans.
    float detectedAsymmetry{};
    // Unlike the retouched mesh, a newly open mouth must exclude paint
    // immediately. This stays private to the current analysis and its fit.
    static constexpr std::array<int,20> mouthIds{
        78,191,80,81,82,13,312,311,310,415,308,324,318,402,317,14,87,178,88,95};
    std::optional<std::array<Point,20>> observedMouth;
    void observeMouth() {
        observedMouth.reset();
        if(landmarks.size()!=meshPoints)return;
        auto& points=observedMouth.emplace();
        for(size_t i=0;i<points.size();++i)points[i]=landmarks[mouthIds[i]];
    }
    void usePausedLimits() {gain=limits;}
    Point chinAnchor() const;
    bool usable(unsigned w,unsigned h) const;
};
// Current-frame local contour. No eye, skin or editable landmark data.
struct VisibleCheek {
    Point center,inward;
    float radius,amount;
};
struct Segmentation {
    unsigned width, height;
    std::vector<float> face, body;
    // Local skin confidence before pupil support is added for eye warping.
    // Semantic segmentation supplies a single confidence for both.
    std::vector<float> skin;
    // A projected eye or nose tip can lie just outside this face's
    // outline. Bind each exception to its exact, current-frame anchors.
    struct ProfileEdge {Point left,right,nose;bool tip;};
    std::array<ProfileEdge,maxFaces> edges{};
    unsigned edgeCount{};
    struct ShadowContour {Point left,right,nose;float strength,lower;};
    std::array<ShadowContour,maxFaces> shadows{};
    unsigned shadowCount{};
    std::vector<VisibleCheek> cheeks{};
    bool partialPair{};
    bool profileEdge(const Face& f,bool requireTip=false) const {
        auto same=[](Point a,Point b){return a.x==b.x && a.y==b.y;};
        for (unsigned i=0;i<edgeCount;++i) {
            const auto& e=edges[i];
            if ((!requireTip || e.tip) && same(e.left,f.leftEye) && same(e.right,f.rightEye) && same(e.nose,f.nose)) return true;
        }
        return false;
    }
};
float faceWarpScale(float eyeSpan);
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
