#include "BeautyFrame.h"
#include "FaceRegions.h"
#include "ModelWorker.h"
#include <algorithm>
#include <cmath>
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
    buffer.ByteWidth = 32;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampling.MaxAnisotropy = 1;
    if (FAILED(device_->CreateSamplerState(&sampling,&linear_))) throw std::runtime_error("Sampler unavailable");
    if (FAILED(device_->CreateComputeShader(bytes->GetBufferPointer(), bytes->GetBufferSize(), nullptr, &shader_))
        || FAILED(device_->CreateBuffer(&buffer, nullptr, &constants_)))
        throw std::runtime_error("Cannot create compute resources");
    bytes.Reset();
    errors.Reset();
    if (FAILED(D3DCompileFromFile(shader,nullptr,nullptr,"thumbnail","cs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&bytes,&errors)) ||
        FAILED(device_->CreateComputeShader(bytes->GetBufferPointer(),bytes->GetBufferSize(),nullptr,&shrink_)))
        throw std::runtime_error("Cannot prepare analysis thumbnail");
}

BeautyFrame::~BeautyFrame()=default;

void BeautyFrame::releaseFrame() {
    if (models_) models_->reset();
    requested_=reading_=false;
    scaled_.Reset();
    readback_.Reset();
    thumbnail_.Reset();
    areas_.Reset();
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
    requested_=reading_=false;
    areas_.Reset();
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

void BeautyFrame::useModels(std::unique_ptr<ModelWorker> models) {
    models_=std::move(models);
    if (models_) models_->reset();
    requested_=reading_=false;
    scaled_.Reset();
    readback_.Reset();
    thumbnail_.Reset();
    areas_.Reset();
}

bool BeautyFrame::requestAnalysis() {
    if (!models_ || !original_ || requested_ || areas_) return false;
    // Read back only a reduced analysis image. The retained source never
    // leaves its GPU texture. Reuse the staging pair at a fixed resolution.
    auto scale=std::min(.5,384.0/std::max(width_,height_));
    const UINT w=static_cast<UINT>(width_*scale+.5), h=static_cast<UINT>(height_*scale+.5);
    if (w<4 || h<4) return false;
    if (!scaled_) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;
        desc.Height=h;
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> reduced,staging;
        if (FAILED(device_->CreateTexture2D(&desc,nullptr,&reduced))) return false;
        desc.Usage=D3D11_USAGE_STAGING;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        desc.BindFlags=0;
        if (FAILED(device_->CreateTexture2D(&desc,nullptr,&staging)) ||
            FAILED(device_->CreateUnorderedAccessView(reduced.Get(),nullptr,&scaled_))) return false;
        thumbnail_=std::move(reduced);
        readback_=std::move(staging);
    }
    context_->CSSetShader(shrink_.Get(),nullptr,0);
    context_->CSSetShaderResources(0,1,input_.GetAddressOf());
    context_->CSSetSamplers(0,1,linear_.GetAddressOf());
    context_->CSSetUnorderedAccessViews(0,1,scaled_.GetAddressOf(),nullptr);
    context_->Dispatch((w+7)/8,(h+7)/8,1);
    ID3D11ShaderResourceView* input=nullptr;
    ID3D11UnorderedAccessView* output=nullptr;
    ID3D11SamplerState* sampler=nullptr;
    context_->CSSetShaderResources(0,1,&input);
    context_->CSSetUnorderedAccessViews(0,1,&output,nullptr);
    context_->CSSetSamplers(0,1,&sampler);
    context_->CSSetShader(nullptr,nullptr,0);
    context_->CopyResource(readback_.Get(),thumbnail_.Get());
    context_->Flush();
    requested_=reading_=true;
    return true;
}

bool BeautyFrame::pollRegions() {
    if (areas_) return true;
    if (!original_ || !models_ || !requested_) return false;
    const FrameKey key{target_,frame_};
    if (reading_) {
        D3D11_TEXTURE2D_DESC desc{};
        readback_->GetDesc(&desc);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const auto hr=context_->Map(readback_.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
        if (hr==DXGI_ERROR_WAS_STILL_DRAWING) return false;
        if (FAILED(hr)) {reset();return false;}
        struct Unmap {
            ID3D11DeviceContext* context;
            ID3D11Resource* image;
            ~Unmap(){context->Unmap(image,0);}
        } unmap{context_.Get(),readback_.Get()};
        AnalysisInput job{key,desc.Width,desc.Height,std::vector<unsigned char>(desc.Width*desc.Height*3)};
        for (UINT y=0;y<desc.Height;++y) {
            auto row=static_cast<unsigned char*>(mapped.pData)+mapped.RowPitch*y;
            auto dest=job.rgb.data()+3*desc.Width*y;
            for (UINT x=0;x<desc.Width;++x) std::copy_n(row+4*x,3,dest+3*x);
        }
        reading_=false;
        if (!models_->submit(std::move(job))) requested_=false;
        return false;
    }
    auto result=models_->take(key);
    return result && setRegions(*result);
}

bool BeautyFrame::setRegions(const FaceRegions& map) {
    if (!original_ || map.key != FrameKey{target_,frame_} || areas_ ||
        !map.width || !map.height || map.width>640 || map.height>640 ||
        map.pixels.size()!=map.width*map.height ||
        std::abs(double(map.width)*height_/width_-map.height)>1.1) return false;
    for (auto p : map.pixels) {
        if (!(std::abs(p.skin)<=1 && std::abs(p.kind)<=1 &&
              std::abs(p.dx)<=.04f && std::abs(p.dy)<=.04f)) return false;
    }
    static_assert(sizeof(RegionPixel)==16);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = map.width;
    desc.Height = map.height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA data{map.pixels.data(),map.width*16,0};
    ComPtr<ID3D11Texture2D> region;
    return SUCCEEDED(device_->CreateTexture2D(&desc,&data,&region)) &&
        SUCCEEDED(device_->CreateShaderResourceView(region.Get(),nullptr,&areas_));
}

ID3D11Texture2D* BeautyFrame::apply(Command command) {
    if (!original_ || command.target != target_ || command.frame != frame_ || command.revision <= revision_)
        return nullptr;
    const auto [smooth, brighten, warmth, precise, body, slim, eyes] = command.settings;
    if (!command.settings.valid()) return nullptr;
    if (FAILED(device_->GetDeviceRemovedReason())) {
        reset();
        return nullptr;
    }
    revision_ = command.revision;
    if ((!smooth && !brighten && !warmth && !slim && !eyes) || (precise && !areas_))
        return original_.Get();
    const float values[]{smooth / 100.f, brighten / 100.f, warmth / 100.f, precise ? 1.f : 0.f,
        slim / 100.f, eyes / 100.f, body ? 1.f : 0.f, 0.f};
    context_->UpdateSubresource(constants_.Get(), 0, nullptr, values, 0, 0);
    context_->CSSetShader(shader_.Get(), nullptr, 0);
    context_->CSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    context_->CSSetShaderResources(0, 1, input_.GetAddressOf());
    context_->CSSetShaderResources(1, 1, areas_.GetAddressOf());
    context_->CSSetSamplers(0, 1, linear_.GetAddressOf());
    context_->CSSetUnorderedAccessViews(0, 1, destination_.GetAddressOf(), nullptr);
    context_->Dispatch((width_ + 7)/8, (height_ + 7)/8, 1);
    ID3D11ShaderResourceView* emptyInput = nullptr;
    ID3D11UnorderedAccessView* emptyOutput = nullptr;
    ID3D11Buffer* emptyBuffer = nullptr;
    context_->CSSetShaderResources(0, 1, &emptyInput);
    context_->CSSetShaderResources(1, 1, &emptyInput);
    ID3D11SamplerState* emptySampler = nullptr;
    context_->CSSetSamplers(0, 1, &emptySampler);
    context_->CSSetUnorderedAccessViews(0, 1, &emptyOutput, nullptr);
    context_->CSSetConstantBuffers(0, 1, &emptyBuffer);
    context_->CSSetShader(nullptr, nullptr, 0);
    return output_.Get();
}
}
