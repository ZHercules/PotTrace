#pragma once
#include "FaceInterval.h"
#include "PoseInterval.h"
#include "ModelWorker.h"
#include "PoseWorker.h"
#include "NextFit.h"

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
    } faceJob,early;
    preview::FitKey anticipated{};
    bool earlyFace{},earlyPose{};
    void clearEarly() {
        early.clear();anticipated={};
        earlyFace=earlyPose=false;
    }
    bool posePending{};
    uint64_t poseStamp{};
    PoseRepeat repeat;
    PoseCadence cadence;
    PoseRecovery poseRecovery;
    FitDeadline deadline;
    FaceIntervals faces;
    std::unique_ptr<PoseInterval> poses;
    FaceTracker confirmed{true},offered{true};
    FrameKey pending{};
    unsigned w{},h{};
    bool active{},withPose{},multiple{};
    uint64_t faceStamp{};
public:
    bool allowsPose(uint64_t ms) const {
        return !multiple && faceStamp && ms>=faceStamp && ms-faceStamp<=100;
    }
    bool configure(bool on,bool body,unsigned width,unsigned height,bool reset) {
        const bool changed=on!=active || (on && (w!=width || h!=height));
        if(!changed && !reset && on && body!=withPose) {
            // Crossing zero on a body slider invalidates only pose work.
            // The current face is still tracked on the same image grid.
            posePending=false;poseStamp=0;repeat.clear();poseRecovery={};
            cadence={};poses.reset();withPose=body;earlyPose=false;
        }
        if (changed || reset) {
            clearEarly();faceJob.clear();posePending=false;poseStamp=0;repeat.clear();
            poseRecovery={};cadence={};
            faces.clear();poses.reset();deadline={};
            confirmed.reset();offered.reset();pending={};
            multiple=false; faceStamp=0;
            w=width; h=height; withPose=body; active=on;
        }
        return changed;
    }
    void settle(bool accepted) {
        if(!accepted){repeat.clear();cadence={};}
        if (!pending.frame) return;
        if (accepted) confirmed=std::move(offered);
        else confirmed.missed(pending);
        pending={};
    }
    FaceRegions update(const AnalysisInput& frame,ModelWorker& model,PoseWorker* body,
                       Pose& current,bool& missing,bool geometryOnly,bool decoded=false,unsigned fps=0,
                       bool requested=false,bool shortLead=false,
                       preview::NextFit* next=nullptr,preview::FitKey identity={},bool refilling=false,
                       bool includeLimbs=false,bool headOnly=false) {
        using namespace std::chrono;
        const auto started=steady_clock::now();
        const auto sample=*frame.motion;
        const bool widePortrait=sample.automaticPortrait && !geometryOnly &&
            fps>=55 && fps<=65 && w>=320 && w*5>=h*8;
        // A pre-submission is a detector job only. Match both its complete
        // decoded key and the exact thumbnail before accepting any output.
        bool directFace=false,directPose=false;
        if(early.key.frame) {
            const bool match=decoded && !sample.skipped && !sample.measuredOpening &&
                anticipated==identity && early.key==frame.key && early.ms==sample.ms &&
                early.pixels==frame.rgb;
            if(match) {
                directFace=earlyFace;
                directPose=earlyPose;
                if(directFace)faceJob.remember(frame,sample.ms);
            } else if(earlyFace)model.reset();
            clearEarly();
        }
        // A face pass must not queue behind repeated negative pose fits.
        // Keep the original recovery budget for body-only geometry.
        const bool waitForPose=geometryOnly || poseRecovery.canWait();
        // With less than two pictures of lead, the normal 20 ms recovery
        // alone can exhaust a 60 Hz interval. Keep verification mandatory.
        const bool mixed=decoded && fps>=24 && fps<=31 && requested;
        const bool pipeline=next && decoded && fps>=55 && fps<=60;
        const auto faceBudget=faceWait(pipeline,shortLead,refilling);
        const auto recovery=mixed ? 23u :
            poseRecoveryMs(decoded && waitForPose,fps,requested,pipeline,shortLead,
                sample.automaticPortrait && sample.opening?identity.view:0);
        const auto liveBudget=livePoseMs(!decoded && sample.automaticPortrait,fps,requested && waitForPose,
                                         sample.opening);
        // On steady body-only playback, try the full pixel and joint
        // verification before scheduling another expensive measurement.
        // A failed check still gets this frame's normal recovery window.
        const bool bufferedBody=pipeline && geometryOnly && recovery && !refilling && !shortLead &&
            !sample.measuredOpening && !sample.opening && !sample.skipped;
        auto deferFit=[&](uint64_t ms) {
            return cadence.stable() && poses && poses->canDeferFit(bufferedBody,ms) && allowsPose(ms);
        };
        auto pollPose=[&](milliseconds budget={}) {
            if (!body->poll(poses,budget)) return false;
            poseRecovery.observe(poses.get(),includeLimbs);
            return true;
        };
        // The face mask and contour do not depend on this frame's pose.
        // Build them while inference is running, then spend only what
        // remains of the original deadline on the current observation.
        std::optional<steady_clock::time_point> poseDeadline;
        // Submit independent model work while this image's masks and
        // deformation are being built. A busy detector is never preempted.
        auto prime=[&] {
            if(!pipeline)return;
            // A face may have started before the current pose completed.
            // Give the independently released pose worker the same input.
            if(early.key.frame) {
                if(body && withPose && !posePending && !earlyPose &&
                   (geometryOnly || poseRecovery.request(true,fps,poseStamp,early.ms,refilling)))
                    earlyPose=body->submit(w,h,early.pixels.data(),early.ms);
                return;
            }
            const bool faceFree=!faceJob.key.frame && !geometryOnly;
            const bool poseFree=body && withPose && !posePending;
            if(!faceFree && !poseFree)return;
            next->take(identity,[&](preview::FitKey id,const unsigned char* rgb) {
                auto key=frame.key;
                ++key.frame;
                if(faceFree) {
                    AnalysisInput scan{key,w,h,{rgb,rgb+3*w*h},true};
                    scan.locateOnly=true;
                    scan.widePortrait=widePortrait;
                    earlyFace=model.submit(std::move(scan));
                }
                if(poseFree && !deferFit(id.observed) && (geometryOnly || poseRecovery.request(true,fps,poseStamp,id.observed,refilling)))
                    earlyPose=body->submit(w,h,rgb,id.observed);
                if(!earlyFace && !earlyPose)return false;
                early.key=key;early.ms=id.observed;
                early.pixels.assign(rgb,rgb+3*w*h);
                anticipated=id;
                return true;
            });
        };
        auto collectPose=[&](steady_clock::time_point until) {
            if(poseDeadline && body && posePending && poseStamp==sample.ms && !multiple) {
                auto measured=body->take(until);
                // Only the final failed wait on this exact frame can use
                // buffered time. Share one exception with the face detector.
                const auto extra=started+milliseconds(18);
                if (!measured && missing && requested && until==*poseDeadline && until<extra &&
                    sample.automaticPortrait && !sample.skipped && steady_clock::now()<extra &&
                    deadline.extendPose(sample.ms,pipeline,refilling,shortLead))
                    measured=body->take(extra);
                if (measured) {
                    current=std::move(*measured);
                    missing=false;
                    pollPose();
                    posePending=false;
                }
            }
        };
        auto finish=[&](FaceRegions map) {
            // While the decoder builds its first reserve, upper bodies
            // without hips cannot verify through the full-torso interval.
            // Take only the result submitted for this exact live picture.
            if (liveBudget && !poseDeadline && missing && posePending && poseStamp==sample.ms &&
                allowsPose(sample.ms) && (!headOnly || map.pausedFaces.empty()))
                poseDeadline=started+milliseconds(liveBudget);
            // Still collect a ready pose for the analysis cache. Never
            // spend the rest of a decoded frame on an unused skeleton.
            if(poseDeadline) {
                const bool complete=decoded && headFromMesh(headOnly,map.pausedFaces);
                collectPose(complete?steady_clock::now():*poseDeadline);
            }
            cadence.observe(bufferedBody && !missing && current.verified && allowsPose(sample.ms));
            prime();
            return map;
        };
        std::vector<Face> hits;
        bool measuredFace=false;
        auto collectFace=[&](std::optional<FaceRegions> result,bool direct){
            faces.clear();
            multiple=!result || result->pausedFaces.size()>1;
            faceStamp=faceJob.ms;
            if (result && (!multiple || (sample.automaticPortrait && !geometryOnly)) &&
                result->pausedFaces.size()<=maxFaces &&
                std::all_of(result->pausedFaces.begin(),result->pausedFaces.end(),
                            [&](const Face& f){return f.usable(w,h);})) {
                faces.remember(w,h,faceJob.pixels.data(),result->pausedFaces,faceJob.ms);
                if(direct) {
                    measuredFace=true;
                    hits=std::move(result->pausedFaces);
                }
            }
            faceJob.clear();
        };
        if (faceJob.key.frame) {
            auto result=model.take(faceJob.key);
            if (!result) {
                const auto poll=facePollMs(decoded,fps,faceJob.ms,sample.ms,geometryOnly,faceBudget);
                if (poll) result=model.waitForResult(faceJob.key,milliseconds(poll));
            }
            if (result || model.failed()) collectFace(std::move(result),directFace);
        }
        const bool recent=!directFace && decoded && fps>=55 && fps<=60 && !geometryOnly &&
            !sample.measuredOpening && !sample.skipped && !faceJob.key.frame &&
            faceStamp && sample.ms>faceStamp && sample.ms-faceStamp<25;
        // Only skip the intervening model run when the original anchor
        // independently verifies this picture. A failure gets a fresh fit.
        if (recent) hits=faces.verify(w,h,frame.rgb.data(),sample.ms);
        // One stationary face does not verify a moving second person.
        // Refit on a partial match, keeping only verified members if late.
        auto partial=[&]{return multiple && hits.size()<faces.size();};
        if (!directFace && (hits.empty() || partial()) && !faceJob.key.frame && (!geometryOnly || !faceStamp || sample.ms-faceStamp>=25)) {
            AnalysisInput scan{frame.key,w,h,frame.rgb,true};
            scan.locateOnly=true;
            scan.widePortrait=widePortrait;
            if (model.submit(std::move(scan))) faceJob.remember(frame,sample.ms);
        }
        if(sample.measuredOpening && faceJob.key==frame.key) {
            // Only the first thumbnail after a reset or renderer change. Run both detectors
            // concurrently on it, sharing one bounded budget. A slow result
            // stays pending for ordinary verification on a later frame.
            const bool openingPortrait=sample.automaticPortrait && fps>=55 && fps<=65;
            // The player already reserves 33 ms for the first body frame.
            // Share that window between the pose and the multi-face check.
            const bool openingBody=openingPortrait && withPose && requested && (decoded || !sample.handoff);
            const auto end=started+milliseconds(openingBody?28:sample.handoff || recovery || openingPortrait?20:16);
            if(body && withPose && !posePending) {
                const auto retire=milliseconds(sample.handoff && fps<80?(openingBody && decoded?13:6):0);
                posePending=body->submit(w,h,frame.rgb.data(),sample.ms,retire);
                poseStamp=posePending?sample.ms:0;
            }
            const auto left=end-steady_clock::now();
            if(auto result=model.waitForResult(frame.key,std::max(steady_clock::duration::zero(),left))) {
                collectFace(std::move(result),true);
                poseDeadline=end;
            }
        } else if(directPose && body && withPose) {
            poseStamp=sample.ms;
            posePending=true;
            if(!multiple && allowsPose(sample.ms)) {
                if(poses)if(auto verified=poses->verifyFast(w,h,frame.rgb.data(),sample.ms)) {
                    current=std::move(*verified);
                    missing=false;
                }
                // Prefer the current model result if it is ready. A valid
                // verification never stalls the pipeline for a new anchor.
                poseDeadline=started+milliseconds(missing?recovery:0);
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
            // A valid 60 Hz observation can usually verify two images.
            // Poll immediately for a better anchor, then spend lead only
            // on failure. Otherwise the producer runs at detector speed.
            const bool verifyFirst=recovery && poses && poses->canVerifyAt(sample.ms) &&
                !sample.skipped && allowsPose(sample.ms);
            const auto retire=pipeline?2:9;
            const int liveRetire=liveBudget && sample.opening && poseStamp<sample.ms?2:0;
            if (!pair && posePending && pollPose(milliseconds(waitForPose && aging && !verifyFirst?retire:liveRetire)))
                posePending=false;
            auto submit=[&] {
                posePending=body->submit(w,h,frame.rgb.data(),sample.ms);
                poseStamp=posePending?sample.ms:0;
            };
            // Only a detector already in flight from an earlier sample
            // can supply a strictly older anchor for this image.
            // Only the decoded producer may extend a failed poll within
            // the same deadline. A live frame never waits for a refresh.
            const bool retry=decoded && waitForPose && posePending && (!aging || pair || recovery) &&
                canRefreshPose(pipeline,verifyFirst,recovery && !refilling && !shortLead && !sample.skipped,
                               poseStamp,sample.ms);
            const bool verifyBeforeSubmit=!posePending && deferFit(sample.ms);
            if (!posePending && !verifyBeforeSubmit && (geometryOnly || poseRecovery.request(decoded,fps,poseStamp,sample.ms,refilling)))
                submit();
            if (allowsPose(sample.ms)) {
                auto refresh=[&]{
                    auto wait=milliseconds(fps>=100 && decodedRefreshDue(decoded,poseStamp,sample.ms,16)?9:5);
                    if (recovery) wait=duration_cast<milliseconds>(started+milliseconds(recovery)-steady_clock::now());
                    if(!pollPose(wait))return false;
                    submit();
                    return true;
                };
                if(auto verified=verifiedPose(poses,w,h,frame.rgb.data(),sample.ms,retry,refresh)) {
                    current=std::move(*verified);
                    missing=false;
                    if(decoded && geometryOnly && !pair)repeat.remember(frame.rgb,sample.ms);
                } else if (recovery) {
                    if (verifyBeforeSubmit) submit();
                    // Non-rigid motion needs its own detector result. A
                    // late, older job is only eligible via verification.
                    poseDeadline=started+milliseconds(recovery);
                }
            }
        }
        // Keep the independent multi-face veto above even when all
        // facial controls are neutral. There is then no face map to bake.
        if (geometryOnly) {
            confirmed.reset();
            return finish({frame.key,w,h,std::vector<RegionPixel>(w*h)});
        }
        if (!sample.measuredOpening && (hits.empty() || partial())) {
            if (!recent) hits=faces.verify(w,h,frame.rgb.data(),sample.ms);
            if ((hits.empty() || partial()) && fps<=65 && faceJob.key==frame.key) {
                // Smiling, turning and a cropped contour all invalidate a
                // translation. The detector is already working on this
                // exact frame. Share its deadline with pose verification.
                // Keep the fractional part of the last millisecond. Dropping
                // it can discard an otherwise on-time current-frame fit.
                const bool overlap=canOverlapFaceScan(fps,faceStamp,sample.ms,!multiple && faces.size()==0,
                    requested && !missing && !sample.skipped);
                const auto normal=mixed?18:decoded?int(faceBudget.fit):
                    sample.automaticPortrait && fps>=55 && fps<=65?(sample.opening?13:10):8;
                auto wait=[&](int ms){
                    auto left=started+milliseconds(ms)-steady_clock::now();
                    return model.waitForResult(frame.key,std::max(steady_clock::duration::zero(),left));
                };
                auto fit=overlap ? model.take(frame.key) : wait(normal);
                if(!fit && !overlap && pipeline && normal<16 && !model.failed() && deadline.extend(sample.ms,shortLead))
                    fit=wait(16);
                if(fit) {
                    collectFace(std::move(fit),true);
                    if (multiple) {
                        current={};
                        missing=withPose;
                    } else if (directPose && missing && recovery && allowsPose(sample.ms)) {
                        // The directly submitted pose may have been waiting
                        // only for this frame's independent single-face check.
                        poseDeadline=started+milliseconds(recovery);
                    }
                }
            }
        }
        offered=confirmed;
        pending=frame.key;
        if (hits.empty()) {
            offered.missed(frame.key);
            return finish({frame.key,w,h,std::vector<RegionPixel>(w*h)});
        }
        if(next && poseDeadline)collectPose(steady_clock::now());
        prime();
        auto masks=offered.analyze(frame.key,w,h,frame.rgb,hits,sample,measuredFace);
        if (masks.partialPair) {
            multiple=true;
            current={};
            missing=withPose;
        }
        auto observations=hits;
        auto map=RegionBuilder{}.build(frame.key,masks,std::move(hits),frame.edits);
        offered.keep(map.tracks);
        if (!frame.showMesh) map.meshes.clear();
        map.pausedFaces=std::move(observations);
        return finish(std::move(map));
    }
};
}
