// lf_hdr_shaders.h - the HDR shaders: the source pass (half float or 10-bit
// to what the network takes) and the output pass (the network's change
// applied to the HDR picture, PQ encoding for an HDR swap chain).
#pragma once

// HDR10 output remains HDR. Optional SDR recorders receive a tone-mapped copy.

// ST.2084 BT.2020 -> linear Rec.709, in units of 80 nits.
#define NODIX_GAME_PQ \
    "float3 DecodeGamePQ(float3 code)\n" \
    "{\n" \
    "    float3 p = pow(saturate(code), 32.0 / 2523.0);\n" \
    "    float3 v = max(p - 3424.0 / 4096.0, 0.0) /\n" \
    "               max(2413.0 / 128.0 - (2392.0 / 128.0) * p, 1e-6);\n" \
    "    float3 wide = 125.0 * pow(v, 16384.0 / 2610.0);\n" \
    "    return mul(float3x3(1.660491, -.587641, -.072850,\n" \
    "                        -.124550, 1.132900, -.008350,\n" \
    "                        -.018151, -.100579, 1.118730), wide);\n" \
    "}\n"
static const char kHdrInHlsl[] = NODIX_GAME_PQ R"hlsl(
float ToLinear1(float c) { return c <= .04045 ? c / 12.92 : pow(max((c + .055) / 1.055, 0), 2.4); }
float3 SrgbToLinear(float3 v) { return float3(ToLinear1(v.r), ToLinear1(v.g), ToLinear1(v.b)); }
float ToSrgb1(float c) { return c <= .0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - .055; }
float3 LinearToSrgb(float3 v) { v = max(v, 0); return float3(ToSrgb1(v.r), ToSrgb1(v.g), ToSrgb1(v.b)); }
float Brightest(float3 v) { return max(0, max(v.r, max(v.g, v.b))); }

// An HDR picture as SDR on an HDR screen (the app's HDR switch off). Round 33, measured on a game in HDR
// (tests\hdrgame.exe, hdrcheck.ps1): colours outside sRGB had their negative parts cut off, which made them
// stronger and brighter than the game drew them (a deep red 60 nits shown at 85), and the knee began at 0.8 of
// SDR white, so the game's SDR white itself came out 7% dim. Now a colour outside sRGB goes towards the grey of
// its own brightness until it is inside (brightness kept), and only what is above nine tenths of SDR white is
// bent towards it.
float3 ScRgbToSdr(float3 c, float white)
{
    float3 v = c / max(white, 1e-3);
    const float y = max(dot(v, float3(.2126, .7152, .0722)), 0);
    const float least = min(v.r, min(v.g, v.b));
    if (least < 0) v = y + (v - y) * (y / max(y - least, 1e-6));
    v = max(v, 0);
    float top = Brightest(v);
    if (top > .9) { float kept = .9 + .1 * (1 - exp(-(top - .9) / .1)); v *= kept / top; }
    return LinearToSrgb(saturate(v));
}

Texture2D<float4> source : register(t0);
RWTexture2D<float4> target : register(u0);
cbuffer Source : register(b0) { uint floatMode; float white; uint upsideDown; };

[numthreads(8, 8, 1)]
void CSMain(uint3 cell : SV_DispatchThreadID)
{
    uint w, h;
    target.GetDimensions(w, h);
    if (cell.x >= w || cell.y >= h) return;
    int2 from = upsideDown ? int2(w - 1 - cell.x, h - 1 - cell.y) : int2(cell.xy);
    float4 c = source.Load(int3(from, 0));
    if (floatMode == 3) c.rgb = DecodeGamePQ(c.rgb);
    if (floatMode == 1 || floatMode == 3) c = float4(LinearToSrgb(max(c.rgb, 0) / (max(white, 1e-3) + Brightest(c.rgb))), 1);
    else if (floatMode == 2) c = float4(ScRgbToSdr(c.rgb, white), 1);
    target[cell.xy] = c;
}
)hlsl";

static const char kHdrOutHlsl[] = NODIX_GAME_PQ R"hlsl(
float ToLinear1(float c) { return c <= .04045 ? c / 12.92 : pow(max((c + .055) / 1.055, 0), 2.4); }
float3 SrgbToLinear(float3 v) { return float3(ToLinear1(v.r), ToLinear1(v.g), ToLinear1(v.b)); }
float ToSrgb1(float c) { return c <= .0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - .055; }
float3 LinearToSrgb(float3 v) { v = max(v, 0); return float3(ToSrgb1(v.r), ToSrgb1(v.g), ToSrgb1(v.b)); }
float Brightest(float3 v) { return max(0, max(v.r, max(v.g, v.b))); }

Texture2D<float4> screenPic : register(t0);
Texture2D<float4> netBefore : register(t1);
Texture2D<float4> netAfter : register(t2);
Texture2D<float4> reducedPic : register(t3);
Texture2D<float> guidePic : register(t4);
SamplerState linearClamp : register(s0);
RWTexture2D<float4> resolvedPic : register(u1);
RWTexture2D<float4> target : register(u0);
cbuffer Output : register(b0) { float white; uint untouched; uint divider; uint displayMode; };

// netAfter is the fully composed linear scRGB scene on the receiver.
// Use one gain for RGB to retain chromaticity and signed wide-gamut values.
float PostLuma(float3 rgb)
{
    return max(0.0, dot(rgb, float3(.2126,.7152,.0722)));
}
float3 PostSharpen(float3 rgb, int2 p, int2 hi, float strength)
{
    float y=PostLuma(rgb);
    float4 n;
    n.x=PostLuma(netAfter.Load(int3(max(p-int2(1,0),0),0)).rgb);
    n.y=PostLuma(netAfter.Load(int3(min(p+int2(1,0),hi),0)).rgb);
    n.z=PostLuma(netAfter.Load(int3(max(p-int2(0,1),0),0)).rgb);
    n.w=PostLuma(netAfter.Load(int3(min(p+int2(0,1),hi),0)).rgb);
    float lo=min(min(n.x,n.y),min(n.z,n.w));
    float top=max(max(n.x,n.y),max(n.z,n.w));
    float paper=max(white,1e-3);
    float contrast=(max(y,top)-min(y,lo))/max(max(y,top),.01*paper);
    float weight=smoothstep(.004,.04,contrast)*(1-.85*smoothstep(.45,.95,contrast));
    weight*=smoothstep(.002,.025,y/paper)*(1-.8*smoothstep(2,8,y/paper));
    float delta=(y-dot(n,float4(.25,.25,.25,.25)))*strength*weight;
    // Bound halos without clipping HDR to diffuse white or crushing blacks.
    float cap=min(.12*y,.18*(max(y,top)-min(y,lo)));
    float gain=1+clamp(delta,-cap,cap)/max(y,1e-5);
    return isfinite(gain) ? clamp(rgb*gain,-65504,65504) : rgb;
}

float3 ToPq(float3 rgb709)
{
    float3 rgb2020 = mul(float3x3(.627404, .329283, .043313,
                                  .069097, .919540, .011362,
                                  .016391, .088013, .895595), rgb709);
    float3 y = pow(saturate(rgb2020 * .008), 2610.0 / 16384.0);
    return pow((3424.0 / 4096.0 + (2413.0 / 128.0) * y) / (1 + (2392.0 / 128.0) * y), 2523.0 / 32.0);
}

[numthreads(8, 8, 1)]
void CSMain(uint3 cell : SV_DispatchThreadID)
{
    uint w, h;
    target.GetDimensions(w, h);
    if (cell.x >= w || cell.y >= h) return;
    if ((displayMode & 32) != 0) {
        // Compare with native HDR10 before NR, local SR and sharpening.
        if (divider!=0xffffffffu && cell.x<divider) {
            float3 original=screenPic.Load(int3(cell.xy,0)).rgb;
            target[cell.xy]=float4((displayMode&2) ? original : DecodeGamePQ(original),1);
            return;
        }
        float3 scene=netAfter.Load(int3(cell.xy,0)).rgb;
        uint sharpPct=(displayMode>>8)&255u;
        [branch] if (sharpPct!=0)
            scene=PostSharpen(scene,int2(cell.xy),int2(w,h)-1,sharpPct*.01);
        target[cell.xy]=float4((displayMode & 2) ? ToPq(scene) : scene,1);
        return;
    }
    float3 screen = screenPic.Load(int3(cell.xy, 0)).rgb;
    float3 before = SrgbToLinear(netBefore.Load(int3(cell.xy, 0)).rgb);
    float3 edited = netAfter.Load(int3(cell.xy, 0)).rgb;
    if (displayMode & 16) {
        // Match ScaleResolve mode 2, including the UNORM8 round trip for FG.
        float2 uv=(float2(cell.xy)+0.5)/float2(w,h);
        float4 base=netBefore.Load(int3(cell.xy,0));
        float3 change=clamp(base.rgb-reducedPic.SampleLevel(linearClamp,uv,0).rgb,-.06,.06);
        uint zw,zh;
        guidePic.GetDimensions(zw,zh);
        int2 hi=int2(zw,zh)-1;
        int2 q=min(int2(uv*float2(zw,zh)),hi);
        float z=guidePic[q];
        float dx=max(abs(z-guidePic[max(q-int2(1,0),0)]),abs(z-guidePic[min(q+int2(1,0),hi)]));
        float dy=max(abs(z-guidePic[max(q-int2(0,1),0)]),abs(z-guidePic[min(q+int2(0,1),hi)]));
        change*=1.0-smoothstep(.02,.09,max(dx,dy)/max(abs(z),.001));
        edited=round(saturate(edited+change)*255.0)/255.0;
        resolvedPic[cell.xy]=float4(edited,base.a);
    }
    float3 after = SrgbToLinear(edited);
    bool keep = untouched || (divider != 0xffffffff && cell.x < divider);
    if (displayMode & 8) {
        if ((displayMode & 2) && (keep || all(before == after))) {
            target[cell.xy] = float4(screen, 1);
            return;
        }
        screen = DecodeGamePQ(screen);
    }
    float3 delta=after-before;
    float peak=max(Brightest(screen),0.0);
    float limit=lerp(.45,.12,smoothstep(.8,5.0,peak/max(white,.001)));
    delta*=rsqrt(1.0+dot(delta,delta)/(limit*limit));
    float3 outRgb = keep ? screen : screen + (white + peak)*delta;
    if (!untouched && divider != 0xffffffff && cell.x >= divider && cell.x < divider + 2)
        outRgb = white * SrgbToLinear(float3(118.0 / 255.0, 185.0 / 255.0, 0));
    // Not kept as HDR: the SDR picture in linear light. With the linear
    // output picked (bit 4) its white is the screen's SDR white, so on an
    // HDR desktop it is as bright as every other SDR window.
    if (!(displayMode & 1)) outRgb = (keep ? before : after) * ((displayMode & 4) ? white : 1.0);
    if (displayMode & 2) outRgb = ToPq(outRgb);
    target[cell.xy] = float4(clamp(outRgb, -65504, 65504), 1);
}
)hlsl";
