#pragma once
#include "DecodedQueue.h"
#include "../Continuity.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <reshade.hpp>

namespace decoded {
using Microsoft::WRL::ComPtr;
inline bool matches(const D3D11_MAPPED_SUBRESOURCE& pixels,const BYTE* bytes) {
    auto src=static_cast<const BYTE*>(pixels.pData);
    for (unsigned y=0;y<height;++y)
        if (memcmp(src+y*pixels.RowPitch,bytes+y*width*4,width*4)) return false;
    return true;
}

struct Deliver {
    ComPtr<ID3D11Texture2D> staging;
    LONG last{}, generation{};
    continuity::Trace trace;
    template<typename Observer>
    void present(Queue& q,reshade::api::swapchain* chain,RECT r,Observer&& observe) {
        auto row=InterlockedIncrement(&q.count)-1;
        if (row<0 || row>=4096) return;
        auto& log=q.rows[row];
        log.at=ticks();
        log.enabled=load(q.enabled);
        log.generation=load(q.generation);
        if (!log.enabled || !log.generation) {staging.Reset();return;}
        if (generation!=log.generation) { last=0; generation=log.generation; }
        auto device=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
        auto back=reinterpret_cast<ID3D11Texture2D*>(chain->get_current_back_buffer().handle);
        if (!device || !back) return;
        D3D11_TEXTURE2D_DESC d{};
        back->GetDesc(&d);
        log.status=1;
        if (r.left<0 || r.top<0 || r.right>LONG(d.Width) || r.bottom>LONG(d.Height) ||
            r.right-r.left!=width || r.bottom-r.top!=height || d.SampleDesc.Count!=1 ||
            d.ArraySize!=1 || d.MipLevels!=1 || d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM ||
            d.MiscFlags&D3D11_RESOURCE_MISC_RESTRICTED_CONTENT) return;
        D3D11_TEXTURE2D_DESC desc{width,height,1,1,d.Format,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
        if (!staging && FAILED(device->CreateTexture2D(&desc,nullptr,&staging))) return;
        ComPtr<ID3D11DeviceContext> ctx;
        device->GetImmediateContext(&ctx);
        D3D11_BOX box{UINT(r.left),UINT(r.top),0,UINT(r.right),UINT(r.bottom),1};
        ctx->CopySubresourceRegion(staging.Get(),0,0,0,0,back,0,&box);
        D3D11_MAPPED_SUBRESOURCE pixels{};
        if (FAILED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&pixels))) return;
        Frame* hit=nullptr;
        bool ambiguous=false;
        LONG available[slots]{},count=0;
        for (auto& f:q.frames) {
            if (InterlockedCompareExchange(&f.state,Comparing,Ready)!=Ready) continue;
            if (f.generation==generation && f.command==log.enabled && f.finished<=log.at) {
                available[count++]=f.serial;
                // Full original, all bytes. No marker, timestamp, player
                // window title or inferred next index is a match criterion.
                if (matches(pixels,f.original)) {
                    if (!hit) { hit=&f; continue; }
                    ambiguous=true;
                }
            }
            InterlockedExchange(&f.state,Ready);
        }
        // The independent observer consumes the same readback when this
        // surface is already final. Its result cannot influence selection.
        if (!hit || !hit->changed) observe(pixels);
        ctx->Unmap(staging.Get(),0);
        log.status=2;
        if (!hit) return;
        log.status=3;
        if (!ambiguous && hit->serial>=last && load(q.generation)==generation && load(q.enabled)==log.enabled) {
            log.serial=last=hit->serial;
            InterlockedExchange(&q.presented,last);
            log.finished=hit->finished;
            log.pts=hit->pts;
            log.changed=hit->changed;
            // Count only consecutive successors ready before this Present.
            for (LONG next=last+1;next<=last+LONG(slots);++next) {
                bool found=false;
                for (LONG i=0;i<count;++i) if (available[i]==next) found=true;
                if (!found) break;
                ++log.reserve;
            }
            log.status=4;
            q.observeReserve(log.reserve);
            if (hit->changed && load(q.enabled)==log.enabled && load(q.generation)==generation) {
                ctx->UpdateSubresource(back,0,&box,hit->adjusted,width*4,0);
                log.status=5;
                // Test-only independent readback of the whole committed result.
                ctx->CopySubresourceRegion(staging.Get(),0,0,0,0,back,0,&box);
                if (SUCCEEDED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&pixels))) {
                    if (matches(pixels,hit->adjusted)) log.status=6;
                    observe(pixels);
                    ctx->Unmap(staging.Get(),0);
                }
            }
        }
        if (log.status==6 || log.status==4)
            trace.observe(generation,log.serial,hit->original,log.status==6?hit->adjusted:hit->original,true,
                          hit->future,hit->stabilized,hit->symmetric!=0);
        InterlockedExchange(&hit->state,Ready);
    }
};
}
