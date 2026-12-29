#pragma once
#include "FaceRegions.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>

namespace pottrace::beauty {
// The last word of the control packet used to hold only 0 or 1.
// Keep its low byte and all subsequent channel offsets unchanged.
struct PortraitLight {
    int8_t fill{},temperature{},diffusion{};
    bool operator==(const PortraitLight&) const = default;
    bool enabled() const {return fill || temperature || diffusion;}
    bool valid() const {
        return std::abs(int(fill))<=100 && std::abs(int(temperature))<=100 && std::abs(int(diffusion))<=100;
    }
};
struct ShapeSettings {
    int smallFace{},smallHead{},waist{},thinLeg{},legLength{},smooth{},white{};
    int narrow{},jaw{},cheek{},shortFace{},vFace{},chin{};
    int nose{},mouth{},brows{},ears{},lipstick{},blush{},shadow{};
    int slimBody{},thinArm{},neck{},shoulders{},bust{},hips{};
    int centerX{},centerY{},radius{},pushX{},pushY{},expand{};
    uint8_t globalSkin{}; // Studio's skin tab also requests a pose mask.
    PortraitLight light{};
    bool operator==(const ShapeSettings&) const = default;
    bool valid() const {
        for (int v:{smallFace,smallHead,waist,thinLeg,legLength,smooth,white,narrow,jaw,cheek,shortFace,
                    vFace,chin,nose,mouth,brows,ears,lipstick,blush,shadow,slimBody,thinArm,neck,shoulders,
                    bust,hips,centerX,centerY,radius,pushX,pushY,expand})
            if (v<-100 || v>100) return false;
        return globalSkin<=1 && light.valid();
    }
    bool makeup() const {return lipstick || blush || shadow;}
    bool sculpt() const {return narrow || jaw || cheek || shortFace || vFace || chin ||
                                nose || mouth || brows || ears || makeup();}
    bool face() const {return smallFace || sculpt();}
    bool manual() const {return pushX || pushY || expand;}
    bool skin() const {return globalSkin || smooth || white;}
    bool torso() const {return slimBody || waist || bust || hips;}
    bool geometry() const {return torso() || thinLeg || legLength || thinArm || neck || shoulders || manual();}
    bool body() const {return geometry() || skin();}
    bool active() const {return face() || smallHead || body();}
};
static_assert(sizeof(ShapeSettings)==33*sizeof(int) && offsetof(ShapeSettings,globalSkin)==128 &&
              offsetof(ShapeSettings,light)==129);
struct BodyBrush {
    Point center;
    float radius;
    static BodyBrush place(const ShapeSettings& s,Point shoulders,Point pelvis,float width) {
        // Keep the brush in the same torso frame when one ankle disappears.
        const float dx=pelvis.x-shoulders.x,dy=pelvis.y-shoulders.y;
        const float depth=.56f+s.centerY*(s.centerY<0?.0056f:.021f);
        const float side=.0065f*s.centerX*width/std::max(1.f,std::hypot(dx,dy));
        return {{shoulders.x+dx*depth+dy*side,shoulders.y+dy*depth-dx*side},
                (.38f+.0028f*s.radius)*width};
    }
};
struct Joint {
    Point p{};
    float confidence{};
};
struct Pose {
    std::array<Joint,33> joints{};
    std::vector<float> mask;
    bool verified{}; // Current pixels passed full interval and joint verification.
    bool matchedTorso{}; // Independent shoulder/hip patches matched the prior fit.
};
void refineSilhouette(Pose& pose,unsigned w,unsigned h,const unsigned char* rgb);
// Register only currently visible joints to a textured local patch.
class PoseRegistration {
    struct Patch {
        Point joint{},fraction{};
        std::array<unsigned char,81> light{};
        int step{};
    };
    std::array<Patch,33> patches{};
    unsigned width{},height{};
public:
    ~PoseRegistration() { clear(); }
    void clear();
    void align(Pose& pose,unsigned w,unsigned h,const unsigned char* rgb);
};
// Triangular mesh on the analysis grid. A bit names a supported vertex,
// never a face track. Connected edges cannot jump over an occluded vertex.
struct BodyGrid {
    static constexpr unsigned extent=384;
    std::array<uint64_t,extent*extent/64> bits{};
    std::array<Point,33> joints{};
    uint64_t visible{};
    bool has(unsigned id) const { return id<joints.size() && ((visible>>id)&1); }
    bool capture(const Pose& pose,unsigned w,unsigned h);
    static void relax(Point& a,Point& b);
    bool covers(unsigned x,unsigned y,unsigned w,unsigned h) const {
        if (x>=w || y>=h || w>extent || h>extent) return false;
        auto i=y*w+x;
        return (bits[i/64]>>(i%64))&1;
    }
    bool inside(Point a,Point b,unsigned w,unsigned h) const {
        auto valid=[&](Point p){return p.x>=0 && p.y>=0 && p.x<w && p.y<h;};
        if (!valid(a) || !valid(b)) return false;
        const auto dx=b.x-a.x,dy=b.y-a.y;
        int steps=1+int(std::max(std::abs(dx),std::abs(dy))*2);
        for (int k=0;k<=steps;++k) {
            float t=float(k)/steps;
            if (!covers(unsigned(a.x+t*dx),unsigned(a.y+t*dy),w,h)) return false;
        }
        return true;
    }
    // Join adjacent cross sections in body coordinates. Each strip ends
    // at an anatomical joint. No edge can cross an unsupported pixel.
    template<class Edge> bool anatomy(unsigned w,unsigned h,Edge edge) const {
        auto line=[&](Point a,Point b) {return !inside(a,b,w,h) || edge(a,b);};
        auto mix=[](Point a,Point b,float t) {
            return Point{a.x+t*(b.x-a.x),a.y+t*(b.y-a.y)};
        };
        auto strip=[&](Point a,Point b,Point c,Point d,int rows,int columns) {
            std::array<Point,11> prior{};
            for (int y=0;y<=rows;++y) {
                auto left=mix(a,c,float(y)/rows),right=mix(b,d,float(y)/rows);
                Point aboveLeft{};
                for (int x=0;x<=columns;++x) {
                    auto p=mix(left,right,float(x)/columns);
                    if (x && !line(prior[x-1],p)) return false;
                    if (y && !line(prior[x],p)) return false;
                    if (x && y && !line(aboveLeft,p)) return false;
                    aboveLeft=prior[x];prior[x]=p;
                }
            }
            return true;
        };
        if (!has(11) || !has(12)) return true;
        auto a=joints[11],b=joints[12];
        const float span=std::hypot(b.x-a.x,b.y-a.y);
        if (!(span>=6 && span<w+h)) return true;
        if (has(23) && has(24)) {
            auto c=joints[23],d=joints[24];
            if (!strip(mix(a,b,-.08f),mix(a,b,1.08f),mix(c,d,-.18f),mix(c,d,1.18f),10,8)) return false;
        }
        auto limb=[&](unsigned i,unsigned j,float start,float end) {
            if (!has(i) || !has(j)) return true;
            auto p=joints[i],q=joints[j];
            auto dx=q.x-p.x,dy=q.y-p.y;
            const float length=std::hypot(dx,dy);
            if (!(length>3 && length<span*2.5f) || !inside(p,q,w,h)) return true;
            auto side=[&](Point v,float r) {
                return Point{v.x-dy*r*span/length,v.y+dx*r*span/length};
            };
            return strip(side(p,-start),side(p,start),side(q,-end),side(q,end),
                         std::clamp(int(8*length/span),3,12),4);
        };
        auto join=[&](unsigned i,unsigned j) {
            return !has(i) || !has(j) || line(joints[i],joints[j]);
        };
        for (unsigned side:{0u,1u}) {
            if (!limb(11+side,13+side,.16f,.12f) || !limb(13+side,15+side,.12f,.08f) ||
                !limb(23+side,25+side,.22f,.14f) || !limb(25+side,27+side,.14f,.09f)) return false;
            if (has(15+side) && (!limb(15+side,19+side,.08f,.045f) ||
                !join(15+side,17+side) || !join(17+side,19+side) ||
                !join(15+side,21+side) || !join(21+side,19+side))) return false;
            if (has(27+side) && (!limb(27+side,31+side,.085f,.05f) ||
                !join(27+side,29+side) || !join(29+side,31+side))) return false;
        }
        return true;
    }
    // Round isolated raster steps only in the visual guide. The two
    // segments sharing this edge compute exactly the same endpoint.
    Point smoothEdge(Point p,unsigned w,unsigned h) const {
        bool vertical=p.x==std::floor(p.x);
        int x=int(p.x),y=int(p.y);
        auto transition=[&](int offset,int row) {
            auto sample=[&](int i) {
                return int(covers(x+(vertical?i:row),y+(vertical?row:i),w,h));
            };
            return sample(offset)-sample(offset-1);
        };
        int sign=transition(0,0),sum=0;
        for (int row:{-1,1}) {
            if (transition(0,row)) continue;
            if (transition(-1,row)==sign) --sum;
            else if (transition(1,row)==sign) ++sum;
        }
        (vertical?p.x:p.y)+=sum*.20f;
        return p;
    }
    // March the full-resolution mask even where the coarser display grid
    // has no vertex. Split diagonal contacts around each supported corner.
    template<class Sink> bool trace(unsigned w,unsigned h,Sink emit) const {
        if (w>extent || h>extent) return false;
        for (unsigned y=1;y<h;++y) for (unsigned x=1;x<w;++x) {
            const bool a=covers(x-1,y-1,w,h),b=covers(x,y-1,w,h);
            const bool c=covers(x,y,w,h),d=covers(x-1,y,w,h);
            if (a==b && b==c && c==d) continue;
            const Point top{float(x),y-.5f},right{x+.5f,float(y)};
            const Point bottom{float(x),y+.5f},left{x-.5f,float(y)};
            if (a==c && b==d) {
                if (!emit(top,a?left:right) || !emit(bottom,a?right:left)) return false;
                continue;
            }
            const Point first=a!=b?top:b!=c?right:bottom;
            const Point last=d!=a?left:c!=d?bottom:right;
            if (!emit(first,last)) return false;
        }
        return true;
    }
};
struct BodyMotion {
    struct Fragment {
        FrameKey key{};
        uint64_t ms{};
        Point center{};
        float length{},strength{};
        unsigned count{};
    };
    std::array<Fragment,11> fragments{};
    FrameKey key{};
    unsigned width{},height{};
    uint64_t ms{};
    std::array<Joint,33> joints{};
    std::array<unsigned char,27> colors{},localColors{},wideColors{};
    MotionStrength waist{},slim{},length{},skin{},head{},upper{};
    std::array<MotionStrength,2> armEdge{};
    float shoulderWidth{},hipWidth{},reach{},headRadius{};
    float sharedRisk{};
};
// Per host, only for consecutively confirmed body fits. No video output
// or detector masks are carried forward.
class BodyContour {
    unsigned width{},height{};
    std::vector<Point> previous;
    std::vector<unsigned char> tiles;
public:
    ~BodyContour() { clear(); }
    void clear();
    void stabilize(std::vector<Point>& field,const unsigned char* rgb,unsigned w,unsigned h);
};
class PoseModel {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    explicit PoseModel(const std::filesystem::path& folder);
    PoseModel(const std::filesystem::path& folder,int threads);
    ~PoseModel();
    Pose detect(unsigned w,unsigned h,const unsigned char* rgb);
};
// All geometry uses analysis pixels. The shader samples the original at
// output + displacement. A negative skin weight selects body-only controls.
enum class ShapeStatus : int { FaceOnly, Applied, NoPose, NoLegs, OutsideBrush };
ShapeStatus applyShape(FaceRegions& map,const ShapeSettings& settings,const std::vector<Face>& faces,
                const Pose& pose,const unsigned char* rgb,BodyMotion* motion=nullptr,MotionSample sample={},
                BodyContour* contour=nullptr);
}
