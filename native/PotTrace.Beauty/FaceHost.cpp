#include "FaceChannel.h"
#include "ModelWorker.h"
#include "PoseWorker.h"
#include "ContinuousTracking.h"
#include "PersonSync.h"
#include "WarpContinuity.h"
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
    PoseInterval interval;
    ContinuousTracking continuous;
    warp::Guide guide;
    warp::State geometry;
    std::optional<FrameKey> pending;
    LONG receipt=0,previousView=0;
    LONG64 lastSegment=0;
    std::optional<Pose> pausedPose;
    auto& c=*link.c;
    InterlockedExchange(&c.worker,LONG(GetCurrentProcessId()));
    if (InterlockedCompareExchange(&c.online,1,0)!=0) return;
    std::vector<unsigned char> previous;
    std::vector<Face> pausedFaces;
    auto discardPaused=[&] {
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
            person.settle(false);
            contour.clear();
            guide.clear();
            geometry.clear();
            forget();
            ++movie; lastLook=0; pausedAdjusted=false;
            continuous.configure(false,false,0,0,true);
            pending.reset(); receipt=previousView=0; lastSegment=0;
            interval.clear(); bodyMotion={}; tentative={}; c.ticket={};
            model.reset();
            ++epoch;
            last=Failed;
            lastEdits={};
            lastShape={};
            c.poseStatus=0;
            discardPaused();
            SecureZeroMemory(c.rgb,sizeof(c.rgb));
            SecureZeroMemory(c.regions,sizeof(c.regions));
            c.clearMeshes();
            c.bodyGrid={};
            lastBodyMesh=false;
            c.job={};
            c.jobShape={};
            InterlockedExchange(&c.state,Free);
            InterlockedExchange(&c.clear,0);
            continue;
        }
        if (signal!=WAIT_OBJECT_0) {
            if (!(c.control.flags&4)) forget();
            // A neutral look (including compare) bypasses the host entirely.
            if ((lastMesh || lastBodyMesh) && !(InterlockedCompareExchange64(&c.command,0,0)&meshFlag)) {
                c.clearMeshes();
                c.bodyGrid={};
                lastBodyMesh=false;
                discardPaused();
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
        const auto work=paused?70ms:std::chrono::milliseconds(c.ticket.workMs());
        const auto deadline=std::chrono::steady_clock::now()+work;
        auto& report=c.ticket;
        const bool accepted=report.accepted(receipt);
        person.settle(accepted);
        continuous.settle(accepted);
        if (receipt && !accepted) {
            interval.clear();
            if (pending) model.discard(*pending);
            last=Failed;
            discardPaused();
        } else if (receipt) bodyMotion=tentative;
        pending.reset();
        receipt=id;
        report.offered=id;
        const auto segment=report.segment;
        const bool decoded=segment<0 && c.prerender==1;
        const bool changed=lastSegment!=segment;
        const bool skipped=!changed && previousView && DWORD(report.view)-DWORD(previousView)!=1;
        const bool resetTracking=changed || (skipped && DWORD(report.view)-DWORD(previousView)!=2);
        if (changed || skipped) {
            interval.clear();
            // A seek/track transition invalidates the geometric timeline.
            // A missing presentation is never a new measurement.
            if (resetTracking) {
                bodyMotion={}; model.reset(); ++epoch;
                discardPaused(); last=Failed;
            }
        }
        previousView=report.view;
        lastSegment=segment;
        tentative=bodyMotion;
        report.subject={};
        LONG result=Failed;
        const bool showMesh=c.meshRequested==1;
        const auto edits=c.job.edits;
        const auto shape=c.jobShape;
        if (!edits.valid() || !shape.valid()) break;
        const bool showBodyMesh=(c.job.flags&bodyMeshFlag) && !c.job.compare;
        const bool needPose=shape.body() || shape.smallHead || showBodyMesh;
        const bool sync=(c.job.flags&4) && showMesh;
        const bool fast=!paused && report.fps>=45 && canTrackBetweenDetections(showMesh,edits,shape);
        if (continuous.configure(fast,needPose,w,h,resetTracking)) {
            model.reset(); ++epoch;
            bodyMotion=tentative={};
            discardPaused(); last=Failed;
        }
        const bool verifyInterval=!fast && shape.body() && !shape.smallHead && !shape.smooth && !shape.white &&
            !paused && !showMesh && !edits.count && !c.job.compare;
        const bool geometryOnly=(fast || verifyInterval) && !edits.target && bodyGeometryOnly(report.look,shape);
        if (!verifyInterval) interval.clear();
        const bool same=paused && (last==Ready || last==Empty) && lastWidth==w &&
            previous.size()==3*w*h && std::equal(previous.begin(),previous.end(),c.rgb);
        auto look=c.ticket.look;
        const bool changedLook=lastLook!=look;
        if (!accepted || changed || skipped || changedLook || lastShape!=shape || paused ||
            showMesh || edits.count || c.job.compare || !shape.body()) contour.clear();
        const bool live=!decoded && !paused && !showMesh && !edits.count && !edits.target &&
            !c.job.compare && !c.job.flags;
        if(geometry.width && (!live || !accepted || changed || skipped || changedLook || lastShape!=shape)) {
            geometry.clear();
            guide.clear();
        }
        lastLook=look;
        pausedAdjusted=same && (pausedAdjusted || changedLook || lastEdits!=edits || lastShape!=shape);
        const bool adjusted=pausedAdjusted;
        MotionSample sample{uint64_t(report.observed),paused,adjusted,
            paused?0.f:report.faceRisk,0,paused?0.f:report.eyeRisk,
            paused?0.f:report.waistRisk,paused?0.f:report.legRisk,skipped};
        sample.opening=decoded && fast && accepted && !changed && !skipped &&
            report.view>1 && report.view<=report.fps/8+1;
        sample.measuredOpening=measureFirstFit(decoded,fast,changed,report.view,report.fps);
        if (same && !changedLook && (!needPose || !posture || pausedPose) && lastMesh==showMesh &&
            lastBodyMesh==showBodyMesh && lastEdits==edits && lastShape==shape && lastSync==sync && c.person!=Confirming) {
            result=last;
            InterlockedIncrement(&c.reused);
        } else {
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
                auto ready=posture->take(reserveFace?deadline-4ms:deadline);
                if (!ready) return;
                poseMissing=false;
                measured=true;
                if (paused) pausedPose=std::move(*ready);
                else currentPose=std::move(*ready);
            };
            std::optional<FaceRegions> map;
            FrameKey key{{uint64_t(c.playerStart),epoch},analysis};
            auto compose=[&](const std::vector<unsigned char>& rgb,const std::vector<Face>& observations,
                             FaceRegions* unedited=nullptr) {
                auto applied=edits;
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
                discardPaused();
                key.frame=++analysis;
                AnalysisInput image{key,w,h,{c.rgb,c.rgb+3*w*h},showMesh,sync?Edits{}:edits,paused,sync || shape.active() || decoded || showBodyMesh,sample};
                if (paused) {previous=image.rgb; lastWidth=w;}
                // Body-only still needs the full multi-face veto. A
                // neutral face needs no skin segmentation or warp map.
                image.locateOnly=geometryOnly;
                if (fast) {
                    map=continuous.update(image,model,posture?&*posture:nullptr,currentPose,poseMissing,geometryOnly,
                                          decoded,unsigned(report.fps));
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
                if (!paused && (shape.active() || decoded || showBodyMesh) && map) anchors=map->pausedFaces;
                if (sync && map) {
                    if (paused) map=compose(previous,pausedFaces,&*map);
                    else map=compose({c.rgb,c.rgb+3*w*h},map->pausedFaces,&*map);
                }
            }
            if (map && map->width==w && map->height==h && map->pixels.size()==w*h) {
                if (paused) anchors=pausedFaces;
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
                if (shape.active()) {
                    if (adjusted) for (auto& f:anchors) f.usePausedLimits();
                    std::erase_if(anchors,[=](const Face& f){return !f.usable(w,h);});
                    // Bake the independent eye and jaw gains once. Brush
                    // composition has already done that for edited maps.
                    if (!geometryOnly && !(fast && anchors.empty())) for (auto& pixel:map->pixels) {
                        if (!edits.count) {
                            float gain=.01f*(pixel.kind<0?edits.eyes:edits.slim);
                            pixel.dx*=gain;
                            pixel.dy*=gain;
                        }
                        pixel.kind=0;
                    }
                    auto state=applyShape(*map,shape,anchors,
                                          pausedPose?*pausedPose:currentPose,c.rgb,&tentative,sample,
                                          !paused && !showMesh && !edits.count && !c.job.compare ? &contour : nullptr);
                    if (poseMissing) tentative=bodyMotion;
                    if (verifyInterval && measured && state==ShapeStatus::Applied && anchors.size()<=1)
                        interval.remember(w,h,c.rgb,currentPose,sample.ms);
                    else if (state!=ShapeStatus::Applied || anchors.size()>1) interval.clear();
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
                for (unsigned i=0;i<w*h;++i) {
                    auto pixel=pack(map->pixels[i]);
                    c.regions[i]=pixel;
                    if (pixel!=0x80008080u) result=Ready;
                }
                // Ordinary Present has no borrowed future frames. Use only
                // an acknowledged predecessor and this frame's own fit.
                if(live && result==Ready && map->tracks.size()<=1 && anchors.size()<=1 &&
                   (!shape.body() || c.poseStatus==LONG(ShapeStatus::Applied))) {
                    guide.capture(c.rgb,w,h,w*3,true);
                    geometry.apply(guide,{},{c.regions,size_t(w)*h},w,h,DWORD(report.view),sample.ms,
                                   false,{},c.poseStatus);
                } else if(geometry.width) {
                    geometry.clear();
                    guide.clear();
                }
            }
            if (paused && poseMissing && posture) result=Expired;
            if (result==Failed || result==Expired) {interval.clear(); discardPaused(); c.clearMeshes();}
        }
        if(result!=Ready && geometry.width) {
            geometry.clear();
            guide.clear();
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
