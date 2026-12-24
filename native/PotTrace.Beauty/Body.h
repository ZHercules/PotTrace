#pragma once
#include "FaceRegions.h"
#include <filesystem>
#include <memory>

namespace pottrace::beauty {
struct ShapeSettings {
    int smallFace{},smallHead{},waist{},thinLeg{},legLength{},smooth{},white{};
    bool operator==(const ShapeSettings&) const = default;
    bool valid() const {
        for (int v:{smallFace,smallHead,waist,thinLeg,legLength,smooth,white})
            if (v<0 || v>100) return false;
        return true;
    }
    bool body() const { return waist || thinLeg || legLength || smooth || white; }
    bool active() const {return smallFace || smallHead || body();}
};
struct Joint {
    Point p{};
    float confidence{};
};
struct Pose {
    std::array<Joint,33> joints{};
    std::vector<float> mask;
};
struct BodyMotion {
    FrameKey key{};
    unsigned width{},height{};
    uint64_t ms{};
    std::array<Joint,33> joints{};
    std::array<unsigned char,27> colors{},localColors{};
    MotionStrength waist{},slim{},length{},skin{},head{};
    float shoulderWidth{},hipWidth{},reach{};
    float sharedRisk{};
};
class PoseModel {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    explicit PoseModel(const std::filesystem::path& folder);
    PoseModel(const std::filesystem::path& folder,int threads);
    ~PoseModel();
    Pose detect(unsigned w,unsigned h,const unsigned char* rgb);
};
// All geometry uses analysis pixels. The shader samples the original at
// output + displacement. A negative skin weight selects body-only controls.
enum class ShapeStatus : int { FaceOnly, Applied, NoPose, NoLegs };
ShapeStatus applyShape(FaceRegions& map,const ShapeSettings& settings,const std::vector<Face>& faces,
                const Pose& pose,const unsigned char* rgb,BodyMotion* motion=nullptr,MotionSample sample={});
}
