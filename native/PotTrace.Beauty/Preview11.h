#pragma once
#include <chrono>
#include "PreviewOverlay.h"
#include "Quad11.h"
#include "Basic11.h"
#include "Face11.h"
#include "Thumbnail11.h"
#include "Overlay11.h"
#include "Tint11.h"

namespace pottrace::beauty::preview {
// Per swap chain. Never retain a buffer/view owned by DXGI beyond Present.
// Record on a private context and restore the player's immediate-context state.
struct __declspec(uuid("488A49C1-F60C-45E6-ABB2-913821A736DE")) Preview11 {
    unsigned w{},h{},tw{},th{};
    DXGI_FORMAT format{};
    ComPtr<ID3D11DeviceContext> commands;
    ComPtr<ID3D11Texture2D> source,regions,tiny,read;
    ComPtr<ID3D11ShaderResourceView> image,mask;
    ComPtr<ID3D11RenderTargetView> thumbnailTarget;
    ComPtr<ID3D11SamplerState> linear;
    ComPtr<ID3D11VertexShader> quad,overlay;
    ComPtr<ID3D11PixelShader> thumbnail,basic,face,tint;
    ComPtr<ID3D11Buffer> constants,vertices,indices;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11BlendState> blend;
    ReadbackRecovery recovery;
    bool draining{};

    static bool supports(const D3D11_TEXTURE2D_DESC& d,RECT r) {
        return (d.Format==DXGI_FORMAT_B8G8R8A8_UNORM || d.Format==DXGI_FORMAT_R8G8B8A8_UNORM) &&
            d.SampleDesc.Count==1 && d.ArraySize==1 && d.MipLevels==1 &&
            (d.BindFlags&D3D11_BIND_RENDER_TARGET) && !(d.MiscFlags&D3D11_RESOURCE_MISC_RESTRICTED_CONTENT) &&
            r.left>=0 && r.top>=0 && r.right<=LONG(d.Width) && r.bottom<=LONG(d.Height) &&
            r.right-r.left>=160 && r.bottom-r.top>=90;
    }

    bool prepare(ID3D11Device* d,ID3D11Texture2D* back,RECT r,unsigned extent=edge) {
        if (!d || !back || d->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0) return false;
        D3D11_TEXTURE2D_DESC desc{};
        back->GetDesc(&desc);
        if (!supports(desc,r)) return false;
        const unsigned width=r.right-r.left,height=r.bottom-r.top;
        if (blend && format==desc.Format && width==w && height==h && std::max(tw,th)==extent) return true;
        *this={};
        w=width; h=height; format=desc.Format;
        tw=w*extent/std::max(w,h); th=h*extent/std::max(w,h);
        if (!validSize(tw,th) || FAILED(d->CreateDeferredContext(0,&commands))) return false;
        D3D11_TEXTURE2D_DESC tex{w,h,1,1,format,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
        if (FAILED(d->CreateTexture2D(&tex,nullptr,&source)) ||
            FAILED(d->CreateShaderResourceView(source.Get(),nullptr,&image))) return false;
        tex.Width=tw; tex.Height=th;
        tex.Format=DXGI_FORMAT_B8G8R8A8_UNORM; // same packed region channels as D3D9
        if (FAILED(d->CreateTexture2D(&tex,nullptr,&regions)) ||
            FAILED(d->CreateShaderResourceView(regions.Get(),nullptr,&mask))) return false;
        tex.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        tex.BindFlags=D3D11_BIND_RENDER_TARGET;
        if (FAILED(d->CreateTexture2D(&tex,nullptr,&tiny)) ||
            FAILED(d->CreateRenderTargetView(tiny.Get(),nullptr,&thumbnailTarget))) return false;
        tex.Usage=D3D11_USAGE_STAGING; tex.BindFlags=0; tex.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if (FAILED(d->CreateTexture2D(&tex,nullptr,&read)) ||
            FAILED(d->CreateVertexShader(Quad11,sizeof Quad11,nullptr,&quad)) ||
            FAILED(d->CreateVertexShader(Overlay11,sizeof Overlay11,nullptr,&overlay)) ||
            FAILED(d->CreatePixelShader(Basic11,sizeof Basic11,nullptr,&basic)) ||
            FAILED(d->CreatePixelShader(Face11,sizeof Face11,nullptr,&face)) ||
            FAILED(d->CreatePixelShader(Thumbnail11,sizeof Thumbnail11,nullptr,&thumbnail)) ||
            FAILED(d->CreatePixelShader(Tint11,sizeof Tint11,nullptr,&tint))) return false;
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.ComparisonFunc=D3D11_COMPARISON_NEVER;
        if (FAILED(d->CreateSamplerState(&sampler,&linear))) return false;
        D3D11_BUFFER_DESC buf{48,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
        if (FAILED(d->CreateBuffer(&buf,nullptr,&constants))) return false;
        buf={UINT(meshPoints*sizeof(Vertex)),D3D11_USAGE_DYNAMIC,D3D11_BIND_VERTEX_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
        if (FAILED(d->CreateBuffer(&buf,nullptr,&vertices))) return false;
        buf={sizeof(faceEdges),D3D11_USAGE_IMMUTABLE,D3D11_BIND_INDEX_BUFFER,0,0,0};
        D3D11_SUBRESOURCE_DATA data{faceEdges,0,0};
        if (FAILED(d->CreateBuffer(&buf,&data,&indices))) return false;
        D3D11_INPUT_ELEMENT_DESC fields[]={
            {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,offsetof(Vertex,color),D3D11_INPUT_PER_VERTEX_DATA,0}};
        if (FAILED(d->CreateInputLayout(fields,2,Overlay11,sizeof Overlay11,&layout))) return false;
        D3D11_BLEND_DESC alpha{};
        alpha.RenderTarget[0]={TRUE,D3D11_BLEND_SRC_ALPHA,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,
            D3D11_BLEND_ONE,D3D11_BLEND_ZERO,D3D11_BLEND_OP_ADD,7};
        return SUCCEEDED(d->CreateBlendState(&alpha,&blend));
    }

    bool submit(ID3D11DeviceContext* ctx) {
        ComPtr<ID3D11CommandList> list;
        if (FAILED(commands->FinishCommandList(FALSE,&list))) { *this={}; return false; }
        ctx->ExecuteCommandList(list.Get(),TRUE);
        return true;
    }
    void copy(ID3D11Texture2D* back,RECT r) {
        D3D11_BOX box{UINT(r.left),UINT(r.top),0,UINT(r.right),UINT(r.bottom),1};
        commands->CopySubresourceRegion(source.Get(),0,0,0,0,back,0,&box);
    }
    void pass(ID3D11RenderTargetView* target,D3D11_VIEWPORT viewport,ID3D11PixelShader* shader) {
        commands->RSSetViewports(1,&viewport);
        commands->OMSetRenderTargets(1,&target,nullptr);
        commands->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->VSSetShader(quad.Get(),nullptr,0);
        commands->PSSetShader(shader,nullptr,0);
        commands->PSSetShaderResources(0,1,image.GetAddressOf());
        commands->PSSetSamplers(0,1,linear.GetAddressOf());
        commands->Draw(3,0);
    }
    static Status readStatus(HRESULT hr,bool expired) {
        if (hr==DXGI_ERROR_WAS_STILL_DRAWING) return expired?Late:Waiting;
        return SUCCEEDED(hr)?Rendered:DeviceError;
    }
    Status shrink(ID3D11Device* d,ID3D11Texture2D* back,RECT r,Channel& c,
                  std::chrono::milliseconds workerWait={}) {
        ComPtr<ID3D11DeviceContext> ctx;
        d->GetImmediateContext(&ctx);
        copy(back,r);
        pass(thumbnailTarget.Get(),{0,0,float(tw),float(th),0,1},thumbnail.Get());
        commands->OMSetRenderTargets(0,nullptr,nullptr);
        commands->CopyResource(read.Get(),tiny.Get());
        if (!submit(ctx.Get())) return DeviceError;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ctx->Flush();
        // GetTickCount64 may advance by an entire scheduler tick between
        // adjacent polls, even if only microseconds actually elapsed.
        using Clock=std::chrono::steady_clock;
        const auto slice=recovery.budget(c.ticket.fps,c.ticket.segment);
        const auto liveUs=c.paused?50000:c.ticket.fps>=100?std::max(4400,slice):slice;
        draining=!workerWait.count() && !c.paused && c.ticket.fps>=45 && slice>4000;
        const auto readStart=Clock::now();
        const auto limit=readStart+(workerWait.count()>0?workerWait:std::chrono::microseconds(liveUs));
        for (;;) {
            HRESULT hr=ctx->Map(read.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
            const auto status=readStatus(hr,Clock::now()>=limit);
            if (!workerWait.count() && status!=Waiting)
                recovery.observe(status,draining && Clock::now()-readStart>
                    std::chrono::microseconds(presentationBudget(c.ticket.fps,false)*2/5));
            if (status==Rendered) break;
            if (status!=Waiting) return status;
            SwitchToThread();
        }
        unpackThumbnail(mapped,c);
        ctx->Unmap(read.Get(),0);
        return Rendered;
    }
    void unpackThumbnail(const D3D11_MAPPED_SUBRESOURCE& mapped,Channel& c) const {
        for (unsigned y=0;y<th;++y) {
            auto row=static_cast<unsigned char*>(mapped.pData)+y*mapped.RowPitch;
            auto out=&c.rgb[y*tw*3];
            for (unsigned x=0;x<tw;++x) {
                memcpy(out,row+4*x,3);
                out+=3;
            }
        }
    }
    bool draw(ID3D11Device* d,ID3D11Texture2D* back,RECT r,Channel& c,Settings s) {
        ComPtr<ID3D11RenderTargetView> target;
        if (FAILED(d->CreateRenderTargetView(back,nullptr,&target))) return false;
        ComPtr<ID3D11DeviceContext> ctx;
        d->GetImmediateContext(&ctx);
        bool skinOnly=(c.job.flags&8)!=0;
        if (skinOnly) copy(back,r); // AI path already copied this exact Present in shrink().
        else {
            commands->UpdateSubresource(regions.Get(),0,nullptr,c.regions,tw*4,0);
            commands->PSSetShaderResources(1,1,mask.GetAddressOf());
        }
        const float values[]={float(w),float(h),float(r.left),float(r.top),
            s.smooth*.01f,s.brighten*.01f,s.warmth*.02f,0,
            s.slim*.01f,s.eyes*.01f,c.jobShape.smooth*.01f,c.jobShape.white*.01f};
        commands->UpdateSubresource(constants.Get(),0,nullptr,values,0,0);
        commands->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        pass(target.Get(),{float(r.left),float(r.top),float(w),float(h),0,1},skinOnly?basic.Get():face.Get());
        // A body-only frame still needs the skin pass, with no overlay.
        if (((c.job.flags&1) && c.meshCount!=0) || (c.job.flags&bodyMeshFlag)) {
            commands->VSSetConstantBuffers(0,1,constants.GetAddressOf());
            commands->VSSetShader(overlay.Get(),nullptr,0);
            commands->PSSetShader(tint.Get(),nullptr,0);
            commands->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);
            const UINT stride=sizeof(Vertex),offset=0;
            commands->IASetInputLayout(layout.Get());
            commands->IASetVertexBuffers(0,1,vertices.GetAddressOf(),&stride,&offset);
            commands->IASetIndexBuffer(indices.Get(),DXGI_FORMAT_R16_UINT,0);
            if (!overlayGeometry([&](const Vertex* points,unsigned n,bool lines,bool indexed=true) {
                D3D11_MAPPED_SUBRESOURCE map{};
                if (FAILED(commands->Map(vertices.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))) return false;
                memcpy(map.pData,points,n*sizeof(Vertex));
                commands->Unmap(vertices.Get(),0);
                commands->IASetPrimitiveTopology(lines?D3D11_PRIMITIVE_TOPOLOGY_LINELIST:D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                if (lines && indexed) commands->DrawIndexed(UINT(std::size(faceEdges)),0,0);
                else commands->Draw(n,0);
                return true;
            },r,c,s,tw,th)) { *this={}; return false; }
        }
        return submit(ctx.Get());
    }
};
}
