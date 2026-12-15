#pragma once
#include <windows.h>
#include <bit>
#include <cstdint>
#include <stdexcept>

// Windows x64 C ABI for the digest-pinned MediaPipe Tasks 1.4.0 DLL.
// Only the image-mode calls used here are bound. The DLL is optional.
namespace pottrace::beauty::mp {
using Handle = void*;
struct Base {
    const char* buffer{};
    unsigned size{};
    const char* path{};
    int file=-1, delegate=1, environment=0, system=3;
    const char *version{}, *ca{}, *app{}, *appVersion{}, *npu{};
    int threads=3;
    bool xnnpack=true;
    const char *cache{}, *serialized{}, *token{};
    int gpu{};
    uintptr_t runtime{}, accelerator{};
    void* context{};
};
struct LandmarkOptions {
    Base base;
    int mode=1, faces=4;
    float detection=.60f, presence=.70f, tracking=.60f;
    bool blendshapes{}, transforms{};
    void *callback{}, *data{};
};
struct SegmentOptions {
    Base base;
    int mode=1;
    const char* locale="en";
    bool confidence=true, categories=false;
    void *callback{}, *data{};
};
struct Landmark {
    float x,y,z;
    bool hasVisibility;
    float visibility;
    bool hasPresence;
    float presence;
    char* name;
};
struct Landmarks { Landmark* points; uint32_t count; };
struct FaceResult {
    Landmarks* faces;
    uint32_t count;
    void* blends;
    uint32_t blendCount;
    void* matrices;
    uint32_t matrixCount;
};
struct PoseOptions {
    Base base;
    int mode=1, poses=1;
    float detection=.52f,presence=.55f,tracking=.55f;
    bool masks=true;
    void *callback{}, *data{};
};
struct PoseResult {
    Handle* masks;
    uint32_t maskCount;
    Landmarks* poses;
    uint32_t count;
    Landmarks* world;
    uint32_t worldCount;
};
static_assert(sizeof(PoseOptions)==184 && sizeof(PoseResult)==48);
struct SegmentResult {
    Handle* masks;
    uint32_t count;
    Handle categories;
    uint32_t hasCategories;
    float* scores;
    uint32_t scoreCount;
};
static_assert(sizeof(void*)==8 && sizeof(Base)==144 && sizeof(Landmark)==40);

class Module {
public:
    explicit Module(const wchar_t* path) :
        dll_(LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (!dll_) throw std::runtime_error("MediaPipe runtime unavailable");
    }
    ~Module() { FreeLibrary(dll_); }
    Module(const Module&)=delete;
    Module& operator=(const Module&)=delete;
    template<class T> T get(const char* symbol) {
        auto address=GetProcAddress(dll_,symbol);
        if (!address) throw std::runtime_error("MediaPipe version mismatch");
        return std::bit_cast<T>(address);
    }
private:
    HMODULE dll_;
};

struct Api {
    Module module;
    explicit Api(const wchar_t* path):module(path) {}
    using Status=int;
    using Error=char**;
    using Close=Status(*)(Handle,Error);
    using Dimension=int(*)(Handle);
    template<class T> using Create=Status(*)(T*,Handle*,Error);
    template<class T> using Infer=Status(*)(Handle,Handle,const void*,T*,Error);
    using CreateImage=Status(*)(int,int,int,const unsigned char*,int,Handle*,Error);
    using Data=Status(*)(Handle,const float**,Error);
    Create<LandmarkOptions> createFace=module.get<Create<LandmarkOptions>>("MpFaceLandmarkerCreate");
    Create<SegmentOptions> createSegment=module.get<Create<SegmentOptions>>("MpImageSegmenterCreate");
    Infer<FaceResult> detect=module.get<Infer<FaceResult>>("MpFaceLandmarkerDetectImage");
    Infer<SegmentResult> segment=module.get<Infer<SegmentResult>>("MpImageSegmenterSegmentImage");
    Close closeFace=module.get<Close>("MpFaceLandmarkerClose");
    Close closeSegment=module.get<Close>("MpImageSegmenterClose");
    void (*freeFaces)(FaceResult*)=module.get<void(*)(FaceResult*)>("MpFaceLandmarkerCloseResult");
    void (*freeMasks)(SegmentResult*)=module.get<void(*)(SegmentResult*)>("MpImageSegmenterCloseResult");
    CreateImage createImage=module.get<CreateImage>("MpImageCreateFromUint8Data");
    void (*freeImage)(Handle)=module.get<void(*)(Handle)>("MpImageFree");
    Dimension width=module.get<Dimension>("MpImageGetWidth");
    Dimension height=module.get<Dimension>("MpImageGetHeight");
    Dimension stride=module.get<Dimension>("MpImageGetWidthStep");
    Data data=module.get<Data>("MpImageDataFloat32");
};
}
