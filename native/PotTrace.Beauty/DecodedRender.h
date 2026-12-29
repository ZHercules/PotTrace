#pragma once
#include "Preview11.h"
#include "Unpack11.h"
#include "PackDelta11.h"
#include <span>
#include <vector>

namespace pottrace::beauty::prerender {
// An isolated device for the portable player-filter probe. No swap-chain
// references, player contexts or file access. All calls on one worker.
struct DecodedRender {
    preview::Preview11 effect;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> input,back,packed,read;
    ComPtr<ID3D11ShaderResourceView> planes,adjusted;
    ComPtr<ID3D11RenderTargetView> target,output;
    ComPtr<ID3D11PixelShader> unpack,convert;
    ComPtr<ID3D11Buffer> conversion;
    RECT rect{};
    unsigned w{},h{};
    bool prepared=false,canRepeat=false;
    bool initialize(unsigned width,unsigned height,D3D_DRIVER_TYPE driver=D3D_DRIVER_TYPE_HARDWARE,
                    int matrix=1,bool full=false) {
        if (width<160 || height<90 || (width|height)&1 || width>4096 || height>2160) return false;
        prepared=canRepeat=false;
        w=width; h=height; rect={0,0,LONG(w),LONG(h)};
        if (FAILED(D3D11CreateDevice(nullptr,driver,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)))
            return false;
        if (matrix!=1 && matrix!=5 && matrix!=6) return false;
        const float color[]={matrix==1?.2126f:.299f,matrix==1?.0722f:.114f,
            full?255.f:219.f,full?255.f:224.f};
        D3D11_BUFFER_DESC desc{16,D3D11_USAGE_IMMUTABLE,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
        D3D11_SUBRESOURCE_DATA init{color,0,0};
        if (FAILED(device->CreateBuffer(&desc,&init,&conversion))) return false;
        D3D11_TEXTURE2D_DESC tex{w,h,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,
            D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,0};
        if (FAILED(device->CreateTexture2D(&tex,nullptr,&back)) ||
            FAILED(device->CreateRenderTargetView(back.Get(),nullptr,&target)) ||
            FAILED(device->CreateShaderResourceView(back.Get(),nullptr,&adjusted)) ||
            !effect.prepare(device.Get(),back.Get(),rect)) return false;
        tex.Height=h+h/2;
        tex.Format=DXGI_FORMAT_R8_UNORM;
        tex.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&tex,nullptr,&input)) ||
            FAILED(device->CreateShaderResourceView(input.Get(),nullptr,&planes))) return false;
        tex.BindFlags=D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&tex,nullptr,&packed)) ||
            FAILED(device->CreateRenderTargetView(packed.Get(),nullptr,&output))) return false;
        tex.BindFlags=0; tex.Usage=D3D11_USAGE_STAGING; tex.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(device->CreateTexture2D(&tex,nullptr,&read)) &&
            SUCCEEDED(device->CreatePixelShader(Unpack11,sizeof Unpack11,nullptr,&unpack)) &&
            SUCCEEDED(device->CreatePixelShader(PackDelta11,sizeof PackDelta11,nullptr,&convert));
    }
    void pass(bool encode) {
        D3D11_VIEWPORT view{0,0,float(w),float(encode?h+h/2:h),0,1};
        context->RSSetViewports(1,&view);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(effect.quad.Get(),nullptr,0);
        context->PSSetConstantBuffers(0,1,conversion.GetAddressOf());
        context->PSSetShader(encode?convert.Get():unpack.Get(),nullptr,0);
        context->OMSetRenderTargets(1,encode?output.GetAddressOf():target.GetAddressOf(),nullptr);
        ID3D11ShaderResourceView* sources[]={planes.Get(),effect.image.Get(),adjusted.Get()};
        context->PSSetShaderResources(0,encode?3:1,sources);
        context->Draw(3,0);
        context->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* empty[3]{};
        context->PSSetShaderResources(0,3,empty);
    }
    bool prepare(std::span<const uint8_t> bytes,preview::Channel& c,std::chrono::milliseconds workerWait={}) {
        prepared=canRepeat=false;
        if (!input || !effect.blend || bytes.size()!=w*h*3/2) return false;
        context->UpdateSubresource(input.Get(),0,nullptr,bytes.data(),w,0);
        pass(false);
        if (effect.shrink(device.Get(),back.Get(),rect,c,workerWait)!=preview::Rendered) return false;
        c.width=effect.tw; c.height=effect.th;
        prepared=true;
        return true;
    }
    // Only after byte equality of all three planes within the same committed
    // sequence. The immutable input, effect.source and its thumbnail are
    // untouched by finish(). The processed back buffer is never an input.
    bool prepareIdentical(preview::Channel& c,unsigned extent) {
        if(!canRepeat || c.job.flags || !effect.blend || std::max(effect.tw,effect.th)!=extent)return false;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(context->Map(effect.read.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped)))return false;
        effect.unpackThumbnail(mapped,c);
        context->Unmap(effect.read.Get(),0);
        c.width=effect.tw;c.height=effect.th;
        prepared=true;
        canRepeat=false;
        return true;
    }
    bool finish(preview::Channel& c,Settings settings,std::vector<uint8_t>& result, std::chrono::milliseconds budget=std::chrono::milliseconds(10),
                const preview::MakeupFrame* paint=nullptr) {
        if (!prepared) return false;
        prepared=false;
        if (!effect.draw(device.Get(),back.Get(),rect,c,settings,paint)) return false;
        pass(true);
        context->CopyResource(read.Get(),packed.Get());
        context->Flush();
        // Map success proves the complete output is CPU-readable. Never
        // count a pending copy as a frame in reserve.
        using Clock=std::chrono::steady_clock;
        const auto deadline=Clock::now()+budget;
        result.resize(w*h*3/2);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        for (;;) {
            auto hr=context->Map(read.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
            if (SUCCEEDED(hr)) break;
            if (hr!=DXGI_ERROR_WAS_STILL_DRAWING || Clock::now()>=deadline) return false;
            SwitchToThread();
        }
        for (unsigned y=0;y<h+h/2;++y)
            memcpy(result.data()+y*w,static_cast<const uint8_t*>(mapped.pData)+y*mapped.RowPitch,w);
        context->Unmap(read.Get(),0);
        canRepeat=!c.job.flags;
        return true;
    }
};
}
