#pragma once
#include "Body.h"
#include "EdgeGraphic.h"
#include <algorithm>
#include <cmath>

namespace pottrace::beauty {
// Catch-up after a stall can consume several frame intervals in one
// inference. Spend lead on a pending observation before it ages out.
inline bool decodedRefreshDue(bool decoded,uint64_t submitted,uint64_t current,unsigned ageMs) {
    return decoded && submitted && current>submitted && current-submitted>=ageMs;
}

// A verified torso can be composed while the next face scan runs.
// Only one 60 Hz interval after a negative scan qualifies. The caller
// still polls for a completed group detection before committing the pose.
inline bool canOverlapFaceScan(unsigned fps,uint64_t stamp,uint64_t now,bool negative,bool verifiedBody) {
    return fps>=55 && fps<=65 && negative && verifiedBody && stamp && now>stamp && now-stamp<25;
}

// Mirror the small-head handoff in applyShape. A fully resolved
// single face supplies the whole head warp. Neither a distant mesh
// nor a profile can make that claim independently of its pose.
inline bool headFromMesh(bool headOnly,const std::vector<Face>& faces) {
    if (!headOnly || faces.size()!=1 || !(faces[0].gain.jaw>0)) return false;
    const auto& f=faces[0];
    const auto dx=f.rightEye.x-f.leftEye.x,dy=f.rightEye.y-f.leftEye.y;
    return faceWarpScale(std::sqrt(dx*dx+dy*dy))==1.f;
}

struct FaceWait {unsigned poll,fit;};
inline FaceWait faceWait(bool pipeline,bool shortLead,bool refilling) {
    if (shortLead) return {3,8};
    // PotFrames sets refilling below 250 ms. With more lead, allow
    // an occasional second crop to complete on the same input.
    if (pipeline && !refilling) return {16,25};
    return {6,pipeline?10u:12u};
}

// A verified frame may finish before its independent detector job.
// At 60 Hz the next request is only 16-17 ms later on the media clock.
// Retire that job within the existing face deadline so this frame can
// verify its own pixels or request a new measurement on a failed match.
inline unsigned facePollMs(bool decoded,unsigned fps,uint64_t submitted,uint64_t current,
                           bool geometryOnly,FaceWait wait) {
    if (!geometryOnly && fps>=55 && fps<=60 && decodedRefreshDue(decoded,submitted,current,15))
        return wait.poll;
    return decodedRefreshDue(decoded,submitted,current,geometryOnly?50:25)?4u:0u;
}

// A decoded job with a requested body effect can spend part of the
// reserve on a fresh measurement if rigid verification fails. The timer
// starts before the face and pose polls, so their costs never stack.
inline unsigned poseRecoveryMs(bool decoded,unsigned fps,bool requested,bool pipeline=false,bool shortLead=false,
                                int openingView=0) {
    if(!decoded || !requested || fps<45 || fps>60)return 0;
    // The first decoded pair can arrive back to back after cold inference.
    // Share the existing 20/17 ms opening allowance with composition.
    if(pipeline && fps>=55 && (openingView==2 || openingView==3)) return openingView==2?16u:13u;
    // Through the eighth decoded frame retain four milliseconds of
    // the handoff interval for composition. Never add a second wait.
    if(pipeline && fps>=55 && openingView>=4 && openingView<=8)return 12;
    if(shortLead)return 9;
    // Preserve time for the warp, readback and presentation on every
    // frame. Enlarging this to 20 ms as soon as the queue grows drains it.
    return pipeline && fps>=55?11u:20u;
}

// No borrowed pose on the live path. Leave time for composition within
// the ordinary 14.5 ms slice or the bounded startup allowance.
inline unsigned livePoseMs(bool automatic,unsigned fps,bool requested,bool opening=false) {
    return automatic && requested && fps>=55 && fps<=65 ? (opening?14u:11u) : 0u;
}

class FitDeadline {
    uint64_t previous{};
public:
    // Grant up to one exceptional recovery per eight pictures, and
    // only while there is enough lead for the following render.
    bool extend(uint64_t ms,bool shortLead) {
        if(shortLead || !ms || (previous && ms>=previous && ms-previous<130))return false;
        previous=ms;
        return true;
    }
    bool extendPose(uint64_t ms,bool pipeline,bool refilling,bool shortLead) {
        return pipeline && !refilling && extend(ms,shortLead);
    }
};

// At 120 fps a blocking poll at 16 ms can consume the entire third
// frame. Poll without blocking first when this frame can still be
// independently verified. Do not change the anchor lifetime or use count.
inline bool poseWaitDue(bool decoded,uint64_t submitted,uint64_t current,unsigned fps,bool canVerify) {
    return decodedRefreshDue(decoded,submitted,current,fps>=100 && canVerify?24:16);
}

// With a full queue the previous inference can still be in flight
// after the older verification expired. Let it finish inside the same
// deadline, but only while its own 60 ms verification window is open.
inline bool canRefreshPose(bool pipeline,bool verifyFirst,bool buffered,uint64_t submitted,uint64_t current) {
    return !pipeline || verifyFirst ||
        (buffered && submitted && current>submitted && current-submitted<=60);
}

// Wait for four successive full-image and joint verifications before
// deferring any inference. Return to full cadence on the first failure.
class PoseCadence {
    unsigned verified{};
public:
    void observe(bool passed) {verified=passed?std::min(verified+1,4u):0;}
    bool stable() const {return verified==4;}
};

// A repeated decoded thumbnail may try the same detector anchor once
// before polling its replacement. It must still pass verifyFast on this
// frame, with the original observation's expiry and remaining uses.
class PoseRepeat {
    std::vector<unsigned char> pixels;
    uint64_t last{};
public:
    ~PoseRepeat(){clear();}
    void clear() {
        if(!pixels.empty())SecureZeroMemory(pixels.data(),pixels.size());
        pixels.clear();
        last=0;
    }
    void remember(const std::vector<unsigned char>& rgb,uint64_t ms) {
        pixels=rgb;
        last=ms;
    }
    bool consume(const std::vector<unsigned char>& rgb,uint64_t ms) {
        const bool same=last && ms>last && ms-last<=25 && !pixels.empty() && rgb==pixels;
        clear();
        return same;
    }
};

// A real model observation supplies the search locations. Verification
// supplies silhouette support only. Skin colour still comes from the current
// RGB frame. Never feed a verified interval back to remember.
class PoseInterval {
    static constexpr int radius=8;
    static constexpr unsigned normalUses=3,fastUses=7;
    static constexpr int ids[]={0,11,12,23,24,25,26,27,28};
    struct Probe { int index; uint8_t light,left,right; };
    struct Patch {
        int id;
        Joint joint;
        std::array<Probe,36> probes;
    };
    // Sparse verification samples. Keep the strength of foreground
    // evidence in the original one-byte slot, without an RGB thumbnail.
    struct Evidence {
        int index;
        uint8_t light,left,right;
        int8_t red,blue;
        uint8_t coverage;
    };
    std::vector<Patch> patches;
    std::vector<Patch> details;
    std::vector<Evidence> evidence;
    int width{},height{},firstRow{};
    bool shoulders{},limb{};
    EdgeGraphic graphic;
    uint64_t observed{};
    mutable uint64_t last{};
    mutable unsigned remaining{};
    static uint8_t luma(const unsigned char* c) {
        return uint8_t((c[0]+2*c[1]+c[2])/4);
    }
    static int cost(const Patch& patch,const unsigned char* rgb,int delta) {
        int sum=0;
        for (const auto& p:patch.probes)
            sum+=std::abs(p.light-luma(rgb+3*(p.index+delta)));
        return sum;
    }
    template<class T> static int lightChange(const T& p,const unsigned char* c,float fraction) {
        int here=(luma(c-3)+2*luma(c)+luma(c+3))/4;
        int expected=(p.left+2*p.light+p.right)/4+int(.5f*fraction*(p.left-p.right));
        return here-expected;
    }
    template<class T> static void erase(std::vector<T>& v) {
        if (!v.empty()) SecureZeroMemory(v.data(),v.size()*sizeof(T));
        v.clear();
    }
public:
    ~PoseInterval() {clear();}
    bool mayHaveShoulders() const { return shoulders; }
    bool mayHaveLimb() const { return limb; }
    void clear() {
        shoulders=limb=false;
        remaining=0;
        graphic={};
        erase(patches);
        erase(details);
        erase(evidence);
    }
    void remember(unsigned w,unsigned h,const unsigned char* rgb,const Pose& pose,uint64_t ms) {
        clear();
        if (!rgb || !ms || w<48 || h<48 || w>384 || h>384 || pose.mask.size()!=w*h) return;
        // This signal budgets detector time only. It is not a successful
        // interval check and supplies no coordinates to the next frame.
        // A weak pair merits another measurement, never a warp.
        auto possible=[&](const Joint& j) {
            return j.confidence>=.35f && j.confidence<=1 &&
                   j.p.x>=0 && j.p.x<w && j.p.y>=0 && j.p.y<h;
        };
        shoulders=possible(pose.joints[11]) && possible(pose.joints[12]);
        if (!shoulders) for (int i:{11,12,13,14,23,24,25,26}) {
            const auto& a=pose.joints[i];
            const auto& b=pose.joints[i+2];
            if (possible(a) && possible(b) && std::min(a.confidence,b.confidence)>=.75f) {
                limb=true;
                break;
            }
        }
        width=int(w); height=int(h);
        patches.reserve(std::size(ids));
        auto rememberPatch=[&](int id,const Joint& j,std::vector<Patch>& group) {
            auto& patch=group.emplace_back();
            patch.id=id; patch.joint=j;
            int i=0;
            for (int y=-5;y<=5;y+=2) for (int x=-5;x<=5;x+=2) {
                int k=(int(j.p.y)+y)*width+int(j.p.x)+x;
                const auto* c=rgb+3*k;
                patch.probes[i++]={k,luma(c),luma(c-3),luma(c+3)};
            }
        };
        constexpr int border=radius+6;
        for (int id:ids) {
            const auto& j=pose.joints[id];
            if (!(j.confidence>=.6f && j.confidence<=1)) {
                if (id==11 || id==12 || id==23 || id==24) return;
                continue;
            }
            if (!(j.p.x>=border && j.p.x<width-border && j.p.y>=border && j.p.y<height-border)) return;
            rememberPatch(id,j,patches);
        }
        // Verify ears and extremities independently. A missing finger
        // cannot determine torso motion or veto a verified waist.
        for (int id:{7,8,13,14,15,16,17,18,19,20,21,22,29,30,31,32}) {
            const auto& j=pose.joints[id];
            if (j.confidence>=.6f && j.confidence<=1 && j.p.x>=border && j.p.x<width-border &&
                j.p.y>=border && j.p.y<height-border) rememberPatch(id,j,details);
        }
        // A complete skeleton and unrelated foreground are insufficient.
        // The source detection must connect its torso to this support.
        Point torso{};
        for (int id:{11,12,23,24}) {
            torso.x+=.25f*pose.joints[id].p.x;
            torso.y+=.25f*pose.joints[id].p.y;
        }
        int covered=0;
        for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x)
            covered+=pose.mask[(int(torso.y)+y)*width+int(torso.x)+x]>.5f;
        if (covered<5) return;
        // Examine every pixel of each foreground row and a surrounding
        // band for new edges. A sparse grid covers the rest of the scene.
        int support=0;
        firstRow=height;
        for (int y=0;y<height;++y) {
            int lo=width,hi=-1;
            for (int x=0;x<width;++x) if (pose.mask[y*width+x]>.50f) {
                lo=std::min(x,lo); hi=x; ++support;
            }
            if(hi>=0)firstRow=std::min(firstRow,y);
            if (hi>=0 && (lo<radius+5 || hi>=width-radius-5 || y<radius || y>=height-radius)) return;
            for (int x=0;x<width;++x) {
                if ((x<lo-5 || x>hi+5) && (y%4 || x%4)) continue;
                int k=y*width+x;
                const auto* c=rgb+3*k;
                evidence.push_back({k,luma(c),luma(x?c-3:c),luma(x+1<width?c+3:c),
                                    int8_t((c[0]-c[1])/2),int8_t((c[2]-c[1])/2),
                                    uint8_t(pose.mask[k]>.50f && pose.mask[k]<=1.f ?
                                            pose.mask[k]*255.f+.5f : 0.f)});
            }
        }
        if (support<128) return;
        graphic=EdgeGraphic::detect(rgb,width,height);
        if(firstRow<graphic.bottom+5)graphic={};
        last=observed=ms;
        remaining=fastUses;
    }
    // At 55-60 Hz only the picture immediately following a real
    // measurement may defer a new detector job. Verification consumes
    // the opportunity even on failure. This never extends the anchor.
    bool canDeferFit(bool buffered,uint64_t ms) const {
        return buffered && observed==last && canVerifyAt(ms) && ms-observed<=19;
    }
    bool canVerifyAt(uint64_t ms) const {
        return remaining && ms>last && ms-observed<=60;
    }
    std::optional<Pose> verify(unsigned w,unsigned h,const unsigned char* rgb,uint64_t ms) const {
        return check(w,h,rgb,ms,false);
    }
    std::optional<Pose> verifyFast(unsigned w,unsigned h,const unsigned char* rgb,uint64_t ms) const {
        return check(w,h,rgb,ms,true);
    }
private:
    std::optional<Pose> check(unsigned w,unsigned h,const unsigned char* rgb,uint64_t ms,bool fast) const {
        // Fail closed until another successful detection. Observations are
        // always compared directly with that detection, including reversals.
        unsigned budget=remaining;
        remaining=0;
        if (!budget || (!fast && fastUses-budget>=normalUses) || !rgb || w!=unsigned(width) || h!=unsigned(height) ||
            ms<=last || ms-observed>(fast?60u:70u)) return {};
        // Only the immediate horizontal neighbors can participate in
        // interpolation. Four minima always include a competing location.
        struct Match {int score=INT_MAX,x{},y{};};
        std::array<Match,4> matches{};
        for (int y=-radius;y<=radius;++y) for (int x=-radius;x<=radius;++x) {
            int score=0;
            for (const auto& patch:patches) {
                score+=cost(patch,rgb,y*width+x);
                if (score>=matches.back().score) break;
            }
            if (score>=matches.back().score) continue;
            Match next{score,x,y};
            for (auto& match:matches) if (next.score<match.score) std::swap(match,next);
        }
        const auto [best,dx,dy]=matches.front();
        int n=36*int(patches.size());
        // A near half-pixel shift can tie the neighboring horizontal
        // samples. Require a unique minimum outside that interpolation
        // interval, then resolve the fractional shift from local gradients.
        for (auto& match:matches) {
            if (match.y==dy && std::abs(match.x-dx)<=(fast?1:0)) continue;
            if (match.score-best<n*2) return {};
        }
        if (best>n*(fast?25:14)) return {};
        int delta=dy*width+dx;
        // Estimate a common horizontal subpixel correction. Sharp features
        // must agree on both magnitude and direction across the skeleton.
        float fraction=0;
        if (fast) {
            float energy=0,projection=0;
            for (auto& patch:patches) for (auto& p:patch.probes) {
                auto c=rgb+3*(p.index+delta);
                float grad=.25f*(p.left-p.right+luma(c-3)-luma(c+3));
                energy+=grad*grad;
                projection+=grad*(luma(c)-p.light);
            }
            if (energy<n*6) return {};
            fraction=projection/energy;
        }
        // The symmetric gradient can overestimate a half-pixel pan on
        // sharp clothing. Check the actual one-sided interpolation fit
        // before rejecting it. Keep the independent patch and scene vetoes.
        if (!fast || std::abs(fraction)>.5f) {
            float improvement=0,estimate=0,error=0;
            for (int side:{-1,1}) {
                float energy=0,projection=0;
                for (const auto& patch:patches) for (auto& p:patch.probes) {
                    int slope=(side>0?p.left:p.right)-p.light;
                    int diff=luma(rgb+3*(p.index+delta))-p.light;
                    if (side<0) error+=float(diff*diff);
                    energy+=float(slope*slope); projection+=float(slope*diff);
                }
                if (energy>0 && projection>0 && projection*projection>improvement*energy) {
                    estimate=side*projection/energy;
                    improvement=projection*projection/energy;
                }
            }
            if (!fast || (fraction*estimate>0 && improvement>.70f*error)) fraction=estimate;
        }
        if (std::abs(fraction)>(fast?.72f:.48f)) return {};
        if (std::abs(fraction)<.04f) fraction=0;
        auto residual=[&](const auto& p,const unsigned char* c) {
            int slope=(fraction>0?p.left:p.right)-p.light;
            return std::abs(luma(c)-p.light-int(std::abs(fraction)*slope));
        };
        Pose current;
        auto aligned=[&](const Patch& patch) {
            // Require independent local evidence at each important joint.
            int here=0,other=INT_MAX;
            for (auto& p:patch.probes) {
                auto c=rgb+3*(p.index+delta);
                here+=fast?std::abs(lightChange(p,c,fraction)):residual(p,c);
            }
            for (int y=-2;y<=2;++y) for (int x=-2;x<=2;++x) {
                if ((std::abs(x)>(fast?1:0) || y) && std::abs(dx+x)<=radius && std::abs(dy+y)<=radius)
                    other=std::min(other,cost(patch,rgb,delta+y*width+x));
            }
            if (here>36*(fast?17:13) || other<=here+18) return false;
            auto& j=current.joints[patch.id];
            j=patch.joint; j.p.x+=dx+fraction; j.p.y+=dy;
            return true;
        };
        for (const auto& patch:patches) if (!aligned(patch)) return {};
        for (const auto& patch:details) aligned(patch);
        // Newly uncovered strips have no correspondence. Require that
        // the background continues smoothly to the edge.
        auto strip=[&](int start,int step,int span) {
            for (int i=1;i<=span;++i)
                if (std::abs(luma(rgb+3*start)-luma(rgb+3*(start+i*step)))>16) return false;
            return true;
        };
        if (dx) for (int y=0;y<height;++y)
            if (!strip(y*width+dx+(dx>0?0:width-1),dx>0?-1:1,std::abs(dx))) return {};
        if (dy) for (int x=0;x<width;++x)
            if (!strip(x+(dy+(dy>0?0:height-1))*width,dy>0?-width:width,std::abs(dy))) return {};
        current.mask.resize(w*h);
        // Under point sampling, a translating edge can flicker by an
        // entire pixel. Check coherent changes locally in both luminance
        // and opponent color, including the background on either side.
        struct Block {int count,error,light,red,blue;};
        std::array<Block,48*48> blocks{};
        struct Run {int end,count;};
        std::array<Run,384> columns{};
        int errors=0,total=0,run=0,prev=-2;
        const bool fixed=firstRow+dy>=graphic.bottom+5 && graphic.unchanged(rgb,width,height);
        for (const auto& p:evidence) {
            int x=p.index%width+dx,y=p.index/width+dy;
            if (x<0 || x>=width || y<0 || y>=height) continue;
            if(fixed && !p.coverage &&
               (graphic.contains(x,y) || graphic.contains(x-dx,y-dy)))continue;
            int k=p.index+delta;
            const auto* c=rgb+3*k;
            int light=fast && x && x+1<width?lightChange(p,c,fraction):residual(p,c);
            int red=(c[0]-c[1])/2-p.red,blue=(c[2]-c[1])/2-p.blue;
            int error=std::max({std::abs(light),std::abs(red),std::abs(blue)});
            if (fast) {
                auto& b=blocks[48*(y/8)+x/8];
                ++b.count; b.light+=light;b.red+=red;b.blue+=blue;b.error+=error;
                // A second contour just outside the foreground can be too
                // thin to dominate an entire block. Check for continuous
                // new edges in previously uniform pixels.
                if (!p.coverage && std::abs(p.left-p.light)<12 && std::abs(p.right-p.light)<12 &&
                    std::abs(luma(c)-p.light)>20) {
                    auto& column=columns[x];
                    column.count=column.end+1==y?column.count+1:1;
                    column.end=y;
                    if (column.count>=6) return {};
                }
                if (error>26) {
                    run=p.index==prev+1?run+1:1;prev=p.index;
                    if (run>=8) return {};
                }
            } else if (error>48 || (error>24 && ++errors>12)) return {};
            total+=error;
            if (p.coverage) {
                // Verification can only weaken support. A refresh and a
                // verified copy of the same soft edge should agree.
                float confidence=(p.coverage/255.f)*std::clamp(fast?(84-error)/40.f:(36-error)/16.f,0.f,1.f);
                current.mask[k]+=confidence*(1-std::abs(fraction));
                if (fraction) current.mask[k+(fraction>0?1:-1)]+=confidence*std::abs(fraction);
            }
        }
        if (fast) for (auto& b:blocks) {
            int samples=std::max(b.count,16);
            if (b.error>32*samples || std::abs(b.light)>20*samples ||
                std::max(std::abs(b.red),std::abs(b.blue))>22*samples)
                return {};
        }
        if (total>(fast?7:4)*int(evidence.size())) return {};
        remaining=budget-1; last=ms;
        current.verified=true;
        return current;
    }
};
// Do not spend an entire frame waiting for an offscreen body. The
// asynchronous detector stays active and can rearm on one observation.
class PoseRecovery {
    unsigned absent{};
public:
    void observe(const PoseInterval* fit,bool includeLimbs=false) {
        absent=fit && (fit->mayHaveShoulders() || (includeLimbs && fit->mayHaveLimb()))?0:std::min(2u,absent+1);
    }
    bool canWait() const {return absent<2;}
    // After two negative shoulder checks, probe every other picture,
    // or every fourth while refilling. A possible pair restores the full
    // cadence immediately. Negative observations never supply joints.
    bool request(bool decoded,unsigned fps,uint64_t submitted,uint64_t now,bool refilling=false) const {
        return canWait() || !decoded || fps<55 || fps>60 || !submitted ||
               now<=submitted || now-submitted>=(refilling?60u:30u);
    }
};

// The producer of a decoded frame can spend a bounded part of its lead
// waiting for a fresher detector result. Never feed a verified guess back
// into tracking, and run the full current-image check after every retry.
template<class Refresh>
std::optional<Pose> verifiedPose(const std::unique_ptr<PoseInterval>& latest,
        unsigned w,unsigned h,const unsigned char* rgb,uint64_t ms,bool canWait,Refresh refresh) {
    if(latest)if(auto pose=latest->verifyFast(w,h,rgb,ms))return pose;
    if(canWait && refresh() && latest)return latest->verifyFast(w,h,rgb,ms);
    return {};
}
}
