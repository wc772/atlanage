R"HLSL(
cbuffer Material : register(b0) {
    int2 extent, origin;
    int2 size; int corner, bend;
    uint tint; int density, light, blur;
    int2 hot; int radius, axis;
};
Texture2D<uint> source : register(t0);
RWTexture2D<uint> result : register(u0);
uint4 channels(uint p) { return (p >> uint4(16,8,0,24)) & 255; }
uint packed(uint4 c) { return (c.a<<24)|(c.r<<16)|(c.g<<8)|c.b; }
uint readAt(int2 q) { return source.Load(int3(clamp(q,0,extent-1),0)); }

// 水平和垂直滤波均在预乘空间内完成。整数舍入与内置画布一致。
[numthreads(16,16,1)]
void soften(uint3 id : SV_DispatchThreadID) {
    int2 q = id.xy;
    if (any(q >= extent)) return;
    uint4 sum = 0;
    int2 step = axis == 0 ? int2(1,0) : int2(0,1);
    [loop] for (int i=-radius; i<=radius; i++) sum += channels(readAt(q+step*i));
    result[q] = packed((sum+(uint)radius)/(uint)(radius*2+1));
}

uint4 over(uint4 base, uint3 rgb, uint opacity) {
    if (opacity == 0) return base;
    uint a = opacity + base.a * (255-opacity)/255;
    uint3 c = (rgb*opacity*255 + base.rgb*base.a*(255-opacity))/(255*a);
    return uint4(min(c,255),a);
}
[numthreads(16,16,1)]
void lens(uint3 id : SV_DispatchThreadID) {
    int2 q = id.xy;
    if (any(q >= extent)) return;
    float2 uv = q-origin+.5-size*.5;
    float2 z = abs(uv)-size*.5+corner;
    float2 outside = max(z,0);
    float len = length(outside);
    float d = len+min(max(z.x,z.y),0)-corner;
    if (d >= .5) { result[q]=0; return; }
    float2 normal = len > 0 ? outside/max(len,.0001) : (z.x>z.y ? float2(1,0) : float2(0,1));
    normal *= float2(uv.x<0 ? -1 : 1, uv.y<0 ? -1 : 1);
    float rim = saturate(1+d/clamp(corner*3/4+4,4,38));
    float offset = bend*rim*rim;
    float2 samplePos = q-normal*offset+.5;
    uint4 c = channels(readAt((int2)samplePos));
    if (c.a > 0 && c.a < 255) c.rgb = min(255,c.rgb*255/c.a);
    if (offset > 1 && c.a == 255) {
        float2 shift = normal*(offset*.105);
        uint4 red = channels(readAt((int2)(samplePos-shift)));
        uint4 blue = channels(readAt((int2)(samplePos+shift)));
        if (red.a==255 && blue.a==255) { c.r=red.r; c.b=blue.b; }
    }
    c = over(c,channels(tint).rgb,(density*255+50)/100);
    float incidence = dot(normal,float2(-.6,.8));
    float shine = .045+.08*(uv.y/size.y+.5)+rim*rim*(.12+.13*incidence)
                + saturate(1.85+d)*(.32+.58*incidence*incidence+.18*incidence);
    if (all(hot>=0)) {
        float2 delta = q-hot;
        shine += (.29+.55*rim)/(1+dot(delta,delta)*.00028);
    }
    c = over(c,uint3(255,255,255),(uint)(255*saturate(shine*light*.01)));
    c.a = (uint)(c.a*saturate(.5-d)+.5);
    result[q] = packed(c);
}
)HLSL"
