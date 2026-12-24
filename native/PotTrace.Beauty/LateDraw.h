#pragma once
// D3D11 mpv Studio adapter. Never change a player-owned texture or the
// queued source frame. Restrict replacement to the single Y/U/V video draw.
#include "LateFrame.h"
#include <mutex>

namespace late {
using namespace pottrace::beauty::prerender;
struct State {
    std::mutex mutex;
    std::array<LateFrame,stagedCount> frames;
    Repaint repaint;
    Handoff handoff;
    Version owner{};
    RetiredDraw retired;
    uint64_t order{};
    void clear() {
        handoff={};owner={};
        auto erase=[](LateFrame& f) {
            f.version={};
            SecureZeroMemory(f.original.data(),f.original.size());
            SecureZeroMemory(f.changes.bytes.data(),f.changes.bytes.size());
            f={};
        };
        for(auto& f:frames)erase(f);
        erase(repaint.frame);
        if(!repaint.work.empty())SecureZeroMemory(repaint.work.data(),repaint.work.size());
        std::vector<uint8_t>().swap(repaint.work);
        repaint.confirmed=false;
    }
};
inline State state;
inline std::atomic<bool> pending;
inline bool starting(Version v) {
    std::unique_lock lock(state.mutex,std::try_to_lock);
    return lock && state.handoff.active(v,GetTickCount64());
}
inline thread_local bool drawing=false;
inline thread_local Version used,verified;
inline thread_local uint64_t selection{};
inline thread_local ULONGLONG lastDraw{};
inline thread_local bool painted;
inline thread_local ID3D11Device* selectedDevice=nullptr;
inline thread_local ID3D11Device* uploading=nullptr;
inline thread_local ID3D11Device* videoDevice=nullptr;
inline thread_local HWND videoWindow=nullptr;
// Test-only counters. The harness owns the section. No media, frame
// identifiers or control data is exchanged through this diagnostic view.
struct Counters {
    LONG* data{};
    Counters() {
        wchar_t key[34]{};
        if(GetEnvironmentVariableW(L"POTTRACE_DRAW_COUNTERS",key,34)!=32 ||
           wcsspn(key,L"0123456789abcdef")!=32)return;
        const std::wstring name=std::wstring(L"Local\\PotTrace.Draw.")+key;
        if(auto handle=OpenFileMappingW(FILE_MAP_WRITE,FALSE,name.c_str())) {
            data=static_cast<LONG*>(MapViewOfFile(handle,FILE_MAP_WRITE,0,0,17*sizeof(LONG)));
            CloseHandle(handle);
        }
    }
    ~Counters(){if(data)UnmapViewOfFile(data);}
};
inline void count(int index) {
    static Counters stats;
    if(stats.data)InterlockedIncrement(stats.data+index);
}

inline Version current(Channel* c) {
    static pottrace::mpv::SurfaceLink media(false);
    auto screen=media.view;
    auto token=screen?screen->bound:0;
    if(!c || !screen || token<=0 || screen->current!=token || !screen->matches(token) ||
       c->playerStart!=start(GetCurrentProcess()) || !c->worker || c->online!=1 ||
       !c->heartbeat || GetTickCount64()-c->heartbeat>900 || c->prerender!=1 || c->rendererApi!=11 ||
       c->paused || c->clear || c->control.flags || c->control.compare || c->control.edits.count ||
       c->control.edits.target) return {};
    auto cmd=InterlockedCompareExchange64(&c->command,0,0);
    auto hwnd=reinterpret_cast<HWND>(c->surface);
    DWORD pid{};
    if(!hwnd || !GetWindowThreadProcessId(hwnd,&pid) || pid!=GetCurrentProcessId() ||
        GetAncestor(hwnd,GA_ROOT)!=reinterpret_cast<HWND>(c->main) ||
        !decode(cmd) || (cmd&meshFlag) || c->control.revision!=(cmd>>revisionShift))return {};
    const auto segment=pottrace::motion::segment(false,token);
    if(!screen->matches(token) || screen->current!=token || c->clear || c->prerender!=1 ||
       InterlockedCompareExchange64(&c->command,0,0)!=cmd)return {};
    return {segment,(uint64_t(DWORD(c->worker))<<32)|DWORD(token),uint64_t(cmd)};
}

void discard(api::device*,api::resource dst) noexcept {
    if(!pending.load() || drawing || !dst.handle)return;
    std::lock_guard lock(state.mutex);
    for(auto& f:state.frames)f.forget(dst.handle);
    state.repaint.frame.forget(dst.handle);
}
void mapped(api::device* d,api::resource dst,uint32_t,const api::subresource_box*,
            api::map_access,api::subresource_data*) noexcept {discard(d,dst);}
bool copied(api::command_list*,api::resource,api::resource dst) noexcept {
    discard(nullptr,dst);return false;
}
bool region(api::command_list*,api::resource,uint32_t,const api::subresource_box*,api::resource dst,
            uint32_t,const api::subresource_box*,api::filter_mode) noexcept {
    discard(nullptr,dst);return false;
}
bool observe(api::device* device,const api::subresource_data& data,api::resource dst,uint32_t sub,
             const api::subresource_box* area) noexcept {
    if(!pending.load() || drawing || !dst.handle || device->get_api()!=api::device_api::d3d11)return false;
    auto desc=device->get_resource_desc(dst);
    if(desc.type!=api::resource_type::texture_2d || desc.texture.format!=api::format::r8_unorm)return false;
    const unsigned w=desc.texture.width,h=desc.texture.height;
    bool complete=!sub && (!area || (!area->left && !area->top && area->right==w && area->bottom==h));
    auto native=reinterpret_cast<ID3D11Device*>(device->get_native());
    if(native!=videoDevice){discard(device,dst);return false;}
    std::lock_guard lock(state.mutex);
    for(auto& f:state.frames) {
        if(uploading!=native)f.resetUploads();
        f.observe(dst.handle,w,h,complete?data.data:nullptr,data.row_pitch);
    }
    if(state.repaint.confirmed) {
        auto& prior=state.repaint.frame;
        if(uploading!=native)prior.resetUploads();
        prior.observe(dst.handle,w,h,complete?data.data:nullptr,data.row_pitch);
    }
    uploading=native;
    return false;
}
struct Resources {
    ID3D11Device* owner{};
    unsigned w{},h{};
    ComPtr<ID3D11Texture2D> textures[3];
    ComPtr<ID3D11ShaderResourceView> views[3];
    bool prepare(ID3D11Device* d,unsigned width,unsigned height) {
        if(owner==d && w==width && h==height)return true;
        *this={};
        for(unsigned i=0;i<3;++i){
            D3D11_TEXTURE2D_DESC desc{i?width/2:width,i?height/2:height,1,1,DXGI_FORMAT_R8_UNORM,
                {1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
            if(FAILED(d->CreateTexture2D(&desc,nullptr,&textures[i])) ||
               FAILED(d->CreateShaderResourceView(textures[i].Get(),nullptr,&views[i])))return false;
        }
        owner=d;w=width;h=height;
        return true;
    }
};
inline thread_local Resources cache;
// Called at the clean Present, before publishing its negative receipt.
// A racing filter job must never re-arm this or an older command.
inline void withdraw(Version v) {
    {
        std::lock_guard lock(state.mutex);
        state.retired.stop(v);
        if(state.retired.blocks(state.owner)) {
            pending=false;
            state.clear();
        }
    }
    // COM release can synchronously invoke the resource deletion callback.
    verified={};lastDraw=0;
    cache={};
}
inline void boundary() {
    used={};selectedDevice=nullptr;uploading=nullptr;
    videoDevice=nullptr;videoWindow=nullptr;
    if(!pending.load()) {selection=0;cache={};return;}
    std::lock_guard lock(state.mutex);
    for(auto& f:state.frames)f.resetUploads();
    state.repaint.frame.resetUploads();
    if(!selection || state.repaint.ticket!=selection)state.repaint.confirmed=false;
    selection=0;
}
inline void finished() {
    boundary();
    cache={};verified={};lastDraw=0;
}
bool draw(api::command_list* list,uint32_t vertices,uint32_t instances,uint32_t first,uint32_t instance) noexcept try {
    if(!pending.load() || drawing || instances!=1 || instance || list->get_device()->get_api()!=api::device_api::d3d11)
        return false;
    auto d=reinterpret_cast<ID3D11Device*>(list->get_device()->get_native());
    if(d!=uploading || d!=videoDevice || !videoWindow || used.segment)return false;
    auto ctx=reinterpret_cast<ID3D11DeviceContext*>(list->get_native());
    if(ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    ID3D11ShaderResourceView* orig[3]{};
    ctx->PSGetShaderResources(0,3,orig);
    struct Restore { ID3D11ShaderResourceView** slots; ~Restore(){for(unsigned i=0;i<3;++i)if(slots[i])slots[i]->Release();} } cleanup{orig};
    LateFrame::Handles ids{};
    for(unsigned i=0;i<3;++i) {
        if(!orig[i])return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        orig[i]->GetDesc(&desc);
        if(desc.Format!=DXGI_FORMAT_R8_UNORM || desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D ||
           desc.Texture2D.MostDetailedMip!=0)return false;
        ComPtr<ID3D11Resource> r;
        orig[i]->GetResource(&r);
        ids[i]=reinterpret_cast<uint64_t>(r.Get());
    }
    Link link(name(GetCurrentProcessId(),start(GetCurrentProcess())));
    auto v=current(link.c);
    if(!v.segment || videoWindow!=reinterpret_cast<HWND>(link.c->surface))return false;
    count(1);
    std::unique_lock lock(state.mutex);
    if(!pending || state.owner!=v || state.retired.blocks(v))return false;
    auto now=GetTickCount64();
    bool conflict{};
    auto hit=matchDraw(state.frames,v,now,ids,conflict);
    const bool fresh=hit!=nullptr;
    if(!fresh)hit=state.repaint.take(v,now,ids,conflict);
    if(!hit){
        count(conflict?5:4);
        if(!conflict) {
            // Distinguish queue exhaustion, a different source image and
            // partial plane uploads. Never infer a match from these counts.
            unsigned candidates=0,most=0;
            for(const auto& f:state.frames) {
                if(f.version!=v || now<f.created || now-f.created>=500)continue;
                ++candidates;
                unsigned planes=0;
                for(unsigned i=0;i<3;++i)
                    planes+=f.matched[i]==ids[i] || f.alternate[i]==ids[i];
                most=std::max(most,planes);
            }
            count(candidates?10+int(most):9);
        }
        return false;
    }
    const bool effect=hit->effect;
    selection=effect?hit->order:0;
    if(fresh && selection)state.repaint.remember(*hit,selection);
    else state.repaint.confirmed=false;
    if(!fresh)count(16);
    if(retireEarlier(state.frames,*hit))count(15);
    struct Guard { Guard(){drawing=true;} ~Guard(){drawing=false;} } nested;
    if(effect) {
        if(!cache.prepare(d,hit->w,hit->h))return false;
        if(fresh) {
            if(!hit->resolve())return false;
        } else {
            state.repaint.work=hit->original;
            if(!hit->changes.apply(state.repaint.work))return false;
        }
        auto p=PlaneSet::packed((fresh?hit->original:state.repaint.work).data(),hit->w,hit->h);
        unsigned i=0;
        for(auto plane:{p.y,p.u,p.v})ctx->UpdateSubresource(cache.textures[i++].Get(),0,nullptr,plane,hit->w,0);
    }
    // The next draw, even of the same source, needs fresh upload evidence.
    if(fresh)hit->version={};
    for(auto& f:state.frames)f.resetUploads();
    if(current(link.c)!=v || state.retired.blocks(v))return false;
    used=v;painted=effect;selectedDevice=d;
    if(!effect){count(6);return false;}
    ID3D11ShaderResourceView* replacement[]={cache.views[0].Get(),cache.views[1].Get(),cache.views[2].Get()};
    ctx->PSSetShaderResources(0,3,replacement);
    ctx->Draw(vertices,first);
    ctx->PSSetShaderResources(0,3,orig);
    count(2);
    return true;
} catch(...) {return false;}
inline bool receipt(api::swapchain* chain,Channel* c) {
    if(chain->get_device()->get_api()!=api::device_api::d3d11 ||
        chain->get_color_space()!=api::color_space::srgb)return false;
    videoDevice=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
    videoWindow=static_cast<HWND>(chain->get_hwnd());
    if(!used.segment || selectedDevice!=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native()))return false;
    const auto v=used;
    used={};
    // Capture before revalidation. A simultaneous withdrawal publishes
    // its own negative challenge, which a late success must not replace.
    const LONG prior=c?InterlockedCompareExchange(&c->ack,0,0):0;
    if(c && current(c)==v) {
        verified=v;lastDraw=GetTickCount64();
        if(selection) {
            std::lock_guard lock(state.mutex);
            state.repaint.confirm(selection,v,lastDraw);
        }
        if(painted)count(3);
        if(painted)InterlockedIncrement(&c->rendered);
        InterlockedIncrement(&c->completed);
        c->status=painted?Rendered:NoFace;
        InterlockedCompareExchange(&c->ack,LONG(v.command>>revisionShift),prior);
    }
    return true;
}
}
extern "C" __declspec(dllexport) int PotTrace_StageFrameV3(
        pottrace::beauty::prerender::Version v,unsigned w,unsigned h,
        pottrace::beauty::prerender::PlaneSet input,const pottrace::beauty::prerender::FramePatch* patch,
        pottrace::beauty::prerender::FitKey fit) noexcept try {
    auto& s=late::state;
    std::lock_guard lock(s.mutex);
    // A late destroy from the previous filter must not erase the new
    // movie's producer. A zero-width, height-one request is a scoped reset.
    if(!v.segment || (!w && h==1)) {
        if(!v.segment || s.owner==v){late::pending=false;s.clear();}
        return 0;
    }
    if(s.retired.blocks(v))return 0;
    const auto now=GetTickCount64();
    if(!w && !h) {s.handoff.request(v,now);return 0;}
    Link link(name(GetCurrentProcessId(),start(GetCurrentProcess())));
    if(late::current(link.c)!=v)return 0;
    if(s.owner.segment && s.owner!=v)s.clear();
    s.owner=v;
    const auto slot=nextSlot(s.frames,v,now);
    if(slot && s.frames[*slot].version==v && now-s.frames[*slot].created<500)late::count(14);
    if(!slot || !s.frames[*slot].assign(v,now,w,h,input,patch))return 0;
    auto& next=s.frames[*slot];
    next.order=++s.order;
    next.fit=fit;
    if(fit.group && patch)for(auto& prior:s.frames)prior.refine(next);
    late::count(patch?0:7);
    late::pending=true;
    return 1;
} catch(...) {return 0;}
