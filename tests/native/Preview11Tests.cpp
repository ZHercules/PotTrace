#include "Preview11.h"
#include "MakeupProtocol.h"
#include <iostream>
#include <string_view>
#include <vector>
using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;

#define CHECK(condition) do { if (!(condition)) { std::cerr << "Failed: " #condition << " at " << __LINE__ << '\n'; return 1; } } while (0)

// A cropped SDR ramp with fine texture, a protected hole and a nonopaque
// alpha channel. Use actual GPU output for the material comparisons.
static int makeupPixels(ID3D11Device* device,ID3D11DeviceContext* ctx) {
    constexpr unsigned w=192,h=108,mw=128,mh=64,x0=32,y0=22,n=mw*mh;
    constexpr RECT r{12,8,12+w,8+h};
    constexpr unsigned pitch=w+24;
    using Pixels=std::vector<uint32_t>;
    Pixels input(pitch*(h+16),0xff182430u);
    auto index=[](unsigned x,unsigned y){return (r.top+y)*pitch+r.left+x;};
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const auto v=unsigned(std::clamp(3*int(y)-36,5,220))+(x%2)*9;
        input[index(x,y)]=0xb3000000u|((v-4)<<16)|(v<<8)|(v+25);
    }
    D3D11_TEXTURE2D_DESC desc{pitch,h+16,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
                              D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET,0,0};
    ComPtr<ID3D11Texture2D> back,read;
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&back)));
    desc.Usage=D3D11_USAGE_STAGING;
    desc.BindFlags=0;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&read)));
    Preview11 gpu;
    CHECK(gpu.prepare(device,back.Get(),r));
    Pixels field(gpu.tw*gpu.th,pack({})),result(input.size());
    MakeupFrame frame;
    frame.pixels.resize(3*n);
    // Use a nonconsecutive slice. The first three faces have no visible ROI.
    frame.lips[3]={float(x0)/w,float(y0)/h,float(x0+mw)/w,float(y0+mh)/h,mw,mh,0};
    frame.face[3]=frame.lips[3];
    frame.face[3].offset=n;
    for (unsigned y=0;y<mh;++y) for (unsigned x=0;x<mw;++x) {
        const auto p=y*mw+x,u=x*255/(mw-1),v=y*255/(mh-1);
        const bool hole=x>=60 && x<68;
        frame.pixels[p]=hole?0:(v<<24)|(u<<16)|(v<<8)|255;
        frame.pixels[p+n]=hole?0:0xffffffffu;
        frame.pixels[p+2*n]=hole?0:0xff000000u|(v<<16)|(u<<8)|255;
    }
    CHECK(frame.valid());
    auto draw=[&](ShapeSettings shape={},Settings settings={0,0,0,true}) {
        ctx->UpdateSubresource(back.Get(),0,nullptr,input.data(),pitch*4,0);
        if (!gpu.drawRegions(device,back.Get(),r,field.data(),shape,settings,nullptr,&frame)) return false;
        ctx->CopyResource(read.Get(),back.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&map))) return false;
        for (unsigned y=0;y<h+16;++y)
            memcpy(result.data()+y*pitch,static_cast<uint8_t*>(map.pData)+y*map.RowPitch,pitch*4);
        ctx->Unmap(read.Get(),0);
        return true;
    };
    const auto patch=index(72,56),hole=index(95,56),outside=index(29,56);
    auto green=[](uint32_t pixel){return int((pixel>>8)&255);};
    auto texture=[&](const Pixels& image){return green(image[patch+1])-green(image[patch]);};
    // Local placements are rasterized on the CPU. Lip and foundation
    // distribution, and all six material selectors, are GPU operations.
    constexpr uint32_t colors[]={0xc01c36,0xf4c4a2,0xd73055,0x542d70,0xffefce,0x74493d};
    constexpr uint8_t finishes[]={10,10,4,5,4,2};
    for (unsigned layer=0;layer<6;++layer) {
        frame.look={};
        auto& l=frame.look.layers[layer];
        l.color=colors[layer];
        std::vector<Pixels> distributions;
        for (l.style=0;l.style<(layer<2?5:1);++l.style) {
            Pixels plain;
            std::vector<Pixels> materials;
            for (l.finish=0;l.finish<finishes[layer];++l.finish) {
                for (int strength:{0,100}) {
                    l.strength=uint8_t(strength);
                    Pixels negative;
                    for (int amount:{-100,0,100}) {
                        l.amount=amount;
                        CHECK(draw());
                        if (!amount) { CHECK(result==input); continue; }
                        CHECK(result[patch]!=input[patch] && (result[patch]>>24)==0xb3);
                        CHECK(result[hole]==input[hole] && result[outside]==input[outside]);
                        if (amount<0) { negative=result; continue; }
                        int direction=0;
                        for (unsigned shift:{0,8,16}) {
                            auto channel=[&](uint32_t c){return int((c>>shift)&255);};
                            direction+=(channel(result[patch])-channel(input[patch]))*
                                       (channel(negative[patch])-channel(input[patch]));
                        }
                        CHECK(direction<0);
                        if (!strength) {
                            if (plain.empty()) plain=result;
                            CHECK(result==plain);
                        } else {
                            CHECK(result!=plain);
                            CHECK(std::find(materials.begin(),materials.end(),result)==materials.end());
                            materials.push_back(result);
                        }
                    }
                }
            }
            if (layer==0 && l.style==1) {
                // Matte preserves creases better than mist. A mirror
                // peak is narrower than wet gloss and stays off dark lips.
                CHECK(texture(materials[0])>texture(materials[1])+2);
                const auto dark=index(72,24),mid=index(72,62),high=index(72,84);
                CHECK(materials[6][dark]==plain[dark]);
                CHECK(green(materials[6][mid])<green(materials[5][mid]));
                CHECK(green(materials[6][high])>green(materials[5][high]));
            }
            CHECK(std::find(distributions.begin(),distributions.end(),plain)==distributions.end());
            distributions.push_back(plain);
        }
        if (!layer) {
            CHECK(green(distributions[0][patch])>green(distributions[1][patch])+10);
            const auto outer=index(72,27),inner=index(72,81);
            CHECK(green(distributions[2][outer])>green(distributions[1][outer]));
            CHECK(distributions[2][inner]==distributions[1][inner]);
            CHECK(green(distributions[4][outer])>green(distributions[2][outer]));
        }
    }
    frame.look={};
    auto& lip=frame.look.layers[0];
    lip={100,0xe00d23,0x1637d4,3,0,0,1};
    auto redBlue=[](uint32_t p){return int(p&255)-int((p>>16)&255);};
    CHECK(draw());
    CHECK(redBlue(result[index(38,56)])>80 && redBlue(result[index(154,56)])<-80);
    lip.flags=3;
    CHECK(draw());
    CHECK(redBlue(result[index(72,26)])>80 && redBlue(result[index(72,82)])<-80);
    lip={60,colors[0],0,1,7,40,0};
    CHECK(draw());
    const auto pearl=result;
    for (int i=0;i<120;++i) CHECK(draw() && pearl==result);
    // A 6.72-pixel warp takes a sample from outside to inside the lip.
    // Filtering across the leading edge of a protected texel must stay clear.
    std::fill(field.begin(),field.end(),pack({0,0,.035f,0}));
    CHECK(draw({},Settings{0,0,0,true,false,100,0}));
    const auto shifted=result;
    lip.amount=0;
    CHECK(draw({},Settings{0,0,0,true,false,100,0}));
    CHECK(shifted[outside]!=result[outside]);
    CHECK(shifted[index(85,56)]==result[index(85,56)]);
    // One eyelid texel is eligible for shadow only. Bilinear filtering
    // must not import the foundation from its neighbor after the warp.
    const auto protectedPixel=index(85,56);
    const auto eyelid=n+(56-y0)*mw+60;
    const auto bare=result[protectedPixel];
    frame.pixels[eyelid]=0x00ff0000;
    frame.pixels[eyelid+n]=0xff808000u;
    frame.look.layers[1]={100,colors[1]};
    CHECK(draw({},Settings{0,0,0,true,false,100,0}) && result[protectedPixel]==bare);
    frame.look.layers[3]={100,colors[3]};
    CHECK(draw({},Settings{0,0,0,true,false,100,0}) && result[protectedPixel]!=bare);
    frame.pixels[eyelid+n]=0;
    CHECK(draw({},Settings{0,0,0,true,false,100,0}) && result[protectedPixel]==bare);
    frame.look.layers[1]={100,colors[1],0,2,1,100};
    frame.look.layers[3]={};
    std::fill(field.begin(),field.end(),pack({1,0,0,0}));
    CHECK(draw({},Settings{-100,0,0,true}) && texture(result)>texture(input));
    CHECK(draw({},Settings{100,0,0,true}) && texture(result)<texture(input));
    frame.look.layers[1]={};
    // A thin dark strand between the landmarks crosses an otherwise
    // eligible eyelid. There is no skin coverage anywhere in this draw.
    std::fill(field.begin(),field.end(),pack({}));
    const auto clean=input;
    for (unsigned y=40;y<72;++y) input[index(72,y)]=0xb3424755u;
    frame.look.layers[3]={100,colors[3],0,0,3,100};
    CHECK(draw() && result[patch]==input[patch] && result[patch+1]!=input[patch+1]);
    // Lip-only draws must also check the full-resolution input for hair.
    frame.look={};
    lip={100,colors[0],0,1};
    CHECK(draw() && result[patch]==input[patch] && result[patch+1]!=input[patch+1]);
    input=clean;
    // A soft-focus base and powder blush fall on the same fine ridges.
    // Together they may smooth them but must preserve the contrast sign.
    frame.look={};
    frame.look.layers[1]={100,colors[1],0,2,2,100};
    frame.look.layers[2]={100,colors[2],0,0,0,100};
    CHECK(draw() && texture(result)>0 && texture(result)<texture(input));
    std::fill(field.begin(),field.end(),pack({1,0,0,0}));
    CHECK(draw({},Settings{0,100,0,true}) && texture(result)>=0);
    CHECK(draw({},Settings{35,0,0,true}) && texture(result)>=0);
    frame.look={};
    lip={0,colors[0],0,1,7,40,0};
    std::fill(field.begin(),field.end(),pack({0,1,0,0},true));
    CHECK(draw({.blush=100}));
    const auto classic=result;
    lip.amount=60;
    CHECK(draw({.blush=100}));
    CHECK(result[outside]==classic[outside] && classic[outside]!=input[outside]);
    CHECK(result[patch]!=classic[patch] && result[patch]!=pearl[patch]);
    frame.lips[3].offset=UINT_MAX;
    CHECK(draw({.blush=100}) && result==classic);
    // Six adjacent strips use all three textures in the same draw.
    // Removing a layer must leave the other five exactly as rendered.
    frame.lips[3].offset=0;
    std::fill(field.begin(),field.end(),pack({}));
    for (unsigned x=0;x<mw;++x) {
        const auto part=std::min(x/20,5u);
        const auto p=(56-y0)*mw+x;
        frame.pixels[p]=part?0:0x808080ffu;
        frame.pixels[n+p]=part>0 && part<5?255u<<(8*(part-1)):0;
        frame.pixels[2*n+p]=part==5?0xff8080ffu:0xff808000u;
    }
    for (unsigned i=0;i<6;++i) frame.look.layers[i]={70,colors[i],0,0,0,60};
    CHECK(draw());
    const auto all=result;
    for (unsigned i=0;i<6;++i) {
        frame.look.layers[i].amount=0;
        CHECK(draw());
        for (unsigned j=0;j<6;++j) {
            const auto p=index(x0+10+20*j,56);
            CHECK(all[p]!=input[p] && result[p]==(i==j?input[p]:all[p]));
        }
        frame.look.layers[i].amount=70;
    }
    frame.lips[0]=frame.lips[3]; // ambiguous overlapping people
    CHECK(draw() && result[index(x0+10,56)]==input[index(x0+10,56)]);
    frame.lips[0]={};
    // Shift the footprint 0.45 texels in both directions. A strong lower
    // neighbor pushes the bilinear coverage above the nearest value, even
    // though both right-hand taps are zero-filled exclusions.
    for (auto* t:{&frame.lips[3],&frame.face[3]}) {
        t->left-=.45f/w; t->right-=.45f/w;
        t->top-=.45f/h; t->bottom-=.45f/h;
    }
    const auto edgePixel=(56-y0)*mw+72-x0;
    for (auto p:{edgePixel,edgePixel+mw}) {
        const auto coverage=p==edgePixel?64u:255u;
        frame.pixels[p]=0x80fa8000u|coverage; // u = 250/255
        frame.pixels[p+n]=0x00ff0000;
        frame.pixels[p+2*n]=(coverage<<24)|0x00658300u; // center of a glitter fleck
        frame.pixels[p+1]=frame.pixels[p+n+1]=frame.pixels[p+2*n+1]=0;
    }
    frame.look={};
    lip={100,0xff0000,0x0000ff,3,0,0,1};
    CHECK(draw() && result[patch]!=input[patch] && result[patch+1]==input[patch+1]);
    const auto gradient=result[patch];
    lip={100,0x0500fa,0,1}; // the same gradient color at u = 250/255
    CHECK(draw() && result[patch]==gradient);
    frame.look={};
    frame.look.layers[3]={100,colors[3],0,0,3,100};
    CHECK(draw() && result[patch]!=input[patch]);
    const auto glitter=result[patch];
    // Supplying valid UVs on adjacent skin, still with no eye shadow
    // there, must leave the original particle at the same coordinate.
    for (auto p:{edgePixel,edgePixel+mw}) {
        frame.pixels[p+n+1]=0x000000ff;
        frame.pixels[p+2*n+1]=0xff658300u;
    }
    CHECK(draw() && result[patch]==glitter);
    // The last column of a smaller tile is clamped to its center.
    // A previous, larger upload must not steer its vertical interpolation.
    frame.look={};
    lip={100,0xff0000,0x0000ff,3,0,0,1};
    auto& crop=frame.lips[3];
    const auto large=crop;
    auto shrink=[&]{
        crop={71.f/w,(55.f-.45f)/h,73.f/w,(58.f-.45f)/h,2,3,0};
        for(unsigned i=0;i<6;++i)frame.pixels[i]=i<4?0x80fa80ffu:0x800580ffu;
        return draw();
    };
    std::fill_n(frame.pixels.begin(),n,0xffffffffu);
    CHECK(draw() && shrink());
    const auto edgeColor=result[patch];
    crop=large;
    std::fill_n(frame.pixels.begin(),n,0u);
    CHECK(draw() && shrink() && result[patch]==edgeColor && edgeColor!=input[patch]);
    return 0;
}

int main(int argc,char** argv) {
    // A busy staging texture must only skip one frame. Device errors shut
    // down the entire preview session, including edits and identity tracking.
    CHECK(Preview11::readStatus(DXGI_ERROR_WAS_STILL_DRAWING,false)==Waiting);
    CHECK(Preview11::readStatus(DXGI_ERROR_WAS_STILL_DRAWING,true)==Late);
    CHECK(Preview11::readStatus(DXGI_ERROR_DEVICE_REMOVED,true)==DeviceError);
    CHECK(Preview11::readStatus(S_OK,true)==Rendered);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    const bool hardware=argc==2 && std::string_view(argv[1])=="hardware";
    const auto driver=hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,driver,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&ctx)));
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
        // Scene grading always uses the current final viewport, including
        // a frame with no face and an already composited reserve frame.
        for (int sign:{-1,1}) {
            reset();
            const auto k=static_cast<int8_t>(100*sign);
            CHECK(gpu.grade(device.Get(),back.Get(),r,{k,0,0}));
            CHECK((int(sample(220,100)&255)-0x48)*sign>10);
            CHECK(sample(400,250)==skin);
            reset();
            CHECK(gpu.grade(device.Get(),back.Get(),r,{0,k,0}));
            const auto value=sample(220,100);
            int red=int((value>>16)&255),blue=int(value&255);
            if(format==DXGI_FORMAT_R8G8B8A8_UNORM) std::swap(red,blue);
            CHECK((red-blue)*sign>20);
        }
        reset();
        CHECK(gpu.grade(device.Get(),back.Get(),r,{}));
        CHECK(sample(100,100)==skin && sample(220,100)==0xff484848u);
        CHECK(!gpu.grade(device.Get(),back.Get(),r,{101,0,0}));
        CHECK(gpu.shrink(device.Get(),back.Get(),r,c)==Rendered);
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
        c.jobShape.white=0;
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,Settings{0,-100,0,true}));
        CHECK((sample(100,100)&0xff00)<(skin&0xff00));
        c.jobShape.white=100;
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,Settings{0,-100,0,true}));
        CHECK(sample(100,100)==skin);
        c.jobShape={.lipstick=100};
        for (float sign:{1.f,-1.f}) {
            std::fill_n(c.regions,gpu.tw*gpu.th,pack({0,sign,0,0},true));
            CHECK(gpu.draw(device.Get(),back.Get(),r,c,Settings{0,0,0,true,false,100,100}));
            CHECK((int(sample(100,100)&0xff00)-int(skin&0xff00))*sign<0);
        }
        std::fill_n(c.regions,gpu.tw*gpu.th,pack({},true));
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,settings));
        CHECK(sample(100,100)==skin);
        c.jobShape={};
        c.job.flags=0;
        std::fill_n(c.regions,gpu.tw*gpu.th,pack({}));
        CHECK(!gpu.makeup.shader);
        MakeupFrame paint;
        paint.look.layers[0]={100,0xd51f21,0,1};
        paint.lips[0]={.1f,.3f,.5f,.8f,1,1,0};
        paint.pixels={0x808080ffu};
        CHECK(gpu.draw(device.Get(),back.Get(),r,c,Settings{0,0,0,true},&paint));
        CHECK(gpu.makeup.lip.texture && !gpu.makeup.face.texture);
        const auto lips=sample(100,100);
        const auto redShift=format==DXGI_FORMAT_B8G8R8A8_UNORM?16:0;
        CHECK(((lips>>redShift)&255)>180 && (lips&0xff00)<(skin&0xff00));
        CHECK(sample(26,100)==skin && sample(220,100)==0xff484848u);
        c.job.flags=bodyMeshFlag|brushGuideFlag;
        c.poseStatus=LONG(ShapeStatus::Applied);
        for (auto i:{11,12,23,24}) c.bodyGrid.visible|=uint64_t(1)<<i;
        c.bodyGrid.joints[11]={80,50};c.bodyGrid.joints[12]={160,50};
        c.bodyGrid.joints[23]={90,150};c.bodyGrid.joints[24]={150,150};
        bool guide=false;
        CHECK(overlayGeometry([&](const Vertex* vertices,unsigned count,bool lines,bool indexed=true) {
            if (lines && !indexed && count==132) {
                guide=true;
                return std::abs(vertices[0].x-(150.4f*320/384-.5f))<.01f;
            }
            return true;
        },r,c,settings,gpu.tw,gpu.th) && guide);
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
        CHECK(!gpu.makeup.shader && !gpu.makeup.lip.texture);
    }
    CHECK(makeupPixels(device.Get(),ctx.Get())==0);
    std::cout<<(hardware?"Hardware":"WARP")<<" D3D11 preview pixels, crop, state, mesh, resize and makeup materials passed\n";
}
