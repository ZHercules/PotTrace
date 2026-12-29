#include "AnalysisCache.h"
#include "ModelWorker.h"
#include "PoseWorker.h"
#include "ContinuousTracking.h"
#include "PersonSync.h"
#include "WarpContinuity.h"
#include "MotionEnvelope.h"
#include <chrono>

using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;
using namespace std::chrono_literals;

namespace {
struct SessionModels {
    ModelWorker model;
    std::unique_ptr<PoseModel> body;
    PersonSession person;
    explicit SessionModels(const wchar_t* dir):model(dir,SkinMode::FaceOnly),person(dir) {
        try {body=std::make_unique<PoseModel>(dir);}
        catch (const std::exception&) { /* A missing optional asset must not disable face editing. */ }
    }
};
void serve(Link& link,HANDLE player,HANDLE ui,SessionModels& models) {
    auto& [model,body,person]=models;
    std::optional<PoseWorker> posture;
    if (body) posture.emplace(*body);
    // Only the small, deadline-bound composition step runs above normal.
    // The two inference threads have already started at ordinary priority.
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
    BodyMotion bodyMotion{},tentative{};
    BodyContour contour;
    MotionEnvelope envelope;
    PoseInterval interval;
    PoseRegistration registration;
    ContinuousTracking continuous;
    warp::Guide guide;
    warp::State geometry;
    std::optional<FrameKey> pending;
    LONG receipt=0,previousView=0;
    LONG64 lastSegment=0;
    uint64_t liveStart=0;
    uint64_t lastDecoded=0,bodyOpening=0;
    std::optional<Pose> pausedPose;
    auto& c=*link.c;
    InterlockedExchange(&c.worker,LONG(GetCurrentProcessId()));
    auto makeupWire=link.makeup.data;
    if(makeupWire)InterlockedExchange(&makeupWire->worker,c.worker);
    MakeupFrame painted;
    if (InterlockedCompareExchange(&c.online,1,0)!=0) return;
    std::optional<RecomposeServer> replay;
    std::optional<NextLink> next;
    std::optional<Analysis> liveFit;
    std::vector<unsigned char> previous;
    std::vector<Face> pausedFaces;
    LONG64 liveAt=0;
    LONG liveRevision=0;
    auto clearInput=[&] {
        liveFit.reset();
        liveAt=0;
        SecureZeroMemory(previous.data(),previous.size());
        previous.clear();
        pausedFaces.clear();
        pausedPose.reset();
    };
    unsigned lastWidth=0;
    bool lastMesh=false,lastBodyMesh=false,lastSync=false;
    auto forget=[&] {
        if (lastSync) person.clear();
        c.letters={};
        InterlockedExchange(&c.person,Inactive);
        lastSync=false;
    };
    Edits lastEdits{};
    ShapeSettings lastShape{};
    uint64_t analysis=0;
    LONG last=Failed;
    uint64_t epoch=1,movie=1;
    LONG64 lastLook=0;
    bool pausedAdjusted=false;
    while (WaitForSingleObject(ui,0)==WAIT_TIMEOUT && WaitForSingleObject(player,0)==WAIT_TIMEOUT) {
        auto signal=WaitForSingleObject(link.request.h,150);
        if (InterlockedCompareExchange(&c.online,1,1)!=1) break;
        if (InterlockedCompareExchange(&c.clear,1,1)) {
            RenderLease clearing(c);
            if (!clearing.held) {
                // Let an in-flight renderer observe cancellation and drop its lease.
                SetEvent(link.reply.h);
                Sleep(1);
                SetEvent(link.request.h);
                continue;
            }
            if(replay)replay->cache.clear();
            person.settle(false);
            contour.clear();
            envelope.clear();
            guide.clear();
            geometry.clear();
            forget();
            ++movie; lastLook=0; pausedAdjusted=false;
            continuous.configure(false,false,0,0,true);
            pending.reset(); receipt=previousView=0; lastSegment=0;
            registration.clear();
            interval.clear(); bodyMotion={}; tentative={}; c.ticket={};
            model.reset();
            ++epoch;
            last=Failed;
            lastEdits={};
            lastShape={};
            c.poseStatus=0;
            clearInput();
            SecureZeroMemory(c.rgb,sizeof(c.rgb));
            SecureZeroMemory(c.regions,sizeof(c.regions));
            c.clearMeshes();
            c.bodyGrid={};
            lastBodyMesh=false;
            c.job={};
            c.jobShape={};
            painted.reset();
            if(makeupWire)makeupWire->clear();
            InterlockedExchange(&c.state,Free);
            InterlockedExchange(&c.clear,0);
            continue;
        }
        if (signal!=WAIT_OBJECT_0) {
            if (liveAt) clearInput();
            if(makeupWire && !c.command){
                RenderLease idle(c);
                if(idle.held && !c.command && c.state!=Busy){
                    makeupWire->clear();
                    painted.reset();
                    last=Failed;
                }
            }
            if(replay && (!c.prerender || c.paused || !c.command ||
                GetTickCount64()-lastDecoded>AnalysisCache::maxAgeMs))replay->cache.clear();
            if (!(c.control.flags&4)) forget();
            // A neutral look (including compare) bypasses the host entirely.
            if ((lastMesh || lastBodyMesh) && !(InterlockedCompareExchange64(&c.command,0,0)&meshFlag)) {
                c.clearMeshes();
                c.bodyGrid={};
                lastBodyMesh=false;
                clearInput();
                last=Failed;
                lastMesh=false;
            }
            if (c.heartbeat && GetTickCount64()-c.heartbeat>1200) break;
            continue;
        }
        if (InterlockedCompareExchange(&c.state,Busy,Busy)!=Busy) continue;
        const auto w=c.width,h=c.height;
        const LONG id=c.frame;
        if (!validSize(w,h) || id<=0) break;
        const bool paused=c.paused!=0;
        const bool liveMixed=!paused && c.ticket.segment>0 && c.ticket.fps>=26 && c.ticket.fps<=31 &&
            !c.job.flags && !c.job.edits.target && !c.job.edits.count && c.jobShape.geometry() && !c.jobShape.manual();
        const auto work=paused?70ms:liveMixed?28ms:std::chrono::milliseconds(c.ticket.workMs());
        const auto started=std::chrono::steady_clock::now();
        const auto deadline=started+work;
        auto& report=c.ticket;
        const bool accepted=report.accepted(receipt);
        person.settle(accepted);
        continuous.settle(accepted);
        if (receipt && !accepted) {
            interval.clear();
            if (pending) model.discard(*pending);
            last=Failed;
            clearInput();
        } else if (receipt) bodyMotion=tentative;
        pending.reset();
        receipt=id;
        report.offered=id;
        const auto segment=report.segment;
        const bool decoded=segment<0 && c.prerender==1;
        const bool retain=decoded && !paused && (c.job.flags&~(shortLeadFlag|nextFitFlag|refillFitFlag))==retainFitFlag && !c.job.compare &&
            !c.job.edits.target && !c.job.edits.count && !c.jobShape.manual();
        if (retain) {
            lastDecoded=GetTickCount64();
            if(!next && (c.job.flags&nextFitFlag) && report.fps>=55 && report.fps<=60)
                next.emplace(name(GetProcessId(player),c.playerStart),c.worker,true);
            if(!replay)try {replay.emplace(c,name(GetProcessId(player),c.playerStart));}
                        catch(...) { /* Keep the ordinary render path available. */ }
        }
        const bool changed=lastSegment!=segment;
        const bool openingSegment=!lastSegment && changed;
        // A live handoff or skipped analysis can occur while verified
        // pictures are still pending for display. They retain their own
        // unique timeline; a later decoder cannot address those fits.
        if(replay && (paused || !c.prerender || !c.command ||
            (!retain && GetTickCount64()-lastDecoded>AnalysisCache::maxAgeMs)))replay->cache.clear();
        const bool handoff=lastSegment && segment && (lastSegment<0)!=(segment<0);
        if (!accepted || (changed && !handoff)) registration.clear();
        const bool skipped=!changed && previousView && DWORD(report.view)-DWORD(previousView)!=1;
        const bool resetTracking=changed || (skipped && DWORD(report.view)-DWORD(previousView)!=2);
        if (changed || skipped) {
            interval.clear();
            // A seek/track transition invalidates the geometric timeline.
            // A missing presentation is never a new measurement.
            if (resetTracking) {
                bodyMotion={}; model.reset(); ++epoch;
                clearInput(); last=Failed;
            }
        }
        const auto previousDecodedView=accepted && lastSegment<0?previousView:0;
        previousView=report.view;
        lastSegment=segment;
        tentative=bodyMotion;
        report.subject={};
        LONG result=Failed;
        const bool showMesh=c.meshRequested==1;
        const auto edits=c.job.edits;
        const auto shape=c.jobShape;
        if (!edits.valid() || !shape.valid()) break;
        // Snapshot is owned by this job, not by the potentially much
        // newer panel command. Never attach an old layer to another frame.
        MakeupLook makeup{};
        if(makeupWire && makeupWire->jobRevision==c.job.revision && !c.job.compare &&
           makeupWire->job.valid())makeup=makeupWire->job;
        const bool paint=makeup.active();
        const bool showBodyMesh=(c.job.flags&bodyMeshFlag) && !c.job.compare;
        const bool bodyRequested=shape.geometry() || shape.smooth || shape.white || showBodyMesh;
        const bool needPose=bodyRequested || shape.smallHead || (body && shape.globalSkin);
        const bool sync=(c.job.flags&4) && showMesh;
        // At video rates a full pose inference can outlast one frame.
        // Use verified motion for visible body points and recompute skin
        // on this frame. Keep manual and identity edits on direct inference.
        // A distant person can require several face crops in addition
        // to the pose. Overlap the two on automatic 24-31 Hz mixed jobs.
        const bool mixed=retain && report.fps>=24 && report.fps<=31 && posture && shape.geometry() &&
            (shape.face() || shape.skin() || edits.slim || edits.eyes);
        const bool fast=!paused && (report.fps>=45 || mixed) && !showMesh &&
            !edits.count && !edits.target && !shape.manual() && !c.job.compare;
        const bool changedMode=continuous.configure(fast,needPose,w,h,resetTracking);
        // Cadence can become known several frames after unpausing. The
        // first fast frame then needs its own fit just like a clock switch.
        const bool resumeFast=fast && changedMode && accepted && !changed && !skipped && last==Ready;
        if (changedMode) {
            model.reset(); ++epoch;
            bodyMotion=tentative={};
            clearInput(); last=Failed;
        }
        const bool verifyInterval=!fast && shape.body() && canTrackBetweenDetections(showMesh || showBodyMesh,edits,shape) &&
            !paused && !c.job.compare;
        const bool geometryOnly=!paint && (fast || verifyInterval) && !edits.target && bodyGeometryOnly(report.look,shape);
        if (!verifyInterval) interval.clear();
        const bool matchingSize=(last==Ready || last==Empty) && lastWidth==w && previous.size()==3*w*h;
        const bool same=paused && !liveAt && matchingSize && std::equal(previous.begin(),previous.end(),c.rgb);
        auto look=c.ticket.look;
        const bool changedLook=lastLook!=look;
        if (!accepted || changed || skipped || changedLook || lastShape!=shape || paused ||
            showMesh || edits.count || c.job.compare || !shape.body()) contour.clear();
        const bool live=!decoded && !paused && !showMesh && !edits.count && !edits.target &&
            !c.job.compare && !c.job.flags;
        // A duplicate paint may reuse its accepted neutral observation
        // across revisions. Only the original revision can reuse its output.
        const bool cacheLive=live && report.canRepaintLive();
        const bool repaint=cacheLive && accepted && !changed && !skipped && !changedMode &&
            matchingSize && report.samePresentation(liveAt) &&
            std::equal(previous.begin(),previous.end(),c.rgb);
        const auto command=(LONG64(c.job.revision)<<revisionShift)|look;
        if(geometry.width && (!live || !accepted || changed || skipped || changedLook || lastShape!=shape)) {
            geometry.clear();
            guide.clear();
        }
        // A new command, seek, rejected receipt or manual operation
        // cannot inherit even a fractional automatic displacement.
        const auto controls=decode(command);
        // Geometry bakes the eye gain before the envelope. Filter supported
        // pixels even with leg length or eyes enabled, but never extrapolate
        // those mixed edits over a missing joint or a protected eye.
        const bool localOnly=shape.legLength || (controls && controls->eyes);
        const bool smoothWarp=fast && !showBodyMesh && report.fps<=65 && controls &&
            !shape.makeup() && (!localOnly || shape.geometry()) &&
            (shape.geometry() || shape.smallHead || shape.face() || controls->slim);
        if (!smoothWarp || !accepted || changed || skipped || changedMode || changedLook ||
            lastShape!=shape || lastEdits!=edits) envelope.clear();
        lastLook=look;
        pausedAdjusted=same && (pausedAdjusted || changedLook || lastEdits!=edits || lastShape!=shape);
        const bool adjusted=pausedAdjusted;
        MotionSample sample{uint64_t(report.observed),paused,adjusted,
            paused?0.f:report.faceRisk,0,paused?0.f:report.eyeRisk,
            paused?0.f:report.waistRisk,paused?0.f:report.legRisk,skipped};
        sample.handoff=handoff || resumeFast ||
            decodedSplice(decoded,fast,changed,report.view,report.fps,previousDecodedView);
        sample.automaticPortrait=!paused && !showMesh && !showBodyMesh && !edits.count && !edits.target &&
            !shape.manual() && !c.job.compare && report.fps>=15 && report.fps<=65;
        sample.opening=decoded && fast && accepted && !changed && !skipped &&
            report.view>1 && report.view<=report.fps/8+1;
        const bool firstPortrait=openingSegment && fast && sample.automaticPortrait &&
            report.fps>=55;
        if (changed || changedMode)
            liveStart=live && c.prerender==1 && (firstPortrait || resumeFast) ? sample.ms : 0;
        if (live && liveStart && sample.automaticPortrait && !sample.skipped && c.prerender==1 &&
            sample.ms>=liveStart && sample.ms-liveStart<=700)
            sample.opening=true;
        if (changed || changedMode)
            bodyOpening=fast && sample.automaticPortrait && bodyRequested && report.fps>=55 &&
                (firstPortrait || sample.handoff) ? sample.ms : 0;
        sample.measuredOpening=firstPortrait || (fast && (sample.handoff || (mixed && (resetTracking || changedMode)))) ||
            measureFirstFit(decoded,fast,changed,report.view,report.fps);
        if (painted.look.sameRegions(makeup) && ((repaint && liveRevision==c.job.revision) || (same && (!needPose || !posture || pausedPose))) && !changedLook && lastMesh==showMesh &&
            lastBodyMesh==showBodyMesh && lastEdits==edits && lastShape==shape && lastSync==sync && c.person!=Confirming) {
            result=last;
            InterlockedIncrement(&c.reused);
        } else if(repaint && liveFit && liveFit->supports(command,shape,paint)) {
            const bool keepWarp=last==Ready && !changedLook && lastShape==shape && lastEdits==edits;
            result=liveFit->compose(command,shape,c.regions,c.poseStatus,makeup,&painted,keepWarp);
            lastShape=shape;
            lastEdits=edits;
            liveRevision=c.job.revision;
            InterlockedIncrement(&c.reused);
        } else {
            painted.reset();
            if (c.meshCount) c.clearMeshes();
            if (lastBodyMesh) c.bodyGrid={};
            lastBodyMesh=showBodyMesh;
            if (!sync) forget();
            lastSync=sync;
            lastMesh=showMesh;
            lastEdits=edits;
            lastShape=shape;
            c.poseStatus=0;
            Pose currentPose;
            bool poseMissing=needPose && !(same && pausedPose);
            bool measured=false;
            std::vector<Face> anchors;
            auto detectPose=[&] {
                if (!needPose || !posture || pausedPose) return false;
                if (verifyInterval) {
                    if (auto verified=interval.verify(w,h,c.rgb,sample.ms)) {
                        currentPose=std::move(*verified);
                        poseMissing=false;
                        return false;
                    }
                    interval.clear();
                }
                return posture->submit(w,h,c.rgb);
            };
            auto collectPose=[&](bool submitted,bool faceReady=false) {
                if (!submitted) return;
                // At 24–30 Hz the synchronous pose wait can consume almost
                // the entire Present budget. Leave time to compose a valid
                // face even if the independent pose worker is still busy.
                const bool reserveFace=live && faceReady && report.fps>=15 && report.fps<=31;
                auto until=reserveFace?deadline-4ms:deadline;
                auto ready=posture->take(until);
                if (!ready) return;
                poseMissing=false;
                measured=true;
                if (paused) pausedPose=std::move(*ready);
                else currentPose=std::move(*ready);
            };
            std::optional<FaceRegions> map;
            FrameKey key{{uint64_t(c.playerStart),epoch},analysis};
            auto applied=edits;
            auto compose=[&](const std::vector<unsigned char>& rgb,const std::vector<Face>& observations,
                             FaceRegions* unedited=nullptr) {
                if (sync) {
                    person.stage();
                    auto status=person.update({key.target.instance,movie},edits.target,c.heartbeat,observations,w,h,rgb);
                    InterlockedExchange(&c.person,status);
                    // Keep slider gains baked on all faces even while the
                    // selected person is missing. Never warp another face.
                    if (status>0) applied.target=status;
                    else if (person.enrolled()) applied.target=INT_MAX;
                }
                auto output=unedited && !edits.count ? std::move(*unedited)
                                                     : composePaused(key,w,h,rgb,observations,applied,adjusted);
                if (sync) {
                    c.letters={};
                    c.letters.selected=person.targetLetter();
                    for (size_t i=0;i<output.tracks.size() && i<maxFaces;++i) {
                        auto& track=output.tracks[i];
                        c.letters.visible[i]=person.letter(track);
                        if (track==applied.target) track=edits.target;
                        else if (track==edits.target) track=0;
                    }
                }
                return output;
            };
            if (same) {
                collectPose(detectPose());
                map=compose(previous,pausedFaces);
                InterlockedIncrement(&c.reused);
            } else {
                clearInput();
                key.frame=++analysis;
                AnalysisInput image{key,w,h,{c.rgb,c.rgb+3*w*h},showMesh || shape.sculpt() || retain || paint,sync?Edits{}:edits,paused,sync || paint || shape.active() || decoded || cacheLive || showBodyMesh,sample};
                if (paused || cacheLive) {
                    previous=image.rgb;lastWidth=w;
                    if (cacheLive) {liveAt=report.observed;liveRevision=c.job.revision;}
                }
                // Body-only still needs the full multi-face veto. A
                // neutral face needs no skin segmentation or warp map.
                image.locateOnly=geometryOnly;
                if (fast) {
                    map=continuous.update(image,model,posture?&*posture:nullptr,currentPose,poseMissing,geometryOnly,
                                          decoded,unsigned(report.fps),bodyRequested || shape.smallHead,
                                          retain && (c.job.flags&shortLeadFlag),
                                          retain && (c.job.flags&nextFitFlag) && next?next->slot:nullptr,{segment,report.observed,report.view,w,h},
                                          retain && (c.job.flags&refillFitFlag),
                                          shape.thinArm || shape.thinLeg || shape.skin(),
                                          shape.smallHead && !bodyRequested && !shape.globalSkin);
                } else if (model.submit(std::move(image))) {
                    // The face worker and the host analyse the very same
                    // thumbnail concurrently. Never apply a prior pose.
                    pending=key;
                    bool submitted=detectPose();
                    map=model.waitForResult(key,work);
                    if (map) {
                        if (geometryOnly) map->pixels.resize(w*h);
                        collectPose(submitted,!geometryOnly && !map->pausedFaces.empty());
                    }
                    else result=missingResult(model.failed());
                }
                if (paused && map) pausedFaces=std::move(map->pausedFaces);
                if (!paused && (paint || shape.active() || decoded || cacheLive || showBodyMesh) && map) anchors=map->pausedFaces;
                if (sync && map) {
                    if (paused) map=compose(previous,pausedFaces,&*map);
                    else map=compose({c.rgb,c.rgb+3*w*h},map->pausedFaces,&*map);
                }
            }
            if (map && map->width==w && map->height==h && map->pixels.size()==w*h) {
                if (paused) anchors=pausedFaces;
                if (!same) {
                    // Preserve only the patch references across a short
                    // timeout. The next fit must match on its own pixels.
                    if (anchors.size()>1 || !needPose) registration.clear();
                    else if (!poseMissing) registration.align(pausedPose?*pausedPose:currentPose,w,h,c.rgb);
                    else if (!fast || !accepted || skipped || changed || !continuous.allowsPose(sample.ms) ||
                             !bodyMotion.ms || sample.ms<bodyMotion.ms || sample.ms-bodyMotion.ms>35)
                        registration.clear();
                }
                if (decoded && !paused && anchors.size()<=1) {
                    auto copy=[](Point p){return lookahead::Point{p.x,p.y};};
                    auto& r=report.subject;
                    if (anchors.size()==1 && anchors.front().usable(w,h)) {
                        const auto& f=anchors.front();
                        r.leftEye=copy(f.leftEye); r.rightEye=copy(f.rightEye);
                        r.nose=copy(f.nose); r.leftJaw=copy(f.leftJaw); r.rightJaw=copy(f.rightJaw);
                    }
                    auto joint=[&](int i) {
                        const auto& j=currentPose.joints[i];
                        return j.confidence>=.60f?copy(j.p):lookahead::Point{};
                    };
                    r.leftShoulder=joint(11); r.rightShoulder=joint(12);
                    r.leftHip=joint(23); r.rightHip=joint(24);
                    r.leftKnee=joint(25); r.rightKnee=joint(26);
                    r.leftAnkle=joint(27); r.rightAnkle=joint(28);
                }
                // The pose can finish one picture after the face during a
                // handoff. Start the first supported torso from the current
                // measurement, even if the first detector deadline expired.
                if (bodyOpening && !poseMissing && !bodyMotion.ms && anchors.size()<=1 &&
                    sample.automaticPortrait && !sample.skipped && sample.ms>=bodyOpening &&
                    sample.ms-bodyOpening<=66 && bodyRequested) {
                    sample.handoff=true;
                    bodyOpening=0;
                }
                if((retain && replay && replay->active()) || cacheLive) {
                    const FitKey fit{segment,report.observed,report.view,w,h};
                    try {
                        if(retain)replay->cache.add(std::make_shared<Analysis>(fit,*map,anchors,currentPose,
                            c.rgb,tentative,sample,geometryOnly,needPose));
                        else liveFit.emplace(fit,*map,anchors,currentPose,c.rgb,tentative,sample,geometryOnly,needPose);
                    } catch(const std::bad_alloc&) {
                        if(replay)replay->cache.clear();
                        liveFit.reset();
                    }
                }
                // Use the accepted camera-space anchors. Brush and face
                // warps are sampled once by the shader after this step.
                if(shape.active() || paint) {
                    if (adjusted) for (auto& f:anchors) f.usePausedLimits();
                    if (edits.count) for (auto& f:anchors) correctLandmarks(f,applied);
                    std::erase_if(anchors,[=](const Face& f){return !f.usable(w,h);});
                }
                const bool confirmed=!sync || !edits.target || c.person>0;
                if(paint && confirmed)buildMakeup(painted,makeup,*map,anchors,c.rgb,applied.target);
                if (shape.active()) {
                    // Bake the independent eye and jaw gains once. Brush
                    // composition has already done that for edited maps.
                    if (!geometryOnly && !(fast && anchors.empty())) bakeGains(*map,edits);
                    auto state=applyShape(*map,shape,anchors,
                                          pausedPose?*pausedPose:currentPose,c.rgb,&tentative,sample,
                                          !paused && !showMesh && !edits.count && !c.job.compare ? &contour : nullptr);
                    if (poseMissing) tentative=bodyMotion;
                    if (verifyInterval && measured && state==ShapeStatus::Applied && anchors.size()<=1)
                        interval.remember(w,h,c.rgb,currentPose,sample.ms);
                    else if (state!=ShapeStatus::Applied || anchors.size()>1) interval.clear();
                    // A missing optional body mask must not hide the status
                    // of a successful face pass on a close-up.
                    if (!bodyRequested && shape.globalSkin && state==ShapeStatus::NoPose)
                        state=ShapeStatus::FaceOnly;
                    c.poseStatus=(!body && state==ShapeStatus::NoPose)?-1:LONG(state);
                }
                result=Empty;
                if (showBodyMesh) {
                    const bool supported=anchors.size()<=1 && !poseMissing &&
                        c.bodyGrid.capture(pausedPose?*pausedPose:currentPose,w,h);
                    if (supported) {
                        result=Ready;
                        if (!c.poseStatus) c.poseStatus=LONG(ShapeStatus::Applied);
                    } else c.poseStatus=body?LONG(ShapeStatus::NoPose):-1;
                }
                if (showMesh) {
                    for (const auto& mesh:map->meshes) {
                        if (mesh.size()!=meshPoints || c.meshCount>=LONG(maxFaces)) continue;
                        c.tracks[c.meshCount]=map->tracks.at(c.meshCount);
                        std::copy(mesh.begin(),mesh.end(),c.meshes[c.meshCount++]);
                        result=Ready;
                    }
                }
                if(smoothWarp) {
                    // Do not bridge contested ownership or manual/feature
                    // masks. Only pose-independent contours can use a
                    // brief verified gap during multi-person face edits.
                    const bool bridge=!localOnly && !shape.sculpt() && (!needPose || (anchors.size()<=1 &&
                        continuous.allowsPose(sample.ms))) && map->tracks.size()==anchors.size();
                    envelope.apply(*map,c.rgb,sample.ms,!shape.active(),bridge,shape.geometry() || shape.smallHead);
                }
                if(packRegions(*map,shape.makeup(),c.regions) || !painted.empty())result=Ready;
                // Ordinary Present has no borrowed future frames. Use only
                // an acknowledged predecessor and this frame's own fit.
                if(live && result==Ready && map->tracks.size()<=1 && anchors.size()<=1 &&
                   (!shape.body() || Receipt::supportsWarp(shape,c.poseStatus,anchors.size()==1))) {
                    guide.capture(c.rgb,w,h,w*3,true);
                    geometry.apply(guide,{},{c.regions,size_t(w)*h},w,h,DWORD(report.view),sample.ms,
                                   false,{},c.poseStatus);
                } else if(geometry.width) {
                    geometry.clear();
                    guide.clear();
                }
            }
            if (paused && poseMissing && posture && (bodyRequested || result!=Ready)) result=Expired;
            if (result==Failed || result==Expired) {interval.clear(); clearInput(); c.clearMeshes();}
        }
        if(result!=Ready && geometry.width) {
            geometry.clear();
            guide.clear();
        }
        if(makeupWire){
            painted.look=makeup;
            if(painted.unavailable)link.makeup.skipped(c.job.revision);
            if(paint && result==Ready) {
                if(!makeupWire->result.write(id,c.job.revision,painted))link.makeup.skipped(c.job.revision);
            } else makeupWire->result.clear();
        }
        last=result;
        if (result!=Ready || c.poseStatus!=LONG(ShapeStatus::Applied)) contour.clear();
        SecureZeroMemory(c.rgb,3*w*h);
        c.done=id;
        InterlockedExchange(&c.state,result);
        SetEvent(link.reply.h);
    }
}
}
int wmain(int argc,wchar_t** argv) {
    if (argc!=4) return 2;
    const DWORD pid=wcstoul(argv[1],nullptr,10), parent=wcstoul(argv[2],nullptr,10);
    Handle player(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    Handle ui(OpenProcess(SYNCHRONIZE,FALSE,parent));
    if (!ui.h || !player.h) return 3;
    // Destruction is in reverse declaration order. Release the per-player
    // mapping and events before slow model shutdown so the panel can create
    // a fresh channel when switching back to basic effects.
    std::optional<SessionModels> models;
    Link link(name(pid,start(player.h)));
    if (!link.c || DWORD(link.c->panel)!=parent || link.c->playerStart!=start(player.h)) return 4;
    try { serve(link,player.h,ui.h,models.emplace(argv[3])); }
    catch (...) {InterlockedExchange(&link.c->online,-1);return 5;}
    if (InterlockedExchange(&link.c->online,0)==1) {
        // Panel disappeared without its usual Reset. Repaint the bound
        // video child only, and only if it still belongs to this player.
        HWND window=reinterpret_cast<HWND>(link.c->surface);
        DWORD owner=0;
        if (GetWindowThreadProcessId(window,&owner) && owner==pid &&
            GetAncestor(window,GA_ROOT)==reinterpret_cast<HWND>(link.c->main))
            InvalidateRect(window,nullptr,FALSE);
    }
    return 0;
}
