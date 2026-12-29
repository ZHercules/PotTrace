#pragma once
#include "Retouch.h"
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

namespace pottrace::beauty {
std::vector<char> verifiedAsset(const std::filesystem::path& file,std::string_view expected);
std::filesystem::path verifiedMediaPipe(const std::filesystem::path& dir);
enum class SkinMode { Semantic, FaceOnly };
struct AnalysisInput {
    FrameKey key;
    unsigned width, height;
    std::vector<unsigned char> rgb;
    bool showMesh=false;
    Edits edits{};
    bool paused=false;
    bool observe=false;
    std::optional<MotionSample> motion{};
    bool locateOnly=false;
    bool widePortrait=false;
};
FaceRegions composePaused(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                          std::vector<Face> faces,const Edits& edits,bool adjusted=false);
// Dedicated worker, one job in flight and at most one pending thumbnail.
// Submit from a single presentation owner. Reset on discontinuities.
class ModelWorker {
public:
    explicit ModelWorker(const std::filesystem::path& folder, SkinMode mode=SkinMode::Semantic);
    ~ModelWorker();
    bool submit(AnalysisInput image);
    std::optional<FaceRegions> take(FrameKey current);
    // For the isolated inference process only. Rendering never waits here.
    std::optional<FaceRegions> waitForResult(FrameKey current, std::chrono::steady_clock::duration budget);
    bool failed() const;
    // A timed-out analysis carries no evidence, even if inference finished.
    // Call before submitting another key, including for an in-flight job.
    void discard(FrameKey key);
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
