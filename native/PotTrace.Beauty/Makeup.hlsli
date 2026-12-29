// D3D11 SDR only. The CPU supplies tight UNORM rectangles in source space.
// A slice number always refers to the same person across the three arrays.
Texture2DArray<float4> lipTiles : register(t2);
Texture2DArray<float4> faceTiles : register(t3);
Texture2DArray<float4> detailTiles : register(t4);

struct Finish {
    float retain,soften,suppress,gloss;
    float width,pearl,glitter,metal;
};
struct PaintLayer {
    float3 color;
    float amount;
    float strength;
    uint style,flags,pad;
    Finish material;
};
struct PaintTile {
    float4 bounds;
    float2 extent,scale;
};
cbuffer Makeup : register(b1) {
    PaintLayer layers[6];
    float3 secondColor;
    uint slices;
    PaintTile lips[4],faces[4];
    float4 bounds;
};
struct Coverage {
    float4 lip;     // coverage, inward distance, u, v
    float4 face;    // foundation, blush, shadow, highlight
    float3 detail;  // contour, u, v
    float2 lipSize,faceSize;
};

bool covered(Coverage c) {
    return c.lip.r>0 || any(c.face>0) || c.detail.r>0;
}
bool contains(float4 box,float2 uv) {
    return all(uv>=box.xy) && all(uv<box.zw);
}
float2 tilePixel(PaintTile t,float2 uv) {
    // The unused part of a slice may contain a previous frame. Neither
    // the nearest texel nor the bilinear footprint may cross the crop.
    return clamp((uv-t.bounds.xy)*t.scale,.5,t.extent-.5);
}
Coverage coverageAt(float2 uv) {
    Coverage result=(Coverage)0;
    uint count=contains(bounds,uv)?slices:0;
    [loop] for (uint i=0;i<count;++i) {
        Coverage c=(Coverage)0;
        PaintTile l=lips[i];
        [branch] if (contains(l.bounds,uv)) {
            float2 xy=tilePixel(l,uv);
            float4 nearest=lipTiles.Load(int4(int2(xy),i,0));
            // Bilinear coverage is useful at AA edges, but must never
            // bridge a hard exclusion (teeth, open mouth, occlusion).
            if (nearest.r>0) {
                float3 coord=float3(xy/float2(256,128),i);
                c.lip=lipTiles.SampleLevel(linearClamp,coord,0);
                // A high-coverage neighbor can hide an empty tap in the
                // filtered average. Check the four raw coverage values.
                if (any(xy>=l.extent-.5) || any(lipTiles.GatherRed(linearClamp,coord)==0))
                    c.lip.gba=nearest.gba;
                c.lipSize=(l.bounds.zw-l.bounds.xy)*p0.xy;
            }
        }
        PaintTile f=faces[i];
        [branch] if (contains(f.bounds,uv)) {
            float2 xy=tilePixel(f,uv);
            int4 texel=int4(int2(xy),i,0);
            float4 nearest=detailTiles.Load(texel);
            if (nearest.a>0) {
                float3 coord=float3(xy/256.0,i);
                // Each channel has its own protected areas. Visibility
                // is already in the weights and must not be multiplied twice.
                c.face=faceTiles.SampleLevel(linearClamp,coord,0)*step(.5/255,faceTiles.Load(texel));
                c.detail=detailTiles.SampleLevel(linearClamp,coord,0).rgb;
                if (any(xy>=f.extent-.5) || any(detailTiles.GatherAlpha(linearClamp,coord)==0))
                    c.detail.gb=nearest.gb;
                if (nearest.r==0) c.detail.r=0;
                c.faceSize=(f.bounds.zw-f.bounds.xy)*p0.xy;
            }
        }
        if (covered(c)) {
            if (covered(result)) { result=(Coverage)0; break; }
            result=c;
        }
    }
    return result;
}

float lipDistribution(PaintLayer l,float4 lip,inout float3 color) {
    if (l.style==0) return .45;
    if (l.style==1) return 1;
    if (l.style==2) return .11+.89*smoothstep(.05,.94,lip.g);
    if (l.style==3) {
        float t=(l.flags&2)?lip.a:lip.b;
        if (!(l.flags&1)) return .18+.82*t;
        color=lerp(color,secondColor,t);
        return 1;
    }
    // Distance is normalized by the local lip thickness. Feather inward.
    return smoothstep(0,.56,lip.g);
}

// Procedural flecks live in mouth/face UV. Fade them below the projected
// cell footprint instead of aliasing a subpixel pattern on distant faces.
float flecks(float2 uv,float2 size,bool lip,float glitter) {
    float2 cells=(lip?float2(36,14):float2(76,80))*(1-.32*glitter);
    float2 footprint=size/cells;
    float fade=smoothstep(.9,2.7,min(footprint.x,footprint.y));
    float2 p=uv*cells;
    uint2 cell=uint2(p);
    uint h=cell.x*73856093u ^ cell.y*19349663u;
    h=(h^(h>>13))*1274126177u;
    float gain=float(h&1023u)/1023;
    float2 offset=frac(p)-.5;
    return fade*smoothstep(.22+.48*glitter,1,gain)*(1-smoothstep(.01,.24,dot(offset,offset)));
}
float3 reflectLight(float3 rgb,float3 intensity) {
    // The input and swatches are SDR code values. Work in linear light
    // only for the additive lobe and reserve headroom in every channel.
    float3 radiance=lerp(rgb/12.92,pow(abs((rgb+.055)/1.055),2.4),step(.04045,rgb));
    radiance+=(1-radiance)*saturate(intensity);
    return lerp(12.92*radiance,1.055*pow(abs(radiance),1/2.4)-.055,step(.0031308,radiance))-rgb;
}

float3 finishDelta(Finish m,float3 rgb,float3 tint,float sourceY,float guideY,
                   float2 uv,float2 size,bool lip) {
    float3 delta=-.115*m.suppress*smoothstep(.35,.88,guideY);
    [branch] if (m.gloss>0) {
        float y=.66*sourceY+.34*guideY;
        float support=smoothstep(.19,.48,y);
        float peak=smoothstep(.88-m.width,.88,y);
        float sharp=lerp(smoothstep(13,53,size.x),1,saturate(m.width*2));
        float3 glint=m.gloss*peak*sharp*lerp(1,.09+.91*tint,m.metal);
        if (m.pearl+m.glitter>0) {
            float grain=flecks(uv,size,lip,m.glitter);
            float3 hue=lerp(float3(1,.61,.43),float3(.54,.71,1),uv.y);
            glint+=hue*(m.pearl*(.016+.058*grain)+m.glitter*.34*grain);
        }
        delta+=reflectLight(rgb,glint*support);
    }
    return delta;
}

float3 foundation(uint style,float3 chroma,float light,float3 guide,float3 tint) {
    if (style==0) return .24*chroma+.05*light;
    if (style==1) return .52*chroma+.09*light;
    if (style==2) return .39*chroma+.08*light;
    if (style==3) return .79*chroma+.22*light;
    float redness=smoothstep(.015,.19,(guide.r-guide.g)-max(0,tint.r-tint.g));
    return (.15+.48*redness)*chroma+.04*light+redness*float3(-.06,.018,.007);
}

float3 applyMakeup(Coverage c,float3 rgb,float3 source,float3 guide,float contour,float remaining) {
    float sourceY=dot(source,Luma),guideY=dot(guide,Luma);
    float3 fine=source-guide;
    // The 3x3 guide can have opposite contrast on alternating one-pixel
    // ridges. Preserve added sharpness and reserve 30% of source detail
    // whenever it survived the skin pass.
    float minimum=remaining>1?remaining:min(remaining,.30);
    float weights[6]={c.lip.r,c.face.r*contour,c.face.g*contour,c.face.b,c.face.a*contour,c.detail.r*contour};
    // Over the existing skin/legacy result: foundation, contour, blush,
    // eye shadow, lipstick and finally highlight.
    const uint order[6]={1,5,2,3,0,4};
    [loop] for (uint stage=0;stage<6;++stage) {
        uint id=order[stage];
        PaintLayer l=layers[id];
        float w=weights[id]*l.amount;
        [branch] if (w==0) continue;
        bool lip=id==0;
        float3 tint=l.color;
        if (lip) w*=lipDistribution(l,c.lip,tint);
        float3 diff=tint-rgb+fine*remaining;
        float light=dot(diff,Luma);
        float3 chroma=diff-light;
        float3 dye;
        if (lip) dye=.87*chroma+.35*light;
        else if (id==1) dye=foundation(l.style,chroma,light,guide,tint);
        else if (id==2) dye=.46*chroma+.11*light;
        else if (id==3) dye=.68*chroma+.33*light;
        else if (id==4) {
            w*=smoothstep(.17,.56,guideY);
            dye=.09*chroma+.14*(1-rgb)*(.55+.45*dot(tint,Luma));
        } else {
            // Avoid deepening existing cast shadows along the nose.
            if (l.style==0) w*=.75*smoothstep(.16,.43,guideY);
            dye=.16*chroma-.24*rgb*(1-.46*dot(tint,Luma));
        }
        // Existing whitening and earlier layers have first use of
        // highlight headroom. Keep reverse controls bounded as well.
        float3 change=min(dye,(1-rgb)*.92);
        float soften=id==1 && l.style==2?.36:0;
        if (l.strength>0) {
            float strength=l.strength*(lip?1:.65);
            float3 material=finishDelta(l.material,saturate(rgb+change),tint,sourceY,guideY,
                                        lip?c.lip.ba:c.detail.gb,lip?c.lipSize:c.faceSize,lip);
            change+=strength*material;
            soften+=(1-soften)*strength*((1-l.material.retain)*.63+l.material.soften);
        }
        // The finish acts on detail left by the distribution. Pass the
        // actual coverage-weighted remainder on to the next layer.
        float reduction=min(saturate(remaining-minimum),saturate(remaining)*soften);
        change-=fine*reduction;
        remaining-=w*reduction;
        rgb=saturate(rgb+w*clamp(change,-.56,.56));
    }
    return rgb;
}
