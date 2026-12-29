#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <memory>

namespace pottrace::beauty {
using Microsoft::WRL::ComPtr;
struct Settings {
    int smooth, brighten, warmth;
    bool precise = false, body = false;
    int slim = 0, eyes = 0;
    bool operator==(const Settings&) const = default;
    bool valid() const {
        return smooth >= -100 && smooth <= 100 && brighten >= -100 && brighten <= 100 &&
               warmth >= -100 && warmth <= 100 && slim >= -100 && slim <= 100 &&
               eyes >= -100 && eyes <= 100 && (precise || (!body && !slim && !eyes));
    }
};
struct Target {
    uint64_t instance, epoch;
    bool operator==(const Target&) const = default;
};
struct Command {
    Target target;
    uint64_t frame, revision;
    Settings settings;
};
enum class Signal { Unknown, FullRangeSdr709, Hdr };
struct FaceRegions;
class ModelWorker;
// Single render thread on a dedicated device. The caller must verify the
// presented frame, SDR RGB conversion and target epoch before submission.
class BeautyFrame {
public:
    BeautyFrame(ID3D11Device* device, const wchar_t* shader);
    ~BeautyFrame();
    BeautyFrame(const BeautyFrame&) = delete;
    BeautyFrame& operator=(const BeautyFrame&) = delete;
    bool bind(Target target);
    bool present(Target target, uint64_t frame, ID3D11Texture2D* image, Signal signal);
    bool setRegions(const FaceRegions& regions);
    // Attach/detach on the control boundary. Enqueue once per presented
    // frame, then poll without blocking or consuming any other frame's map.
    void useModels(std::unique_ptr<ModelWorker> models);
    bool requestAnalysis();
    bool pollRegions();
    // Borrowed read-only surface, valid until the next operation. Never a
    // renderer acknowledgement. nullptr means no image may be applied.
    ID3D11Texture2D* apply(Command command);
    void reset();
    bool retained() const { return original_ != nullptr; }
private:
    void releaseFrame();
    Target target_{};
    uint64_t frame_ = 0, revision_ = 0;
    UINT width_ = 0, height_ = 0;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11ComputeShader> shader_;
    ComPtr<ID3D11ComputeShader> shrink_;
    ComPtr<ID3D11Texture2D> thumbnail_, readback_;
    ComPtr<ID3D11UnorderedAccessView> scaled_;
    std::unique_ptr<ModelWorker> models_;
    bool requested_ = false, reading_ = false;
    ComPtr<ID3D11Buffer> constants_;
    ComPtr<ID3D11Texture2D> original_, output_;
    ComPtr<ID3D11ShaderResourceView> input_;
    ComPtr<ID3D11ShaderResourceView> areas_;
    ComPtr<ID3D11SamplerState> linear_;
    ComPtr<ID3D11UnorderedAccessView> destination_;
};
}
