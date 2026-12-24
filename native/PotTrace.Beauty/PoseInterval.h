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

// At 120 fps a blocking poll at 16 ms can consume the entire third
// frame. Poll without blocking first when this frame can still be
// independently verified. Do not change the anchor lifetime or use count.
inline bool poseWaitDue(bool decoded,uint64_t submitted,uint64_t current,unsigned fps,bool canVerify) {
    return decodedRefreshDue(decoded,submitted,current,fps>=100 && canVerify?24:16);
}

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

// A single real model observation supplies the search locations. Only the
// body geometry path may use the result. It cannot establish identity or
// provide skin segmentation. Never feed a verified interval back to remember.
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
    std::vector<Patch> arms;
    std::vector<Evidence> evidence;
    int width{},height{},firstRow{};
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
    void clear() {
        remaining=0;
        graphic={};
        erase(patches);
        erase(arms);
        erase(evidence);
    }
    void remember(unsigned w,unsigned h,const unsigned char* rgb,const Pose& pose,uint64_t ms) {
        clear();
        if (!rgb || !ms || w<48 || h<48 || w>384 || h>384 || pose.mask.size()!=w*h) return;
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
        // Arms articulate independently. Do not let a hand determine
        // torso translation or veto an otherwise verified waist.
        for (int id:{13,14,15,16}) {
            const auto& j=pose.joints[id];
            if (j.confidence>=.6f && j.confidence<=1 && j.p.x>=border && j.p.x<width-border &&
                j.p.y>=border && j.p.y<height-border) rememberPatch(id,j,arms);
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
        for (const auto& patch:arms) aligned(patch);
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
        return current;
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
