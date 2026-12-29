#include "MakeupMasks.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace pottrace::beauty::preview {
namespace {
Point operator+(Point a,Point b) {return {a.x+b.x,a.y+b.y};}
Point operator-(Point a,Point b) {return {a.x-b.x,a.y-b.y};}
Point operator*(Point a,float t) {return {a.x*t,a.y*t};}
float dot(Point a,Point b) {return a.x*b.x+a.y*b.y;}
float cross(Point a,Point b) {return a.x*b.y-a.y*b.x;}
float length(Point p) {return std::sqrt(dot(p,p));}
float unit(float x) {return std::clamp(x,0.f,1.f);}
float smooth(float lo,float hi,float value) {
    float t=unit((value-lo)/(hi-lo));
    return t*t*(3-2*t);
}
unsigned unorm(float x) {return unsigned(255*unit(x)+.5f);}
float gain(float a,float b) {return a>0 && a<=1 && b>0 && b<=1 ? std::min(a,b) : 0;}

// Grid coordinates are always in (unwarped) analysis pixels. Leave a
// transparent rim inside the tile so clamping cannot extend a painted edge.
struct Grid {
    Point first,step;
    MakeupTile tile;
    unsigned count() const {return tile.width*tile.height;}
};
Grid crop(const Polygon& poly,const FaceRegions& map,bool lip) {
    Point lo=poly.front(),hi=lo;
    for (Point p:poly) {
        lo={std::min(lo.x,p.x),std::min(lo.y,p.y)};
        hi={std::max(hi.x,p.x),std::max(hi.y,p.y)};
    }
    const float padding=lip?1.f:2.f;
    lo={std::max(0.f,lo.x-padding),std::max(0.f,lo.y-padding)};
    hi={std::min(float(map.width),hi.x+padding),std::min(float(map.height),hi.y+padding)};
    const auto size=hi-lo;
    if (!(size.x>0 && size.y>0)) return {};
    // Oversample small features. On close-ups a coarser upper bound
    // keeps the 40-segment lip search within a 60 Hz composition budget.
    const float scale=lip?4.f:1.5f;
    const unsigned w=std::min(lip?176u:192u,unsigned(std::ceil(size.x*scale)));
    const unsigned h=std::min(lip?96u:208u,unsigned(std::ceil(size.y*scale)));
    Point step{size.x/w,size.y/h};
    return {lo+step*.5f,step,{lo.x/map.width,lo.y/map.height,hi.x/map.width,hi.y/map.height,w,h,0}};
}

// Reuse one bounded scanline for the face, all overlapping neighbours and
// feature exclusions. Face::usable bounds polygons at 128 points.
enum : unsigned char { Inside=1, Blocked=2, Lip=4, Orbit=8 };
struct Row {
    const Grid& grid;
    float y;
    std::array<unsigned char,256> flags{};
    void mark(std::span<const Point> polygon,unsigned char bit) {
        std::array<float,128> hits;
        unsigned n=0;
        auto a=polygon.back();
        for (auto b:polygon) {
            if ((a.y>y)!=(b.y>y)) hits[n++]=a.x+(y-a.y)*(b.x-a.x)/(b.y-a.y);
            a=b;
        }
        if (n>2) std::sort(hits.begin(),hits.begin()+n);
        else if (n==2 && hits[0]>hits[1]) std::swap(hits[0],hits[1]);
        auto index=[&](float x) {
            return unsigned(std::clamp(std::ceil((x-grid.first.x)/grid.step.x),0.f,float(grid.tile.width)));
        };
        for (unsigned j=1;j<n;j+=2) {
            const auto end=index(hits[j]);
            for (unsigned x=index(hits[j-1]);x<end;++x) flags[x]|=bit;
        }
    }
};

struct Source {
    const FaceRegions& map;
    std::span<const Face> faces;
    const unsigned char* rgb;
    std::array<bool,maxFaces> usable{};

    Row row(const Grid& grid,unsigned j,const Face& f) const {
        Row line{grid,grid.first.y+j*grid.step.y};
        line.mark(f.oval,Inside);
        for (size_t i=0;i<faces.size();++i)
            if (&faces[i]!=&f && usable[i]) line.mark(faces[i].oval,Blocked);
        return line;
    }
    bool contains(Point p) const {return p.x>=0 && p.y>=0 && p.x<map.width && p.y<map.height;}
    unsigned index(Point p) const {return unsigned(p.y)*map.width+unsigned(p.x);}
    float light(Point p) const {
        if (!contains(p)) return 0;
        auto c=rgb+3*index(p);
        return (c[0]+2*c[1]+c[2])*.25f;
    }
};
struct Basis {
    Point center,across,down;
    float size,skin,exposure;
    Basis(const Face& f,const Source& source):
        center((f.leftEye+f.rightEye)*.5f),across(f.rightEye-f.leftEye),down{-across.y,across.x},
        size(length(across)),skin(gain(f.gain.skin,f.limits.skin)) {
        const float a=source.light(center-across*.48f+down*.4f);
        const float b=source.light(center+across*.48f+down*.4f);
        const float c=source.light(center-down*.55f);
        exposure=a+b+c-std::min({a,b,c})-std::max({a,b,c});
        across=across*(1.f/(size*size));
        down=down*(1.f/(size*size));
    }
    Point local(Point p) const {return {dot(p-center,across),dot(p-center,down)};}
};

// Teeth, deep shadows and objects with implausible lip chromaticity are
// independent vetoes. A dark red or violet lip can have little absolute
// red-green separation. Test relative colour and local illumination.
float lipVisibility(const unsigned char* c,float exposure) {
    const float r=c[0],g=c[1],b=c[2],y=(r+2*g+b)*.25f;
    if (y<9 || g>r+6 || b>r+39) return 0;
    const float chroma=(r-g+.35f*(b-g))/y;
    const float neutral=smooth(100,180,y);
    return smooth(9,std::max(24.f,.30f*exposure),y)*
           smooth(.012f+.085f*neutral,.12f+.065f*neutral,chroma);
}

struct Segment {
    Point start,delta;
    float inv;
    float distance2(Point p) const {
        auto offset=p-start;
        auto error=offset-delta*unit(dot(offset,delta)*inv);
        return dot(error,error);
    }
};
struct Rim {
    std::array<Segment,20> edges;
    float area{};
    explicit Rim(std::span<const Point> points) {
        for (unsigned i=0;i<edges.size();++i) {
            Point a=points[i],b=points[(i+1)%edges.size()],delta=b-a;
            edges[i]={a,delta,1.f/std::max(1e-8f,dot(delta,delta))};
            area+=.5f*cross(a-points.front(),b-points.front());
        }
    }
    bool folded() const {
        for (unsigned i=0;i<edges.size();++i) for (unsigned j=i+2;j<edges.size();++j) {
            if (!i && j==edges.size()-1) continue;
            const auto& a=edges[i];
            const auto& b=edges[j];
            const auto d=b.start-a.start;
            if (cross(a.delta,d)*cross(a.delta,d+b.delta)<0 &&
                cross(b.delta,d)*cross(b.delta,d-a.delta)<0) return true;
        }
        return false;
    }
};

bool drawLips(uint32_t* dst,const Grid& grid,const Source& src,const Face& f,const Basis& basis) {
    const auto& outer=f.protect[1];
    if (outer.size()!=20) return false;
    std::array<Point,20> inner;
    for (unsigned i=0;i<inner.size();++i) {
        inner[i]=f.observedMouth?(*f.observedMouth)[i]:f.landmarks[Face::mouthIds[i]];
        if (!src.contains(inner[i])) return false;
    }
    const Point across=outer[10]-outer[0];
    const float width=length(across),square=width*width;
    if (!(width>3 && width<1.65f*basis.size && dot(across,basis.across)>.16f)) return false;
    const Point axis=across*(1/square);
    const Rim outside(outer),opening(inner);
    // A closed mouth can have a line for the opening, with tiny local
    // reversals. Keep that seam, but reject inverted or folded open mouths.
    if (outside.area<.055f*square || outside.area>1.3f*square || outside.folded() ||
        dot(inner[10]-inner[0],axis)<.32f || opening.area<-.02f*square ||
        opening.area>outside.area-.026f*square || (opening.area>.03f*square && opening.folded()) ||
        cross(axis,inner[5]-outer[5])<.006f || cross(axis,outer[15]-inner[15])<.006f) return false;
    for (unsigned i=0;i<inner.size();++i)
        if (length(outer[i]-inner[i])>.45f*width) return false;
    const float center=dot((inner[5]+inner[15])*.5f-outer.front(),axis);
    const float left=smooth(.03f,.27f,center),right=smooth(.03f,.27f,1-center);
    const float visibility=basis.skin*smooth(3,9,width);
    const float aa=1.f/std::max(grid.step.x,grid.step.y);
    bool any=false;
    for (unsigned j=0;j<grid.tile.height;++j) {
        auto row=src.row(grid,j,f);
        row.mark(outer,Lip);
        row.mark(inner,Blocked);
        for (unsigned i=0;i<grid.tile.width;++i) {
            if (row.flags[i]!=(Inside|Lip)) continue;
            Point p{grid.first.x+i*grid.step.x,row.y};
            const auto index=src.index(p);
            if (src.map.pixels[index].skin<0) continue;
            const float evidence=lipVisibility(src.rgb+3*index,basis.exposure);
            if (!evidence) continue;
            float upper=square,lower=square,hole=square;
            for (unsigned k=0;k<10;++k) {
                upper=std::min(upper,outside.edges[k].distance2(p));
                lower=std::min(lower,outside.edges[k+10].distance2(p));
            }
            for (const auto& edge:opening.edges) hole=std::min(hole,edge.distance2(p));
            upper=std::sqrt(upper);
            lower=std::sqrt(lower);
            const float d=std::min(upper,lower),inside=std::sqrt(hole);
            const float ramp=unit(aa*(opening.area>.01f*square?std::min(d,inside):d));
            const float u=unit(dot(p-outer.front(),axis));
            const float side=left+(right-left)*smooth(center-.09f,center+.09f,u);
            const unsigned coverage=unorm(visibility*side*evidence*ramp);
            if (!coverage) continue;
            const float r=d/std::max(.0001f,d+inside);
            // Interpolate between both outer arcs. The nearest arc can
            // change away from the seam on asymmetric lips or at corners.
            const float v=upper/std::max(.0001f,upper+lower);
            dst[j*grid.tile.width+i]=coverage|(unorm(r)<<8)|(unorm(u)<<16)|(unorm(v)<<24);
            any=true;
        }
    }
    return any;
}

float ellipse(float x,float y,float rx,float ry) {
    x/=rx; y/=ry;
    return 1-smooth(0,1,x*x+y*y);
}

// The broad skin protection polygon spans both eyes and the bridge of the
// nose. Shadow and inner-corner light need the actual eye and brow contours.
struct Eye {
    std::array<Point,16> rim;
    std::array<Point,10> brow;
    Point upper{},lower{},corner{};
    float radius{},height{};
    Eye(const Source& src,const Face& f,const Basis& basis,bool right) {
        constexpr int eyes[][16]={{33,246,161,160,159,158,157,173,133,155,154,153,145,144,163,7},
                                  {263,466,388,387,386,385,384,398,362,382,381,380,374,373,390,249}};
        constexpr int brows[][10]={{70,63,105,66,107,55,65,52,53,46},{300,293,334,296,336,285,295,282,283,276}};
        for (unsigned i=0;i<rim.size();++i) {
            rim[i]=f.landmarks[eyes[right][i]];
            if (!src.contains(rim[i])) return;
        }
        for (unsigned i=0;i<brow.size();++i) {
            brow[i]=f.landmarks[brows[right][i]];
            if (!src.contains(brow[i])) return;
        }
        float sign=right?1.f:-1.f;
        const float width=sign*dot(rim[0]-rim[8],basis.across);
        const float gap=dot(rim[4]-brow[7],basis.down);
        if (width<.16f || width>.85f || gap<.035f || gap>.48f) return;
        radius=width*.67f;
        height=std::min(.16f,gap*.66f);
        upper=basis.local((rim[4]+brow[7])*.5f);
        lower=basis.local(rim[12])+Point{0,.054f};
        corner=basis.local(rim[8])+Point{-.05f*sign,.018f};
        upper.x*=sign; lower.x*=sign; corner.x*=sign;
    }
    void protect(Row& row) const {
        if (!radius) return;
        row.mark(rim,Blocked);
        row.mark(brow,Blocked);
    }
    float shadow(unsigned style,Point p) const {
        const float x=p.x-upper.x,y=p.y-upper.y;
        switch (style) {
        case 0: return ellipse(x,y,radius,height);
        case 1: return ellipse(x,y,radius,height)*(.18f+.82f*smooth(-.74f,.65f,x/radius));
        case 2: return ellipse(x-.6f*radius,y+.012f,.64f*radius,height);
        case 3: return ellipse(p.x-lower.x,p.y-lower.y,.86f*radius,.075f);
        default: return 0;
        }
    }
};
float lidVisibility(const Source& src,unsigned i,float exposure) {
    auto c=src.rgb+i*3;
    const float r=c[0],g=c[1],b=c[2],y=(r+2*g+b)*.25f;
    if (y<12 || r<g-4 || b>r+15 || r+b>2*g+125) return 0;
    const auto w=src.map.width;
    float contrast=0;
    if (i>=w && i+w<w*src.map.height && i%w && i%w+1<w) {
        for (unsigned j:{i-1,i+1,i-w,i+w}) {
            auto sample=src.rgb+3*j;
            contrast=std::max(contrast,(sample[0]+2*sample[1]+sample[2])*.25f-y);
        }
    }
    return smooth(.36f,.68f,y/std::max(exposure,35.f))*(1-smooth(40,85,contrast))*
        smooth(1,12,r-.5f*(g+b))*(1-smooth(220,250,y));
}

// Local coordinates in eye spans, reflected so x always increases toward
// the ear. Anchor the lateral bands at the measured cheek and mandible.
struct Side {
    Eye eye;
    Point nose,cheek,jaw;
    float chin,forehead;
    Side(const Source& src,const Face& f,const Basis& basis,bool right):
        eye(src,f,basis,right),nose(basis.local(f.nose)),cheek(basis.local(f.oval[right?9:27])),
        jaw(basis.local(f.oval[right?13:23])),chin(basis.local(f.oval[18]).y),forehead(basis.local(f.oval[0]).y) {
        const float sign=right?1.f:-1.f;
        nose.x*=sign;
        cheek.x*=sign;
        jaw.x*=sign;
    }
    float blush(unsigned style,Point p) const {
        const float x=p.x-.5f;
        switch (style) {
        case 0: return ellipse(x-.06f,p.y-.43f,.385f,.30f);
        case 1: return std::max(ellipse(x-.055f,p.y-.32f,.50f,.235f),
                                 .62f*ellipse(p.x-.68f*nose.x,p.y-.68f*nose.y,.49f,.16f));
        case 2: return ellipse(p.x-.66f*cheek.x,p.y-.39f+.52f*(p.x-.65f),.46f,.18f);
        case 3: return ellipse(x,p.y-.215f,.37f,.15f);
        default: return 0;
        }
    }
    float highlight(unsigned style,Point p) const {
        switch (style) {
        case 0: return ellipse(p.x-nose.x*p.y/std::max(.24f,nose.y),p.y-.60f*nose.y,.103f,.32f);
        case 1: return ellipse(p.x-.65f*cheek.x,p.y-.26f+.31f*(p.x-.72f),.32f,.138f);
        case 2: return ellipse(p.x,p.y-.56f*forehead,.46f,.32f);
        case 3: return ellipse(p.x-.34f*nose.x,p.y-.82f*chin,.33f,.178f);
        case 4: return ellipse(p.x-eye.corner.x,p.y-eye.corner.y,.088f,.078f);
        default: return 0;
        }
    }
    float contour(unsigned style,Point p) const {
        switch (style) {
        case 0: {
            // Both points are reflected together. Measure from the projected
            // bridge so a ridge can cross the eye midpoint during a turn.
            // Head pitch shortens the bridge. Taper before landmark 1 (tip)
            // instead of projecting a fixed-length shadow onto the nostrils.
            if (nose.y<=.10f || p.y>=nose.y) return 0;
            const float along=p.y/nose.y;
            const float visibility=smooth(.10f,.28f,nose.y)*(1-smooth(.60f,.96f,along));
            return visibility*ellipse(std::abs(p.x-nose.x*along)-.14f,
                                      p.y-.60f*nose.y,.102f,.29f);
        }
        case 1: return ellipse(p.x-.69f*cheek.x,p.y-.55f+.52f*(p.x-.76f),.43f,.164f);
        case 2: {
            const auto d=p-jaw;
            return ellipse(d.x+.09f+.86f*d.y,d.y,.185f,.51f);
        }
        default: return 0;
        }
    }
};

// Use the unbaked mask's feather and confidence once. Positive interpolation
// is bounded by a nearest-texel veto so holes and body pixels stay clear.
float skinAt(const FaceRegions& map,Point p,unsigned i) {
    if (!(map.pixels[i].skin>0)) return 0;
    float x=std::clamp(p.x-.5f,0.f,float(map.width-1)),y=std::clamp(p.y-.5f,0.f,float(map.height-1));
    unsigned x0=unsigned(x),y0=unsigned(y),x1=std::min(x0+1,map.width-1),y1=std::min(y0+1,map.height-1);
    auto row=[&](unsigned j) {
        float a=std::max(0.f,map.pixels[j*map.width+x0].skin),b=std::max(0.f,map.pixels[j*map.width+x1].skin);
        return a+(b-a)*(x-x0);
    };
    const auto top=row(y0);
    return top+(row(y1)-top)*(y-y0);
}
bool drawFace(uint32_t* dst,const Grid& grid,const Source& src,const Face& f,const Basis& basis,
              const MakeupLook& look) {
    const auto& layer=look.layers;
    const Side sides[]={{src,f,basis,false},{src,f,basis,true}};
    const bool corner=layer[4].amount && layer[4].style==4;
    const float eyes=std::min(basis.skin,gain(f.gain.eyes,f.limits.eyes));
    const bool needsSkin=layer[1].amount || layer[2].amount || (layer[4].amount && !corner) || layer[5].amount;
    if (!eyes && !needsSkin) return false;
    bool any=false;
    for (unsigned j=0;j<grid.tile.height;++j) {
        auto row=src.row(grid,j,f);
        row.mark(f.protect[0],Orbit);
        for (size_t k=1;k<f.protect.size();++k) row.mark(f.protect[k],Blocked);
        for (const auto& side:sides) side.eye.protect(row);
        for (unsigned i=0;i<grid.tile.width;++i) {
            if ((row.flags[i]&(Inside|Blocked))!=Inside) continue;
            Point p{grid.first.x+i*grid.step.x,row.y};
            const unsigned index=src.index(p);
            if (src.map.pixels[index].skin<0) continue;
            const float skin=needsSkin && !(row.flags[i]&Orbit) ? std::min(basis.skin,skinAt(src.map,p,index)) : 0;
            auto uv=basis.local(p);
            Point q{std::abs(uv.x),uv.y};
            const auto& side=sides[uv.x>0];
            float shadow=0,light=0,lid=0;
            if (eyes && side.eye.radius && (layer[3].amount || corner) && q.y>-.65f && q.y<.48f) {
                if (layer[3].amount) shadow=side.eye.shadow(layer[3].style,q);
                if (corner) light=side.highlight(4,q);
                if (light || shadow) {
                    lid=eyes*lidVisibility(src,index,basis.exposure);
                    shadow*=lid;
                    light*=lid;
                }
            }
            if (!skin && !lid) continue;
            const float foundation=layer[1].amount?skin:0;
            const float blush=layer[2].amount?skin*side.blush(layer[2].style,q):0;
            if (layer[4].amount && !corner) light=skin*side.highlight(layer[4].style,q);
            const float contour=layer[5].amount?skin*side.contour(layer[5].style,q):0;
            const unsigned rgba=unorm(foundation)|(unorm(blush)<<8)|(unorm(shadow)<<16)|(unorm(light)<<24);
            const unsigned shade=unorm(contour);
            if (!rgba && !shade) continue;
            const unsigned offset=j*grid.tile.width+i;
            dst[offset]=rgba;
            dst[offset+grid.count()]=shade|(unorm(.5f+.32f*uv.x)<<8)|(unorm(.4f+.30f*uv.y)<<16)|
                                     (unorm(std::max(skin,lid))<<24);
            any=true;
        }
    }
    return any;
}
}

void buildMakeup(MakeupFrame& out,const MakeupLook& look,const FaceRegions& map,
                 std::span<const Face> faces,const unsigned char* rgb,int target) {
    const auto request=look;
    out.reset();
    if (!request.valid()) return;
    out.look=request;
    const auto mask=request.mask();
    if (!mask || !rgb || faces.size()>maxFaces || map.width<4 || map.height<4 ||
        map.width>640 || map.height>640 || map.pixels.size()!=map.width*map.height) return;
    Source source{map,faces,rgb};
    std::array<Grid,maxFaces> lips{},face{};
    unsigned budget=0;
    for (size_t i=0;i<faces.size();++i) {
        const auto& f=faces[i];
        source.usable[i]=f.usable(map.width,map.height);
        if (!source.usable[i] || (target && f.track!=target) || !gain(f.gain.skin,f.limits.skin) ||
            f.landmarks.size()!=meshPoints || f.oval.size()!=ovalIds.size()) continue;
        if (mask&1) lips[i]=crop(f.protect[1],map,true);
        if (mask&~1u) face[i]=crop(f.oval,map,false);
        budget+=lips[i].count()+2*face[i].count();
    }
    try {out.pixels.reserve(budget);}
    catch(const std::bad_alloc&) {out.unavailable=true;return;} // preserve the base frame
    for (size_t i=0;i<faces.size();++i) {
        if (!lips[i].count() && !face[i].count()) continue;
        const auto& f=faces[i];
        Basis basis(f,source);
        for (auto grid:{&lips[i],&face[i]}) {
            if (!grid->count()) continue;
            const bool lip=grid==&lips[i];
            const auto offset=unsigned(out.pixels.size());
            out.pixels.resize(offset+grid->count()*(lip?1:2));
            auto dst=out.pixels.data()+offset;
            const bool painted=lip?drawLips(dst,*grid,source,f,basis):drawFace(dst,*grid,source,f,basis,request);
            if (!painted) {out.pixels.resize(offset);continue;}
            auto& tile=lip?out.lips[i]:out.face[i];
            tile=grid->tile;
            tile.offset=offset;
        }
    }
}
}
