#include "PersonSync.h"
#include "ModelWorker.h"
#ifdef POTTRACE_SFACE
#include <onnxruntime_c_api.h>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>
#endif

namespace pottrace::beauty {
#ifdef POTTRACE_SFACE
namespace {
constexpr int side=112,plane=side*side;
// Five canonical SFace coordinates in the OpenCV FaceRecognizerSF convention.
// Fit an inverse similarity transform directly, then sample the unedited RGB.
bool alignFace(const Face& f,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
               std::vector<float>& data) {
    if (!f.usable(w,h) || f.landmarks.size()!=meshPoints || rgb.size()!=3ull*w*h) return false;
    float span=std::hypot(f.leftEye.x-f.rightEye.x,f.leftEye.y-f.rightEye.y);
    if (span<17) return false;
    const Point src[]={f.leftEye,f.rightEye,f.nose,f.landmarks[61],f.landmarks[291]};
    constexpr Point dest[]={{38.2946f,51.6963f},{73.5318f,51.5014f},{56.0252f,71.7366f},
                            {41.5493f,92.3655f},{70.7299f,92.2041f}};
    Point a{},b{};
    for(int i=0;i<5;++i) {
        a.x+=src[i].x/5;a.y+=src[i].y/5;
        b.x+=dest[i].x/5;b.y+=dest[i].y/5;
    }
    float re=0,im=0,scale=0;
    for(int i=0;i<5;++i) {
        float x=dest[i].x-b.x,y=dest[i].y-b.y,u=src[i].x-a.x,v=src[i].y-a.y;
        re+=x*u+y*v; im+=x*v-y*u; scale+=x*x+y*y;
    }
    re/=scale;im/=scale;
    auto project=[&](float x,float y) {
        return Point{a.x+re*(x-b.x)-im*(y-b.y),a.y+im*(x-b.x)+re*(y-b.y)};
    };
    for(int i=0;i<5;++i) {
        auto p=project(dest[i].x,dest[i].y);
        if (!(std::hypot(p.x-src[i].x,p.y-src[i].y)<.32f*span)) return false;
    }
    int valid=0;
    for(int y=0;y<side;++y) for(int x=0;x<side;++x) {
        auto p=project(float(x),float(y));
        p.x-=.5f;p.y-=.5f;
        if (!(p.x>=0 && p.x<w-1 && p.y>=0 && p.y<h-1)) continue;
        ++valid;
        auto ix=unsigned(p.x),iy=unsigned(p.y);
        for(int c=0;c<3;++c) {
            auto row=[&](unsigned j) {
                auto k=3*(j*w+ix)+c;
                return rgb[k]+(rgb[k+3]-rgb[k])*(p.x-ix);
            };
            float top=row(iy);
            data[c*plane+y*side+x]=top+(row(iy+1)-top)*(p.y-iy);
        }
    }
    return valid>plane*.82f;
}
}
struct PersonModel::Impl {
    HMODULE module{};
    const OrtApi* api{};
    OrtEnv* env{};
    OrtSessionOptions* options{};
    OrtSession* session{};
    OrtMemoryInfo* memory{};
    void check(OrtStatus* status) const {
        if (status) {api->ReleaseStatus(status);throw std::runtime_error("SFace runtime unavailable");}
    }
    void load(const std::filesystem::path& folder) {
        auto bytes=verifiedAsset(folder/"face_recognition_sface_2021dec.onnx",
            "0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79");
        module=LoadLibraryExW(L"onnxruntime.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) throw std::runtime_error("No system ONNX Runtime");
        auto entry=std::bit_cast<decltype(&OrtGetApiBase)>(GetProcAddress(module,"OrtGetApiBase"));
        if (!entry || !(api=entry()->GetApi(ORT_API_VERSION))) throw std::runtime_error("ONNX Runtime version");
        check(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR,"PotTrace",&env));
        check(api->DisableTelemetryEvents(env));
        check(api->CreateSessionOptions(&options));
        check(api->SetIntraOpNumThreads(options,2));
        check(api->SetInterOpNumThreads(options,1));
        check(api->AddSessionConfigEntry(options,"session.intra_op.allow_spinning","0"));
        check(api->CreateSessionFromArray(env,bytes.data(),bytes.size(),options,&session));
        check(api->CreateCpuMemoryInfo(OrtArenaAllocator,OrtMemTypeDefault,&memory));
    }
    Descriptor compute(std::vector<float>& data) const {
        Descriptor result{};
        const int64_t shape[]={1,3,side,side},outputShape[]={1,128};
        const char* input="data";
        const char* output="fc1";
        struct Tensor {
            const OrtApi* api;
            OrtValue* value{};
            ~Tensor(){if(value) api->ReleaseValue(value);}
        } in{api},out{api};
        check(api->CreateTensorWithDataAsOrtValue(memory,data.data(),data.size()*sizeof(float),shape,4,
              ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,&in.value));
        check(api->CreateTensorWithDataAsOrtValue(memory,result.data(),sizeof(result),outputShape,2,
              ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,&out.value));
        check(api->Run(session,nullptr,&input,&in.value,1,&output,1,&out.value));
        float norm=std::sqrt(std::inner_product(result.begin(),result.end(),result.begin(),0.f));
        if (!(norm>.00001f && std::isfinite(norm))) throw std::runtime_error("Invalid face descriptor");
        for(auto& v:result) v/=norm;
        return result;
    }
    ~Impl() {
        if (memory) api->ReleaseMemoryInfo(memory);
        if (session) api->ReleaseSession(session);
        if (options) api->ReleaseSessionOptions(options);
        if (env) api->ReleaseEnv(env);
        if (module) FreeLibrary(module);
    }
};
PersonModel::PersonModel(const std::filesystem::path& folder) {
    try {
        impl=std::make_unique<Impl>();
        impl->load(folder);
    } catch(const std::exception&) {impl.reset();}
}
bool PersonModel::prepare(const Face& face,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                          FaceSample& sample) {
    sample.input.assign(plane*3,0);
    return alignFace(face,w,h,rgb,sample.input);
}
std::optional<Descriptor> PersonModel::describe(FaceSample& sample) {
    if (!impl) return {};
    if (sample.input.size()!=plane*3) return {};
    try {return impl->compute(sample.input);}
    catch(const std::exception&) {impl.reset();return {};}
}
#else
struct PersonModel::Impl {};
PersonModel::PersonModel(const std::filesystem::path&) {}
bool PersonModel::prepare(const Face&,unsigned,unsigned,const std::vector<unsigned char>&,FaceSample&) {return false;}
std::optional<Descriptor> PersonModel::describe(FaceSample&) {return {};}
#endif
PersonModel::~PersonModel()=default;
}
