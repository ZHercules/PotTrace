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

cbuffer Preview : register(b0) { float4 viewport; };
struct Colored {float4 position : SV_Position; float4 color : COLOR;};
Colored overlay(float2 xy : POSITION, float4 color : COLOR) {
    Colored v;
    float2 uv=(xy+.5-viewport.zw)/viewport.xy;
    v.position=float4(uv*float2(2,-2)+float2(-1,1),0,1);
    v.color=color.bgra;
    return v;
}
float4 tint(Colored v) : SV_Target {return v.color;}
