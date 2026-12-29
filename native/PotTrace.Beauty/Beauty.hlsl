// Full-range SDR R'G'B' after Rec.709 conversion. No temporal samples.
#ifdef POTTRACE_EVR_PREVIEW
#ifdef POTTRACE_DX11_ADDON
Texture2D<float4> image : register(t0);
Texture2D<float4> area : register(t1);
SamplerState linearClamp : register(s0);
cbuffer Preview : register(b0) { float4 p0, controls, shape; };
#ifdef POTTRACE_BASIC_ADDON
#define smoothing controls.x
#define lift controls.y
#define warmth controls.z
#endif
#define READ_AT(texture, uv) texture.SampleLevel(linearClamp,uv,0)
#define TARGET SV_Target
#else
// The test player's ps_3_0 pass supplies the input size in c0.
sampler s0 : register(s0);
float4 p0 : register(c0);
#ifdef POTTRACE_BASIC_ADDON
float4 basicControls : register(c1);
#define smoothing basicControls.x
#define lift basicControls.y
#define warmth basicControls.z
#endif
#ifdef POTTRACE_FACE_ADDON
sampler area : register(s1);
float4 controls : register(c1);
float4 shape : register(c2);
#endif
#define READ_AT(texture, uv) tex2D(texture,uv)
#define image s0
#define TARGET COLOR
#endif
#define NEIGHBOR_LOOP [loop]
#else
Texture2D<float4> Source : register(t0);
Texture2D<float4> Regions : register(t1);
SamplerState LinearClamp : register(s0);
RWTexture2D<float4> Output : register(u0);
cbuffer Controls : register(b0) {
    float smoothing, lift, warmth, preciseMode;
    float slim, enlarge, body, unused;
};
#define NEIGHBOR_LOOP [unroll]

[numthreads(8,8,1)]
void thumbnail(uint3 id : SV_DispatchThreadID) {
    uint w,h;
    Output.GetDimensions(w,h);
    if (id.x >= w || id.y >= h) return;
    float2 uv=(float2(id.xy)+0.5)/float2(w,h);
    Output[id.xy] = Source.SampleLevel(LinearClamp,uv,0);
}
#endif
static const float3 Luma = float3(0.2126, 0.7152, 0.0722);
#ifdef POTTRACE_MAKEUP
#include "Makeup.hlsli"
#endif

float skinWeight(float3 rgb, float y) {
    float2 chroma = float2((rgb.b-y)/1.8556, (rgb.r-y)/1.5748);
    float2 delta = (chroma - float2(-0.083, 0.108)) / float2(0.098, 0.11);
    float mask = 1 - smoothstep(0.36, 1.0, dot(delta, delta));
    // Dim, cooler skin can have almost no blue difference. Retain a red
    // bias requirement so a neutral grey background stays neutral.
    float2 dim = (chroma - float2(-.012,.045)) / float2(.060,.060);
    float rose = (1 - smoothstep(.36,1.0,dot(dim,dim))) *
        smoothstep(.012,.057,rgb.r-max(rgb.g,rgb.b)) * (1-smoothstep(.52,.70,y));
    mask = max(mask, .85 * rose);
    return mask * smoothstep(0.055, 0.23, y) * (1 - smoothstep(0.76, 0.95, y));
}

float3 tap(float2 coord, float2 halfp) {
#ifdef POTTRACE_DX11_ADDON
    return image.SampleLevel(linearClamp,coord,0).rgb;
#elif defined(POTTRACE_EVR_PREVIEW)
    return tex2Dlod(s0,float4(clamp(coord,halfp,1-halfp),0,0)).rgb;
#else
    return Source.SampleLevel(LinearClamp,coord,0).rgb;
#endif
}

// A strand is darker than both flanks and stays dark along its tangent.
// Reject isolated dark noise and ordinary one-sided shading. Work at the
// display resolution because a strand can be smaller than one mesh texel.
float4 directionalLuma(float2 uv, float2 stepUV, float2 halfp) {
    return float4(dot(tap(uv+float2(stepUV.x,0),halfp),Luma),
                  dot(tap(uv+float2(0,stepUV.y),halfp),Luma),
                  dot(tap(uv+stepUV,halfp),Luma),
                  dot(tap(uv+float2(stepUV.x,-stepUV.y),halfp),Luma));
}

float strandProtection(float2 uv, float2 stepUV, float2 halfp, float centerY) {
    float4 forward = directionalLuma(uv,stepUV,halfp);
    float4 backward = directionalLuma(uv,-stepUV,halfp);
    float4 darkLine = max(centerY,max(forward,backward));
    float4 contrast = min(forward,backward)-darkLine.yxwz;
    float best = max(max(contrast.x,contrast.y),max(contrast.z,contrast.w));
    return smoothstep(.045,.085,best);
}

#ifndef POTTRACE_FACE_ADDON
// The basic pass has no face mesh. A 3x3 guide still sees a single codec
// chroma block, so do not use it to set a large brightness offset.
float toneCoverage(float2 uv, float2 size, float2 halfp, float3 guide) {
    float3 sum = 0;
    float count = 0;
    float2 stride = clamp(min(size.x,size.y)*.0065,5.0,11.0)/size;
    // Rotate the sampling grid relative to horizontal/vertical block edges.
    // Reject dissimilar samples so a cheek cannot tint a nearby background.
    [loop] for (int y=-3;y<=3;++y) {
        [loop] for (int x=-3;x<=3;++x) {
            float2 offset = float2(.866*x-.5*y,.5*x+.866*y);
            float3 sampleColor = tap(uv + offset*stride,halfp);
            float3 diff = sampleColor-guide;
            float2 chroma = abs(diff.rb-diff.gg);
            float weight = (1-smoothstep(.06,.16,abs(diff.g))) *
                           (1-smoothstep(.040,.072,max(chroma.x,chroma.y)));
            sum += weight*sampleColor;
            count += weight;
        }
    }
    float3 field = sum/max(count,1);
    float luma = dot(field,Luma);
    float red = field.r-dot(field.gb,float2(.7,.3));
    // Near-neutral colors are ambiguous in basic mode. Keep the response
    // low there, with a gradual ramp to full strength on warmer skin.
    float confidence = smoothstep(.014+.042*luma,.075+.044*luma,red);
    return min(confidence,skinWeight(field,luma));
}
#endif

#ifdef POTTRACE_EVR_PREVIEW
#ifdef POTTRACE_DX11_ADDON
// SV_Position occupies v0 in the fullscreen VS. Derive UV from the pixel
// center so a cropped viewport never samples outside its source texture.
float4 main(float4 position : SV_Position) : TARGET {
    float2 tex=(position.xy-p0.zw)/p0.xy;
#else
float4 main(float2 tex : TEXCOORD0) : TARGET {
#endif
    float2 stepXY = 1.0 / p0.xy;
    float2 halfp = stepXY * 0.5;
#ifdef POTTRACE_FACE_ADDON
    float4 region = READ_AT(area, tex);
    float2 displacement = (region.ba*255.0 - 128.0)*(0.035/127.0);
    tex = clamp(tex + displacement*(region.g < 0.5 ? shape.y : shape.x), halfp, 1.0-halfp);
    float2 maskPair = READ_AT(area, tex).rg;
    float bodyWeight = saturate((maskPair.g*255.0-128.0)/127.0);
    float makeup = 0;
    if (controls.w > 0) {
        float2 signedMasks = (maskPair*255.0-128.0)/127.0;
        maskPair.r = saturate(signedMasks.x);
        bodyWeight = saturate(-signedMasks.x);
        makeup = signedMasks.y;
    }
    // In the unbaked map G also denotes the jaw. Only a requested body
    // pass with zero facial coverage may treat it as exposed body skin.
    bool bodyPixel = bodyWeight>0 && maskPair.r==0;
    float localWeight = bodyPixel ? bodyWeight : maskPair.r;
    float smoothing = clamp(controls.x + (bodyPixel ? shape.z : 0),-1,1);
    float lift = clamp(controls.y + (bodyPixel ? shape.w : 0),-1,1);
    float warmth = controls.z;
#endif
    float4 center = READ_AT(image, tex);
    float2 uv = tex;
    float2 size = p0.xy;
#else
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    Source.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    int2 p = int2(id.xy);
    float4 center = Source[p];
    float2 uv = (float2(p)+0.5) / float2(w,h);
    float2 size = float2(w,h);
    float2 stepXY = 1.0 / size;
    float2 halfp = stepXY * .5;
    float localWeight = 0;
    if (preciseMode > 0) {
        float4 region = Regions.SampleLevel(LinearClamp,uv,0);
        float2 offset = region.zw * (region.y < 0 ? enlarge : slim);
        if (any(offset != 0)) {
            uv += offset;
            center.rgb = Source.SampleLevel(LinearClamp,uv,0).rgb;
            region = Regions.SampleLevel(LinearClamp,uv,0);
        }
        localWeight = max(region.x,0) + body * max(-region.x,0);
    }
#endif
#ifdef POTTRACE_FACE_ADDON
    float3 pigment = makeup*float3(.165,-.078,-.026);
#ifdef POTTRACE_MAKEUP
    // Source, skin mask and all paint planes share the final warped UV.
    Coverage paint=coverageAt(uv);
    if (smoothing==0 && lift==0 && warmth==0) localWeight=0;
    if (localWeight<=0 && !covered(paint)) return float4(saturate(center.rgb+pigment),center.a);
    if (localWeight<=0) smoothing=0;
#else
    if (localWeight<=0) return float4(saturate(center.rgb+pigment),center.a);
#endif
#elif !defined(POTTRACE_EVR_PREVIEW)
    if (preciseMode>0 && localWeight<=0) { Output[p]=center; return; }
#endif
    // First remove fine grain from the guide itself. Driving the lift curve
    // or the skin gate directly with a noisy pixel amplifies shadow noise.
    float3 nearSum = center.rgb, wideSum = 0;
    float nearCount = 1, wideCount = 0, edge = 0;
    float radius = clamp(min(size.x,size.y)/135.0,6.0,12.0);
    NEIGHBOR_LOOP for (int j=-1; j<=1; ++j) {
        NEIGHBOR_LOOP for (int i=-1; i<=1; ++i) {
            if (i==0 && j==0) continue;
            float radial = i*j == 0 ? 1 : 0.75;
            float2 dir = float2(i,j);
            float3 neighbor = tap(uv + dir*stepXY,halfp);
            float contrast = length(neighbor - center.rgb);
            float weight = (1 - smoothstep(.11,.26,contrast)) * radial;
            edge = max(edge, contrast);
            nearSum += neighbor * weight;
            nearCount += weight;
            if (smoothing > 0) {
                // Rotate the outer ring to avoid repeated rows of samples.
                // Block long taps when a nearer tap crosses a contour.
                float3 mid = tap(uv + dir*stepXY*(radius*.5),halfp);
                float2 ray = (dir+.32*float2(-j,i))*radial;
                float3 farColor = tap(uv + ray*stepXY*radius,halfp);
                float middle = weight*(1-smoothstep(.115,.245,length(mid-center.rgb)));
                float path = middle*(1-smoothstep(.11,.225,length(farColor-center.rgb)));
                float outer = path*(.35 + 1.55*smoothing);
                wideSum += mid*middle + farColor*outer;
                wideCount += middle + outer;
                // Reserve the broadest scale for close-ups at high strength.
                // Tighten the color gate as the sampling distance increases.
                if (smoothing > .45) {
                    float3 broad = tap(uv + ray*stepXY*(1.75*radius),halfp);
                    float weight4 = path * (1-smoothstep(.105,.185,length(broad-center.rgb)))
                        * (2.15*smoothstep(.45,1.0,smoothing));
                    wideSum += broad*weight4;
                    wideCount += weight4;
                }
            }
        }
    }
    float3 guide = nearSum/nearCount;
    float y = dot(guide,Luma);
    float mask = skinWeight(guide,y);
#ifdef POTTRACE_FACE_ADDON
    mask = localWeight * smoothstep(.04,.18,y) * (1-smoothstep(.80,.97,y));
#elif !defined(POTTRACE_EVR_PREVIEW)
    if (preciseMode>0) mask = localWeight * smoothstep(.04,.18,y) * (1-smoothstep(.80,.97,y));
#endif
    float contour = 1 - smoothstep(.18,.34,edge);
    // Integer steps keep bilinear filtering from erasing diagonal strands.
    float strandStep = clamp(floor(.45*radius+.5),3,4);
    float centerY = dot(center.rgb,Luma);
    float hair = 0;
#ifdef POTTRACE_MAKEUP
    [branch] if (localWeight>0 || paint.lip.r>0 || any(paint.face) || paint.detail.r>0) {
#endif
    hair = strandProtection(uv,stepXY*strandStep,halfp,centerY);
#if defined(POTTRACE_FACE_ADDON) || !defined(POTTRACE_EVR_PREVIEW)
    // A lock wider than the first ring can still cover a mesh texel.
    // Keep the two-sided and along-strand tests at the larger scale so
    // round blemishes and one-sided cheek shading remain treatable.
#ifndef POTTRACE_FACE_ADDON
    if (preciseMode>0)
#endif
    {
        float broadStep = clamp(floor(radius+.5),6,11);
        hair = max(hair,strandProtection(uv,stepXY*broadStep,halfp,centerY));
    }
#endif
#ifdef POTTRACE_MAKEUP
    }
    // Lips and eyelids are outside the ordinary skin mask. Protect fine
    // strands without erasing valid pigment along the mouth or lash line.
    paint.lip.r *= 1 - hair;
    paint.face.b *= 1 - hair;
#endif
    contour *= 1 - hair;
    mask *= contour;
    float3 base = (nearSum+wideSum)/(nearCount+wideCount);
    float blend = smoothing*(1.9-.9*abs(smoothing));
    // Suppress fine luma and color noise even with the smoothing slider at
    // zero. Only the smoothing control introduces the broader skin filter.
    float denoise = abs(lift)*(.55+.23*(1-smoothstep(.25,.72,y)));
    float3 clean = lerp(center.rgb,guide,denoise);
    float3 detail = lerp(clean,base,.98*blend) - center.rgb;
    // Reverse smoothing restores local detail without a wide halo.
    if (smoothing<0) detail = (center.rgb-guide)*(-1.4*smoothing);
    float light = lift * .42 * y * (1-y);
    float3 tone = warmth * float3(0.065, -0.011, -0.081);
#ifdef POTTRACE_FACE_ADDON
    tone += lift * .16 * (y-guide);
#endif
    float3 correction = mask*(detail+light+tone);
#ifdef POTTRACE_FACE_ADDON
    correction += pigment;
#else
    bool basicTone = lift!=0 || warmth!=0;
#ifndef POTTRACE_EVR_PREVIEW
    basicTone = basicTone && preciseMode<=0;
#endif
    if (basicTone) {
        float coverage = toneCoverage(uv,size,halfp,guide);
        correction = mask*detail + (contour*coverage)*(light+tone);
    }
#endif
    float4 result = float4(saturate(center.rgb + correction), center.a);
#ifdef POTTRACE_MAKEUP
    [branch] if (covered(paint)) {
        // Both the lift denoiser and smoothing blend remove fine detail.
        // Negative smoothing bypasses the denoiser and restores it instead.
        float removed=smoothing<0?1.4*smoothing:lerp(denoise,1,.98*blend);
        result.rgb=applyMakeup(paint,result.rgb,center.rgb,guide,contour,1-mask*removed);
    }
#endif
#ifdef POTTRACE_EVR_PREVIEW
    return result;
#else
    Output[p] = result;
#endif
}
