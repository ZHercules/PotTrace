#include "ModelWorker.h"
#include "MediaPipeApi.h"
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <future>

namespace pottrace::beauty {
FaceRegions composePaused(FrameKey key,unsigned w,unsigned h,const std::vector<unsigned char>& rgb,
                          std::vector<Face> faces,const Edits& edits,bool adjusted) {
    // Redraw from the same stabilized fit, without advancing the tracker
    // or feeding any manual corrections back into its history.
    if (adjusted) for (auto& f:faces) f.usePausedLimits();
    if (edits.count) for (auto& f:faces) correctLandmarks(f,edits);
    auto masks=localSkin(w,h,rgb,faces);
    return RegionBuilder{}.build(key,masks,std::move(faces),edits);
}
std::vector<char> verifiedAsset(const std::filesystem::path& file, std::string_view expected) {
    namespace fs=std::filesystem;
    auto size=fs::file_size(file);
    if (!size || size>80000000 || fs::is_symlink(file)) throw std::runtime_error("Invalid asset");
    std::vector<char> bytes(static_cast<size_t>(size));
    std::array<unsigned char,32> digest{};
    if (!std::ifstream(file,std::ios::binary).read(bytes.data(),static_cast<std::streamsize>(size)) ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(bytes.data()),
                   static_cast<ULONG>(bytes.size()),digest.data(),32)!=0)
        throw std::runtime_error("Cannot check MediaPipe assets");
    constexpr std::string_view hex="0123456789abcdef";
    std::string hash;
    for (auto value:digest) { hash+=hex[value>>4]; hash+=hex[value&15]; }
    if (hash!=expected) throw std::runtime_error("Model asset checksum mismatch");
    return bytes;
}
namespace fs=std::filesystem;
fs::path verifiedMediaPipe(const fs::path& dir) {
    auto dll=fs::absolute(dir/"libmediapipe.dll");
    verifiedAsset(dll,"ac9d4a1fd9869dfce2d66ccca5bb6f658c0b66421d75a9226d8364c28021af3d");
    verifiedAsset(dir/"dxcompiler.dll","b86a738ece4c05dbe2d9bbb29668a2ccb28a0740773c9b027cdc61e8d07b4d75");
    return dll;
}

namespace {
Face extract(const mp::Landmarks& mesh,unsigned w,unsigned h,Point origin,bool showMesh,int turn) {
    if (mesh.count!=478 || !mesh.points) throw std::runtime_error("Unexpected face topology");
    auto point=[&](int i)->Point {
        const auto& p=mesh.points[i];
        if (turn>0) return {origin.x-p.y*h,origin.y+p.x*w};
        if (turn<0) return {origin.x+p.y*h,origin.y-p.x*w};
        return {origin.x+p.x*w,origin.y+p.y*h};
    };
    auto contour=[&](std::initializer_list<int> ids) {
        Polygon poly;
        for (auto i:ids) poly.push_back(point(i));
        return poly;
    };
    auto middle=[&](int i,int j,float fraction=.5f) {
        auto a=point(i), b=point(j);
        return Point{a.x+(b.x-a.x)*fraction,a.y+(b.y-a.y)*fraction};
    };
    Face face{};
    if (showMesh) {
        // The last ten iris landmarks are outside the canonical triangle mesh.
        face.landmarks.reserve(meshPoints);
        for (unsigned i=0;i<meshPoints;++i) face.landmarks.push_back(point(i));
    }
    face.oval.reserve(ovalIds.size());
    for (int i:ovalIds) face.oval.push_back(point(i));
    // Enclose the eyebrows and eyes together, including the bridge of glasses.
    face.protect={contour({70,63,105,66,107,336,296,334,293,300,263,373,374,380,362,168,133,153,145,144,33}),
                  contour({61,185,40,39,37,0,267,269,270,409,291,375,321,405,314,17,84,181,91,146}),
                  contour({98,2,327,326,97})};
    face.leftEye=middle(33,133);
    face.rightEye=middle(362,263);
    face.nose=point(1);
    face.leftJaw=middle(132,1,.24f);
    face.rightJaw=middle(361,1,.24f);
    return face;
}

struct Models {
    std::vector<char> mesh, segment;
    mp::Api api;
    mp::Handle face{}, skin{}, peer{};
    FrameKey lastWide{};
    unsigned wideRun{};
    explicit Models(const fs::path& dir,SkinMode mode):
        mesh(verifiedAsset(dir/"face_landmarker.task","64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff")),
        segment(mode==SkinMode::Semantic ? verifiedAsset(dir/"selfie_multiclass_256x256.tflite",
            "c6748b1253a99067ef71f7e26ca71096cd449baefa8f101900ea23016507e0e0") : std::vector<char>{}),
        api(verifiedMediaPipe(dir).c_str()) {
        mp::LandmarkOptions l{};
        l.base.threads=2;
        l.base.buffer=mesh.data(); l.base.size=static_cast<unsigned>(mesh.size());
        mp::SegmentOptions s{};
        s.base.threads=static_cast<int>(std::clamp(std::thread::hardware_concurrency()/3,1u,6u));
        s.base.buffer=segment.data(); s.base.size=static_cast<unsigned>(segment.size());
        if (api.createFace(&l,&face,nullptr)) throw std::runtime_error("Face model unavailable");
        // Two disjoint close-ups can share the same model bytes, never
        // the same inference handle. The ordinary detector remains usable
        // when a second instance is unavailable.
        if (mode==SkinMode::FaceOnly && api.createFace(&l,&peer,nullptr)) peer=nullptr;
        if (mode==SkinMode::Semantic && api.createSegment(&s,&skin,nullptr)) {
            api.closeFace(face,nullptr);
            throw std::runtime_error("Segmentation model unavailable");
        }
    }
    ~Models() {
        if (peer) api.closeFace(peer,nullptr);
        if (skin) api.closeSegment(skin,nullptr);
        api.closeFace(face,nullptr);
    }
    std::vector<float> channel(mp::Handle mask,unsigned w,unsigned h) {
        const float* data=nullptr;
        if (!mask || unsigned(api.width(mask))!=w || unsigned(api.height(mask))!=h ||
            api.data(mask,&data,nullptr) || !data) throw std::runtime_error("Invalid mask");
        const int stride=api.stride(mask);
        if (stride<int(w*4) || stride%4) throw std::runtime_error("Invalid stride");
        std::vector<float> values(size_t(w)*h);
        for (unsigned y=0;y<h;++y) std::copy_n(data+y*(stride/4),w,values.data()+y*w);
        return values;
    }

    std::unique_ptr<void,decltype(api.freeImage)> imageFrom(const AnalysisInput& job) {
        mp::Handle image=nullptr;
        const auto w=job.width, h=job.height;
        if (api.createImage(1,int(w),int(h),job.rgb.data(),int(job.rgb.size()),&image,nullptr))
            throw std::runtime_error("Invalid thumbnail");
        return {image,api.freeImage};
    }
    std::vector<Face> detect(const AnalysisInput& job,Point origin={},int turn=0,mp::Handle detector=nullptr) {
        auto image=imageFrom(job);
        mp::FaceResult landmarks{};
        if (api.detect(detector?detector:face,image.get(),nullptr,&landmarks,nullptr)) throw std::runtime_error("Detection failed");
        std::unique_ptr<mp::FaceResult,decltype(api.freeFaces)> cleanFace(&landmarks,api.freeFaces);
        std::vector<Face> faces;
        for (unsigned i=0;i<landmarks.count;++i)
            faces.push_back(extract(landmarks.faces[i],job.width,job.height,origin,job.showMesh || job.paused,turn));
        return faces;
    }
    std::vector<Face> detectSideways(const AnalysisInput& job,int turn) {
        // Rotate only the detector input. Map every landmark back before
        // matching tracks, fitting the jaw, building masks or applying edits.
        const unsigned w=job.width,h=job.height,side=std::max(w,h);
        const unsigned left=(side-w)/2,top=(side-h)/2;
        AnalysisInput rotated{job.key,side,side,std::vector<unsigned char>(3*side*side,80),job.showMesh || job.paused};
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            unsigned u=turn>0?top+y:side-1-top-y;
            unsigned v=turn>0?side-1-left-x:left+x;
            std::copy_n(job.rgb.data()+3*(y*w+x),3,rotated.rgb.data()+3*(v*side+u));
        }
        const Point origin=turn>0?Point{float(side-left),-float(top)}:Point{-float(left),float(side-top)};
        auto faces=detect(rotated,origin,turn);
        if (faces.size()!=1 || !faces.front().usable(w,h)) return {};
        const auto& f=faces.front();
        float vertical=turn*(f.rightEye.y-f.leftEye.y);
        if (vertical<std::max(18.f,std::abs(f.rightEye.x-f.leftEye.x))) return {};
        return faces;
    }
    std::vector<Face> cropFaces(const AnalysisInput& job,unsigned side,unsigned x,unsigned y,mp::Handle detector=nullptr) {
        AnalysisInput crop{job.key,side,side,std::vector<unsigned char>(3*side*side),job.showMesh || job.paused};
        for (unsigned row=0;row<side;++row)
            std::copy_n(job.rgb.data()+3*((y+row)*job.width+x),3*side,crop.rgb.data()+3*row*side);
        auto result=detect(crop,{float(x),float(y)},0,detector);
        SecureZeroMemory(crop.rgb.data(),crop.rgb.size());
        return result;
    }
    // On a wide shot the full-frame detector can return just one of
    // two faces, alternating sides. Search both on this exact thumbnail.
    // The hint chooses windows only. Never carry a mask or person across
    // frames. Recheck the whole frame periodically and on any failed fit.
    std::vector<Face> detectWide(const AnalysisInput& job) {
        const auto w=job.width,h=job.height;
        const unsigned side=std::min(h,w*3/8),top=(h-side)/2;
        const unsigned x=w*5/16-side/2;
        auto right=std::async(std::launch::async,[&]{
            return cropFaces(job,side,w-side-x,top,peer);
        });
        auto faces=cropFaces(job,side,x,top);
        auto other=right.get();
        for(auto& f:other)faces.push_back(std::move(f));
        std::erase_if(faces,[=](const Face& f){return !f.usable(w,h);});
        return faces;
    }
    static bool sameDetection(const Face& found,const Face& candidate) {
        auto distance=[](Point a,Point b){return std::hypot(a.x-b.x,a.y-b.y);};
        float span=std::max(distance(found.leftEye,found.rightEye),
                            distance(candidate.leftEye,candidate.rightEye));
        return distance(found.nose,candidate.nose)<.65f*span &&
               distance(found.leftEye,candidate.leftEye)<.8f*span &&
               distance(found.rightEye,candidate.rightEye)<.8f*span;
    }
    std::vector<Face> detectLocal(const AnalysisInput& job,const RegionBuilder& builder) {
        const auto w=job.width,h=job.height;
        int tried=builder.searchTurn(job.key,w,h);
        if (tried) {
            auto aligned=detectSideways(job,tried);
            if (!aligned.empty()) return aligned;
        }
        const bool wide=peer && job.widePortrait && job.locateOnly && w>=320 && w*5>=h*8;
        const bool continuing=wide && wideRun && wideRun<30 && lastWide.target==job.key.target &&
            job.key.frame>lastWide.frame && job.key.frame-lastWide.frame<=3;
        lastWide=job.key;
        auto distant=[=](const Face& f){
            return std::hypot(f.rightEye.x-f.leftEye.x,f.rightEye.y-f.leftEye.y)<.072f*w;
        };
        if(continuing) {
            auto pair=detectWide(job);
            if(!pair.empty() && std::all_of(pair.begin(),pair.end(),distant)) {
                ++wideRun;
                return pair;
            }
        }
        wideRun=0;
        auto faces=detect(job);
        // Cropped, unusable detections must not block the local search.
        std::erase_if(faces,[=](const Face& f){return !f.usable(w,h);});
        if(wide && !continuing && faces.size()<=2 &&
           std::all_of(faces.begin(),faces.end(),distant) &&
           (faces.size()!=1 || std::abs((faces[0].leftEye.x+faces[0].rightEye.x)*.5f-.5f*w)>.1f*w)) {
            auto pair=detectWide(job);
            // A crop finding a different face at the same count must
            // not replace a verified full-frame detection.
            auto retained=[&](const Face& found) {
                return std::any_of(pair.begin(),pair.end(),
                    [&](const Face& f){return sameDetection(found,f);});
            };
            if(!pair.empty() && pair.size()>=faces.size() && std::all_of(pair.begin(),pair.end(),distant) &&
                std::all_of(faces.begin(),faces.end(),retained)) {
                ++wideRun;
                return pair;
            }
        }
        if (faces.size()==1) {
            auto& f=faces.front();
            float x=std::abs(f.rightEye.x-f.leftEye.x),y=f.rightEye.y-f.leftEye.y;
            int turn=y>0?1:-1;
            // A very tight crop may produce a plausible but badly tilted
            // first fit. Do not replace an ordinary upright or multi-face fit.
            bool rolled=std::abs(y)>std::max(18.f,x*1.15f);
            bool close=x>.19f*std::max(w,h) && std::abs(y)>.4f*x;
            if (turn!=tried && (rolled || close)) {
                auto aligned=detectSideways(job,turn);
                if (!aligned.empty()) return aligned;
            }
            // With few detector pixels between the eyes, an apparently
            // successful full-frame fit can alternate between two poses.
            // Verify that single face at a larger scale on the SAME frame.
            const float span=std::hypot(x,y);
            if (span<.07f*std::max(w,h) && std::min(w,h)>=96 && f.usable(w,h)) {
                const unsigned side=std::min({w,h,std::clamp(unsigned(span*6.5f),112u,160u)});
                const Point center{(f.leftEye.x+f.rightEye.x)*.5f,(f.leftEye.y+f.rightEye.y)*.5f};
                auto local=cropFaces(job,side,std::clamp(int(center.x)-int(side/2),0,int(w-side)),
                                            std::clamp(int(center.y)-int(side/2),0,int(h-side)));
                if (local.size()==1 && local.front().usable(w,h)) {
                    const auto& candidate=local.front();
                    auto closeTo=[span](Point a,Point b){return std::hypot(a.x-b.x,a.y-b.y)<span*.56f;};
                    const float scale=std::hypot(candidate.rightEye.x-candidate.leftEye.x,
                                                 candidate.rightEye.y-candidate.leftEye.y)/span;
                    if (scale>.74f && scale<1.34f && closeTo(candidate.leftEye,f.leftEye) &&
                        closeTo(candidate.rightEye,f.rightEye) && closeTo(candidate.nose,f.nose)) return local;
                }
            }
        }
        if (!faces.empty() || std::min(w,h)<80 || std::max(w,h)<160) return faces;
        // Keep the small-face crop search first on wide video. A near-square
        // image can already be filled by a single sideways face.
        bool tight=std::min(w,h)*3>=std::max(w,h)*2;
        if (tight) for (int turn:{1,-1}) if (turn!=tried) {
            auto aligned=detectSideways(job,turn);
            if (!aligned.empty()) return aligned;
        }
        const unsigned side=std::min({w,h,160u,std::max(w,h)*3/5});
        const unsigned dx=w-side,dy=h-side;
        using Offset=std::pair<unsigned,unsigned>;
        std::vector<Offset> windows;
        if (auto p=builder.searchCenter(job.key,w,h))
            windows.emplace_back(std::clamp(int(p->x)-int(side/2),0,int(dx)),
                                 std::clamp(int(p->y)-int(side/2),0,int(dy)));
        windows.emplace_back(dx/2,dy/2);
        if (dy<=side/2) {
            windows.emplace_back(0,dy/2); windows.emplace_back(dx,dy/2);
        } else if (dx<=side/2) {
            windows.emplace_back(dx/2,0); windows.emplace_back(dx/2,dy);
        } else {
            for (auto x:{0u,dx}) for (auto y:{0u,dy}) windows.emplace_back(x,y);
        }
        // A first hit on one side says nothing about the other.
        // In a distant full-body shot both initial crops can miss.
        // Search the remaining windows in pairs, preserving merge order.
        auto merge=[&](std::vector<Face> local) {
            for (auto& candidate:local) {
                if (!candidate.usable(w,h)) continue;
                auto duplicate=[&](const Face& found) {return sameDetection(found,candidate);};
                if (std::none_of(faces.begin(),faces.end(),duplicate)) faces.push_back(std::move(candidate));
                if (faces.size()==maxFaces) return;
            }
        };
        for (auto it=windows.begin();it!=windows.end();++it) {
            if (std::find(windows.begin(),it,*it)!=it) continue;
            const auto [x,y]=*it;
            if (wide && it+1!=windows.end() && std::find(windows.begin(),it+1,it[1])==it+1) {
                const auto other=*++it;
                auto pending=std::async(std::launch::async,[&]{
                    return cropFaces(job,side,other.first,other.second,peer);
                });
                merge(cropFaces(job,side,x,y));
                auto more=pending.get();
                if (faces.size()<maxFaces) merge(std::move(more));
            } else merge(cropFaces(job,side,x,y));
            if (faces.size()==maxFaces) break;
        }
        return faces;
    }
    FaceRegions infer(const AnalysisInput& job, RegionBuilder& builder, FaceTracker& tracker) {
        if (!skin) {
            auto faces=detectLocal(job,builder);
            // A background detection is a search reference only. It must
            // never advance a track, produce a map or enroll an identity.
            if (job.locateOnly) {
                FaceRegions result{job.key,job.width,job.height,{}};
                result.pausedFaces=std::move(faces);
                return result;
            }
            // Fit the same silhouette with or without the overlay. Manual
            // corrections are applied last so automatic fitting cannot undo them.
            std::optional<Segmentation> regions;
            if (job.motion) regions=tracker.analyze(job.key,job.width,job.height,job.rgb,faces,*job.motion,true);
            else tracker.match(job.key,job.width,job.height,job.rgb,faces);
            auto observations=job.observe || job.paused ? faces : std::vector<Face>{};
            if (job.edits.count && job.edits.valid() &&
                std::any_of(job.edits.ops,job.edits.ops+job.edits.count,[](auto& op){return op.tool==Tool::Correct;})) {
                for (auto& f:faces) correctLandmarks(f,job.edits);
                regions.reset();
            }
            if (!regions) regions=localSkin(job.width,job.height,job.rgb,faces);
            auto result=builder.build(job.key,*regions,std::move(faces),job.edits);
            tracker.keep(result.tracks);
            if (!job.showMesh) result.meshes.clear();
            result.pausedFaces=std::move(observations);
            return result;
        }
        // Separate task handles and input wrappers. At most one pair of
        // inferences at once, sharing only the immutable reduced RGB data.
        auto faces=std::async(std::launch::async,[&]{return detect(job);});
        auto image=imageFrom(job);
        const auto w=job.width,h=job.height;
        mp::SegmentResult masks{};
        if (api.segment(skin,image.get(),nullptr,&masks,nullptr)) throw std::runtime_error("Segmentation failed");
        std::unique_ptr<mp::SegmentResult,decltype(api.freeMasks)> cleanMasks(&masks,api.freeMasks);
        if (masks.count!=6 || !masks.masks) throw std::runtime_error("Unexpected segmentation classes");
        return builder.build(job.key,{w,h,channel(masks.masks[3],w,h),channel(masks.masks[2],w,h)},faces.get());
    }
};
}

struct ModelWorker::Impl {
    struct History {
        RegionBuilder builder;
        FaceTracker tracker;
        void reset() {builder.reset();tracker.reset();}
    };
    Models models;
    std::mutex lock;
    std::condition_variable wake;
    std::condition_variable completed;
    std::optional<AnalysisInput> pending;
    std::optional<FaceRegions> result;
    History confirmed;
    std::optional<History> candidate;
    FrameKey latest{};
    uint64_t generation=0;
    bool failed=false, stopping=false,discarded=false;
    std::thread thread;
    Impl(const fs::path& path,SkinMode mode): models(path,mode),thread([this]{run();}) {}
    ~Impl() {
        {std::lock_guard guard(lock);stopping=true;}
        wake.notify_one();
        thread.join();
    }

    void run() {
        while (true) {
            std::unique_lock guard(lock);
            wake.wait(guard,[&]{return stopping || pending;});
            if (stopping) return;
            auto job=std::move(*pending);
            pending.reset();
            auto previous=generation;
            auto next=confirmed;
            guard.unlock();
            std::optional<FaceRegions> output;
            try { output=models.infer(job,next.builder,next.tracker); }
            catch (const std::exception&) {next.reset();}
            if (job.locateOnly) SecureZeroMemory(job.rgb.data(),job.rgb.size());
            guard.lock();
            if (generation!=previous || latest!=job.key || discarded) continue;
            failed=!output;
            if (output) candidate=std::move(next);
            result=std::move(output);
            completed.notify_all();
        }
    }
};
ModelWorker::ModelWorker(const fs::path& folder,SkinMode mode):impl_(std::make_unique<Impl>(folder,mode)) {}
ModelWorker::~ModelWorker()=default;

bool ModelWorker::submit(AnalysisInput job) {
    if (!job.key.target.instance || !job.key.target.epoch || !job.key.frame ||
        job.width<4 || job.height<4 || job.width>640 || job.height>640 ||
        job.rgb.size()!=job.width*job.height*3) return false;
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (i.latest.frame && (job.key.target!=i.latest.target || job.key.frame<=i.latest.frame)) return false;
    // The host can still reject an already consumed result at its draw
    // deadline. Only advance once the next request commits that decision.
    if (i.candidate && !i.result) i.confirmed=std::move(*i.candidate);
    i.candidate.reset();
    i.discarded=false;
    i.latest=job.key;
    i.failed=false;
    i.result.reset();
    i.pending=std::move(job);
    i.completed.notify_all();
    i.wake.notify_one();
    return true;
}
std::optional<FaceRegions> ModelWorker::take(FrameKey current) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (current!=i.latest) return {};
    return std::exchange(i.result,std::nullopt);
}
std::optional<FaceRegions> ModelWorker::waitForResult(FrameKey key,std::chrono::steady_clock::duration budget) {
    auto& i=*impl_;
    std::unique_lock guard(i.lock);
    i.completed.wait_for(guard,budget,[&] {
        return i.latest!=key || i.failed || i.discarded || i.result.has_value();
    });
    if (i.latest!=key) return {};
    return std::exchange(i.result,std::nullopt);
}
bool ModelWorker::failed() const {
    std::lock_guard guard(impl_->lock);
    return impl_->failed;
}
void ModelWorker::discard(FrameKey key) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (key!=i.latest || i.discarded) return;
    i.discarded=true;
    i.pending.reset();
    i.candidate.reset();
    i.result.reset();
    i.confirmed.builder.reset();
    i.confirmed.tracker.missed(key);
    i.completed.notify_all();
}
void ModelWorker::reset() {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    ++i.generation;
    if (i.candidate && !i.result) i.confirmed=std::move(*i.candidate);
    i.candidate.reset();
    i.confirmed.reset();
    i.latest={};
    i.failed=false;
    i.pending.reset();
    i.result.reset();
    i.completed.notify_all();
    i.wake.notify_one();
}
}
