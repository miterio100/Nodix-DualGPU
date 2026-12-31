// Receiver colour transforms, in multiples of diffuse white. IDs match the menu.
// Curve families described in GITC-Uplift and Janblade's multipass project.
float ModelPeak(float3 v) { return max(v.r,max(v.g,v.b)); }
float3 ModelEncode(float3 scene,uint curve) {
    if (!all(isfinite(scene))) return 0;
    if (curve==1) return SrgbEncode(GamutClip(NeutwoLuminance(scene)));
    float3 v=max(scene,0);
    if (curve==7) return saturate(v);
    float p=ModelPeak(v);
    if (p<1e-6) return SrgbEncode(v);
    float mapped=p;
    if (curve==2) mapped=p*rsqrt(1+p*p);
    if (curve==3) {
        float e=max(4*p-3,0);
        mapped=min(p,.75)+.25*e*rsqrt(1+e*e);
    }
    if (curve==4) {
        float y=Luminance(v);
        if (y>.75) v*=(1-.25*exp(3-4*y))/y;
        return SrgbEncode(v/max(1.0,ModelPeak(v)));
    }
    if (curve==5 || curve==6) {
        float e=p*.26496256;
        float code=e<=1.0/12.0 ? sqrt(3*e) : .17883277*log(max(12*e-.28466892,1e-6))+.55991073;
        if(curve==6) code=NitsToPq(float3(p,p,p)*203.0).x;
        mapped=SrgbDecode(saturate(float3(code,code,code))).x;
    }
    return SrgbEncode(v*(mapped/p));
}

// Recover relative scene light for the comparison without amplifying near-white
// noise beyond the PQ range. Soft knee is approximate after gamut clipping.
float3 ModelLight(float3 code,uint curve) {
    code=saturate(code);
    if(curve==7) return code;
    float3 v=SrgbDecode(code);
    float p=ModelPeak(v);
    if (p<1e-7) return v;
    if(curve==4) {
        float y=Luminance(v);
        if(y>.75) v*=(.75-.25*log(max(4*(1-y),1e-5)))/y;
        return v;
    }
    float peakLight=p;
    if(curve==2) peakLight=p*rsqrt(max(1-p*p,1e-6));
    if(curve==3 && p>.75) {
        float e=4*p-3;
        peakLight=.75+.25*e*rsqrt(max(1-e*e,1e-6));
    }
    if(curve==5) {
        float s=ModelPeak(code);
        peakLight=(s<=.5 ? s*s/3 : (exp((s-.55991073)/.17883277)+.28466892)/12)/.26496256;
    }
    if(curve==6) peakLight=ModelPeak(PqToNits(code))/203;
    return v*(min(peakLight,125.0)/p);
}
float3 EditCode(float3 code,uint curve) {
    if(curve<=1) return code;
    return SrgbEncode(GamutClip(NeutwoLuminance(ModelLight(code,curve))));
}
