// Optional ReShade add-on for the 1.7.22859 EVR pipeline.
// Only work on the player's own D3D9 video swap chain, inside Present.
#include "FaceMesh.h"
#include <d3d9.h>
#include <reshade.hpp>
#include "FaceShader.h"
#include "BasicShader.h"
#include "FaceTopology.h"

using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;
namespace api=reshade::api;
namespace {
struct Vertex { float x,y,z,rhw; DWORD color; };

// Tiny 5 x 7 capitals rendered with the existing mesh state. No font,
// texture or device resources need to survive a player resize or reset.
bool drawLetter(IDirect3DDevice9* d,const RECT& r,Vertex (&vertices)[meshPoints],char letter,bool selected) {
    if (letter<'A' || letter>'Z') return true;
    static constexpr unsigned char glyphs[26][7]={
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{15,16,16,16,16,16,15},
        {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {15,16,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
        {7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17},{17,25,21,21,19,17,17},{14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4},{17,17,17,21,21,27,17},{17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
    };
    float top=vertices[10].y;
    for (auto id:ovalIds) top=std::min(top,vertices[id].y);
    float center=(vertices[33].x+vertices[263].x)*.5f;
    float unit=std::clamp(std::round((r.bottom-r.top)/360.f),2.f,5.f);
    float x=std::clamp(std::round(center-5.5f*unit),r.left+2.f,r.right-11*unit-2)-.5f;
    float y=std::clamp(std::round(top-13*unit),r.top+2.f,r.bottom-11*unit-2)-.5f;
    unsigned n=0;
    auto box=[&](float l,float t,float w,float h,DWORD color) {
        const Vertex a{l,t,0,1,color},b{l+w,t,0,1,color},c{l,t+h,0,1,color},e{l+w,t+h,0,1,color};
        for (auto p:{a,b,c,b,e,c}) vertices[n++]=p;
    };
    static_assert(meshPoints>=6*(2+5*7));
    box(x-1,y-1,11*unit+2,11*unit+2,0xee11171c);
    box(x,y,11*unit,11*unit,selected?0xffffcf70:0xff80e5f4);
    for (int row=0;row<7;++row) for (int col=0;col<5;++col)
        if (glyphs[letter-'A'][row]&(16>>col))
            box(x+(col+3)*unit,y+(row+2)*unit,unit,unit,0xff11171c);
    return SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,n/3,vertices,sizeof(Vertex)));
}

// Final overlay inside the same saved D3D9 state as the video pass. Never
// put lines into the analysis thumbnail or beauty sampling texture.
bool drawMeshes(IDirect3DDevice9* d,const RECT& r,Channel& c,Settings s,unsigned tw,unsigned th) {
    const LONG count=c.meshCount;
    if (count<=0 || count>LONG(maxFaces)) return false;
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
    Vertex vertices[meshPoints];
    const float sx=float(r.right-r.left)/tw,sy=float(r.bottom-r.top)/th;
    for (LONG face=0;face<count;++face) {
        auto& mesh=c.meshes[face];
        for (unsigned i=0;i<meshPoints;++i) {
            auto p=mesh[i];
            if (!(p.x>=-.5f*tw && p.x<1.5f*tw && p.y>=-.5f*th && p.y<1.5f*th)) return false;
            p=displayPoint(p,c,tw,th,s);
            if (c.job.flags&2) c.hit.points[face][i]={p.x/tw,p.y/th};
            vertices[i]={r.left+p.x*sx-.5f,r.top+p.y*sy-.5f,0,1,0};
        }
        // Reduce opacity on distant faces where neighboring lines cluster.
        float span=std::hypot(vertices[33].x-vertices[263].x,vertices[33].y-vertices[263].y);
        DWORD alpha=DWORD(std::clamp(span*.65f,52.f,118.f));
        if (c.job.opacity) alpha=DWORD(std::clamp(c.job.opacity,10L,100L)*255/100);
        const DWORD color=c.job.tint==1?0x00ffcf70:c.job.tint==2?0x00ffffff:0x002ce0f9;
        for (auto& v:vertices) v.color=(alpha<<24)|color;
        if (FAILED(d->DrawIndexedPrimitiveUP(D3DPT_LINELIST,0,meshPoints,UINT(std::size(faceEdges)/2),
            faceEdges,D3DFMT_INDEX16,vertices,sizeof(Vertex)))) return false;
        if (c.job.thick) {
            for (auto& v:vertices) {v.x+=.8f;v.y+=.8f;}
            if (FAILED(d->DrawIndexedPrimitiveUP(D3DPT_LINELIST,0,meshPoints,UINT(std::size(faceEdges)/2),
                faceEdges,D3DFMT_INDEX16,vertices,sizeof(Vertex)))) return false;
        }
        if (c.job.flags&4) {
            char letter=c.letters.visible[face];
            if (!drawLetter(d,r,vertices,letter,letter==c.letters.selected)) return false;
        }
    }
    return true;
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
        const float values[]={float(w),float(h),0,0,s.smooth*.01f,s.brighten*.01f,s.warmth*.02f,0,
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
        return !(c.job.flags&1) || drawMeshes(d,r,c,s,tw,th);
    }
};
Status process(api::swapchain* chain,const api::rect* src,const api::rect* dest,Surfaces& gpu,Link& link,LONG64 cmd,Settings settings) {
    auto& c=*link.c;
    if (InterlockedCompareExchange(&c.state,Busy,Busy)==Busy) return Late;
    const auto revision=LONG(cmd>>revisionShift);
    if (InterlockedCompareExchange(&c.control.revision,0,0)!=revision) return Late;
    c.job=c.control;
    c.jobShape=c.shape;
    if (InterlockedCompareExchange(&c.control.revision,0,0)!=revision || c.command!=cmd) return Late;
    if (!c.jobShape.valid()) return Unavailable;
    if (c.job.edits.count || c.jobShape.active()) {
        c.job.edits.slim=settings.slim;
        c.job.edits.eyes=settings.eyes;
        settings.slim=settings.eyes=100;
    }
    auto device=reinterpret_cast<IDirect3DDevice9*>(chain->get_device()->get_native());
    auto back=reinterpret_cast<IDirect3DSurface9*>(chain->get_current_back_buffer().handle);
    D3DSURFACE_DESC desc{};
    if (!back || FAILED(back->GetDesc(&desc)) ||
        (desc.Format!=D3DFMT_X8R8G8B8 && desc.Format!=D3DFMT_A8R8G8B8)) return Unsupported;
    RECT rect{0,0,LONG(desc.Width),LONG(desc.Height)};
    if (src) rect={src->left,src->top,src->right,src->bottom};
    if (rect.left<0 || rect.top<0 || rect.right>LONG(desc.Width) || rect.bottom>LONG(desc.Height) ||
        rect.right-rect.left<160 || rect.bottom-rect.top<90) return Unsupported;
    if (!gpu.init(device,rect.right-rect.left,rect.bottom-rect.top,desc.Format)) return DeviceError;
    if (c.job.flags==8) {
        if (c.command!=cmd || c.online!=1 || c.jobShape.active() || settings.slim || settings.eyes) return Late;
        return gpu.draw(device,back,rect,c,settings)?Rendered:DeviceError;
    }
    if (!gpu.shrink(device,back,rect,c)) return DeviceError;
    c.width=gpu.tw; c.height=gpu.th;
    c.meshRequested=(cmd&meshFlag)!=0;
    LONG frame=c.frame==LONG_MAX?1:c.frame+1;
    c.frame=frame;
    ResetEvent(link.reply.h);
    InterlockedExchange(&c.state,Busy);
    SetEvent(link.request.h);
    // EVR owns the incoming frame. Never use results from another Present.
    if (WaitForSingleObject(link.reply.h,c.paused?75:24)!=WAIT_OBJECT_0) return Late;
    if (c.state==Empty) return NoFace;
    if (c.state==Failed) return Unavailable;
    if (!c.matches(frame,cmd) || c.online!=1 || GetTickCount64()-c.heartbeat>900) return Late;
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
    if (!c.job.compare && !gpu.draw(device,back,rect,c,settings)) return DeviceError;
    std::copy_n(c.tracks,maxFaces,c.hit.ids);
    if ((c.job.flags&4) && !c.job.compare) c.hit.letters=c.letters;
    c.hit.count=c.meshCount;
    return c.job.compare?Original:Rendered;
}
void init(api::swapchain* chain,bool) {
    if (chain->get_device()->get_api()==api::device_api::d3d9) chain->create_private_data<Surfaces>();
}
void destroy(api::swapchain* chain,bool) {
    if (chain->get_device()->get_api()==api::device_api::d3d9) chain->destroy_private_data<Surfaces>();
}
void present(api::command_queue*,api::swapchain* chain,const api::rect* src,const api::rect* dest,uint32_t,const api::rect*) try {
    if (chain->get_device()->get_api()!=api::device_api::d3d9) return;
    auto gpu=chain->get_private_data<Surfaces>();
    if (!gpu) return;
    static const auto created=start(GetCurrentProcess());
    Link link(name(GetCurrentProcessId(),created));
    auto c=link.c;
    if (!c || c->playerStart!=created || c->online!=1 || !c->heartbeat || GetTickCount64()-c->heartbeat>900) {
        if (gpu->source) *gpu={};
        return;
    }
    HWND video=static_cast<HWND>(chain->get_hwnd());
    if (!video || video!=reinterpret_cast<HWND>(c->surface) ||
        GetAncestor(video,GA_ROOT)!=reinterpret_cast<HWND>(c->main)) return;
    InterlockedIncrement(&c->views);
    auto now=GetTickCount64();
    auto cmd=InterlockedCompareExchange64(&c->command,0,0);
    auto settings=decode(cmd);
    Status status=Original;
    if (settings) status=process(chain,src,dest,*gpu,link,cmd,*settings);
    else if (gpu->source) *gpu={};
    if (!settings || status==NoFace || status==Unavailable) {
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
    if (InterlockedCompareExchange64(&c->command,0,0)==cmd) {
        c->elapsed=LONG(GetTickCount64()-now);
        c->status=status;
        // meshCount is already being rebuilt when the panel polls the next frame.
        c->displayedMeshes=status==Rendered && (c->job.flags&1)?c->meshCount:0;
        InterlockedExchange(&c->ack,LONG(cmd>>revisionShift));
    }
} catch (...) { /* keep the player's own frame */ }
}
extern "C" __declspec(dllexport) const char* NAME="PotTrace Face Preview";
BOOL APIENTRY DllMain(HMODULE self,DWORD why,LPVOID) {
    if (why==DLL_PROCESS_ATTACH) {
        if (!reshade::register_addon(self)) return FALSE;
        reshade::register_event<reshade::addon_event::init_swapchain>(init);
        reshade::register_event<reshade::addon_event::destroy_swapchain>(destroy);
        reshade::register_event<reshade::addon_event::present>(present);
    } else if (why==DLL_PROCESS_DETACH) reshade::unregister_addon(self);
    return TRUE;
}
