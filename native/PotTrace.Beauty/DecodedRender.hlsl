// BT.601 or BT.709 SDR 4:2:0. Y on top, side-by-side U and V below.
// Apply RGB deltas to the original planes. Unchanged pixels do not undergo
// a second chroma resampling or a lossy range conversion.
Texture2D<float> planes : register(t0);
Texture2D<float4> original : register(t1);
Texture2D<float4> adjusted : register(t2);
cbuffer Color : register(b0) { float4 conversion; };
float3 weights() {
    return float3(conversion.x,1-conversion.x-conversion.y,conversion.y);
}
float4 unpack(float4 position:SV_Position) : SV_Target {
    uint w,h;
    planes.GetDimensions(w,h);
    h=h*2/3;
    uint2 xy=uint2(position.xy);
    uint2 chroma=xy/2+uint2(0,h);
    float black=conversion.z==219 ? 16 : 0;
    float y=(planes[xy]*255-black)/conversion.z;
    float cb=(planes[chroma]*255-128)/conversion.w;
    float cr=(planes[chroma+uint2(w/2,0)]*255-128)/conversion.w;
    float3 k=weights();
    float r=y+2*(1-k.x)*cr, b=y+2*(1-k.z)*cb;
    return float4(r,(y-k.x*r-k.z*b)/k.y,b,1);
}
float3 delta(uint2 xy) {
    return adjusted[xy].rgb-original[xy].rgb;
}
float packDelta(float4 position:SV_Position) : SV_Target {
    uint w,h;
    original.GetDimensions(w,h);
    uint2 xy=uint2(position.xy);
    float3 k=weights();
    float base=planes[xy];
    if (xy.y<h) return base+dot(k,delta(xy))*conversion.z/255;
    bool blue=xy.x<w/2;
    uint2 p=uint2(xy.x%(w/2),xy.y-h)*2;
    float3 d=.25*(delta(p)+delta(p+uint2(1,0))+delta(p+uint2(0,1))+delta(p+uint2(1,1)));
    float y=dot(k,d);
    float c=blue ? (d.b-y)/(1-k.z) : (d.r-y)/(1-k.x);
    return base+c*.5*conversion.w/255;
}
