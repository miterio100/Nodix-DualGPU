// Included inside dlss5. Only neural colour changes resolution. Keep relay guides native.
struct ScaleConfig {
    bool perPass, axes, overlap, protectEdges, cache;
    UINT percent[2], vertical[2];
    static UINT read(const char* key, UINT fallback) {
        char value[8]{};
        const DWORD n = GetEnvironmentVariableA(key,value,sizeof(value));
        if (!n || n >= sizeof(value)) return fallback;
        const int p = atoi(value);
        return p >= 25 && p <= 100 ? UINT(p) : fallback;
    }
};
static ScaleConfig ScaleOptions() {
    const auto dual=LiveNr::current();
    if (dual.menu())
        return ScaleConfig{dual.count()>=2,false,true,true,true,
            {dual.pct(1),dual.pct(2)}, {100,100}};
    static const ScaleConfig cfg{
        DualFrameRelay::enabled("NODIX_NR_PER_PASS"),
        DualFrameRelay::enabled("NODIX_NR_ASYMMETRIC"),
        DualFrameRelay::enabled("NODIX_NR_SCALED_ASYNC"),
        DualFrameRelay::enabled("NODIX_NR_DEPTH_RESOLVE"),
        DualFrameRelay::enabled("NODIX_NR_PROFILE_CACHE"),
        {ScaleConfig::read("NODIX_NR_PASS2",90),ScaleConfig::read("NODIX_NR_PASS3",90)},
        {ScaleConfig::read("NODIX_NR_PASS2_Y",100),ScaleConfig::read("NODIX_NR_PASS3_Y",100)}};
    return cfg;
}
static constexpr char kScaleResolve[] = R"NRSC(
cbuffer Args : register(b0) { uint2 sizePx; uint2 depthPx; uint guardEdges; float2 jitter; };
Texture2D<float4> anchorTex : register(t0);
Texture2D<float4> reduced : register(t1);
Texture2D<float4> processed : register(t2);
Texture2D<float> zTex : register(t3);
RWTexture2D<float4> resolved : register(u0);
SamplerState bilinear : register(s0);
[numthreads(8,8,1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint2 p = id.xy;
    if (any(p >= sizePx)) return;
    float2 uv=(float2(p)+0.5)/sizePx;
    float4 base=anchorTex[p];
    float3 change=processed.SampleLevel(bilinear,uv,0).rgb-reduced.SampleLevel(bilinear,uv,0).rgb;
    if ((guardEdges & 4) != 0) {
        // Apply the bounded neural edit to the actual RR/presentation image.
        // Suppress it where post-processing or UI diverges from the input.
        float2 coord=saturate(uv-jitter/max(float2(depthPx),1.0));
        float3 before=reduced.SampleLevel(bilinear,coord,0).rgb;
        float3 diff=abs(base.rgb-before);
        float weight=1.0-smoothstep(.16,.48,max(diff.r,max(diff.g,diff.b)));
        change=clamp(processed[p].rgb-before,-.15,.15)*weight;
    } else if ((guardEdges & 2) != 0) {
        // Add only a bounded high-frequency residual to receiver DLSS.
        change=clamp(base.rgb-reduced.SampleLevel(bilinear,uv,0).rgb,-0.06,0.06);
        base.rgb=processed[p].rgb;
    }
    if ((guardEdges & 1) != 0) {
        int2 hi=int2(depthPx)-1;
        int2 q=min(int2(uv*depthPx),hi);
        float z=zTex[q];
        float dx=max(abs(z-zTex[max(q-int2(1,0),0)]),abs(z-zTex[min(q+int2(1,0),hi)]));
        float dy=max(abs(z-zTex[max(q-int2(0,1),0)]),abs(z-zTex[min(q+int2(0,1),hi)]));
        change*=1.0-smoothstep(.02,.09,max(dx,dy)/max(abs(z),.001));
    }
    resolved[p]=float4(saturate(base.rgb+change),base.a);
}
)NRSC";
static ID3D12DescriptorHeap* scaleHeap = nullptr;
static ID3D12PipelineState* scalePso = nullptr;
static ID3D12RootSignature* scaleRoot = nullptr;
static void ClearScaleProfiles();

static void ScaleResolve(UINT pass, ID3D12Resource* anchor, ID3D12Resource* input,
    ID3D12Resource* output, ID3D12Resource* target, ID3D12Resource* depth, UINT zw, UINT zh, bool residual=false,
    bool original=false, float jx=0.f, float jy=0.f)
{
    const auto fmt=DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto z=depth ? depth->GetDesc() : D3D12_RESOURCE_DESC{};
    const bool guard=(residual || ScaleOptions().protectEdges) && zw && zh && zw<=z.Width && zh<=z.Height &&
        (z.Format==DXGI_FORMAT_R32_FLOAT || z.Format==DXGI_FORMAT_R16_FLOAT) &&
        !(z.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
    static int previousGuard=-1;
    if (previousGuard!=int(guard)) {
        previousGuard=int(guard);
        Trace("[NR-scale] depth guard=%d guide=%ux%u format=%u",int(guard),zw,zh,UINT(z.Format));
    }
    const UINT stride=lfCore.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const UINT offset=(lfCore.ring_slot*kMaxPasses+pass)*5*stride;
    auto cpu=scaleHeap->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr+=offset;
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    d.Texture2D.MipLevels=1;
    d.Format=fmt;
    for (auto* r : {anchor,input,output}) {
        lfCore.device->CreateShaderResourceView(r,&d,cpu);
        cpu.ptr+=stride;
    }
    d.Format=guard ? z.Format : DXGI_FORMAT_R32_FLOAT;
    lfCore.device->CreateShaderResourceView(guard ? depth : nullptr,&d,cpu);
    cpu.ptr+=stride;
    lfCore.device->CreateUnorderedAccessView(target,nullptr,nullptr,cpu);
    lfCore.cmd->SetDescriptorHeaps(1,&scaleHeap);
    lfCore.cmd->SetComputeRootSignature(scaleRoot);
    lfCore.cmd->SetPipelineState(scalePso);
    const struct { UINT w,h,dw,dh,flags; float x,y; } args{
        g.pic_w,g.pic_h,zw,zh,UINT(guard)|(residual ? 2u : 0u)|(original ? 4u : 0u),jx,jy};
    lfCore.cmd->SetComputeRoot32BitConstants(0,7,&args,0);
    auto gpu=scaleHeap->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr+=offset;
    lfCore.cmd->SetComputeRootDescriptorTable(1,gpu);
    lfCore.cmd->Dispatch((g.pic_w+7)/8,(g.pic_h+7)/8,1);
}
