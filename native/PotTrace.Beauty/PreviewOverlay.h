#pragma once
#include "FaceMesh.h"
#include "FaceTopology.h"

namespace pottrace::beauty::preview {
struct Vertex { float x,y,z,rhw; DWORD color; };

// Tiny 5 x 7 capitals rendered with the existing mesh state. No font,
// texture or device resources need to survive a player resize or reset.
template<class Sink>
bool drawLetter(Sink& sink,const RECT& r,Vertex (&vertices)[meshPoints],char letter,bool selected) {
    if (letter<'A' || letter>'Z') return true;
    static constexpr unsigned char glyphs[26][7]={
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{15,16,16,16,16,16,15},
        {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {15,16,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
        {7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17},{17,25,21,21,19,17,17},{14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4},{17,17,17,21,21,27,17},{17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
    };
    float top=vertices[10].y;
    for (auto id:ovalIds) top=std::min(top,vertices[id].y);
    float center=(vertices[33].x+vertices[263].x)*.5f;
    float unit=std::clamp(std::round((r.bottom-r.top)/360.f),2.f,5.f);
    float x=std::clamp(std::round(center-5.5f*unit),r.left+2.f,r.right-11*unit-2)-.5f;
    float y=std::clamp(std::round(top-13*unit),r.top+2.f,r.bottom-11*unit-2)-.5f;
    unsigned n=0;
    auto box=[&](float l,float t,float w,float h,DWORD color) {
        const Vertex a{l,t,0,1,color},b{l+w,t,0,1,color},c{l,t+h,0,1,color},e{l+w,t+h,0,1,color};
        for (auto p:{a,b,c,b,e,c}) vertices[n++]=p;
    };
    static_assert(meshPoints>=6*(2+5*7));
    box(x-1,y-1,11*unit+2,11*unit+2,0xee11171c);
    box(x,y,11*unit,11*unit,selected?0xffffcf70:0xff80e5f4);
    for (int row=0;row<7;++row) for (int col=0;col<5;++col)
        if (glyphs[letter-'A'][row]&(16>>col))
            box(x+(col+3)*unit,y+(row+2)*unit,unit,unit,0xff11171c);
    return sink(vertices,n,false);
}

template<class Sink>
bool overlayGeometry(Sink sink,const RECT& r,Channel& c,Settings s,unsigned tw,unsigned th) {
    const LONG count=(c.job.flags&1)?c.meshCount:0;
    if (count<0 || count>LONG(maxFaces) || !validSize(tw,th)) return false;
    Vertex vertices[meshPoints];
    const float sx=float(r.right-r.left)/tw,sy=float(r.bottom-r.top)/th;
    if ((c.job.flags&bodyMeshFlag) && !c.job.compare && c.poseStatus>0 &&
        c.poseStatus!=LONG(ShapeStatus::NoPose)) {
        unsigned n=0;
        auto vertex=[&](Point input) {
            auto p=displayPoint(input,c,tw,th,s);
            return Vertex{r.left+p.x*sx-.5f,r.top+p.y*sy-.5f,0,1,0xb32ce0f9};
        };
        auto triangleEdge=[&](Point a,Point b) {
            vertices[n++]=vertex(a);vertices[n++]=vertex(b);
            if (n<meshPoints) return true;
            if (!sink(vertices,n,true,false)) return false;
            n=0;
            return true;
        };
        if (!c.bodyGrid.anatomy(tw,th,triangleEdge) || (n && !sink(vertices,n,true,false))) return false;
        n=0;
        // Solid amber outline follows the same inverse transform as the
        // fine mesh. Overlap the ends slightly so turns leave no pinholes.
        const float radius=std::clamp((r.bottom-r.top)/900.f,.85f,1.8f);
        auto outline=[&](Point a,Point b) {
            a=displayPoint(c.bodyGrid.smoothEdge(a,tw,th),c,tw,th,s);
            b=displayPoint(c.bodyGrid.smoothEdge(b,tw,th),c,tw,th,s);
            const float dx=(b.x-a.x)*sx,dy=(b.y-a.y)*sy;
            const float length=std::hypot(dx,dy);
            if (!(length>.001f)) return true;
            const float u=radius*dx/length,v=radius*dy/length;
            auto corner=[&](Point p,float along,float side) {
                return Vertex{r.left+p.x*sx-.5f+along*u-side*v,
                              r.top+p.y*sy-.5f+along*v+side*u,0,1,0xfaffca63};
            };
            auto p=corner(a,-.55f,1),q=corner(a,-.55f,-1),t=corner(b,.55f,1),z=corner(b,.55f,-1);
            for (auto value:{p,q,t,t,q,z}) vertices[n++]=value;
            if (n+6<=meshPoints) return true;
            if (!sink(vertices,n,false)) return false;
            n=0;
            return true;
        };
        if (!c.bodyGrid.trace(tw,th,outline) || (n && !sink(vertices,n,false))) return false;
        n=0;
        auto mark=[&](Point p,DWORD color) {
            if (!c.bodyGrid.inside(p,p,tw,th)) return;
            auto center=vertex(p);
            auto disc=[&](float size,DWORD fill) {
                center.color=fill;
                auto at=[&](int k) {
                    float angle=k*.523598776f;
                    return Vertex{center.x+size*std::cos(angle),center.y+size*std::sin(angle),0,1,fill};
                };
                for (int k=0;k<12;++k) {
                    vertices[n++]=center; vertices[n++]=at(k); vertices[n++]=at(k+1);
                }
            };
            disc(radius*4.1f,0xff142126);
            disc(radius*2.8f,color);
        };
        for (unsigned id:{11u,12u,13u,14u,15u,16u,19u,20u,23u,24u,25u,26u,27u,28u,29u,30u,31u,32u}) {
            if (!c.bodyGrid.has(id)) continue;
            mark(c.bodyGrid.joints[id],0xff73ffb5);
            if (n+72>meshPoints) {
                if (!sink(vertices,n,false)) return false;
                n=0;
            }
        }
        if (n && !sink(vertices,n,false)) return false;
        n=0;
        if (c.bodyGrid.has(11) && c.bodyGrid.has(12) && c.bodyGrid.has(23) && c.bodyGrid.has(24)) {
            auto middle=[&](int i) {
                auto l=c.bodyGrid.joints[i],other=c.bodyGrid.joints[i+1];
                return Point{(l.x+other.x)*.5f,(l.y+other.y)*.5f};
            };
            auto neck=middle(11),pelvis=middle(23);
            for (float f:{0.f,.32f,.70f,1.f})
                mark({neck.x+(pelvis.x-neck.x)*f,neck.y+(pelvis.y-neck.y)*f},0xffffca63);
            if (c.job.flags&brushGuideFlag) {
                if (n && !sink(vertices,n,false)) return false;
                n=0;
                const auto a=c.bodyGrid.joints[11],b=c.bodyGrid.joints[12];
                auto [center,size]=BodyBrush::place(c.jobShape,neck,pelvis,std::hypot(a.x-b.x,a.y-b.y));
                DWORD color=c.bodyGrid.inside(center,center,tw,th)?0xffffeeff:0xffff6565;
                auto at=[&](float u,float v) {
                    auto point=vertex({center.x+size*u,center.y+size*v});
                    point.color=color;
                    return point;
                };
                for (int k=0;k<64;++k) for (int end:{k,k+1}) {
                    float angle=end*.09817477f;
                    vertices[n++]=at(std::cos(angle),std::sin(angle));
                }
                for (auto v:{at(-.12f,0),at(.12f,0),at(0,-.12f),at(0,.12f)}) vertices[n++]=v;
                if (!sink(vertices,n,true,false)) return false;
                n=0;
            }
        }
        if (n && !sink(vertices,n,false)) return false;
    }
    for (LONG face=0;face<count;++face) {
        auto& mesh=c.meshes[face];
        for (unsigned i=0;i<meshPoints;++i) {
            auto p=mesh[i];
            if (!(p.x>=-.5f*tw && p.x<1.5f*tw && p.y>=-.5f*th && p.y<1.5f*th)) return false;
            p=displayPoint(p,c,tw,th,s);
            if (c.job.flags&2) c.hit.points[face][i]={p.x/tw,p.y/th};
            vertices[i]={r.left+p.x*sx-.5f,r.top+p.y*sy-.5f,0,1,0};
        }
        // Reduce opacity on distant faces where neighboring lines cluster.
        float span=std::hypot(vertices[33].x-vertices[263].x,vertices[33].y-vertices[263].y);
        DWORD alpha=DWORD(std::clamp(span*.65f,52.f,118.f));
        if (c.job.opacity) alpha=DWORD(std::clamp(c.job.opacity,10L,100L)*255/100);
        const DWORD color=c.job.tint==1?0x00ffcf70:c.job.tint==2?0x00ffffff:0x002ce0f9;
        for (auto& v:vertices) v.color=(alpha<<24)|color;
        if (!sink(vertices,meshPoints,true)) return false;
        if (c.job.thick) {
            for (auto& v:vertices) {v.x+=.8f;v.y+=.8f;}
            if (!sink(vertices,meshPoints,true)) return false;
        }
        if (c.job.flags&4) {
            char letter=c.letters.visible[face];
            if (!drawLetter(sink,r,vertices,letter,letter==c.letters.selected)) return false;
        }
    }
    return true;
}

}
