#include "Preview11.h"
#include <iostream>
#include <vector>
using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;

#define CHECK(condition) do { if (!(condition)) { std::cerr << "Failed: " #condition << " at " << __LINE__ << '\n'; return 1; } } while (0)
int main() {
    // A busy staging texture must only skip one frame. Device errors shut
    // down the entire preview session, including edits and identity tracking.
    CHECK(Preview11::readStatus(DXGI_ERROR_WAS_STILL_DRAWING,false)==Waiting);
    CHECK(Preview11::readStatus(DXGI_ERROR_WAS_STILL_DRAWING,true)==Late);
    CHECK(Preview11::readStatus(DXGI_ERROR_DEVICE_REMOVED,true)==DeviceError);
    CHECK(Preview11::readStatus(S_OK,true)==Rendered);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&ctx)));
    for (auto format:{DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM}) {
        constexpr unsigned w=640,h=360;
        D3D11_TEXTURE2D_DESC desc{w,h,1,1,format,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET,0,0};
        ComPtr<ID3D11Texture2D> back,readback;
        CHECK(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&back)));
        desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)));
        const unsigned skin=format==DXGI_FORMAT_B8G8R8A8_UNORM?0xffb48070:0xff7080b4;
        std::vector<unsigned> pixels(w*h,skin);
        // A uniform frame cannot catch an interpolator reading the wrong register.
        for (unsigned y=0;y<180;++y)
            std::fill_n(pixels.begin()+y*w+192,128,0xff484848u);
        auto reset=[&]{ctx->UpdateSubresource(back.Get(),0,nullptr,pixels.data(),w*4,0);};
        auto sample=[&](unsigned x,unsigned y){
            ctx->CopyResource(readback.Get(),back.Get());
            D3D11_MAPPED_SUBRESOURCE map{};
            if(FAILED(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&map))) return 0u;
            unsigned v=static_cast<unsigned*>(map.pData)[y*(map.RowPitch/4)+x];
            ctx->Unmap(readback.Get(),0);
            return v;
        };
        auto data=std::make_unique<Channel>();
        auto& c=*data;
        c.paused=1;
        Preview11 gpu;
        RECT r{0,0,320,180};
        auto check=desc;
        back->GetDesc(&check);
        check.Format=DXGI_FORMAT_R10G10B10A2_UNORM;
        CHECK(!Preview11::supports(check,r));
        check.Format=format;
        check.MiscFlags=D3D11_RESOURCE_MISC_RESTRICTED_CONTENT;
        CHECK(!Preview11::supports(check,r));
        CHECK(!gpu.prepare(device.Get(),back.Get(),{0,0,1024,768}));
        CHECK(gpu.prepare(device.Get(),back.Get(),r));
        CHECK(gpu.tw==384 && gpu.th==216);
        reset();
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        CHECK(gpu.shrink(device.Get(),back.Get(),r,c)==Rendered);
        CHECK(c.rgb[0]==180 && c.rgb[1]==128 && c.rgb[2]==112);
        c.job.flags=8;
        Settings settings{0,100,0,true};
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,settings));
        CHECK((sample(100,100)&0xff00)>(skin&0xff00));
        CHECK(sample(400,250)==skin);
        CHECK(sample(220,100)==0xff484848u);
        reset();
        c.job.flags=0;
        std::fill_n(c.regions,gpu.tw*gpu.th,0x80008080u);
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,settings));
        CHECK(sample(100,100)==skin);
        std::fill_n(c.regions,gpu.tw*gpu.th,0x80ff8080u);
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,settings));
        CHECK((sample(100,100)&0xff00)>(skin&0xff00));
        reset();
        std::fill_n(c.regions,gpu.tw*gpu.th,0x8000ff80u);
        // A valid body mask can outlive the last visible face.
        c.job.flags=7;
        c.meshCount=0;
        c.jobShape.white=100;
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,Settings{0,0,0,true}));
        CHECK((sample(100,100)&0xff00)>(skin&0xff00));
        c.job.flags=7;c.meshCount=1;c.letters.visible[0]='A';
        for(auto& point:c.meshes[0]) point={192,108};
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,settings));
        CHECK(c.hit.points[0][0].x==.5f && c.hit.points[0][0].y==.5f);
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        ctx->IAGetPrimitiveTopology(&topology);
        CHECK(topology==D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        reset();
        c.job.flags=8;
        CHECK(gpu.draw(device.Get(),back.Get(),{80,40,400,220},c,settings));
        CHECK(sample(60,100)==skin);
        CHECK(sample(210,100)==0xff484848u);
        CHECK((sample(350,100)&0xff00)>(skin&0xff00));
        CHECK(gpu.prepare(device.Get(),back.Get(),{0,0,512,320}));
        CHECK(gpu.th==240);
    }
    std::cout<<"D3D11 preview pixels, crop, state, mesh and resize passed\n";
}
