// Two bounded profiles at most. GPU-only intermediates are ordered on the
// receiver DIRECT queue. Each read/write switch has an explicit transition.
// Parameter blocks, descriptors and queries still rotate on their own fences.
struct ScaleProfile {
    NrScalePlan::Size sizes[kMaxPasses]{};
    NVSDK_NGX_Handle* handles[kMaxPasses]{};
    ID3D12Resource* inputs[kMaxPasses]{};
    ID3D12Resource* outputs[kMaxPasses]{};
    UINT width=0,height=0;
    UINT64 mark=0;
    bool fused=false, failed=false, reset=true;
    void release() {
        for (auto& h : handles) ReleaseNrHandle(h);
        for (auto* r : inputs) if (r) r->Release();
        for (auto* r : outputs) if (r) r->Release();
        *this={};
    }
};
// Refiner i uses slot i-1. The last slot is reserved for the first evaluation.
static constexpr UINT firstSlot=kMaxPasses-1;
static ScaleProfile scaleProfiles[2];
static LiveNr::Word lockedInput=0;
static NrScalePlan::Size SrSize(UINT w, UINT h) {
    const auto output=LiveNr::pack(w,h);
    // Latch one valid SR/RR input per output size to avoid recreating NGX
    // features every frame when the title uses dynamic resolution.
    if ((lockedInput>>32)!=output) {
        const auto observed=LiveNr::input.load();
        lockedInput=(observed>>32)==output ? observed : 0;
    }
    return {UINT(lockedInput&65534u),UINT((lockedInput>>16)&65534u)};
}
static ScaleProfile* currentScaleProfile=nullptr;
static void ClearScaleProfiles() {
    // Called after draining the old runtime, before unloading its DLL.
    for (auto& profile : scaleProfiles) profile.release();
    currentScaleProfile=nullptr;
    lockedInput=0;
}
static ScaleProfile* SelectScaleProfile(UINT w,UINT h,UINT passes) {
    const auto cfg=ScaleOptions();
    if ((!cfg.perPass && !cfg.axes) || !scaleHeap || !scalePso || !scaleRoot) return nullptr;
    NrScalePlan::Size dims[kMaxPasses]{};
    const auto menu=LiveNr::current();
    if (passes<2 || passes>kMaxPasses) return nullptr;
    if (!menu.menu() && passes!=3) return nullptr;
    const UINT first=menu.menu() ? menu.pct(0) : ScaleConfig::read("NODIX_NR_PASS1",100);
    const auto sr=menu.menu() && menu.resolution() ? SrSize(w,h) : NrScalePlan::Size{};
    if (menu.menu() && menu.resolution() && !sr.w) return nullptr;
    dims[firstSlot]=sr.w && menu.resolution()==2 ? sr : NrScalePlan::Dimensions(w,h,first,false,first);
    const bool firstReduced=!NrScalePlan::Same(dims[firstSlot],{w,h});
    bool reduced=firstReduced;
    for (UINT i=0;i<passes-1;++i) {
        if (menu.menu())
            dims[i]=sr.w ? sr : NrScalePlan::Dimensions(w,h,menu.pct(i+1),false,100);
        else
            dims[i]=NrScalePlan::Dimensions(w,h,cfg.percent[cfg.perPass ? i : 0],cfg.axes,cfg.vertical[i]);
        reduced |= !NrScalePlan::Same(dims[i],{w,h});
    }
    if (!reduced) return nullptr;
    const UINT count=cfg.cache ? 2u : 1u;
    for (UINT i=0;i<count;++i) {
        auto& p=scaleProfiles[i];
        if (p.width!=w || p.height!=h) continue;
        if (p.failed) return nullptr;
        if (currentScaleProfile!=&p) {
            p.reset=true;
            currentScaleProfile=&p;
            Trace("[NR-scale] cached profile %ux%u",w,h);
        }
        return &p;
    }
    // Feature creation writes g.params. Wait before touching a live bank.
    if (!AcquireNrFrame(false)) return nullptr;
    auto& p=scaleProfiles[count==2 && currentScaleProfile==&scaleProfiles[0] ? 1 : 0];
    const auto done=lfCore.timeline->GetCompletedValue();
    if (done==UINT64_MAX || done<p.mark) return nullptr;
    NodixVit::Clear();
    p.release();
    currentScaleProfile=&p;
    p.width=w; p.height=h;
    // A resolution group is independent of the frame-bank scheduling policy.
    // The two handles keep their own temporal histories.
    p.fused=passes==3 && (cfg.overlap || DualStartup().groupPasses) && NrScalePlan::Same(dims[0],dims[1]);
    p.failed=true;
    for (UINT i=0;i<kMaxPasses;++i) {
        if (i==firstSlot ? !firstReduced : i>=passes-1) continue;
        const auto size=dims[i];
        p.sizes[i]=size;
        const auto fmt=g.source_copy->GetDesc().Format;
        if (i!=1 || !p.fused)
            p.inputs[i]=MakeTex(size.w,size.h,fmt,true,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        p.outputs[i]=MakeTex(size.w,size.h,fmt,true,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if ((!p.inputs[i] && (i!=1 || !p.fused)) || !p.outputs[i] ||
            !CreateOneFeature(size.w,size.h,0,&p.handles[i])) {
            Trace("[NR-scale] pass %u unavailable, falling back to native",i==firstSlot ? 1u : i+2);
            return nullptr;
        }
    }
    p.failed=false;
    Trace("[NR-scale] A %ux%u / %ux%u / %ux%u passes=%u fused=%d async=%d depth=%d cache=%u",
          dims[firstSlot].w,dims[firstSlot].h,dims[0].w,dims[0].h,dims[1].w,dims[1].h,
          passes,p.fused,cfg.overlap,cfg.protectEdges,count);
    for (UINT i=2;i<passes-1;++i)
        Trace("[NR-scale] pass %u %ux%u",i+2,dims[i].w,dims[i].h);
    return &p;
}
