#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>

namespace pottrace::beauty {
using Microsoft::WRL::ComPtr;
struct Settings {
    int smooth, brighten, warmth;
    bool operator==(const Settings&) const = default;
    bool valid() const {
        return smooth >= 0 && smooth <= 100 && brighten >= 0 && brighten <= 100 &&
               warmth >= -50 && warmth <= 50;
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
// Single render thread on a dedicated device. The caller must verify the
// presented frame, SDR RGB conversion and target epoch before submission.
class BeautyFrame {
public:
    BeautyFrame(ID3D11Device* device, const wchar_t* shader);
    BeautyFrame(const BeautyFrame&) = delete;
    BeautyFrame& operator=(const BeautyFrame&) = delete;
    bool bind(Target target);
    bool present(Target target, uint64_t frame, ID3D11Texture2D* image, Signal signal);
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
    ComPtr<ID3D11Buffer> constants_;
    ComPtr<ID3D11Texture2D> original_, output_;
    ComPtr<ID3D11ShaderResourceView> input_;
    ComPtr<ID3D11UnorderedAccessView> destination_;
};
}
