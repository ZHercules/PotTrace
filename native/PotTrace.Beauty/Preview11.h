#pragma once
#include <chrono>
#include "PreviewOverlay.h"
#include "LiveContour.h"
#include "MakeupProtocol.h"
#include "Quad11.h"
#include "Basic11.h"
#include "Face11.h"
#include "Makeup11.h"
#include "Thumbnail11.h"
#include "Portrait11.h"
#include "Overlay11.h"
#include "Tint11.h"

namespace pottrace::beauty::preview {
// Optional resources for the layered SDR pass. Keep the player's original
// input, displacement, skin and classic pigment bindings at t0, t1 and b0.
struct MakeupPass11 {
    struct Material {
        float texture,soften,suppress,gloss;
        float width,pearl,glitter,metal;
    };
    struct Layer {
        float red,green,blue,amount;
        float strength;
        unsigned style,flags,pad;
        Material finish;
    };
    struct Tile {
        float left,top,right,bottom;
        float width,height,scaleX,scaleY;
    };
    struct Constants {
        Layer layers[6];
        float second[3];
        unsigned slices;
        Tile lips[4],faces[4];
        float left,top,right,bottom;
    };
    static_assert(sizeof(Layer)==64 && sizeof(Tile)==32 && sizeof(Constants)==672);
    static Layer layer(unsigned id,const MakeupLayer& l) {
        // Shared recipes, indexed in each part's UI order. New finishes
        // only affect the selected constants, never the spatial masks.
        constexpr Material matte {1.f,.02f,.85f,0,0,0,0,0};
        constexpr Material mist  {.48f,.36f,.78f,0,0,0,0,0};
        constexpr Material velvet{.76f,.14f,.43f,.025f,.68f,0,0,0};
        constexpr Material satin {.89f,.06f,.14f,.075f,.74f,0,0,0};
        constexpr Material cream {.42f,.36f,.08f,.145f,.69f,0,0,0};
        constexpr Material wet   {.82f,.08f,.02f,.26f,.43f,0,0,0};
        constexpr Material mirror{1.f,0,0,.45f,.23f,0,0,0};
        constexpr Material pearl {.82f,.08f,.10f,.068f,.63f,1,0,0};
        constexpr Material glitter{1.f,0,0,.04f,.47f,0,1,0};
        constexpr Material metal {.95f,.04f,.28f,.32f,.53f,0,0,1};
        constexpr Material skin  {.96f,.03f,.09f,.012f,.7f,0,0,0};
        constexpr Material glow  {.68f,.18f,.03f,.18f,.62f,0,0,0};
        constexpr Material shadow{.94f,.04f,.38f,0,0,0,0,0};
        static constexpr Material recipes[6][10]={
            {matte,mist,velvet,satin,cream,wet,mirror,pearl,glitter,metal},
            {skin,matte,mist,velvet,satin,wet,cream,glow,mirror,pearl},
            {mist,velvet,wet,pearl},
            {matte,satin,pearl,glitter,metal},
            {satin,pearl,wet,mirror},
            {mist,shadow}
        };
        return {float(l.color>>16)/255.f,float((l.color>>8)&255)/255.f,float(l.color&255)/255.f,
                l.amount*.01f,l.strength*.01f,l.style,l.flags,0,recipes[id][l.finish]};
    }
    struct Plane {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        unsigned capacity{};
        bool reserve(ID3D11Device* d,unsigned slices,unsigned height) {
            if (capacity>=slices) return true;
            D3D11_TEXTURE2D_DESC desc{256,height,1,slices,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
                                      D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format=desc.Format;
            srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            srv.Texture2DArray={0,1,0,slices};
            Plane next;
            if (FAILED(d->CreateTexture2D(&desc,nullptr,&next.texture)) ||
                FAILED(d->CreateShaderResourceView(next.texture.Get(),&srv,&next.view))) return false;
            next.capacity=slices;
            *this=std::move(next);
            return true;
        }
        void upload(ID3D11DeviceContext* commands,unsigned slice,const MakeupTile& t,const uint32_t* pixels) {
            D3D11_BOX box{0,0,0,t.width,t.height,1};
            commands->UpdateSubresource(texture.Get(),slice,&box,pixels+t.offset,t.width*4,0);
        }
    } lip,face,detail;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11PixelShader> shader;

    bool bind(ID3D11Device* d,ID3D11DeviceContext* commands,const MakeupFrame& frame) {
        if (frame.empty() || !frame.valid()) return false;
        Constants data{};
        for (unsigned i=0;i<6;++i) data.layers[i]=layer(i,frame.look.layers[i]);
        const auto second=frame.look.layers[0].second;
        for (unsigned i=0;i<3;++i) data.second[i]=float((second>>(16-8*i))&255)/255.f;
        data.left=data.top=1;
        auto describe=[&](Tile* tiles,const MakeupTile* source) {
            unsigned count=0;
            for (unsigned i=0;i<4;++i) {
                const auto& t=source[i];
                if (!t.width) continue;
                tiles[i]={t.left,t.top,t.right,t.bottom,float(t.width),float(t.height),
                          t.width/(t.right-t.left),t.height/(t.bottom-t.top)};
                data.left=std::min(data.left,t.left);
                data.top=std::min(data.top,t.top);
                data.right=std::max(data.right,t.right);
                data.bottom=std::max(data.bottom,t.bottom);
                count=i+1;
            }
            return count;
        };
        const auto active=frame.look.mask();
        const auto lips=(active&1)?describe(data.lips,frame.lips):0u;
        const auto faces=(active&~1u)?describe(data.faces,frame.face):0u;
        data.slices=std::max(lips,faces);
        if (!data.slices) return false;
        const D3D11_BUFFER_DESC buffer{sizeof(data),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
        if ((!shader && FAILED(d->CreatePixelShader(Makeup11,sizeof Makeup11,nullptr,&shader))) ||
            (!constants && FAILED(d->CreateBuffer(&buffer,nullptr,&constants))) ||
            !lip.reserve(d,lips,128) || !face.reserve(d,faces,256) || !detail.reserve(d,faces,256)) return false;
        const auto* pixels=frame.pixels.data();
        for (unsigned i=0;i<lips;++i)
            if (frame.lips[i].width) lip.upload(commands,i,frame.lips[i],pixels);
        for (unsigned i=0;i<faces;++i) {
            const auto& t=frame.face[i];
            if (!t.width) continue;
            face.upload(commands,i,t,pixels);
            detail.upload(commands,i,t,pixels+t.width*t.height);
        }
        commands->UpdateSubresource(constants.Get(),0,nullptr,&data,0,0);
        commands->PSSetConstantBuffers(1,1,constants.GetAddressOf());
        ID3D11ShaderResourceView* views[]={lips?lip.view.Get():nullptr,
            faces?face.view.Get():nullptr,faces?detail.view.Get():nullptr};
        commands->PSSetShaderResources(2,3,views);
        return true;
    }
};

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
    ComPtr<ID3D11PixelShader> thumbnail,basic,face,tint,portrait;
    ComPtr<ID3D11Buffer> constants,vertices,indices;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11BlendState> blend;
    MakeupPass11 makeup;
    bool makeupSkipped{};
    ReadbackRecovery recovery;
    std::unique_ptr<LiveContour> contour;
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
            FAILED(d->CreatePixelShader(Portrait11,sizeof Portrait11,nullptr,&portrait)) ||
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
        draining=!workerWait.count() && !c.paused && c.ticket.fps>=45 && slice==8500;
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
    bool grade(ID3D11Device* d,ID3D11Texture2D* back,RECT r,PortraitLight light) {
        if (!light.valid()) return false;
        if (!light.enabled()) return true;
        if (!prepare(d,back,r,blend?std::max(tw,th):edge)) return false;
        ComPtr<ID3D11RenderTargetView> target;
        if (FAILED(d->CreateRenderTargetView(back,nullptr,&target))) return false;
        ComPtr<ID3D11DeviceContext> ctx;
        d->GetImmediateContext(&ctx);
        copy(back,r);
        const float values[12]={float(w),float(h),float(r.left),float(r.top),
            light.fill*.01f,light.temperature*.01f,light.diffusion*.01f};
        commands->UpdateSubresource(constants.Get(),0,nullptr,values,0,0);
        commands->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        pass(target.Get(),{float(r.left),float(r.top),float(w),float(h),0,1},portrait.Get());
        return submit(ctx.Get());
    }
    bool draw(ID3D11Device* d,ID3D11Texture2D* back,RECT r,Channel& c,Settings s,
              const MakeupFrame* paint=nullptr) {
        return drawRegions(d,back,r,c.regions,c.jobShape,s,&c,paint);
    }
    // Recomposition reads a private result while the normal channel
    // can already contain a different decoder job. No mesh in this path.
    bool drawRegions(ID3D11Device* d,ID3D11Texture2D* back,RECT r,const uint32_t* field,
                     const ShapeSettings& shape,Settings s,Channel* overlayJob=nullptr,
                     const MakeupFrame* paint=nullptr) {
        ComPtr<ID3D11RenderTargetView> target;
        if (FAILED(d->CreateRenderTargetView(back,nullptr,&target))) return false;
        ComPtr<ID3D11DeviceContext> ctx;
        d->GetImmediateContext(&ctx);
        bool skinOnly=overlayJob && (overlayJob->job.flags&8);
        if (skinOnly || !overlayJob) copy(back,r); // AI path already copied this exact Present in shrink().
        if(!skinOnly) {
            commands->UpdateSubresource(regions.Get(),0,nullptr,field,tw*4,0);
            commands->PSSetShaderResources(1,1,mask.GetAddressOf());
        }
        const float values[]={float(w),float(h),float(r.left),float(r.top),
            s.smooth*.01f,s.brighten*.01f,s.warmth*.01f,shape.makeup()?1.f:0.f,
            s.slim*.01f,s.eyes*.01f,shape.smooth*.01f,shape.white*.01f};
        commands->UpdateSubresource(constants.Get(),0,nullptr,values,0,0);
        commands->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        auto* shader=skinOnly?basic.Get():face.Get();
        makeupSkipped=false;
        if (!skinOnly && paint) {
            if (makeup.bind(d,commands.Get(),*paint)) shader=makeup.shader.Get();
            else makeupSkipped=true;
        }
        pass(target.Get(),{float(r.left),float(r.top),float(w),float(h),0,1},shader);
        // A body-only frame still needs the skin pass, with no overlay.
        if (overlayJob && (((overlayJob->job.flags&1) && overlayJob->meshCount!=0) || (overlayJob->job.flags&bodyMeshFlag))) {
            auto& c=*overlayJob;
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
