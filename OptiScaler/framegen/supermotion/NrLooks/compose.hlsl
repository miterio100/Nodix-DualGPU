// Model edits are measured in proxy space and reconstructed on the native HDR scene.
#include "look_common.hlsli"
#include "ModelCurves.hlsli"
cbuffer LookConstants : register(b0) {
    uint widthPx, heightPx, mode, nativeHdr;
    float amount, colourMix, detailGain, toneGain;
    float splitAt, whiteScale, exposureEv, autoWeight;
    float highlightGuard, shadowGuard, previewSplit, unusedPad;
    uint previewWidth, previewHeight, previewPass, reservedValue;
    float haloGain, brightenGain, darkenGain, hueGain;
    float chromaGain, lowGain, midGain, highGain;
    float upLimit, downLimit, chromaLimit; uint inputCurve;
    float photoEnabled, faceAmount, localContrast, rollAmount;
    float bloomAmount, vignetteAmount, grainAmount, photoPadding;
};
Texture2D<float4> originalTex : register(t0);
Texture2D<float4> resultTex : register(t1);
Texture2D<float4> nativeTex : register(t2);
Texture2D<float4> previewTex : register(t3);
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
    return ChangeField(nativeHdr!=0 ? ENCODING_SCRGB : ENCODING_SRGB,EditCode(originalTex[p].rgb,inputCurve),EditCode(resultTex[p].rgb,inputCurve),true);
}
float3 GitcChange(int2 p,float3 src,bool sdr) {
    int2 hi=int2(widthPx,heightPx)-1;
    float4 field=EditAt(p);
    float3 low=0;
    float peak=field.w, weightSum=0;
    [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        int2 q=clamp(p+int2(x,y)*max(1,int(reservedValue)),int2(0,0),hi);
        float4 f=EditAt(q);
        float w=exp2(-abs(field.w-f.w)*2);
        low+=f.xyz*w; weightSum+=w; peak=max(peak,f.w);
    }
    low/=max(weightSum,0.001);
    ShapeInput inputField={low.x,field.x-low.x,low.yz,field.yz-low.yz,low.x,peak,field.w,Chroma(LinearToOkLab(src))};
    ShapeSettings shape={toneGain,detailGain,haloGain,brightenGain,darkenGain,chromaGain,hueGain,
        lowGain,midGain,highGain,amount,upLimit,downLimit,chromaLimit};
    return ShapeChange(inputField,shape,sdr);
}
// Scene units here are multiples of diffuse white. Preserve signed BT.709
// components until conversion back to BT.2020. Never tone map the base twice.
float3 SceneLook(int2 p,float3 scene,float3 proxy,float3 model,bool raw) {
    float lum=max(Luminance(scene),0.0);
    float guard=(1-shadowGuard*(1-smoothstep(0.0,.045,lum)))*
                (1-highlightGuard*smoothstep(1.0,6.0,lum));
    float3 edit;
    [branch] if (!raw && mode==2) edit=GitcChange(p,scene,false);
    else edit=ChangeField(ENCODING_SCRGB,proxy,model,true).xyz*(raw?1:amount);
    if (all(edit==0)) return scene;
    // Smoothly compress extreme changes in stops, leaving small edits intact.
    float limit=lerp(.65,3.0,guard);
    edit.x=edit.x*rsqrt(1.0+(edit.x/limit)*(edit.x/limit));
    edit*=guard;
    if (!raw && mode==1) {
        float3 lumaOnly=scene*exp2(edit.x);
        float3 colored=Rebuild(ENCODING_SCRGB,scene,edit,1,1,OPTION_NEAR_BLACK_GUARD,1.5);
        return lerp(lumaOnly,colored,colourMix);
    }
    return Rebuild(ENCODING_SCRGB,scene,edit,1,raw?1:colourMix,OPTION_NEAR_BLACK_GUARD,1.5);
}
float3 Preview(float2 uv) {
    float2 pos=uv*float2(previewWidth,previewHeight)-.5;
    int2 q=int2(floor(pos)), hi=int2(previewWidth,previewHeight)-1;
    float2 f=frac(pos);
    return lerp(lerp(previewTex[clamp(q,0,hi)].rgb,previewTex[clamp(q+int2(1,0),0,hi)].rgb,f.x),
                lerp(previewTex[clamp(q+int2(0,1),0,hi)].rgb,previewTex[clamp(q+1,0,hi)].rgb,f.x),f.y);

}
// Scene-linear processing in units of diffuse white. No extra transfer or history.
float SkinAffinity(float3 lab) {
    float c=length(lab.yz);
    float warm=dot(lab.yz/max(c,1e-5),float2(.67,.742));
    float sat=c/max(lab.x,.04);
    return smoothstep(.80,.97,warm)*smoothstep(.02,.075,sat)*
        (1-smoothstep(.25,.45,sat))*smoothstep(.12,.32,lab.x)*(1-smoothstep(.96,1.25,lab.x));
}
float3 PhotoTap(int2 p) {
    int2 q=clamp(p,0,int2(widthPx,heightPx)-1);
    return mul(BT2020_TO_BT709,PqToNits(nativeTex[q].rgb))/(80*max(whiteScale,.001));
}
float3 PhotoFinish(int2 p,float2 uv,float3 src,float3 result) {
    float3 key=LinearToOkLab(src);
    float protect=faceAmount*SkinAffinity(key);
    float y=max(Luminance(src),0);
    float level=log2(y+.003);
    float weight=0, broad=0;
    float3 glow=0;
    // Two radii. Limit the contribution across discontinuities in exposure.
    [loop] for(int j=0;j<8;++j) {
        int2 axis=int2((j&1)?1:-1,(j&2)?1:-1);
        int2 offset=j<4 ? axis*2 : int2(axis.x-axis.y,axis.x+axis.y)*4;
        float3 v=PhotoTap(p+offset);
        float l=max(Luminance(v),0);
        float stop=log2(l+.003);
        float w=exp2(-abs(level-stop)*1.8);
        broad+=stop*w;
        weight+=w;
        glow+=max(v,0)*(smoothstep(1,3,l)/max(1.0,l));
    }
    float band=clamp(level-broad/max(weight,.001),-.45,.45);
    float mid=smoothstep(.01,.14,y)*(1-smoothstep(.7,2.5,y));
    float3 lab=LinearToOkLab(result);
    // Retain the original hue at skin tones and highlights, allowing lighting edits.
    float anchor=saturate(.08+.75*protect+.32*smoothstep(.8,4,y));
    float2 baseChroma=key.yz*clamp(lab.x/max(.04,key.x),.65,1.4);
    lab.yz=lerp(lab.yz,baseChroma,anchor);
    lab.yz*=1-.10*smoothstep(.1,.30,length(lab.yz));
    lab.x=lerp(lab.x,key.x,(1-.6*photoPadding)*protect);
    float3 rgb=OkLabToLinear(lab)*exp2(localContrast*mid*band*(1-protect));
    rgb+=glow*(bloomAmount*.0125*smoothstep(.001,.04,y));
    // Continuous shoulder above diffuse white. Retain super-white range and hue.
    float lum=max(Luminance(rgb),0);
    float excess=max(lum-1,0);
    if (excess>0) rgb*=(1+excess/(1+.22*rollAmount*excess))/lum;
    float2 edge=uv*2-1;
    rgb*=1-.35*vignetteAmount*smoothstep(.22,1.8,dot(edge,edge));
    // Fixed, achromatic grain so FG does not interpolate random noise each frame.
    float noise=frac(52.982*frac(dot(float2(p),float2(.06711056,.00583715))))-.5;
    return rgb*(1+noise*.12*grainAmount*mid);
}
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
    if (id.x>=widthPx || id.y>=heightPx) return;
    int2 p=int2(id.xy);
    if (mode==99) {
        float3 srcNits=PqToNits(originalTex[p].rgb);
        float3 scene=mul(BT2020_TO_BT709,srcNits)/(80.0*max(whiteScale,.001));
        targetTex[p]=float4(ModelEncode(scene,inputCurve),1);
        return;
    }
    float4 base=originalTex[p];
    float2 uv=(float2(id.xy)+.5)/float2(widthPx,heightPx);
    bool compareLeft=previewPass!=0 && uv.x<previewSplit;
    bool raw=compareLeft || uv.x<splitAt;
    float3 model=resultTex[p].rgb;
    [branch] if(compareLeft) model=Preview(uv);
    if(nativeHdr!=0) {
        float white=max(whiteScale,.001);
        float3 original=mul(BT2020_TO_BT709,PqToNits(nativeTex[p].rgb))/80.0;
        float3 scene=original/white;
        float3 rebuilt=SceneLook(p,scene,EditCode(base.rgb,inputCurve),EditCode(model,inputCurve),raw || mode==0)*white;
        [branch] if (photoEnabled>0 && !raw && mode==2)
            rebuilt=PhotoFinish(p,uv,scene,rebuilt/white)*white;
        float exposure=raw?0:exposureEv;
        if(!raw && autoWeight>0) exposure+=autoWeight*clamp(meterTex[uint2(0,0)].y,-1.5,1.5);
        rebuilt*=exp2(exposure);
        targetTex[p]=float4(all(isfinite(rebuilt))?clamp(rebuilt,-65504,65504):original,1);
        return;
    }
    if(raw) { targetTex[p]=float4(model,base.a); return; }
    float3 src=SrgbDecode(base.rgb), light;
    [branch] if(mode==1) light=RenoCompose(src,SrgbDecode(resultTex[p].rgb));
    else light=Rebuild(ENCODING_SRGB,src,GitcChange(p,src,true),1,colourMix,OPTION_NEAR_BLACK_GUARD,0);
    float ev=exposureEv;
    if(autoWeight>0) ev+=autoWeight*clamp(meterTex[uint2(0,0)].y,-1.5,1.5);
    float3 rgb=SrgbEncode(saturate(light*exp2(ev)));
    targetTex[p]=float4(all(isfinite(rgb))?saturate(rgb):base.rgb,base.a);
}
