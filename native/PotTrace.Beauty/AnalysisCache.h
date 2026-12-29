#pragma once
#include "Recompose.h"
#include "MakeupMasks.h"
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace pottrace::beauty::preview {
inline void bakeGains(FaceRegions& map,const Edits& edits) {
    for(auto& pixel:map.pixels) {
        if(!edits.count) {
            const float gain=.01f*(pixel.kind<0?edits.eyes:edits.slim);
            pixel.dx*=gain;
            pixel.dy*=gain;
        }
        pixel.kind=0;
    }
}
inline bool packRegions(const FaceRegions& map,bool makeup,uint32_t* dst) {
    bool present=false;
    for(auto& pixel:map.pixels) {
        auto value=pack(pixel,makeup);
        *dst++=value;
        present|=value!=(makeup?0x80808080u:0x80008080u);
    }
    return present;
}

// Retain the exact, unscaled floats, including subpixel gains. Empty
// background blocks need no storage. Dense inputs keep a contiguous copy.
template<class T>
class SparseGrid {
    static constexpr size_t block=256/sizeof(T);
    std::vector<T> data;
    std::vector<unsigned> offsets;
    size_t count{};
public:
    SparseGrid()=default;
    explicit SparseGrid(const std::vector<T>& source):count(source.size()) {
        static constexpr T zero[block]{};
        size_t kept=0;
        for(size_t i=0;i<count;i+=block) {
            const auto n=std::min(block,count-i);
            if(std::memcmp(source.data()+i,zero,n*sizeof(T))) {
                offsets.push_back(unsigned(i));
                kept+=n;
            }
        }
        if(kept*sizeof(T)+offsets.capacity()*sizeof(unsigned)>=count*sizeof(T)) {
            std::vector<unsigned>().swap(offsets);
            data=source;
            return;
        }
        data.reserve(kept);
        for(auto i:offsets) {
            const auto n=std::min(block,count-i);
            data.insert(data.end(),source.data()+i,source.data()+i+n);
        }
    }
    ~SparseGrid() {
        if(!data.empty())SecureZeroMemory(data.data(),data.size()*sizeof(T));
        if(!offsets.empty())SecureZeroMemory(offsets.data(),offsets.size()*sizeof(unsigned));
    }
    size_t bytes() const {return data.capacity()*sizeof(T)+offsets.capacity()*sizeof(unsigned);}
    std::vector<T> expand() const {
        if(data.size()==count)return data;
        std::vector<T> out(count);
        size_t pos=0;
        for(auto i:offsets) {
            const auto n=std::min(block,count-i);
            std::copy_n(data.data()+pos,n,out.data()+i);
            pos+=n;
        }
        return out;
    }
};

// Private to FaceHost. This is captured BEFORE any gains, sculpt, skin,
// contour filtering or colour are applied. A replay uses a copy of the
// input motion state and cannot advance or roll back either detector.
struct Analysis {
    FitKey id;
    FrameKey frame;
    MotionSample sample;
    BodyMotion motion;
    Pose pose;
    std::vector<Face> faces;
    std::vector<unsigned char> rgb;
    SparseGrid<RegionPixel> neutral;
    SparseGrid<float> mask;
    bool geometryOnly,withPose;
    uint64_t created=GetTickCount64();

    Analysis(FitKey key,const FaceRegions& map,const std::vector<Face>& anchors,
             const Pose& measured,const unsigned char* input,const BodyMotion& prior,
             MotionSample at,bool compact,bool requested):
        id(key),frame(map.key),sample(at),motion(prior),pose{measured.joints,{},measured.verified,measured.matchedTorso},
        faces(anchors),rgb(input,input+size_t(key.w)*key.h*3),
        neutral(compact?SparseGrid<RegionPixel>{}:SparseGrid<RegionPixel>{map.pixels}),
        mask(measured.mask),geometryOnly(compact),withPose(requested) {
        std::erase_if(faces,[&](const Face& f){return !f.usable(id.w,id.h);});
    }
    Analysis(const Analysis&)=delete;
    ~Analysis() {
        auto wipe=[](auto& v){if(!v.empty())SecureZeroMemory(v.data(),v.size()*sizeof(v[0]));};
        wipe(rgb);
        SecureZeroMemory(&pose.joints,sizeof(pose.joints));
        SecureZeroMemory(&motion,sizeof(motion));
        for(auto& f:faces) {
            wipe(f.landmarks);wipe(f.oval);
            if(f.observedMouth)SecureZeroMemory(&*f.observedMouth,sizeof(*f.observedMouth));
            for(auto& polygon:f.protect)wipe(polygon);
            if (f.slim) SecureZeroMemory(&*f.slim,sizeof(SlimFit));
            f.leftEye=f.rightEye=f.leftJaw=f.rightJaw=f.nose={};
        }
    }
    size_t bytes() const {
        size_t n=sizeof(*this)+rgb.capacity()+neutral.bytes()+mask.bytes()+faces.capacity()*sizeof(Face);
        for(auto& f:faces) {
            n+=(f.landmarks.capacity()+f.oval.capacity())*sizeof(Point)+f.protect.capacity()*sizeof(Polygon);
            for(auto& p:f.protect)n+=p.capacity()*sizeof(Point);
        }
        return n;
    }
    bool supports(LONG64 command,const ShapeSettings& shape,bool paint=false) const {
        if(shape.manual() || !shape.valid() || command&meshFlag || !decode(command))return false;
        if(!withPose && (shape.body() || shape.smallHead))return false;
        if(geometryOnly && (paint || !bodyGeometryOnly(command&(meshFlag-1),shape)))return false;
        if(shape.sculpt() || paint)for(auto& f:faces)if(f.landmarks.size()!=meshPoints)return false;
        return true;
    }
    LONG compose(LONG64 command,const ShapeSettings& shape,uint32_t* dst,LONG& status,
                 const MakeupLook& makeup={},MakeupFrame* paint=nullptr,bool keepWarp=false) const {
        if(!supports(command,shape,makeup.active()) || (makeup.active() && !paint))return Failed;
        auto settings=decode(command);
        FaceRegions map{frame,id.w,id.h,neutral.expand()};
        if(geometryOnly)map.pixels.resize(size_t(id.w)*id.h);
        if(paint){
            paint->reset();
            if(makeup.active())buildMakeup(*paint,makeup,map,faces,rgb.data());
            paint->look=makeup;
        }
        // The caller still owns the exact stabilized field for this
        // observation. A material edit must not rebuild its displacements.
        if(keepWarp)return Ready;
        status=0;
        if(shape.active()) {
            Edits edits{};
            edits.slim=settings->slim;
            edits.eyes=settings->eyes;
            if(!geometryOnly)bakeGains(map,edits);
            auto local=motion;
            auto current=pose;
            current.mask=mask.expand();
            auto state=applyShape(map,shape,faces,current,rgb.data(),&local,sample);
            if(!current.mask.empty())SecureZeroMemory(current.mask.data(),current.mask.size()*sizeof(float));
            if(shape.globalSkin && !shape.geometry() && !shape.smooth && !shape.white && state==ShapeStatus::NoPose)
                state=ShapeStatus::FaceOnly;
            status=LONG(state);
        }
        return (packRegions(map,shape.makeup(),dst) || (paint && !paint->empty()))?Ready:Empty;
    }
};

class AnalysisCache {
    std::mutex mutex;
    std::deque<std::shared_ptr<const Analysis>> items;
    size_t used{},limit;
public:
    // Cover a full 240-frame lead plus decoder/renderer jitter. Bound by
    // time, count and actual storage, including masks and landmarks.
    static constexpr unsigned maxFrames=264,maxAgeMs=5000;
    explicit AnalysisCache(size_t bytes=576ull<<20):limit(bytes){}
    void clear() {
        std::lock_guard lock(mutex);
        items.clear();used=0;
    }
    void add(std::shared_ptr<const Analysis> fit) {
        const auto size=fit->bytes();
        std::lock_guard lock(mutex);
        while(!items.empty() && (items.size()>=maxFrames || used+size>limit ||
              fit->created-items.front()->created>maxAgeMs)) {
            used-=items.front()->bytes();
            items.pop_front();
        }
        if(size>limit)return;
        items.push_back(std::move(fit));
        used+=size;
    }
    std::shared_ptr<const Analysis> find(FitKey key,uint64_t now) {
        std::lock_guard lock(mutex);
        for(auto& item:items)if(item->id==key && now-item->created<=maxAgeMs)return item;
        return {};
    }
};
class RecomposeServer {
    Channel& c;
    RecomposeLink link;
    MakeupLink makeup;
    std::jthread worker;
    void run(std::stop_token stop) {
        auto& slot=*link.slot;
        for(;;) {
            if(WaitForSingleObject(link.request.h,INFINITE)!=WAIT_OBJECT_0 || stop.stop_requested())break;
            const auto state=InterlockedCompareExchange(&slot.state,Busy,Busy);
            if(state==RecomposeSlot::abandoned){slot.release();continue;}
            if(state!=Busy)continue;
            LONG result=Failed;
            try {
                const auto key=slot.key;
                const auto command=slot.command;
                ShapeSettings shape{};
                MakeupLook look;
                const auto rev=LONG(command>>revisionShift);
                if(key.timeline<0 && replayAllowed(c,command,shape)) {
                    // Malformed optional colors cannot invalidate the matched
                    // observation or retire a queue of valid body/face fits.
                    if(!makeup.snapshot(c.worker,rev,look)){look={};makeup.skipped(rev);}
                    if(auto fit=cache.find(key,GetTickCount64())) {
                        MakeupFrame paint;
                        result=fit->compose(command,shape,slot.regions,slot.pose,look,&paint,slot.keepWarp!=0);
                        if(!replayAllowed(c,command,shape))result=Failed;
                        else if(!slot.makeup.write(key.view,rev,paint) || paint.unavailable)makeup.skipped(rev);
                    }
                }
            } catch(...) {result=Failed;}
            slot.complete(result);
            SetEvent(link.reply.h);
        }
    }
public:
    AnalysisCache cache;
    RecomposeServer(Channel& channel,const std::wstring& id):
        c(channel),link(id,channel.worker,true),makeup(id,channel.panel) {
        if(link.slot)worker=std::jthread([this](std::stop_token stop){run(stop);});
    }
    bool active() const {return worker.joinable();}
    ~RecomposeServer(){
        if(active()){
            worker.request_stop();
            SetEvent(link.request.h);
            worker.join();
            link.slot->makeup.clear();
            SecureZeroMemory(link.slot->regions,sizeof(link.slot->regions));
        }
    }
};
}
