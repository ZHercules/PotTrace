// Only the bound player video swap chain is eligible for processing, inside Present.
#include "FaceMesh.h"
#include <d3d9.h>
#include <reshade.hpp>
#include "FaceShader.h"
#include "BasicShader.h"
#include "Preview11.h"
#include "Recompose.h"
#include "../PotTrace.Mpv/Surface.h"
#include "PreviewMotion.h"
#ifndef POTTRACE_MPV
#include "PotFrames.h"
#endif

using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;
namespace api=reshade::api;
#ifdef POTTRACE_LATE_DRAW
#include "LateDraw.h"
#endif
namespace {
#ifdef POTTRACE_MPV
// While withdrawing, both the command and the heartbeat are already zero.
// A negative challenge in the existing ack word is distinct from every
// active revision and from a completed withdrawal (-revision). A fresh
// mapping or a newer request must never accept a previous Present.
struct OriginalPresent {
    api::swapchain* chain{};
    HWND window{};
    LONG panel{},token{},revision{},challenge{};
    uint64_t segment{};
    bool operator==(const OriginalPresent&) const=default;
};
thread_local OriginalPresent retiring;
OriginalPresent original(api::swapchain* chain,Channel* c) {
    if(!c || c->online!=1 || c->heartbeat || c->command || c->prerender ||
       c->playerStart!=start(GetCurrentProcess()) || !c->surface || !c->panel ||
       chain->get_device()->get_api()!=api::device_api::d3d11)return {};
    const LONG challenge=InterlockedCompareExchange(&c->ack,0,0);
    const LONG revision=c->control.revision;
    if(challenge>=-(1<<27) || revision<=0 || revision>=(1<<(63-revisionShift)))return {};
    const HWND window=static_cast<HWND>(chain->get_hwnd());
    DWORD pid{};
    if(!window || window!=reinterpret_cast<HWND>(c->surface) ||
       !GetWindowThreadProcessId(window,&pid) || pid!=GetCurrentProcessId() ||
       GetAncestor(window,GA_ROOT)!=reinterpret_cast<HWND>(c->main) ||
       IsIconic(window) || !IsWindowVisible(window))return {};
    static pottrace::mpv::SurfaceLink media(false);
    const auto screen=media.view;
    const LONG token=screen?screen->bound:0;
    if(!screen || !screen->matches(token))return {};
    const auto segment=pottrace::motion::segment(false,token);
    if(!segment || c->heartbeat || c->command || !screen->matches(token))return {};
    return {chain,window,c->panel,token,revision,challenge,segment};
}
void finishOriginal(api::command_queue*,api::swapchain* chain) noexcept try {
    if(retiring.chain!=chain)return;
    const auto pending=retiring;
    retiring={};
    Link link(name(GetCurrentProcessId(),start(GetCurrentProcess())));
    if(original(chain,link.c)==pending) {
#ifdef POTTRACE_LATE_DRAW
        const auto grant=(uint64_t(DWORD(link.c->worker))<<32)|DWORD(pending.token);
        late::withdraw({pending.segment,grant,uint64_t(pending.revision)<<revisionShift});
        if(original(chain,link.c)!=pending)return;
#endif
        InterlockedCompareExchange(&link.c->ack,-pending.revision,pending.challenge);
    }
} catch(...) {retiring={};}
#endif
// Final overlay inside the same saved D3D9 state as the video pass. Never
// put lines into the analysis thumbnail or beauty sampling texture.
bool drawMeshes(IDirect3DDevice9* d,const RECT& r,Channel& c,Settings s,unsigned tw,unsigned th) {
    const LONG count=c.meshCount;
    if (count<0 || count>LONG(maxFaces)) return false;
    if (FAILED(d->SetPixelShader(nullptr)) || FAILED(d->SetTexture(0,nullptr)) ||
        FAILED(d->SetTexture(1,nullptr)) || FAILED(d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE)) ||
        FAILED(d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1)) ||
        FAILED(d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE)) ||
        FAILED(d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1)) ||
        FAILED(d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE)) ||
        FAILED(d->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE)) ||
        FAILED(d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE)) ||
        FAILED(d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA)) ||
        FAILED(d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA)) ||
        FAILED(d->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD)) ||
        FAILED(d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE,FALSE)) ||
        FAILED(d->SetRenderState(D3DRS_COLORWRITEENABLE,7)) ||
        FAILED(d->SetScissorRect(&r)) || FAILED(d->SetRenderState(D3DRS_SCISSORTESTENABLE,TRUE))) return false;
    d->SetRenderState(D3DRS_ANTIALIASEDLINEENABLE,TRUE);
    return overlayGeometry([&](const Vertex* points,unsigned n,bool lines,bool indexed=true) {
        if (!lines) return SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,n/3,points,sizeof(Vertex)));
        if (!indexed) return SUCCEEDED(d->DrawPrimitiveUP(D3DPT_LINELIST,n/2,points,sizeof(Vertex)));
        return SUCCEEDED(d->DrawIndexedPrimitiveUP(D3DPT_LINELIST,0,n,UINT(std::size(faceEdges)/2),
            faceEdges,D3DFMT_INDEX16,points,sizeof(Vertex)));
    },r,c,s,tw,th);
}

struct __declspec(uuid("7A12733B-36F1-47F8-A066-5846FA64D2D7")) Surfaces {
    unsigned w{},h{},tw{},th{};
    ComPtr<IDirect3DTexture9> source, regions;
    ComPtr<IDirect3DSurface9> original, tiny, read;
    ComPtr<IDirect3DPixelShader9> effect, basic;

    bool init(IDirect3DDevice9* d,unsigned width,unsigned height,D3DFORMAT fmt) {
        if (effect && width==w && height==h) return true;
        *this={};
        w=width; h=height;
        unsigned large=std::max(w,h);
        tw=w*edge/large; th=h*edge/large;
        return validSize(tw,th) &&
            SUCCEEDED(d->CreatePixelShader(reinterpret_cast<const DWORD*>(BasicShader),&basic)) &&
            SUCCEEDED(d->CreateTexture(w,h,1,D3DUSAGE_RENDERTARGET,fmt,D3DPOOL_DEFAULT,&source,nullptr)) &&
            SUCCEEDED(source->GetSurfaceLevel(0,&original)) &&
            SUCCEEDED(d->CreateRenderTarget(tw,th,fmt,D3DMULTISAMPLE_NONE,0,FALSE,&tiny,nullptr)) &&
            SUCCEEDED(d->CreateOffscreenPlainSurface(tw,th,fmt,D3DPOOL_SYSTEMMEM,&read,nullptr)) &&
            SUCCEEDED(d->CreateTexture(tw,th,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&regions,nullptr)) &&
            SUCCEEDED(d->CreatePixelShader(reinterpret_cast<const DWORD*>(FaceShader),&effect));
    }
    bool shrink(IDirect3DDevice9* d, IDirect3DSurface9* back,const RECT& r,Channel& c) {
        if (FAILED(d->StretchRect(back,&r,tiny.Get(),nullptr,D3DTEXF_LINEAR)) ||
            FAILED(d->GetRenderTargetData(tiny.Get(),read.Get()))) return false;
        D3DLOCKED_RECT map{};
        if (FAILED(read->LockRect(&map,nullptr,D3DLOCK_READONLY))) return false;
        for (unsigned y=0;y<th;++y) {
            auto row=static_cast<unsigned char*>(map.pBits)+y*map.Pitch;
            auto out=&c.rgb[y*tw*3];
            for (unsigned x=0;x<tw;++x) {
                *out++=row[x*4+2]; *out++=row[x*4+1]; *out++=row[x*4];
            }
        }
        return SUCCEEDED(read->UnlockRect());
    }
    bool draw(IDirect3DDevice9* d,IDirect3DSurface9* back,const RECT& r,Channel& c,Settings s) {
        const bool skinOnly=(c.job.flags&8)!=0;
        D3DLOCKED_RECT map{};
        if (!skinOnly && FAILED(regions->LockRect(0,&map,nullptr,D3DLOCK_DISCARD))) return false;
        if (!skinOnly) for (unsigned y=0;y<th;++y)
            memcpy(static_cast<char*>(map.pBits)+y*map.Pitch,&c.regions[y*tw],tw*4);
        if ((!skinOnly && FAILED(regions->UnlockRect(0))) || FAILED(d->StretchRect(back,&r,original.Get(),nullptr,D3DTEXF_NONE))) return false;
        ComPtr<IDirect3DStateBlock9> saved;
        ComPtr<IDirect3DSurface9> old,depth;
        if (FAILED(d->CreateStateBlock(D3DSBT_ALL,&saved)) || FAILED(d->GetRenderTarget(0,&old))) return false;
        d->GetDepthStencilSurface(&depth);
        struct Restore {
            IDirect3DDevice9* d;
            IDirect3DStateBlock9* saved;
            IDirect3DSurface9 *old,*depth;
            ~Restore(){d->SetRenderTarget(0,old);d->SetDepthStencilSurface(depth);saved->Apply();}
        } restore{d,saved.Get(),old.Get(),depth.Get()};
        D3DVIEWPORT9 view{DWORD(r.left),DWORD(r.top),w,h,0,1};
        const float values[]={float(w),float(h),0,0,s.smooth*.01f,s.brighten*.01f,s.warmth*.01f,c.jobShape.makeup()?1.f:0.f,
                              s.slim*.01f,s.eyes*.01f,c.jobShape.smooth*.01f,c.jobShape.white*.01f};
        if (FAILED(d->SetDepthStencilSurface(nullptr)) || FAILED(d->SetRenderTarget(0,back)) ||
            FAILED(d->SetViewport(&view)) || FAILED(d->SetVertexShader(nullptr)) ||
            FAILED(d->SetFVF(D3DFVF_XYZRHW|D3DFVF_TEX1)) || FAILED(d->SetPixelShader(skinOnly?basic.Get():effect.Get())) ||
            FAILED(d->SetPixelShaderConstantF(0,values,3)) ||
            FAILED(d->SetTexture(0,source.Get())) || FAILED(d->SetTexture(1,regions.Get()))) return false;
        for (auto option:{D3DRS_ZENABLE,D3DRS_FOGENABLE,D3DRS_ALPHABLENDENABLE,D3DRS_ALPHATESTENABLE,
                          D3DRS_STENCILENABLE,D3DRS_SCISSORTESTENABLE,D3DRS_SRGBWRITEENABLE})
            if (FAILED(d->SetRenderState(option,FALSE))) return false;
        d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
        d->SetRenderState(D3DRS_COLORWRITEENABLE,15);
        for (unsigned i=0;i<2;++i) {
            d->SetSamplerState(i,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
            d->SetSamplerState(i,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
            d->SetSamplerState(i,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
            d->SetSamplerState(i,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
            d->SetSamplerState(i,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
            d->SetSamplerState(i,D3DSAMP_SRGBTEXTURE,FALSE);
        }
        const float l=r.left-.5f,t=r.top-.5f,a=r.right-.5f,b=r.bottom-.5f;
        const float quad[][6]={{l,t,0,1,0,0},{a,t,0,1,1,0},{l,b,0,1,0,1},{a,b,0,1,1,1}};
        if (s!=Settings{0,0,0,true} &&
            FAILED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(quad[0])))) return false;
        return !(c.job.flags&(1|bodyMeshFlag)) || drawMeshes(d,r,c,s,tw,th);
    }
};
// A regular millisecond timeout can round up to a full scheduler tick.
// A high-resolution one-shot timer yields the CPU to the detection workers.
bool waitShort(HANDLE reply,std::chrono::steady_clock::duration left) {
    static thread_local Handle timer(CreateWaitableTimerExW(nullptr,nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE));
    LARGE_INTEGER due{};
    due.QuadPart=-std::max<int64_t>(1,std::chrono::duration_cast<std::chrono::nanoseconds>(left).count()/100);
    if (timer.h && SetWaitableTimer(timer.h,&due,0,nullptr,nullptr,FALSE)) {
        if (!reply) {
            const bool signalled=WaitForSingleObject(timer.h,35)==WAIT_OBJECT_0;
            CancelWaitableTimer(timer.h);
            return signalled;
        }
        HANDLE events[]={reply,timer.h};
        const auto r=WaitForMultipleObjects(2,events,FALSE,35);
        CancelWaitableTimer(timer.h);
        return r==WAIT_OBJECT_0;
    }
    if (!reply) return false;
    const auto deadline=std::chrono::steady_clock::now()+left;
    do {
        if (WaitForSingleObject(reply,0)==WAIT_OBJECT_0) return true;
        SwitchToThread();
    } while (std::chrono::steady_clock::now()<deadline);
    return false;
}

template<class GPU>
Status process(api::swapchain* chain,const api::rect* src,const api::rect* dest,GPU& gpu,Link& link,LONG64 cmd,
               Settings settings,const pottrace::mpv::Surface& surface,LONG token,bool fromLive,bool resumeFast,int allowance,LiveAllowance& liveAllowance) {
    auto& c=*link.c;
    using Timer=std::chrono::steady_clock;
    const auto begin=Timer::now();
#ifndef POTTRACE_MPV
    if constexpr(std::is_same_v<GPU,Preview11>) {
        if(fromLive && c.state==Busy && c.ticket.segment>0 && c.ticket.fps>=55 && c.ticket.fps<=60)
            waitForFit(c,link.reply.h,c.frame,2);
    }
#endif
    if (InterlockedCompareExchange(&c.state,Busy,Busy)==Busy) return Late;
    if (!link.freeze(cmd)) return Late;
    const bool paint=link.makeup.enabled(c.job.revision);
#ifdef POTTRACE_MPV
    constexpr bool potPlayer=false;
#else
    constexpr bool potPlayer=true;
#endif
    const auto segment=pottrace::motion::segment(potPlayer,token);
    if (!c.jobShape.valid()) return Unavailable;
    if (c.job.edits.count || c.jobShape.active()) {
        c.job.edits.slim=settings.slim;
        c.job.edits.eyes=settings.eyes;
        settings.slim=settings.eyes=100;
    }
    // The back buffer and shader pass stay at the source resolution.
    // Under short deadlines shrink the analysis grid only. Manual
    // correction and the distant-head detector keep their full grid.
    constexpr bool dx11=std::is_same_v<GPU,Preview11>;
    using Device=std::conditional_t<dx11,ID3D11Device,IDirect3DDevice9>;
    using Back=std::conditional_t<dx11,ID3D11Texture2D,IDirect3DSurface9>;
    auto device=reinterpret_cast<Device*>(chain->get_device()->get_native());
    auto back=reinterpret_cast<Back*>(chain->get_current_back_buffer().handle);
    if (!device || !back) return Unsupported;
    RECT rect{};
    if (src) rect={src->left,src->top,src->right,src->bottom};
    if constexpr(dx11) {
#ifdef POTTRACE_MPV
        // gpu-next presents the entire swapchain. The HWND can already be
        // larger than this buffer while a resize is in flight.
        if (chain->get_color_space()!=api::color_space::srgb) return Unsupported;
        D3D11_TEXTURE2D_DESC desc{};
        back->GetDesc(&desc);
        rect={0,0,LONG(desc.Width),LONG(desc.Height)};
#else
        // PotPlayer uses a monitor-sized buffer and renders to its top left.
        // DXGI may supply no source/destination rectangle on windowed Present.
        if (chain->get_color_space()!=api::color_space::srgb ||
            (!src && !GetClientRect(static_cast<HWND>(chain->get_hwnd()),&rect))) return Unsupported;
        // A 1:1 pre-render cannot fit this output, even when no decoder pin
        // was negotiated. Do not infer a codec failure from a missing feed.
        if(c.prerender==1 && !c.paused && rect.right>rect.left && rect.bottom>rect.top &&
           !potqueue::supportedSize(rect.right-rect.left,rect.bottom-rect.top))
            c.buffer.unsupported(cmd);
#endif
        const bool fastBody=!paint && c.ticket.fps>=100 && c.jobShape.body() && !(cmd&meshFlag) &&
            !c.paused && canTrackBetweenDetections(false,c.job.edits,c.jobShape);
        unsigned extent=fastBody?256:faceExtent(c.ticket.fps,(cmd&meshFlag)!=0,c.job.edits,c.jobShape,
                                               rect.right-rect.left,rect.bottom-rect.top);
        if constexpr(potPlayer) {
            if (!paint && !fastBody && !(cmd&meshFlag) && !c.job.edits.target && !c.job.edits.count && !c.job.compare &&
                bodyGeometryOnly(cmd&(meshFlag-1),c.jobShape))
                extent=bodyExtent(c.ticket.fps,rect.right-rect.left,rect.bottom-rect.top);
        }
        if (!gpu.prepare(device,back,rect,extent)) return Unsupported;
    } else {
        D3DSURFACE_DESC desc{};
        if (FAILED(back->GetDesc(&desc)) ||
            (desc.Format!=D3DFMT_X8R8G8B8 && desc.Format!=D3DFMT_A8R8G8B8)) return Unsupported;
        if (!src) rect={0,0,LONG(desc.Width),LONG(desc.Height)};
        if (rect.left<0 || rect.top<0 || rect.right>LONG(desc.Width) || rect.bottom>LONG(desc.Height) ||
            rect.right-rect.left<160 || rect.bottom-rect.top<90) return Unsupported;
        if (!gpu.init(device,rect.right-rect.left,rect.bottom-rect.top,desc.Format)) return DeviceError;
    }
    if (c.job.flags==8) {
        if (c.command!=cmd || c.online!=1 || c.jobShape.active() || settings.slim || settings.eyes || !surface.matches(token)) return Late;
        return gpu.draw(device,back,rect,c,settings)?Rendered:DeviceError;
    }
    const bool firstPortrait=potPlayer && dx11 && !c.ticket.segment && !c.paused && !c.job.compare &&
        !c.meshRequested && !c.job.edits.count && !c.job.edits.target && !c.jobShape.manual() &&
        c.ticket.fps>=55 && c.ticket.fps<=65;
    const bool resumeLive=c.ticket.segment<0 && !c.prerender && !c.paused;
    if constexpr(dx11) {
        c.ticket.segment=LONG64(segment);
        // The decoded worker can be initializing a video processor on
        // this adapter. Let the last live thumbnail finish its own copy.
        const bool switching=fromLive && c.ticket.fps>=45 && c.ticket.fps<=65;
        auto status=gpu.shrink(device,back,rect,c,std::chrono::milliseconds((switching || firstPortrait)?12:0));
        if (status!=Rendered) return status;
    } else if (!gpu.shrink(device,back,rect,c)) return DeviceError;
    c.width=gpu.tw; c.height=gpu.th;
    c.meshRequested=(cmd&meshFlag) && ((c.job.flags&5) || c.job.edits.target);
    LONG frame=c.frame==LONG_MAX?1:c.frame+1;
    c.ticket.view=c.views;
    c.ticket.segment=LONG64(segment);
    c.ticket.look=cmd&(meshFlag-1);
    c.ticket.observed=std::chrono::duration_cast<std::chrono::milliseconds>(begin.time_since_epoch()).count();
    c.ticket.faceRisk=c.ticket.eyeRisk=c.ticket.waistRisk=c.ticket.legRisk=0;
    auto presentAt=begin;
    if constexpr(potPlayer && dx11) {
        static thread_local PresentationDelay delay;
        // During handoff, give the decoded job the spare part of this
        // frame instead of padding the live job to its presentation target.
        const bool playing=!fromLive && !c.paused && !c.job.compare && !c.meshRequested && !c.job.edits.count;
        const double rate=playing?pottrace::motion::fps(true,token):0;
        const auto startUs=std::chrono::duration_cast<std::chrono::microseconds>(begin.time_since_epoch()).count();
        presentAt+=std::chrono::microseconds(delay.target(segment,rate,startUs)-startUs);
        if (presentAt>begin && rate<45) c.ticket.fps=std::min(44L,LONG(std::ceil(rate)));
    }
    const bool liveBody=potPlayer && dx11 && !c.job.compare &&
        ((c.job.flags&bodyMeshFlag) || c.jobShape.body() || c.jobShape.smallHead);
    auto deadline=(c.ticket.fps?begin:Timer::now())+
        std::chrono::microseconds(presentationBudget(c.ticket.fps,c.paused!=0,liveBody || fromLive));
    if constexpr(potPlayer && dx11) {
        if(!fromLive && !c.paused && !c.meshRequested && !c.job.compare &&
           !c.job.edits.count && !c.job.edits.target && !c.jobShape.manual())
            deadline+=std::chrono::microseconds(allowance);
    }
    if constexpr(dx11) {
        // Bound an isolated overrun. A missed job can otherwise make the
        // next several current-frame checks start over from a cold fit.
        // On the first live frame the detector needs its own anchor.
        // This is a one-time handoff, never a per-frame pacing delay.
        if (fromLive && c.ticket.fps>=45 && c.ticket.fps<=65)
            deadline=std::max(deadline,begin+std::chrono::milliseconds(17));
        if constexpr(potPlayer) {
            const auto us=std::chrono::duration_cast<std::chrono::microseconds>(begin.time_since_epoch()).count();
            const int grace=liveAllowance.opening(firstPortrait,c.paused?0:c.ticket.fps,us);
            // A cold pose and the first face scan start concurrently.
            // Only their first result can use two 60 Hz intervals.
            const int budget=firstPortrait && liveBody ? 33 : grace;
            if (budget) deadline=std::max(deadline,begin+std::chrono::milliseconds(budget));
            // A pending first decoded frame sets fromLive even while
            // this Present still runs the live detector.
            else if (!c.paused && c.prerender==1 && !c.meshRequested &&
                     !c.job.compare && !c.job.edits.count && !c.job.edits.target && !c.jobShape.manual()) {
                const auto usLeft=liveAllowance.transition(c.ticket.fps,us);
                if (usLeft) deadline=std::max(deadline,begin+std::chrono::microseconds(usLeft));
            }
        }
        if ((resumeLive || resumeFast) && c.ticket.fps>=45)
            deadline=std::max(deadline,begin+std::chrono::milliseconds(28));
        if (gpu.draining || (!c.paused && c.ticket.fps>=100))
            deadline=std::max(deadline,Timer::now()+std::chrono::microseconds(5200));
    }
    LiveContour* contour=nullptr;
    if constexpr(potPlayer && dx11) {
        // Save this thumbnail before the host takes ownership and wipes
        // it. Only a live automatic contour, never skin, makeup or mesh.
        const auto& shape=c.jobShape;
        if(!paint && fromLive && c.prerender==1 && !c.paused && automatic(c.job,shape) &&
           c.ticket.fps>=55 && c.ticket.fps<=60 && !(cmd&meshFlag) &&
           !shape.sculpt() && !shape.smooth && !shape.white && !(shape.active()?c.job.edits.eyes:settings.eyes) &&
           !settings.smooth && !settings.brighten && !settings.warmth){
            if(!gpu.contour)gpu.contour=std::make_unique<LiveContour>();
            contour=gpu.contour.get();
            contour->capture({{segment,uint64_t(cmd)},DWORD(c.views)},c.ticket.observed,c.width,c.height,c.rgb);
        } else gpu.contour.reset();
    }
    auto late=[&]()->Status {
        if constexpr(potPlayer && dx11) {
            if(contour && c.command==cmd && !c.clear && !c.paused) {
                const auto* map=contour->recover();
                ShapeSettings frozen{};
                if(map && surface.matches(token) && segment==pottrace::motion::segment(true,token) &&
                   GetTickCount64()-c.heartbeat<=900 && replayAllowed(c,cmd,frozen) && frozen==c.jobShape &&
                   gpu.drawRegions(device,back,rect,map,frozen,settings)){
                    // No ticket confirmation. The pending detector result
                    // has not been used and cannot train the next frame.
                    InterlockedIncrement(&c.reused);
                    return Rendered;
                }
            }
        }
        return Late;
    };
    if (Timer::now()>=deadline) return late();
    const auto reused=c.reused;
    c.frame=frame;
    ResetEvent(link.reply.h);
    InterlockedExchange(&c.state,Busy);
    SetEvent(link.request.h);
    // The player owns the incoming frame. Never use results from another Present.
    for (;;) {
        auto left=deadline-Timer::now();
        if (left<=Timer::duration::zero()) return late();
        if (c.ticket.fps) {
            if (!waitShort(link.reply.h,left) && (c.done!=frame || c.state==Busy)) return late();
        } else if (WaitForSingleObject(link.reply.h,DWORD(std::chrono::ceil<std::chrono::milliseconds>(left).count()))!=WAIT_OBJECT_0)
            return Late;
        if (c.done==frame && c.state!=Busy) break;
    }
    // All effect, command and segment checks follow this wait.
    // The texture still belongs to this Present, including on a late result.
    const auto remaining=presentAt-Timer::now();
    if (reused==c.reused && remaining>std::chrono::microseconds(150)) waitShort(nullptr,remaining);
    if (c.state==Expired || c.command!=cmd || c.online!=1 || !surface.matches(token) ||
        segment!=pottrace::motion::segment(potPlayer,token)) return Late;
    if (c.state==Empty) {c.ticket.confirm(frame); return NoFace;}
    if (c.state==Failed) return Unavailable;
    if (!c.matches(frame,cmd) || c.online!=1 || GetTickCount64()-c.heartbeat>900 || !surface.matches(token)) return Late;
    // The panel only sees projected points while explicitly editing. Publish
    // the geometry and its live track tokens as a single versioned snapshot.
    InterlockedIncrement(&c.hit.sequence);
    struct Publish {
        HitMap& hit;
        ~Publish(){InterlockedIncrement(&hit.sequence);}
    } publish{c.hit};
    c.hit.count=0;
    c.hit.letters={};
    if (!(c.job.flags&2)) SecureZeroMemory(c.hit.points,sizeof(c.hit.points));
    c.hit.destination=dest?RECT{dest->left,dest->top,dest->right,dest->bottom}:RECT{};
    if (!c.job.compare) {
        if constexpr(dx11) {
            MakeupFrame layers;
            link.makeup.receive(frame,c.job.revision,layers);
            if(c.command!=cmd || c.clear)return Late;
            if(!gpu.draw(device,back,rect,c,settings,layers.empty()?nullptr:&layers))return DeviceError;
            if(gpu.makeupSkipped)link.makeup.skipped(c.job.revision);
        } else if(!gpu.draw(device,back,rect,c,settings))return DeviceError;
    }
    if(contour)contour->confirm(c.regions);
    // Compare can advance tracking of the observed image without drawing.
    c.ticket.confirm(frame);
    std::copy_n(c.tracks,maxFaces,c.hit.ids);
    if ((c.job.flags&4) && !c.job.compare) c.hit.letters=c.letters;
    c.hit.count=c.meshCount;
    return c.job.compare?Original:Rendered;
}
void init(api::swapchain* chain,bool) {
    if (chain->get_device()->get_api()==api::device_api::d3d9) chain->create_private_data<Surfaces>();
    if (chain->get_device()->get_api()==api::device_api::d3d11) chain->create_private_data<Preview11>();
}
void destroy(api::swapchain* chain,bool) {
#ifndef POTTRACE_MPV
    potqueue::read={};
#endif
#ifdef POTTRACE_MPV
    if(retiring.chain==chain)retiring={};
#endif
#ifdef POTTRACE_LATE_DRAW
    late::finished();
#endif
    if (chain->get_device()->get_api()==api::device_api::d3d9) chain->destroy_private_data<Surfaces>();
    if (chain->get_device()->get_api()==api::device_api::d3d11) chain->destroy_private_data<Preview11>();
}
template<class GPU>
void renderRegions(api::swapchain* chain,const api::rect* src,const api::rect* dest,GPU* gpu,
                   Link& link,const pottrace::mpv::Surface* view,LONG token) {
    auto c=link.c;
    bool fromLive=false;
#ifndef POTTRACE_MPV
    potqueue::LivePass live;
    if constexpr(std::is_same_v<GPU,Preview11>){
        if(potqueue::present(chain,src,c,fromLive,live,*gpu)){
            gpu->contour.reset();
            return;
        }
        // The final decoded job may still own the detector on handoff.
        const auto queue=potqueue::session.load();
        if(link.idle.h && c->renderWriter && c->ticket.segment<0 &&
           (!c->prerender || !queue || queue->closed)){
            const auto fps=pottrace::motion::fps(true,token);
            waitShort(link.idle.h,std::chrono::microseconds(PresentationDelay::handoffBudget(fps)));
        }
    }
#endif
#ifdef POTTRACE_LATE_DRAW
    if (late::receipt(chain,c)) return;
    if (c->prerender==1){
        late::count(8);
        // A second producer would reset the speculative tracker and
        // alternate raw/adjusted images for several subsequent frames.
        // Without recent verified draws, retain the normal live path.
        const auto active=late::current(c);
        if(late::starting(active) || (late::pending && late::verified.segment &&
           GetTickCount64()-late::lastDraw<200 && active==late::verified)){
            InterlockedIncrement(&c->missed);
            c->status=Late;
            return;
        }
    }
#endif
    RenderLease writer(*c,link.idle.h);
    if (!writer.held || c->clear) {
        if(!writer.held && !c->clear && c->command)InterlockedIncrement(&c->missed);
        return;
    }
    static thread_local Cadence cadence;
    const auto us=std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto fps=cadence.rate(pottrace::motion::segment(isPot,token),
        pottrace::motion::fps(isPot,token),c->paused!=0,us,fromLive);
    const bool resumeFast=c->ticket.fps<45 && fps>=45 && c->ticket.segment>0 && c->status==Rendered;
    if (InterlockedCompareExchange(&c->state,Busy,Busy)!=Busy) c->ticket.fps=fps;
    auto now=GetTickCount64();
    auto cmd=InterlockedCompareExchange64(&c->command,0,0);
    auto settings=decode(cmd);
    Status status=Original;
    static thread_local LiveAllowance allowance;
    const auto extra=allowance.extra(pottrace::motion::segment(isPot,token),fps);
    if (settings) status=process(chain,src,dest,*gpu,link,cmd,*settings,*view,token,fromLive,resumeFast,extra,allowance);
    else if (gpu->source) *gpu={};
#ifndef POTTRACE_MPV
    if constexpr(std::is_same_v<GPU,Preview11>) {
        const auto end=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        allowance.finish(end-us,status==Rendered && !fromLive && !c->paused);
        if (settings && c->prerender==1 && !c->paused)
            potqueue::observeLive(token,fps,us,status==Rendered);
    }
#endif
    if (status==Unsupported || status==DeviceError) *gpu={};
    if (!settings || status==NoFace || status==Late || status==Unavailable || status==Unsupported || status==DeviceError) {
        InterlockedIncrement(&c->hit.sequence);
        c->hit.count=0;
        c->hit.letters={};
        if (status==NoFace && (c->job.flags&4)) c->hit.letters.selected=c->letters.selected;
        SecureZeroMemory(c->hit.points,sizeof(c->hit.points));
        InterlockedIncrement(&c->hit.sequence);
    }
    if (status==Rendered) InterlockedIncrement(&c->rendered);
    if (status==Late) InterlockedIncrement(&c->missed);
    if (settings) InterlockedIncrement(&c->completed);
    // Cancellation may run between reading the command and publishing
    // the result. Neither a zero command nor a late result may overwrite
    // a request for an unadjusted presentation.
    const LONG priorAck=InterlockedCompareExchange(&c->ack,0,0);
    if (cmd && InterlockedCompareExchange64(&c->command,0,0)==cmd) {
        c->elapsed=LONG(GetTickCount64()-now);
        c->status=status;
        // meshCount is already being rebuilt when the panel polls the next frame.
        c->displayedMeshes=status==Rendered && (c->job.flags&1)?c->meshCount:0;
        InterlockedCompareExchange(&c->ack,LONG(cmd>>revisionShift),priorAck);
    }
}
template<class GPU>
void previewFrame(api::swapchain* chain,const api::rect* src,const api::rect* dest) {
    auto gpu=chain->get_private_data<GPU>();
    if (!gpu) return;
    static const auto created=start(GetCurrentProcess());
    Link link(name(GetCurrentProcessId(),created));
    auto c=link.c;
    if (!c || c->playerStart!=created || c->online!=1 || !c->heartbeat || GetTickCount64()-c->heartbeat>900) {
#ifndef POTTRACE_MPV
        potqueue::read={};
#endif
#ifdef POTTRACE_MPV
        // An effect selected earlier in this very frame cannot be the
        // clean frame, even if withdrawal raced the Present callback.
#ifdef POTTRACE_LATE_DRAW
        if(!(late::used.segment && late::painted))
#endif
            retiring=original(chain,c);
#endif
        if (gpu->source) *gpu={};
        return;
    }
    HWND video=static_cast<HWND>(chain->get_hwnd());
    if (!video || video!=reinterpret_cast<HWND>(c->surface) ||
        GetAncestor(video,GA_ROOT)!=reinterpret_cast<HWND>(c->main)) return;
#ifdef POTTRACE_MPV
    static pottrace::mpv::SurfaceLink media(false);
#else
    static pottrace::mpv::SurfaceLink media(false,true);
#endif
    const auto view=media.view;
    const LONG token=view?view->bound:0;
    if (!view || !view->matches(token)) {
        if (gpu->source) *gpu={};
        return;
    }
    InterlockedExchange(&c->rendererApi,chain->get_device()->get_api()==api::device_api::d3d11?11:9);
    if(link.makeup.data){
        bool supported=false;
        if constexpr(std::is_same_v<GPU,Preview11>){
            auto back=reinterpret_cast<ID3D11Texture2D*>(chain->get_current_back_buffer().handle);
            auto device=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
            if(back && device && device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_0 &&
               chain->get_color_space()==api::color_space::srgb){
                D3D11_TEXTURE2D_DESC desc{};
                back->GetDesc(&desc);
                supported=Preview11::supports(desc,{0,0,LONG(desc.Width),LONG(desc.Height)});
            }
        }
        InterlockedExchange(&link.makeup.data->renderer,supported?1:0);
    }
    InterlockedIncrement(&c->views);
    // Both the live and the decoded path finish in this same viewport.
    // Apply the scene curve once even when there is no face or the model
    // misses its deadline. Never put graded pixels into the detector.
    if constexpr(std::is_same_v<GPU,Preview11>) {
        EditControl packet{};
        ShapeSettings settings{};
        if (auto cmd=portraitCommand(*c,packet,settings)) {
            // Scene grading must not bypass a paint-only Face8 command.
            MakeupLook layers;
            const bool only=link.makeup.snapshot(c->worker,LONG(cmd>>revisionShift),layers) &&
                lightingOnly(cmd,packet,settings,layers);
            if (!only) {
                renderRegions(chain,src,dest,gpu,link,view,token);
                // A slider can advance during the model wait. Re-read the
                // complete new packet instead of flashing ungraded video.
                if (c->command!=cmd) {
                    cmd=portraitCommand(*c,packet,settings);
                    if (!cmd) return;
                }
            }
            if (c->command!=cmd || c->online!=1 || c->clear || GetTickCount64()-c->heartbeat>900 ||
                !view->matches(token) || reinterpret_cast<HWND>(c->surface)!=video) return;
            auto device=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
            auto back=reinterpret_cast<ID3D11Texture2D*>(chain->get_current_back_buffer().handle);
            RECT rect{};
            if (back) {
#ifdef POTTRACE_MPV
                D3D11_TEXTURE2D_DESC desc{};
                back->GetDesc(&desc);
                rect={0,0,LONG(desc.Width),LONG(desc.Height)};
#else
                if (src) rect={src->left,src->top,src->right,src->bottom};
                else if (!GetClientRect(video,&rect)) return;
#endif
            }
            const bool drawn=device && back && chain->get_color_space()==api::color_space::srgb &&
                gpu->grade(device,back,rect,settings.light);
            const auto priorAck=InterlockedCompareExchange(&c->ack,0,0);
            if (c->command!=cmd) return;
            if (only) {
                c->poseStatus=0;
                c->displayedMeshes=0;
                c->status=drawn?Rendered:Unsupported;
                if (drawn) InterlockedIncrement(&c->rendered);
                InterlockedIncrement(&c->completed);
                InterlockedCompareExchange(&c->ack,LONG(cmd>>revisionShift),priorAck);
            } else if (!drawn) c->status=Unsupported;
            return;
        }
    }
    renderRegions(chain,src,dest,gpu,link,view,token);
}
void present(api::command_queue*,api::swapchain* chain,const api::rect* src,const api::rect* dest,uint32_t,const api::rect*) try {
#ifdef POTTRACE_MPV
    retiring={};
#endif
#ifdef POTTRACE_LATE_DRAW
    // Consume the previous selection at most once, even when the active
    // target vanished or the panel withdrew its command before Present.
    struct Boundary {
        ~Boundary() {
            auto device=late::videoDevice;
            auto window=late::videoWindow;
            late::boundary();
            late::videoDevice=device;
            late::videoWindow=window;
        }
    } boundary;
    late::videoDevice=nullptr;
    late::videoWindow=nullptr;
#endif
    auto backend=chain->get_device()->get_api();
    if (backend==api::device_api::d3d9) previewFrame<Surfaces>(chain,src,dest);
    else if (backend==api::device_api::d3d11) previewFrame<Preview11>(chain,src,dest);
} catch (...) { /* keep the player's own frame */ }
}
extern "C" __declspec(dllexport) const char* NAME="PotTrace Face Preview";
BOOL APIENTRY DllMain(HMODULE self,DWORD why,LPVOID) {
    if (why==DLL_PROCESS_ATTACH) {
        if (!reshade::register_addon(self)) return FALSE;
#ifdef POTTRACE_LATE_DRAW
        reshade::register_event<reshade::addon_event::update_texture_region>(late::observe);
        reshade::register_event<reshade::addon_event::destroy_resource>(late::discard);
        reshade::register_event<reshade::addon_event::copy_resource>(late::copied);
        reshade::register_event<reshade::addon_event::copy_texture_region>(late::region);
        reshade::register_event<reshade::addon_event::map_texture_region>(late::mapped);
        reshade::register_event<reshade::addon_event::draw>(late::draw);
#endif
        reshade::register_event<reshade::addon_event::init_swapchain>(init);
        reshade::register_event<reshade::addon_event::destroy_swapchain>(destroy);
        reshade::register_event<reshade::addon_event::present>(present);
#ifdef POTTRACE_MPV
        reshade::register_event<reshade::addon_event::finish_present>(finishOriginal);
#endif
    } else if (why==DLL_PROCESS_DETACH) reshade::unregister_addon(self);
    return TRUE;
}
