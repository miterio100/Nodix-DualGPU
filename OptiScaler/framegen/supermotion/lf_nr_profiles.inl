// Two bounded profiles at most. GPU-only intermediates are ordered on the
// receiver DIRECT queue. Each read/write switch has an explicit transition.
// Parameter blocks, descriptors and queries still rotate on their own fences.
struct ScaleProfile {
    NrScalePlan::Size sizes[3]{};
    NVSDK_NGX_Handle* handles[3]{};
    ID3D12Resource* inputs[3]{};
    ID3D12Resource* outputs[3]{};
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
static ScaleProfile scaleProfiles[2];
static ScaleProfile* currentScaleProfile=nullptr;
static void ClearScaleProfiles() {
    // Called after draining the old runtime, before unloading its DLL.
    for (auto& profile : scaleProfiles) profile.release();
    currentScaleProfile=nullptr;
}
static ScaleProfile* SelectScaleProfile(UINT w,UINT h) {
    const auto& cfg=ScaleOptions();
    if ((!cfg.perPass && !cfg.axes) || !scaleHeap || !scalePso || !scaleRoot) return nullptr;
    NrScalePlan::Size dims[3]{};
    static const UINT first=DualStartup().menu ? UINT(DualStartup().first) :
        ScaleConfig::read("NODIX_NR_PASS1",100);
    const bool two=DualStartup().menu && DualStartup().passes==2;
    dims[2]=NrScalePlan::Dimensions(w,h,first,false,first);
    for (UINT i=0;i<2;++i)
        dims[i]=NrScalePlan::Dimensions(w,h,cfg.percent[cfg.perPass ? i : 0],cfg.axes,cfg.vertical[i]);
    if (first==100 && NrScalePlan::Same(dims[0],{w,h}) && (two || NrScalePlan::Same(dims[1],{w,h}))) return nullptr;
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
    p.fused=!two && (cfg.overlap || DualStartup().groupPasses) && NrScalePlan::Same(dims[0],dims[1]);
    p.failed=true;
    for (UINT i=0;i<(first==100 ? 2u : 3u);++i) {
        if (two && i==1) continue;
        const auto size=dims[i];
        p.sizes[i]=size;
        const auto fmt=DXGI_FORMAT_R8G8B8A8_UNORM;
        if (i!=1 || !p.fused)
            p.inputs[i]=MakeTex(size.w,size.h,fmt,true,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        p.outputs[i]=MakeTex(size.w,size.h,fmt,true,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if ((!p.inputs[i] && (i!=1 || !p.fused)) || !p.outputs[i] ||
            !CreateOneFeature(size.w,size.h,0,&p.handles[i])) {
            Trace("[NR-scale] pass %u unavailable, falling back to native",i==2 ? 1u : i+2);
            return nullptr;
        }
    }
    p.failed=false;
    if (two) Trace("[NR-scale] A %ux%u / %ux%u",dims[2].w,dims[2].h,dims[0].w,dims[0].h);
    else Trace("[NR-scale] A %ux%u / %ux%u / %ux%u fused=%d async=%d depth=%d cache=%u",
          dims[2].w,dims[2].h,dims[0].w,dims[0].h,dims[1].w,dims[1].h,p.fused,cfg.overlap,cfg.protectEdges,count);
    return &p;
}
