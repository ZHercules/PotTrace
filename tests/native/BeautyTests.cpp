#include "BeautyFrame.h"
#include "FaceRegions.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

using namespace pottrace::beauty;
namespace {
void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}
struct Pixel {
    unsigned char r, g, b, a;
    bool operator==(const Pixel&) const = default;
};
constexpr UINT width = 65, height = 33;
using Picture = std::array<Pixel, width * height>;
constexpr Target movie{21, 1};
constexpr Settings off{0,0,0}, natural{20,8,0}, clear{12,18,3}, soft{35,10,5};
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;

ComPtr<ID3D11Texture2D> upload(const Picture& pixels, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels.data(), width * sizeof(Pixel), 0};
    ComPtr<ID3D11Texture2D> result;
    check(SUCCEEDED(device->CreateTexture2D(&desc, &data, &result)), "fixture texture");
    return result;
}
Picture read(ID3D11Texture2D* texture) {
    check(texture != nullptr, "missing processed image");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    check(desc.Width == width && desc.Height == height && desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM, "output format");
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "staging");
    context->CopyResource(staging.Get(), texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "readback");
    Picture pixels{};
    for (UINT row = 0; row < height; ++row) {
        std::memcpy(&pixels[row * width], static_cast<char*>(mapped.pData) + row * mapped.RowPitch, width * sizeof(Pixel));
    }
    context->Unmap(staging.Get(), 0);
    return pixels;
}

void benchmark(const wchar_t* path) {
    BeautyFrame filter(device.Get(), path);
    check(filter.bind(movie), "benchmark binding");
    std::vector<Pixel> input(1920*1080, Pixel{186,133,106,255});
    input.back() = {199,146,119,255};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 1920;
    desc.Height = 1080;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{input.data(), 1920*sizeof(Pixel), 0};
    ComPtr<ID3D11Texture2D> source;
    check(SUCCEEDED(device->CreateTexture2D(&desc,&data,&source)), "1080p input");
    auto query = [](D3D11_QUERY kind) {
        ComPtr<ID3D11Query> result;
        D3D11_QUERY_DESC description{kind,0};
        check(SUCCEEDED(device->CreateQuery(&description,&result)), "timing query");
        return result;
    };
    auto wait = [](ID3D11Query* q, auto& value) {
        auto deadline = GetTickCount64()+2000;
        HRESULT status;
        while ((status = context->GetData(q, &value, sizeof(value), 0)) == S_FALSE) {
            check(GetTickCount64() < deadline, "GPU timing timeout");
            Sleep(1);
        }
        check(status == S_OK, "GPU timing unavailable");
    };
    auto scope = query(D3D11_QUERY_TIMESTAMP_DISJOINT);
    auto start = query(D3D11_QUERY_TIMESTAMP), end = query(D3D11_QUERY_TIMESTAMP);
    std::vector<double> times;
    for (unsigned i=1; i<=140; ++i) {
        context->Begin(scope.Get());
        context->End(start.Get());
        check(filter.present(movie,i,source.Get(), Signal::FullRangeSdr709), "1080p retention");
        check(filter.apply({movie,i,i,natural}) != nullptr, "1080p dispatch");
        context->End(end.Get());
        context->End(scope.Get());
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT frequency{};
        UINT64 before, after;
        wait(scope.Get(), frequency);
        wait(start.Get(), before);
        wait(end.Get(), after);
        if (i > 20 && !frequency.Disjoint && frequency.Frequency && after > before)
            times.push_back(1000.0*static_cast<double>(after-before)/static_cast<double>(frequency.Frequency));
    }
    check(times.size() >= 100, "insufficient valid GPU timestamps");
    std::sort(times.begin(),times.end());
    std::cout << "1080p SDR synthetic skin, GPU copy + dispatch, n=" << times.size()
              << " median_ms=" << times[times.size()/2]
              << " p95_ms=" << times[(times.size()*95+99)/100-1] << '\n';
}

void checkStrands(const wchar_t* path) {
    BeautyFrame filter(device.Get(),path);
    Picture input{};
    input.fill({156,114,106,201});
    FaceRegions mask{{movie,1},width,height,std::vector<RegionPixel>(width*height,{1,0,0,0})};
    for (UINT i=0;i<height;++i) {
        input[i*width+10]={128,86,78,201};
        for (UINT j=0;j<3;++j) input[i*width+26+j]={132,90,82,201};
        input[i*width+31+i]={132,90,82,201};
    }
    auto source=upload(input);
    check(filter.bind(movie) && filter.present(movie,1,source.Get(),Signal::FullRangeSdr709)
          && filter.setRegions(mask),"strand input");
    uint64_t rev=0;
    for (bool precise : {false,true}) for (int smooth : {0,20,100}) {
        auto output=read(filter.apply({movie,1,++rev,{smooth,100,0,precise}}));
        for (UINT x:{10u,27u,47u}) {
            const UINT p=16*width+x;
            check(output[p].g<=input[p].g+3,"lift or smoothing painted over a hair strand");
        }
        check(output[16*width+16].g>=128,"skin beside a strand lost its lift");
    }
    // A broader lock can completely cover the first ring of taps. Its
    // tangent stays dark while its flanks brighten. A round spot should
    // still receive smoothing even at the same contrast.
    input.fill({156,114,106,201});
    for (UINT y=0;y<height;++y) for (UINT x=0;x<width;++x)
        if ((x>=10 && x<=18) || (x>=39 && x<=47 && y>=12 && y<=20))
            input[y*width+x]={125,83,75,201};
    source=upload(input);
    mask.key.frame=2;
    check(filter.present(movie,2,source.Get(),Signal::FullRangeSdr709) && filter.setRegions(mask),
          "broad strand input");
    auto result=read(filter.apply({movie,2,++rev,{100,100,0,true}}));
    check(result[16*width+14].g<=86 && result[16*width+43].g>=96 &&
          result[16*width+25].g>=128,"broad strand, cheek or round spot response");
}
void checkChromaBlocks(const wchar_t* path) {
    BeautyFrame filter(device.Get(),path);
    check(filter.bind(movie),"block test target");
    uint64_t id=0, revision=0;
    // Constant green, alternating red/blue quantization blocks. Any new
    // green variation comes from the pass, not the input.
    double worst=0, wall=0, cheek=255;
    for (const int amplitude : {2,4}) for (UINT block : {4u,8u,16u}) {
        for (Pixel tone : {Pixel{130,120,121,211}, Pixel{82,69,73,211},
                           Pixel{140,124,128,211}, Pixel{101,78,81,211}}) {
            Picture input{};
            for (UINT y=0;y<height;++y) for (UINT x=0;x<width;++x) {
                int sign=((x/block+y/block)%2) ? 1 : -1;
                input[y*width+x]={BYTE(tone.r+amplitude*sign),tone.g,BYTE(tone.b-sign),tone.a};
            }
            auto source=upload(input);
            check(filter.present(movie,++id,source.Get(),Signal::FullRangeSdr709),"chroma input");
            for (int strength : {0,100}) {
                auto result=read(filter.apply({movie,id,++revision,{strength,100,0}}));
                double sum=0, energy=0;
                int count=0;
                for (UINT y=6;y<height-6;++y) for (UINT x=12;x<width-12;++x) {
                    auto p=result[y*width+x];
                    check(p.a==tone.a,"alpha changed in basic pass");
                    const int change=p.g-tone.g;
                    sum+=change;
                    energy+=change*change;
                    ++count;
                }
                double mean=sum/count;
                worst=std::max(worst,std::sqrt(std::max(0.,energy/count-mean*mean)));
                if (tone.g==120) wall=std::max(wall,mean);
                if (tone.g==78) cheek=std::min(cheek,mean);
            }
        }
    }
    std::cout<<"Basic lift block deviation="<<worst<<" near-neutral gain="<<wall
             <<" skin gain="<<cheek<<std::endl;
    check(worst<1.5 && wall<2 && cheek>=15,"chroma blocks became visible brightness patches");
}
void checkTexture(const wchar_t* path) {
    BeautyFrame filter(device.Get(),path);
    Picture input{};
    FaceRegions mask{{movie,1},width,height,std::vector<RegionPixel>(width*height)};
    // Deterministic luma and chroma fluctuations on two flat skin tones.
    uint32_t seed=923;
    auto noise=[&]() {seed=1664525u*seed+1013904223u; return int(seed>>28)-8;};
    for (UINT y=0;y<height;++y) for (UINT x=0;x<width;++x) {
        const auto i=y*width+x;
        int v=noise();
        if (x<23) input[i]={BYTE(82+v+noise()),BYTE(65+v),BYTE(69+v+noise()),201};
        else if (x<44) input[i]={BYTE(151+v+noise()),BYTE(98+v),BYTE(76+v+noise()),201};
        else {
            int blotch=x>=50 && x<=58 && y>=12 && y<=20 ? 16 : 0;
            input[i]={BYTE(171+blotch),BYTE(130+blotch),BYTE(109+blotch),201};
        }
        mask.pixels[i].skin=1;
    }
    for (UINT y=0;y<4;++y) for (UINT x=0;x<width;++x)
        input[y*width+x]=x<20 ? Pixel{94,76,79,201} : Pixel{82,82,82,201};
    auto source=upload(input);
    check(filter.bind(movie) && filter.present(movie,1,source.Get(),Signal::FullRangeSdr709) &&
          filter.setRegions(mask),"test texture setup");
    uint64_t rev=0;
    auto render=[&](Settings s){return read(filter.apply({movie,1,++rev,s}));};
    auto light=render({0,100,0,true}), basic=render({0,100,0}), strong=render({100,0,0,true});
    auto medium=render({55,0,0,true});
    auto contrast=[](const Picture& frame,UINT left,bool chroma) {
        double total=0;
        for (UINT y=8;y<25;++y) for (UINT x=left;x<left+9;++x) {
            auto a=frame[y*width+x], b=frame[y*width+x+1];
            int diff=chroma ? (a.r-a.b)-(b.r-b.b) : a.g-b.g;
            total+=diff*diff;
        }
        return std::sqrt(total/(9*17));
    };
    auto ratio=[&](const Picture& output,UINT left,bool color=false){
        return contrast(output,left,color)/contrast(input,left,color);
    };
    constexpr auto patch=16*width+54;
    double gain=0;
    for (UINT y=8;y<25;++y) for (UINT x=7;x<16;++x)
        gain+=light[y*width+x].g-input[y*width+x].g;
    gain/=9*17;
    std::cout<<"Lift gain="<<gain<<" noise ratios (dark, color, basic)="
             <<ratio(light,7)<<","<<ratio(light,7,true)<<","<<ratio(basic,28)
             <<" smooth="<<ratio(strong,7)<<" broad patch (0/55/100)="
             <<int(input[patch].g)<<"/"<<int(medium[patch].g)<<"/"<<int(strong[patch].g)<<std::endl;
    check(gain>=15 && ratio(light,7)<.76 && ratio(light,7,true)<.72 &&
          ratio(basic,28)<.85, "strong lift amplified or retained visible grain");
    std::cout<<"Dim skin and grey gains="<<basic[10].g-input[10].g<<","<<basic[30].g-input[30].g<<std::endl;
    check(basic[10].g>input[10].g+10 && basic[30]==input[30],
          "dim facial tones missed or neutral region brightened");
    check(ratio(strong,7)<.33 && ratio(strong,7,true)<.33 && strong[patch].g<=140 &&
          strong[patch].g<medium[patch].g && medium[patch].g<input[patch].g,
          "strong smoothing lost chroma or wide texture response");
    check(strong[patch].a==201 && render(off)==input, "texture adjustments did not reset");
    // A broader, low-contrast patch typical of a close-up. The upper
    // slider range should soften it without spreading across a dark line.
    for (UINT y=0;y<height;++y) for (UINT x=0;x<width;++x) {
        const bool inside=x>=24 && x<=38 && y>=9 && y<=23;
        input[y*width+x]=inside ? Pixel{187,146,125,201} : Pixel{171,130,109,201};
        if (x==46) input[y*width+x]={40,30,24,201};
    }
    source=upload(input);
    mask.key.frame=2;
    check(filter.present(movie,2,source.Get(),Signal::FullRangeSdr709) && filter.setRegions(mask),
          "close-up input");
    auto closeup=read(filter.apply({movie,2,++rev,{100,0,0,true}}));
    check(closeup[16*width+31].g<=142 && closeup[16*width+45]==input[16*width+45] &&
          closeup[16*width+46]==input[16*width+46], "close-up smoothing or contour guard");
}
void run(const wchar_t* path) {
    checkStrands(path);
    checkChromaBlocks(path);
    checkTexture(path);
    BeautyFrame filter(device.Get(), path);
    Picture input;
    const Pixel skin{186,133,106,211};
    input.fill(skin);
    constexpr UINT spot = 12 * width + 18;
    input[spot] = {199,146,119,211};
    input[spot + 15] = {253,253,253,255};
    input[spot + 20] = {20,102,210,255};
    input[spot + 25] = {0,0,0,255};
    // The nearest eight pixels are identical to the centre. A one-pixel
    // blur cannot soften this wider patch, even with its slider at 100.
    constexpr UINT patch = 24 * width + 35;
    for (int j=-2;j<=2;++j) for (int i=-2;i<=2;++i)
        input[patch+j*width+i] = {199,146,119,211};
    auto borrowed = upload(input);
    check(!filter.present(movie, 1, borrowed.Get(), Signal::FullRangeSdr709) && !filter.retained(), "disabled component kept a frame");
    check(!filter.bind({0,1}), "invalid player accepted");
    check(filter.bind(movie), "valid target rejected");
    check(filter.present(movie, 1, borrowed.Get(), Signal::FullRangeSdr709) && filter.retained(), "first frame not retained");
    Picture replaced{};
    context->UpdateSubresource(borrowed.Get(), 0, nullptr, replaced.data(), width * sizeof(Pixel), 0);
    uint64_t version = 0;
    auto render = [&](Settings s) { return read(filter.apply({movie,1,++version,s})); };
    check(render(off) == input, "decoder reuse corrupted original");
    Settings faceOnly{0,100,0,true};
    check(render(faceOnly)==input, "missing model fell back to global color");
    FaceRegions areas{{movie,1},width,height,std::vector<RegionPixel>(width*height)};
    areas.pixels[0]={1,0,0,0};
    areas.pixels[1]={-1,0,0,0};
    areas.pixels[patch]={1,0,0,0};
    areas.pixels[spot-1]={0,-1,1.f/width,0};
    areas.pixels[spot+1]={0,1,-1.f/width,0};
    areas.key.frame=2;
    check(!filter.setRegions(areas), "future result accepted");
    areas.key={movie,1};
    check(filter.setRegions(areas), "cannot attach current regions");
    auto faceLight=render(faceOnly);
    check(faceLight[0].g>skin.g && faceLight[1]==skin && faceLight[2]==skin, "face mask not isolated");
    faceOnly.body=true;
    check(render(faceOnly)[1].g>skin.g, "opt-in body missing");
    auto eyes=render({0,0,0,true,false,0,100});
    check(eyes[spot-1]==input[spot] && eyes[spot+1]==skin, "eyes affected jaw");
    auto slim=render({0,0,0,true,false,100,0});
    check(slim[spot+1]==input[spot] && slim[spot-1]==skin, "jaw affected eyes");
    check(render({0,0,0,true,false,0,100})==eyes && render(off)==input, "geometry accumulated");
    check(!filter.apply({movie,1,++version,{0,0,0,true,false,101,0}}), "unsafe jaw value");
    check(!filter.apply({movie,1,++version,{0,0,0,false,false,0,10}}), "geometry without analysis");
    auto preciseMid = render({50,0,0,true});
    auto preciseMax = render({100,0,0,true});
    check(preciseMid[patch].r <= 196 && preciseMax[patch].r <= 194 &&
          preciseMax[patch].r < preciseMid[patch].r && preciseMax[patch].r > skin.r,
          "precision smoothing too weak on a five-pixel blemish");
    check(preciseMax[patch+1] == input[patch+1] && preciseMax[spot] == input[spot] &&
          preciseMax[patch].a == skin.a && render(off)==input, "strong smoothing crossed mask or failed to reset");
    auto smooth = render({100,0,0});
    check(smooth[patch].r <= 194 && smooth[patch].r > skin.r, "wide smoothing unavailable in basic mode");
    check(smooth[spot].r < 199 && smooth[spot].r > 186, "small blemish not softly smoothed");
    check(smooth[spot+14] == skin, "hard edge bled into skin");
    auto detail = render({-100,0,0});
    check(detail[spot].r>input[spot].r && detail[spot+20]==input[spot+20],"negative smoothing detail or edge guard");
    auto dark = render({0,-100,0});
    check(dark[0].g<skin.g && dark[0].r<skin.r && dark[0].a==skin.a,"reverse brightness");
    auto bright = render({0,100,0});
    check(bright[0].r > skin.r && bright[0].g > skin.g && bright[0].a == skin.a, "midtones or alpha");
    auto warm = render({0,0,50}), cool = render({0,0,-50});
    check(warm[0].r > skin.r && warm[0].b < skin.b && cool[0].r < skin.r && cool[0].b > skin.b, "warmth sign");
    auto full = render({100,100,50});
    for (auto i : {spot+15, spot+20, spot+25}) check(full[i] == input[i], "text, background or black changed");
    const auto baseline = render(natural);
    check(baseline != input && render(clear) != baseline && render(soft) != baseline, "indistinguishable presets");
    for (int i=0; i<100; ++i) {
        render({i, 100-i, i-50});
        check(render(natural) == baseline && render(off) == input && filter.retained(), "accumulation or bypass lost original");
    }
    check(!filter.apply({movie,1,version,soft}), "replayed revision accepted");
    check(!filter.apply({movie,1,version+1,{101,0,0}}), "unsafe setting accepted");
    check(!filter.apply({movie,1,version+1,{0,-101,0}}), "invalid brightness accepted");
    check(!filter.apply({movie,1,version+1,{0,0,-101}}), "invalid tone accepted");
    check(!filter.apply({{99,1},1,version+1,natural}), "wrong player received command");
    check(!filter.present({21,2},2,borrowed.Get(), Signal::FullRangeSdr709) && render(off) == input, "preload replaced active frame");
    context->UpdateSubresource(borrowed.Get(),0,nullptr,input.data(),width*sizeof(Pixel),0);
    check(filter.present(movie,2,borrowed.Get(), Signal::FullRangeSdr709), "next frame unavailable");
    check(!filter.setRegions(areas) && read(filter.apply({movie,2,++version,faceOnly}))==input,
        "old face leaked onto next frame");
    context->UpdateSubresource(borrowed.Get(),0,nullptr,replaced.data(),width*sizeof(Pixel),0);
    check(!filter.present(movie,1,borrowed.Get(), Signal::FullRangeSdr709), "out of order frame accepted");
    check(!filter.apply({movie,1,++version,soft}), "old pause command survived frame change");
    check(filter.present(movie,3,borrowed.Get(),Signal::FullRangeSdr709), "third frame unavailable");
    check(read(filter.apply({movie,3,++version,natural})) == replaced, "previous frame leaked");
    check(filter.bind({21,2}) && !filter.retained(), "seek or graph change kept old frame");
    check(!filter.present(movie,3,borrowed.Get(), Signal::FullRangeSdr709), "previous graph was able to submit");
    check(filter.present({21,2},1,borrowed.Get(), Signal::FullRangeSdr709), "post-seek frame unavailable");
    auto unknown = upload(input, DXGI_FORMAT_B8G8R8A8_UNORM);
    check(!filter.present({21,2},2,unknown.Get(), Signal::FullRangeSdr709) && !filter.retained(), "unsupported input left a stale image");
    check(!filter.apply({{21,2},1,999,natural}), "unexpected output for missing frame");
    check(filter.bind({22,1}) && filter.present({22,1},1,borrowed.Get(), Signal::FullRangeSdr709), "target switch");
    check(!filter.present({22,1},2,borrowed.Get(),Signal::Hdr) && !filter.retained(), "HDR cached");
    check(!filter.present({22,1},3,borrowed.Get(),Signal::Unknown), "unknown color space accepted");
    check(filter.present({22,1},4,borrowed.Get(),Signal::FullRangeSdr709), "cannot recover after HDR");
    filter.reset();
    check(!filter.retained() && !filter.present({22,1},2,borrowed.Get(), Signal::FullRangeSdr709), "disable kept target");
}
}
int wmain(int argc, wchar_t** argv) {
    try {
        check(argc == 3, "BeautyTests shader.hlsl warp|hardware");
        const bool warp = std::wstring_view(argv[2]) == L"warp";
        D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        auto hr = D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr,
            0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr)) {
            std::cerr << "Device failed 0x" << std::hex << hr << '\n';
            return 2;
        }
        run(argv[1]);
        if (!warp) benchmark(argv[1]);
        std::cout << (warp ? "WARP" : "Hardware") << " D3D11 offline pixel and lifetime checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
