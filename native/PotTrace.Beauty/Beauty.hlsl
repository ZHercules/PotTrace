// Full-range SDR R'G'B' after Rec.709 conversion. No temporal samples.
Texture2D<float4> Source : register(t0);
RWTexture2D<float4> Output : register(u0);
cbuffer Controls : register(b0) {
    float smoothing, lift, warmth, unused;
};
static const float3 Luma = float3(0.2126, 0.7152, 0.0722);

float skinWeight(float3 rgb, float y) {
    float2 chroma = float2((rgb.b-y)/1.8556, (rgb.r-y)/1.5748);
    float2 delta = (chroma - float2(-0.083, 0.108)) / float2(0.098, 0.11);
    float mask = 1 - smoothstep(0.36, 1.0, dot(delta, delta));
    return mask * smoothstep(0.055, 0.23, y) * (1 - smoothstep(0.76, 0.95, y));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    Source.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    int2 p = int2(id.xy);
    float4 center = Source[p];
    float y = dot(center.rgb, Luma);
    float mask = skinWeight(center.rgb, y);
    if (mask <= 0) {
        Output[p] = center;
        return;
    }
    float sum = 0, count = 0, edge = 0;
    [unroll] for (int j=-1; j<=1; ++j) {
        [unroll] for (int i=-1; i<=1; ++i) {
            int2 q = clamp(p + int2(i,j), int2(0,0), int2(w,h)-1);
            float3 neighbor = Source[q].rgb;
            float d = dot(neighbor, Luma) - y;
            float contrast = length(neighbor - center.rgb);
            float weight = (1 - smoothstep(0.06, 0.19, contrast)) * (i*j == 0 ? 1 : 0.7);
            edge = max(edge, contrast);
            sum += d * weight;
            count += weight;
        }
    }
    mask *= 1 - smoothstep(0.12, 0.32, edge);
    float detail = smoothing * 0.78 * sum / max(count, 1);
    float light = lift * 0.36 * y * (1-y);
    float3 tone = warmth * float3(0.041, -0.007, -0.052);
    Output[p] = float4(saturate(center.rgb + mask * (detail + light + tone)), center.a);
}
