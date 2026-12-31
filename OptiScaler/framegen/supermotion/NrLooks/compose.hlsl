// SDR receiver composition. No capture hooks or additional NGX evaluations.
#include "look_common.hlsli"
cbuffer LookConstants : register(b0) {
    uint widthPx, heightPx, mode, padding0;
    float amount, colourMix, detailGain, toneGain;
    float splitAt, padding1, exposureEv, autoWeight;
};
Texture2D<float4> originalTex : register(t0);
Texture2D<float4> resultTex : register(t1);
Texture2D<float4> meterTex : register(t4);
RWTexture2D<float4> targetTex : register(u0);

// Adaptation of the RenoDX-derived composition in the NODIX DLSS-NR
// shader (see THIRD_PARTY.md). Here the input is already an SDR proxy.
// No second HDR encode. Preserve source chroma for a luma-only transfer.
float3 RenoCompose(float3 src,float3 model) {
    float y=Luminance(src), m=Luminance(model);
    if(m<=1e-5) return src;
    const float floorY=1.0/512.0;
    float3 blend=lerp(src,model,saturate(amount));
    float ratio=(Luminance(blend)+floorY)/(y+floorY);
    float bounded=clamp(pow(max(ratio,1e-6),max(1.0,amount)),0.25,4.0);
    float3 adjusted=blend*(bounded/max(ratio,1e-6));
    float3 lab=LinearToOkLab(adjusted);
    float2 hue=LinearToOkLab(model).yz;
    if(length(hue)>1e-5) lab.yz=lerp(lab.yz,normalize(hue)*length(lab.yz),saturate(amount));
    return GamutClip(lerp(src*bounded,OkLabToLinear(lab),saturate(colourMix)));
}
float4 EditAt(int2 p) {
    return ChangeField(ENCODING_SRGB,originalTex[p].rgb,resultTex[p].rgb,true);
}
float3 GitcCompose(int2 p,float3 src) {
    int2 hi=int2(widthPx,heightPx)-1;
    float4 field=EditAt(p);
    float3 low=0;
    float peak=field.w, weightSum=0;
    [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        int2 q=clamp(p+int2(x,y)*2,int2(0,0),hi);
        float4 f=EditAt(q);
        float w=exp2(-abs(field.w-f.w)*2);
        low+=f.xyz*w; weightSum+=w; peak=max(peak,f.w);
    }
    low/=max(weightSum,0.001);
    ShapeInput inputField={low.x,field.x-low.x,low.yz,field.yz-low.yz,low.x,peak,field.w,Chroma(LinearToOkLab(src))};
    ShapeSettings shape={toneGain,detailGain,0.45,1,1,1,1,1,1,1,amount,0,0,0};
    return Rebuild(ENCODING_SRGB,src,ShapeChange(inputField,shape,true),1,colourMix,OPTION_NEAR_BLACK_GUARD,0);
}
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
    if (id.x>=widthPx || id.y>=heightPx) return;
    int2 p=int2(id.xy);
    float4 base=originalTex[p];
    if (float(id.x)+0.5 < splitAt*widthPx) { targetTex[p]=resultTex[p]; return; }
    float3 src=SrgbDecode(base.rgb), light;
    [branch] if(mode==1) light=RenoCompose(src,SrgbDecode(resultTex[p].rgb));
    else light=GitcCompose(p,src);
    float ev=exposureEv;
    if(autoWeight>0) ev+=autoWeight*clamp(meterTex[uint2(0,0)].y,-1.5,1.5);
    float3 rgb=SrgbEncode(saturate(light*exp2(ev)));
    targetTex[p]=float4(all(isfinite(rgb))?saturate(rgb):base.rgb,base.a);
}
