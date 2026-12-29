#include "Body.h"
#include "MediaPipeApi.h"
#include "ModelWorker.h"
#include <algorithm>
#include <cmath>

namespace pottrace::beauty {
// The low resolution pose mask often stops a few pixels before hair,
// fingers or toes. Classify a narrow corridor using colours from this
// person's mask and its surroundings, then grow only from connected support.
void refineSilhouette(Pose& pose,unsigned w,unsigned h,const unsigned char* rgb) {
    if (!rgb || !w || !h || w>384 || h>384 || pose.mask.size()!=size_t(w)*h) return;
    auto joint=[&](int id){return pose.joints[id].p;};
    auto valid=[&](int id) {
        auto p=joint(id);
        return pose.joints[id].confidence>=.6f && pose.joints[id].confidence<=1 &&
               p.x>=0 && p.y>=0 && p.x<w && p.y<h;
    };
    auto support=[&](int id) {
        if (!valid(id))return false;
        auto p=joint(id);
        return pose.mask[int(p.y)*w+int(p.x)]>.55f;
    };
    if (!support(11) || !support(12))return;
    Point left=joint(11),right=joint(12);
    const float width=std::hypot(left.x-right.x,left.y-right.y);
    if (!(width>=9 && width<.85f*std::max(w,h)))return;
    struct Palette {
        const unsigned char* colors[64]{};
        int count{};
        int distance(const unsigned char* c) const {
            int best=1024;
            for (int i=0;i<count;++i) {
                const int r=c[0]-colors[i][0],g=c[1]-colors[i][1],b=c[2]-colors[i][2];
                best=std::min(best,std::abs(r-g)+std::abs(g-b)+std::abs(r+2*g+b)/6);
            }
            return best;
        }
    };
    std::vector<int> queue;
    std::vector<unsigned char> flags;
    auto refine=[&](Point a,Point b,float extra,float radius) {
        const float length=std::hypot(b.x-a.x,b.y-a.y);
        if (!(length>=2 && length<width))return;
        const float ux=(b.x-a.x)/length,uy=(b.y-a.y)/length;
        const float end=length+extra,begin=-.5f*radius;
        Palette fore,back;
        for (int i=0;i<12;++i) {
            const float along=begin+(end-begin)*i/11;
            for (float side:{-1.6f,-1.2f,-.8f,-.4f,0.f,.4f,.8f,1.2f,1.6f}) {
                float x=a.x+ux*along-uy*side*radius,y=a.y+uy*along+ux*side*radius;
                if (x<0 || y<0 || x>=w || y>=h)continue;
                auto at=int(y)*w+int(x);
                if (std::abs(side)<1 && pose.mask[at]>.78f) fore.colors[fore.count++]=rgb+3*at;
                if (std::abs(side)>1 && pose.mask[at]<.12f) back.colors[back.count++]=rgb+3*at;
            }
        }
        if (fore.count<3 || back.count<3)return;
        const float pad=radius+extra+1;
        const int x0=std::max(0,int(std::min(a.x,b.x)-pad)),x1=std::min(int(w),int(std::max(a.x,b.x)+pad));
        const int y0=std::max(0,int(std::min(a.y,b.y)-pad)),y1=std::min(int(h),int(std::max(a.y,b.y)+pad));
        const int stride=x1-x0+2;
        flags.assign(stride*(y1-y0+2),0);
        queue.clear();
        for (int y=y0;y<y1;++y) for (int x=x0;x<x1;++x) {
            const float dx=x+.5f-a.x,dy=y+.5f-a.y;
            const float along=dx*ux+dy*uy;
            if (along<begin || along>end || std::abs(dx*uy-dy*ux)>radius)continue;
            const int pos=(y-y0+1)*stride+x-x0+1;
            const int index=y*w+x;
            const auto confidence=pose.mask[index];
            if (confidence>.55f) {queue.push_back(pos);continue;}
            if (!(confidence>=0))continue;
            auto c=rgb+3*index;
            const int match=fore.distance(c);
            if (match<=80 && match+16<back.distance(c))flags[pos]=1;
        }
        // A one-pixel guard border keeps expansion inside this corridor.
        for (size_t i=0;i<queue.size();++i) {
            for (int step:{-1,1,-stride,stride}) {
                const int pos=queue[i]+step;
                if (!flags[pos])continue;
                flags[pos]=0;
                queue.push_back(pos);
                pose.mask[(y0+pos/stride-1)*w+(x0+pos%stride-1)]=.85f;
            }
        }
    };
    for (int side:{0,1}) {
        if (support(15+side)) {
            const auto wrist=joint(15+side);
            Point tip=wrist;
            float reach=0;
            for (int id:{17+side,19+side,21+side}) if (valid(id)) {
                const auto p=joint(id);
                float d=std::hypot(wrist.x-p.x,wrist.y-p.y);
                if (d>reach && d<.68f*width) {reach=d;tip=p;}
            }
            refine(wrist,tip,std::min(1.75f*reach,.44f*width),.16f*width);
        }
        if (support(27+side) && valid(31+side))
            refine(joint(27+side),joint(31+side),.24f*width,.22f*width);
    }
    if (support(0) && (valid(7) || valid(8))) {
        auto ear=joint(valid(7)?7:8);
        if (valid(7) && valid(8))ear={(ear.x+joint(8).x)*.5f,(ear.y+joint(8).y)*.5f};
        auto nose=joint(0);
        Point center{(ear.x+nose.x)*.5f,(ear.y+nose.y)*.5f};
        Point toward{left.y-right.y,right.x-left.x};
        if ((nose.x-left.x)*toward.x+(nose.y-left.y)*toward.y<0)
            toward={-toward.x,-toward.y};
        refine(center,{center.x+.46f*toward.x,center.y+.46f*toward.y},.05f*width,.48f*width);
    }
}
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
    refineSilhouette(pose,w,h,rgb);
    // A landmark may have high visibility even after its limb has left
    // the foreground. Require nearby probability mass in this same image.
    // A small disk tolerates fractional joints on the silhouette.
    for (auto& j:pose.joints) {
        if (!j.confidence) continue;
        int x=int(j.p.x),y=int(j.p.y);
        float best=0,sum=0;
        int count=0;
        for (int v=std::max(0,y-2);v<=std::min(int(h)-1,y+2);++v)
            for (int u=std::max(0,x-2);u<=std::min(int(w)-1,x+2);++u) {
                if ((u-x)*(u-x)+(v-y)*(v-y)>4) continue;
                auto value=pose.mask[v*w+u];
                if (value>=0 && value<=1) {sum+=value;best=std::max(best,value);}
                ++count;
            }
        if (best<.50f || sum<.22f*count) j={};
        else j.confidence=std::min(j.confidence,.5f+sum/count);
    }
    return pose;
}
}
