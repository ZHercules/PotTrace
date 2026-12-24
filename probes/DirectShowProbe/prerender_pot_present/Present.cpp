// Laboratory marker reader for the 640x360 synthetic fixture only.
// No file access. Passive unless a second, opt-in render queue is supplied.
// The independent marker reader observes the final buffer after dispatch.
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <reshade.hpp>
#include <array>
#include <string_view>
#include <algorithm>
#include "Deliver.h"
namespace api=reshade::api;
using Microsoft::WRL::ComPtr;
namespace {
struct Sample { LONG64 ticks; LONG marker, width, height, elapsed; };
struct Trace {
    LONG count, reserved;
    Sample rows[4096];
};
static_assert(sizeof(Trace)==8+4096*24);

Trace* connect() {
    wchar_t name[128]{};
    constexpr std::wstring_view prefix=L"Local\\PotTrace.Marker.";
    const auto n=GetEnvironmentVariableW(L"POTTRACE_PP_MARKERS",name,128);
    if(n!=prefix.size()+32 || !std::wstring_view(name,n).starts_with(prefix) ||
       std::wstring_view(name+prefix.size(),32).find_first_not_of(L"0123456789abcdef")!=std::wstring_view::npos)
        return nullptr;
    const auto h=OpenFileMappingW(FILE_MAP_WRITE,FALSE,name);
    if(!h) return nullptr;
    auto v=static_cast<Trace*>(MapViewOfFile(h,FILE_MAP_WRITE,0,0,sizeof(Trace)));
    CloseHandle(h);
    return v;
}
Trace* trace=nullptr;
decoded::Queue* queue=nullptr;

struct __declspec(uuid("D85C73D3-5BA7-47FA-8BF8-04A181379238")) Reader {
    ComPtr<ID3D11Texture2D> sample;
    decoded::Deliver deliver;
    UINT w{},h{};
    DXGI_FORMAT format{};
    RECT previous{};
    static int decode(const D3D11_MAPPED_SUBRESOURCE& view,UINT width,UINT height,UINT x=0,UINT y=0) {
        int n=0;
        for(int i=0;i<12;++i) {
            auto data=static_cast<const BYTE*>(view.pData)+4*(x+(2*i+1)*width/24)+1;
            const auto a=data[(y+height/4)*view.RowPitch],b=data[(y+height*3/4)*view.RowPitch];
            if(a>=180 && b<=65)n|=1<<i;
            else if(a>65 || b<180)return -1;
        }
        return n;
    }
    int marker(api::swapchain* chain, RECT r) {
        int n=read(chain,r);
        // During a resize the HWND can change one submission before the
        // rendered viewport. Inspect the *same* backbuffer under its two
        // possible geometries. Never infer a missing frame from its neighbours.
        if(n==-1 && previous.right && !EqualRect(&r,&previous))
            n=read(chain,previous);
        previous=r;
        return n;
    }
    int read(api::swapchain* chain, RECT r) {
        auto device=reinterpret_cast<ID3D11Device*>(chain->get_device()->get_native());
        auto source=reinterpret_cast<ID3D11Texture2D*>(chain->get_current_back_buffer().handle);
        if(!device || !source) return -2;
        D3D11_TEXTURE2D_DESC d{};
        source->GetDesc(&d);
        if(d.SampleDesc.Count!=1 || (d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM &&
           d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM && d.Format!=DXGI_FORMAT_B8G8R8X8_UNORM)) return -3;
        if(r.left<0 || r.top<0 || r.right>LONG(d.Width) || r.bottom>LONG(d.Height) ||
           r.right-r.left<160 || r.bottom-r.top<90) return -4;
        const double scale=std::min((r.right-r.left)/640.,(r.bottom-r.top)/360.);
        const auto cx=(r.left+r.right)*.5, cy=(r.top+r.bottom)*.5;
        const D3D11_BOX box{UINT(cx-96*scale),UINT(cy-16*scale),0,
                            UINT(cx+96*scale),UINT(cy+16*scale),1};
        const auto width=box.right-box.left, height=box.bottom-box.top;
        if(!sample || w!=width || h!=height || d.Format!=format) {
            sample.Reset();
            w=width; h=height; format=d.Format;
            D3D11_TEXTURE2D_DESC desc{w,h,1,1,format,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
            if(FAILED(device->CreateTexture2D(&desc,nullptr,&sample))) return -5;
        }
        ComPtr<ID3D11DeviceContext> ctx;
        device->GetImmediateContext(&ctx);
        ctx->CopySubresourceRegion(sample.Get(),0,0,0,0,source,0,&box);
        D3D11_MAPPED_SUBRESOURCE view{};
        if(FAILED(ctx->Map(sample.Get(),0,D3D11_MAP_READ,0,&view))) return -6;
        const int n=decode(view,w,h);
        ctx->Unmap(sample.Get(),0);
        return n;
    }
};
void init(api::swapchain* chain,bool) {
    if(chain->get_device()->get_api()==api::device_api::d3d11) chain->create_private_data<Reader>();
}
void destroy(api::swapchain* chain,bool) {
    if(chain->get_device()->get_api()==api::device_api::d3d11) chain->destroy_private_data<Reader>();
}
void present(api::command_queue*,api::swapchain* chain,const api::rect* src,const api::rect*,uint32_t,const api::rect*) {
    if(!trace || chain->get_device()->get_api()!=api::device_api::d3d11) return;
    auto reader=chain->get_private_data<Reader>();
    if(!reader) return;
    RECT r{};
    if(src)r={src->left,src->top,src->right,src->bottom};
    else if(!GetClientRect(static_cast<HWND>(chain->get_hwnd()),&r))return;
    auto i=InterlockedIncrement(&trace->count)-1;
    if(i<0 || i>=4096)return;
    LARGE_INTEGER begin{},end{};
    QueryPerformanceCounter(&begin);
    int n=-1;
    if (queue) reader->deliver.present(*queue,chain,r,[&](const auto& pixels) {
        n=Reader::decode(pixels,192,32,224,164);
    });
    if (n<0) n=reader->marker(chain,r);
    else reader->previous=r;
    QueryPerformanceCounter(&end);
    trace->rows[i]={begin.QuadPart,n,r.right-r.left,r.bottom-r.top,LONG(end.QuadPart-begin.QuadPart)};
}
}
extern "C" __declspec(dllexport) const char* NAME="PotTrace Fixture Marker";
BOOL APIENTRY DllMain(HMODULE self,DWORD why,LPVOID) {
    if(why==DLL_PROCESS_ATTACH) {
        trace=connect();
        if(!trace)return FALSE;
        if(!reshade::register_addon(self)){UnmapViewOfFile(trace);trace=nullptr;return FALSE;}
        queue=decoded::connect();
        reshade::register_event<reshade::addon_event::init_swapchain>(init);
        reshade::register_event<reshade::addon_event::destroy_swapchain>(destroy);
        reshade::register_event<reshade::addon_event::present>(present);
    } else if(why==DLL_PROCESS_DETACH && trace) {
        if (queue) UnmapViewOfFile(queue);
        reshade::unregister_addon(self);
        UnmapViewOfFile(trace);
    }
    return TRUE;
}
