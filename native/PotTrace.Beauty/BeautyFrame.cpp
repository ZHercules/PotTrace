#include "BeautyFrame.h"
#include <d3dcompiler.h>
#include <stdexcept>

namespace pottrace::beauty {
BeautyFrame::BeautyFrame(ID3D11Device* device, const wchar_t* shader) : device_(device) {
    if (!device || !shader || device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
        throw std::invalid_argument("D3D11 feature level 11 required");
    device_->GetImmediateContext(&context_);
    ComPtr<ID3DBlob> bytes, errors;
    if (FAILED(D3DCompileFromFile(shader, nullptr, nullptr, "main", "cs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &bytes, &errors)))
        throw std::runtime_error(errors ? static_cast<char*>(errors->GetBufferPointer()) : "Cannot load shader");
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = 16;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device_->CreateComputeShader(bytes->GetBufferPointer(), bytes->GetBufferSize(), nullptr, &shader_))
        || FAILED(device_->CreateBuffer(&buffer, nullptr, &constants_)))
        throw std::runtime_error("Cannot create compute resources");
}

void BeautyFrame::releaseFrame() {
    input_.Reset();
    destination_.Reset();
    original_.Reset();
    output_.Reset();
    width_ = height_ = 0;
}
void BeautyFrame::reset() {
    releaseFrame();
    target_ = {};
    frame_ = revision_ = 0;
}
bool BeautyFrame::bind(Target target) {
    reset();
    if (!target.instance || !target.epoch) return false;
    target_ = target;
    return true;
}

bool BeautyFrame::present(Target target, uint64_t frame, ID3D11Texture2D* image, Signal signal) {
    if (!target_.instance || target != target_ || frame <= frame_) return false;
    frame_ = frame; // Even an unusable new frame invalidates the old one.
    auto reject = [this] { releaseFrame(); return false; };
    if (signal != Signal::FullRangeSdr709 || !image ||
        image == original_.Get() || image == output_.Get()) return reject();
    D3D11_TEXTURE2D_DESC desc{};
    image->GetDesc(&desc);
    ComPtr<ID3D11Device> owner;
    image->GetDevice(&owner);
    if (owner.Get() != device_.Get() || FAILED(device_->GetDeviceRemovedReason()) ||
        desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM || desc.ArraySize != 1 ||
        desc.MipLevels != 1 || desc.SampleDesc.Count != 1 || desc.MiscFlags != 0) return reject();
    if (desc.Width != width_ || desc.Height != height_) {
        releaseFrame();
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = 0;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &original_)) ||
            FAILED(device_->CreateShaderResourceView(original_.Get(), nullptr, &input_))) return reject();
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &output_)) ||
            FAILED(device_->CreateUnorderedAccessView(output_.Get(), nullptr, &destination_))) return reject();
        width_ = desc.Width;
        height_ = desc.Height;
    }
    context_->CopyResource(original_.Get(), image);
    return true;
}

ID3D11Texture2D* BeautyFrame::apply(Command command) {
    if (!original_ || command.target != target_ || command.frame != frame_ || command.revision <= revision_)
        return nullptr;
    const auto [smooth, brighten, warmth] = command.settings;
    if (!command.settings.valid()) return nullptr;
    if (FAILED(device_->GetDeviceRemovedReason())) {
        reset();
        return nullptr;
    }
    revision_ = command.revision;
    if (!smooth && !brighten && !warmth) return original_.Get();
    const float values[]{smooth / 100.f, brighten / 100.f, warmth / 50.f, 0.f};
    context_->UpdateSubresource(constants_.Get(), 0, nullptr, values, 0, 0);
    context_->CSSetShader(shader_.Get(), nullptr, 0);
    context_->CSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    context_->CSSetShaderResources(0, 1, input_.GetAddressOf());
    context_->CSSetUnorderedAccessViews(0, 1, destination_.GetAddressOf(), nullptr);
    context_->Dispatch((width_ + 7)/8, (height_ + 7)/8, 1);
    ID3D11ShaderResourceView* emptyInput = nullptr;
    ID3D11UnorderedAccessView* emptyOutput = nullptr;
    ID3D11Buffer* emptyBuffer = nullptr;
    context_->CSSetShaderResources(0, 1, &emptyInput);
    context_->CSSetUnorderedAccessViews(0, 1, &emptyOutput, nullptr);
    context_->CSSetConstantBuffers(0, 1, &emptyBuffer);
    context_->CSSetShader(nullptr, nullptr, 0);
    return output_.Get();
}
}
