#pragma once
#include "FaceInterval.h"
#include "PoseInterval.h"
#include "ModelWorker.h"
#include "PoseWorker.h"

namespace pottrace::beauty {
// One pending observation per detector. Work never queues behind a busy
// model. Only instantaneous checks on the current thumbnail supply geometry.
// The detector snapshots are not meshes, masks or presentation receipts.
class ContinuousTracking {
    struct Input {
        FrameKey key{};
        uint64_t ms{};
        std::vector<unsigned char> pixels;
        void clear() {
            SecureZeroMemory(pixels.data(),pixels.size());
            pixels.clear();
            key={};ms=0;
        }
        ~Input(){clear();}
        void remember(const AnalysisInput& frame,uint64_t at) {
            key=frame.key; ms=at; pixels=frame.rgb;
        }
    } faceJob;
    bool posePending{};
    uint64_t poseStamp{};
    PoseRepeat repeat;
    FaceInterval faces;
    std::unique_ptr<PoseInterval> poses;
    FaceTracker confirmed{true},offered{true};
    FrameKey pending{};
    unsigned w{},h{};
    bool active{},withPose{},multiple{};
    uint64_t faceStamp{};
public:
    bool configure(bool on,bool body,unsigned width,unsigned height,bool reset) {
        const bool changed=on!=active || (on && (w!=width || h!=height || body!=withPose));
        if (changed || reset) {
            faceJob.clear();posePending=false;poseStamp=0;repeat.clear();
            faces.clear();poses.reset();
            confirmed.reset();offered.reset();pending={};
            multiple=false; faceStamp=0;
            w=width; h=height; withPose=body; active=on;
        }
        return changed;
    }
    void settle(bool accepted) {
        if(!accepted)repeat.clear();
        if (!pending.frame) return;
        if (accepted) confirmed=std::move(offered);
        else confirmed.missed(pending);
        pending={};
    }
    FaceRegions update(const AnalysisInput& frame,ModelWorker& model,PoseWorker* body,
                       Pose& current,bool& missing,bool geometryOnly,bool decoded=false,unsigned fps=0) {
        const auto sample=*frame.motion;
        std::vector<Face> hits;
        auto collectFace=[&](std::optional<FaceRegions> result,bool direct){
            faces.clear();
            multiple=!result || result->pausedFaces.size()>1;
            faceStamp=faceJob.ms;
            if(result && result->pausedFaces.size()==1) {
                auto& face=result->pausedFaces.front();
                faces.remember(w,h,faceJob.pixels.data(),face,faceJob.ms);
                if(direct && face.usable(w,h))hits.push_back(std::move(face));
            }
            faceJob.clear();
        };
        if (faceJob.key.frame) {
            auto result=model.take(faceJob.key);
            if(!result && decodedRefreshDue(decoded,faceJob.ms,sample.ms,geometryOnly?50:25))
                result=model.waitForResult(faceJob.key,std::chrono::milliseconds(4));
            if (result || model.failed()) collectFace(std::move(result),false);
        }
        if (!faceJob.key.frame && (!geometryOnly || !faceStamp || sample.ms-faceStamp>=25)) {
            AnalysisInput scan{frame.key,w,h,frame.rgb,true};
            scan.locateOnly=true;
            if (model.submit(std::move(scan))) faceJob.remember(frame,sample.ms);
        }
        if(sample.measuredOpening && faceJob.key==frame.key) {
            // Only the first thumbnail after a reset. Run both detectors
            // concurrently on it, sharing one bounded budget. A slow result
            // stays pending for ordinary verification on a later frame.
            using namespace std::chrono;
            const auto end=steady_clock::now()+milliseconds(16);
            if(body && withPose && !posePending) {
                posePending=body->submit(w,h,frame.rgb.data(),sample.ms);
                poseStamp=posePending?sample.ms:0;
            }
            if(auto result=model.waitForResult(frame.key,milliseconds(12))) {
                collectFace(std::move(result),true);
                if(body && posePending && !multiple && poseStamp==sample.ms) {
                    if(auto measured=body->take(end)) {
                        current=std::move(*measured);
                        missing=false;
                        body->poll(poses);
                        posePending=false;
                    }
                }
            }
        } else if (body && withPose) {
            // At a brief stop, switching detector anchors between identical
            // inputs can itself create a jump. Defer one poll only. The
            // refresh path below still gets a new anchor on any failure.
            // An older moving anchor can bias the first image of a still
            // run. Prefer a newly finished observation after ~one 60 Hz
            // interval, but continue overlapping work at higher rates.
            const bool aging=posePending && poseWaitDue(decoded,poseStamp,sample.ms,fps,
                geometryOnly && poses && !multiple && !sample.skipped);
            const bool pair=repeat.consume(frame.rgb,sample.ms) && decoded && geometryOnly &&
                !sample.skipped && !multiple && posePending && poses &&
                !decodedRefreshDue(decoded,poseStamp,sample.ms,30);
            if (!pair && posePending && body->poll(poses,std::chrono::milliseconds(aging?9:0)))
                posePending=false;
            auto submit=[&] {
                posePending=body->submit(w,h,frame.rgb.data(),sample.ms);
                poseStamp=posePending?sample.ms:0;
            };
            // Only a detector already in flight from an earlier sample
            // can supply a strictly older anchor for this image.
            // Spend at most one pose wait per job, including a failed poll.
            const bool retry=decoded && posePending && (!aging || pair);
            if (!posePending) submit();
            if (!multiple && faceStamp && sample.ms-faceStamp<=100) {
                auto refresh=[&]{
                    const auto budget=fps>=100 && decodedRefreshDue(decoded,poseStamp,sample.ms,16)?9:5;
                    if(!body->poll(poses,std::chrono::milliseconds(budget)))return false;
                    submit();
                    return true;
                };
                if(auto verified=verifiedPose(poses,w,h,frame.rgb.data(),sample.ms,retry,refresh)) {
                    current=std::move(*verified);
                    missing=false;
                    if(decoded && geometryOnly && !pair)repeat.remember(frame.rgb,sample.ms);
                }
            }
        }
        // Keep the independent multi-face veto above even when all
        // facial controls are neutral. There is then no face map to bake.
        if (geometryOnly) {
            confirmed.reset();
            return {frame.key,w,h,std::vector<RegionPixel>(w*h)};
        }
        if (!sample.measuredOpening)
            if (auto f=faces.verify(w,h,frame.rgb.data(),sample.ms)) hits.push_back(std::move(*f));
        offered=confirmed;
        pending=frame.key;
        if (hits.empty()) {
            offered.missed(frame.key);
            return {frame.key,w,h,std::vector<RegionPixel>(w*h)};
        }
        auto masks=offered.analyze(frame.key,w,h,frame.rgb,hits,sample);
        auto observations=hits;
        auto map=RegionBuilder{}.build(frame.key,masks,std::move(hits),frame.edits);
        offered.keep(map.tracks);
        if (!frame.showMesh) map.meshes.clear();
        map.pausedFaces=std::move(observations);
        return map;
    }
};
}
