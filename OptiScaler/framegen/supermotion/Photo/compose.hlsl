// D3D12 SDR adapter for Uplift's change-field and look functions.
// Native private textures, no ReShade uniforms or previous-frame split mask.
#include "look_common.hlsli"
cbuffer PhotoConstants : register(b0) {
    uint widthPx, heightPx, useFaces, showMask;
    float amount, colourMix, detailGain, toneGain;
    float splitAt, threshold, exposureEv, autoWeight;
};
Texture2D<float4> originalTex : register(t0);
Texture2D<float4> resultTex : register(t1);
Texture2D<float4> firstTex : register(t2);
Texture2D<float4> protectedTex : register(t3);
Texture2D<float4> meterTex : register(t4);
RWTexture2D<float4> photoOut : register(u0);

float4 EditAt(int2 p) {
    return ChangeField(ENCODING_SRGB,originalTex[p].rgb,resultTex[p].rgb,true);
}

[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
    if (id.x>=widthPx || id.y>=heightPx) return;
    int2 p=int2(id.xy), hi=int2(widthPx,heightPx)-1;
    float4 base=originalTex[p];
    if (float(id.x)+0.5 < splitAt*widthPx) { photoOut[p]=base; return; }
    float4 field=EditAt(p);
    float3 low=0;
    float peak=field.w, weightSum=0, coverage=0;
    // Small, edge-aware neighbourhood in place of Uplift's full pyramid.
    [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        int2 q=clamp(p+int2(x,y)*2,int2(0,0),hi);
        float4 f=EditAt(q);
        float w=exp2(-abs(field.w-f.w)*2);
        low+=f.xyz*w; weightSum+=w; peak=max(peak,f.w);
        if(useFaces) {
            float3 delta=abs(firstTex[q].rgb-protectedTex[q].rgb);
            coverage+=w*smoothstep(threshold,threshold*3,max(delta.x,max(delta.y,delta.z)));
        }
    }
    low/=max(weightSum,0.001);
    float mask=saturate(coverage*1.8/max(weightSum,0.001));
    float3 src=SrgbDecode(base.rgb);
    ShapeInput inputField={low.x,field.x-low.x,low.yz,field.yz-low.yz,low.x,peak,field.w,Chroma(LinearToOkLab(src))};
    ShapeSettings shape={toneGain,detailGain,0.45,1,1,1,1,1,1,1,amount,0,0,0};
    float3 edit=ShapeChange(inputField,shape,true);
    if(useFaces) {
        float3 safeEdit=ChangeField(ENCODING_SRGB,base.rgb,protectedTex[p].rgb,true).xyz;
        edit=lerp(edit,safeEdit*amount,mask);
    }
    float3 light=Rebuild(ENCODING_SRGB,src,edit,1,colourMix,OPTION_NEAR_BLACK_GUARD,0);
    float ev=exposureEv+autoWeight*clamp(meterTex[uint2(0,0)].y,-1.5,1.5);
    float3 rgb=SrgbEncode(saturate(light*exp2(ev)));
    if(showMask && useFaces) rgb=lerp(rgb,float3(1,0.1,0.45),mask*0.8);
    photoOut[p]=float4(all(isfinite(rgb))?saturate(rgb):base.rgb,base.a);
}
