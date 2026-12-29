// The viewport is the player video child, which can be smaller than the DXGI buffer.
struct Quad {float4 position : SV_Position; float2 uv : TEXCOORD0;};
Quad fullscreen(uint id : SV_VertexID) {
    Quad v;
    v.uv=float2((id<<1)&2,id&2);
    v.position=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);
    return v;
}
Texture2D<float4> image : register(t0);
SamplerState linearClamp : register(s0);
float4 thumbnail(Quad v) : SV_Target {
    // A single bilinear sample aliases small features under fractional pans.
    // Integrate over the thumbnail pixel only. The video texture stays sharp.
    float2 d = float2(ddx(v.uv.x),ddy(v.uv.y));
    float4 c = 0;
    [unroll] for (int y=0; y<4; ++y)
        [unroll] for (int x=0; x<4; ++x)
            c += image.SampleLevel(linearClamp,v.uv+d*(float2(x,y)*0.25-0.375),0);
    return c * 0.0625;
}

cbuffer Preview : register(b0) { float4 viewport, light; };

// Grade the current SDR viewport once, after either presentation path.
// The fill curve is monotone at both extremes and fixes black and white.
float4 portrait(Quad v) : SV_Target {
    float4 pixel=image.SampleLevel(linearClamp,v.uv,0);
    float3 c=pixel.rgb;
    if (light.z!=0) {
        // Soften small tonal variations without bleeding lips, lashes or
        // hair into the skin. Negative diffusion restores local contrast.
        float2 stepUV=clamp(min(viewport.x,viewport.y)*.0025,1.25,5.0)/viewport.xy;
        float3 sum=0;
        float total=0;
        [unroll] for (int i=-1;i<=1;++i) [unroll] for (int j=-1;j<=1;++j) {
            if (i==0 && j==0) continue;
            float3 delta=image.SampleLevel(linearClamp,v.uv+float2(i,j)*stepUV,0).rgb-c;
            float weight=1-smoothstep(.0025,.026,dot(delta,delta));
            sum+=delta*weight;
            total+=weight;
        }
        c=saturate(c+light.z*sum/(1+total));
    }
    float3 lit=c+(.86*light.x)*c*(1-c);
    float3 response=lit*(1-lit);
    // Let the cooler channel borrow from green in amber light. Reduce
    // the red correction on saturated warm colors to retain skin tone.
    float orange=smoothstep(.035,.28,c.r-c.b);
    lit.r+=light.y*(.48-.44*orange)*response.r;
    float cool=saturate(-light.y);
    lit.b-=light.y*.72*response.b;
    lit.b+=cool*.32*max(lit.g-lit.b,0);
    // Correct the magenta cast of a large blue gain under warm lighting.
    lit.g-=light.y*.28*orange*response.g;
    // A heavily amber shadow has little blue left to amplify. Feather
    // in a neutral fill without raising true black or cooling highlights.
    float shadow=smoothstep(.025,.18,c.r)*(1-smoothstep(.20,.47,c.g));
    lit+=cool*shadow*float3(.034,.047,.046+.039*orange);
    return float4(saturate(lit),pixel.a);
}
struct Colored {float4 position : SV_Position; float4 color : COLOR;};
Colored overlay(float2 xy : POSITION, float4 color : COLOR) {
    Colored v;
    float2 uv=(xy+.5-viewport.zw)/viewport.xy;
    v.position=float4(uv*float2(2,-2)+float2(-1,1),0,1);
    v.color=color.bgra;
    return v;
}
float4 tint(Colored v) : SV_Target {return v.color;}
