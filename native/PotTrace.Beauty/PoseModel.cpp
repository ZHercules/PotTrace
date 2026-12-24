#include "Body.h"
#include "MediaPipeApi.h"
#include "ModelWorker.h"
#include <algorithm>
#include <cmath>

namespace pottrace::beauty {
struct PoseModel::Impl {
    std::vector<char> bytes;
    mp::Api api;
    mp::Handle model{};
    mp::Api::Infer<mp::PoseResult> infer=api.module.get<decltype(infer)>("MpPoseLandmarkerDetectImage");
    mp::Api::Close close=api.module.get<decltype(close)>("MpPoseLandmarkerClose");
    void (*release)(mp::PoseResult*)=api.module.get<decltype(release)>("MpPoseLandmarkerCloseResult");
    Impl(const std::filesystem::path& dir,int threads):
        bytes(verifiedAsset(dir/"pose_landmarker_lite.task",
            "59929e1d1ee95287735ddd833b19cf4ac46d29bc7afddbbf6753c459690d574a")),
        api(verifiedMediaPipe(dir).c_str()) {
        mp::PoseOptions options;
        // Detect a second subject so the single-owner check below can
        // reject ambiguous scenes instead of silently picking the first.
        options.poses=2;
        options.base.buffer=bytes.data();
        options.base.size=static_cast<unsigned>(bytes.size());
        options.base.threads=std::clamp(threads,1,4);
        auto create=api.module.get<mp::Api::Create<mp::PoseOptions>>("MpPoseLandmarkerCreate");
        if (create(&options,&model,nullptr) || !model) throw std::runtime_error("Pose model unavailable");
    }
    ~Impl() {if (model) close(model,nullptr);}
};
PoseModel::PoseModel(const std::filesystem::path& folder):PoseModel(folder,4) {}
PoseModel::PoseModel(const std::filesystem::path& folder,int threads):impl(std::make_unique<Impl>(folder,threads)) {}
PoseModel::~PoseModel()=default;
Pose PoseModel::detect(unsigned w,unsigned h,const unsigned char* rgb) {
    if (!w || !h || w>384 || h>384 || !rgb) return {};
    auto& a=impl->api;
    mp::Handle image{};
    if (a.createImage(1,int(w),int(h),rgb,int(3*w*h),&image,nullptr) || !image) return {};
    std::unique_ptr<void,decltype(a.freeImage)> frame(image,a.freeImage);
    mp::PoseResult r{};
    if (impl->infer(impl->model,image,nullptr,&r,nullptr)) return {};
    std::unique_ptr<mp::PoseResult,decltype(impl->release)> result(&r,impl->release);
    if (r.count!=1 || !r.poses || r.poses->count!=33 || !r.poses->points ||
        r.maskCount!=1 || !r.masks || !*r.masks) return {};
    auto mask=*r.masks;
    const float* data=nullptr;
    int stride=a.stride(mask);
    if (a.width(mask)!=int(w) || a.height(mask)!=int(h) || stride<int(4*w) || stride%4 ||
        a.data(mask,&data,nullptr) || !data) return {};
    Pose pose{};
    for (unsigned i=0;i<33;++i) {
        const auto& q=r.poses->points[i];
        if (!(q.x>=0 && q.x<1 && q.y>=0 && q.y<1 && q.hasPresence && q.hasVisibility &&
              q.visibility>0 && q.presence>0)) continue;
        pose.joints[i]={{q.x*w,q.y*h},std::min(q.visibility,q.presence)};
    }
    pose.mask.resize(w*h);
    for (unsigned y=0;y<h;++y) std::copy_n(data+y*(stride/4),w,pose.mask.data()+y*w);
    return pose;
}
}
