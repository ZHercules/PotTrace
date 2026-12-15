#include "BeautyFrame.h"
#include <array>
#include <algorithm>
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

void run(const wchar_t* path) {
    BeautyFrame filter(device.Get(), path);
    Picture input;
    const Pixel skin{186,133,106,211};
    input.fill(skin);
    constexpr UINT spot = 12 * width + 18;
    input[spot] = {199,146,119,211};
    input[spot + 15] = {253,253,253,255};
    input[spot + 20] = {20,102,210,255};
    input[spot + 25] = {0,0,0,255};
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
    auto smooth = render({100,0,0});
    check(smooth[spot].r < 199 && smooth[spot].r > 186, "small blemish not softly smoothed");
    check(smooth[spot+14] == skin, "hard edge bled into skin");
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
    check(!filter.apply({movie,1,version+1,{0,-1,0}}), "negative brightness accepted");
    check(!filter.apply({movie,1,version+1,{0,0,-51}}), "invalid tone accepted");
    check(!filter.apply({{99,1},1,version+1,natural}), "wrong player received command");
    check(!filter.present({21,2},2,borrowed.Get(), Signal::FullRangeSdr709) && render(off) == input, "preload replaced active frame");
    check(filter.present(movie,2,borrowed.Get(), Signal::FullRangeSdr709), "next frame unavailable");
    check(!filter.present(movie,1,borrowed.Get(), Signal::FullRangeSdr709), "out of order frame accepted");
    check(!filter.apply({movie,1,++version,soft}), "old pause command survived frame change");
    check(read(filter.apply({movie,2,++version,natural})) == replaced, "previous frame leaked");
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
