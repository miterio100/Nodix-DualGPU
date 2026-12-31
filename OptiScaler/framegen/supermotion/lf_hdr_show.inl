// lf_hdr_show.inl - HDR output: the swap chain format and colour space, and
// the pass that hands the captured HDR picture on - as scRGB to the screen, or
// as HDR10 (PQ, 10 bits) to DLSS MFG, which takes no other HDR.
static ID3D12RootSignature *hdr_root = nullptr;
static ID3D12PipelineState *hdr_pso = nullptr;
static ID3D12DescriptorHeap *hdr_heap = nullptr;
struct HdrOptions {
    bool async, ring, descriptors, batch, direct;
};
static const HdrOptions& HdrFlags()
{
    static const HdrOptions flags{
        DualFrameRelay::enabled("NODIX_HDR_ASYNC"),
        DualFrameRelay::enabled("NODIX_HDR_RING"),
        DualFrameRelay::enabled("NODIX_HDR_DESCRIPTOR_RING"),
        DualFrameRelay::enabled("NODIX_HDR_BATCH_FG"),
        DualFrameRelay::enabled("NODIX_HDR_DIRECT_RESOLVE")};
    return flags;
}
static bool HdrPagedViews()
{
    static const bool borrowed=DualFrameRelay::enabled("NODIX_NR_DIRECT_OUTPUT") ||
        DualFrameRelay::enabled("NODIX_HDR_FUSED_RESIDUAL");
    return HdrFlags().descriptors || borrowed;
}
static ID3D12Resource *hdr_targets[3]{};
static unsigned hdr_next = 0;
struct HdrViews {
    ID3D12Resource *src, *proxy, *edited, *dst;
};
static HdrViews hdr_views[GpuCore::kRing+1]{};
static int hdr_last_slot = -1;
struct HdrStats {
    unsigned frames, waits, batches, direct, rewrites;
    double waitMs, viewWaitMs;
};
static HdrStats hdr_stats{};

static void HdrRelease()
{
    for (auto& t : hdr_targets) { if (t) t->Release(); t = nullptr; }
    for (auto& v : hdr_views) v = {};
    hdr_next = 0;
    hdr_last_slot = -1;
    hdr_stats = {};
    if (hdr_heap) { hdr_heap->Release(); hdr_heap = nullptr; }
    if (hdr_pso) { hdr_pso->Release(); hdr_pso = nullptr; }
    if (hdr_root) { hdr_root->Release(); hdr_root = nullptr; }
}

static bool ShowFormatReady(bool hdr, bool pq)
{
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    if (FAILED(lfShow.chain->GetDesc1(&desc))) return false;
    const auto format = hdr ? (pq ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT) : DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto space = hdr ? (pq ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709) : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    if (desc.Format != format)
    {
        CloseFgResources();
        if (!AwaitMark(lfCore.timeline, lfCore.timeline_value, 30000)) return false;
        if (FAILED(ShowResizeBuffers(format, desc.Flags)))
        { Trace("[hdr] the swap chain kept its old format"); return false; }
        Trace("[hdr] output %s", hdr ? (pq ? "HDR10 PQ, 10 bits" : "half-float scRGB") : "SDR, 8 bits");
        lfShow.color_space_set = false;
    }

    if (lfShow.color_space_set && lfShow.color_space == space) return true;
    UINT support = 0;
    if (FAILED(lfShow.chain->CheckColorSpaceSupport(space, &support)) ||
        !(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) ||
        FAILED(lfShow.chain->SetColorSpace1(space)))
    {
        Trace("[hdr] the screen does not take colour space %u", (unsigned)space);

        return hdr ? false : true;
    }
    lfShow.color_space_set = true;
    lfShow.color_space = space;
    return true;
}

static bool HdrPipelineReady(UINT w, UINT height, DXGI_FORMAT format)
{
    if (hdr_targets[0])
    {
        const auto d = hdr_targets[0]->GetDesc();
        if (d.Width == w && d.Height == height && d.Format == format) return true;
        if (lfCore.timeline_value && !AwaitMark(lfCore.timeline, lfCore.timeline_value, 30000)) return false;
    }

    HdrRelease();
    winrt::com_ptr<ID3DBlob> blob, diag, signature;
    HRESULT status = CachedCompile(kHdrOutHlsl, sizeof(kHdrOutHlsl)-1,
        "lf-hdr-out", nullptr, nullptr, "CSMain", "cs_5_0", 0, 0, blob.put(), diag.put());
    if (FAILED(status))
    { Trace("[hdr] shader build %s", diag ? (char *)diag->GetBufferPointer() : "failed"); return false; }
    D3D12_DESCRIPTOR_RANGE table[2] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 5, 0, 0, 0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 5}};
    D3D12_ROOT_PARAMETER params[2] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable = {2, table};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants = {0, 0, 4};
    D3D12_STATIC_SAMPLER_DESC linearClamp{};
    linearClamp.Filter=D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    linearClamp.AddressU=linearClamp.AddressV=linearClamp.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    linearClamp.MaxAnisotropy=1;
    linearClamp.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    D3D12_ROOT_SIGNATURE_DESC rs = {2, params, 1, &linearClamp};
    if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, signature.put(), diag.put())))
        return false;
    if (FAILED(lfCore.device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                         IID_PPV_ARGS(&hdr_root)))) return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC ps = {};
    ps.pRootSignature = hdr_root;
    ps.CS = {blob->GetBufferPointer(), blob->GetBufferSize()};
    if (FAILED(lfCore.device->CreateComputePipelineState(&ps, IID_PPV_ARGS(&hdr_pso)))) return false;
    D3D12_DESCRIPTOR_HEAP_DESC heap = {};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    // Reserve page zero for shared SDR/proxy bindings. FP16 pages retire with the allocator.
    heap.NumDescriptors = 7 * (GpuCore::kRing+1);
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(lfCore.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&hdr_heap)))) return false;
    const auto& f = HdrFlags();
    for (unsigned i=0; i<(f.ring ? 3u : 1u); ++i) {
        hdr_targets[i] = NewTexture(w, height, format, true);
        if (!hdr_targets[i]) { HdrRelease(); return false; }
    }
    Trace("[HDR-sync] async=%d ring=%d descriptors=%d batch=%d direct=%d",
          int(f.async),int(f.ring),int(f.descriptors),int(f.batch),int(f.direct));
    return true;
}

static ID3D12Resource *HdrSelectTarget(Pipeline &pipe, bool pq)
{
    const UINT w = pipe.stretched ? pipe.screen_w : pipe.work_w;
    const UINT height = pipe.stretched ? pipe.screen_h : pipe.work_h;
    if (!lfCap.bridge12 || !lfCap.has_frame) return nullptr;
    const auto native_desc = lfCap.bridge12->GetDesc();
    if (native_desc.Width != w || native_desc.Height != height)
    { Trace("[hdr] source and output sizes differ - old HDR frame not shown"); return nullptr; }
    if (!HdrPipelineReady(w, height, pq ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT)) return nullptr;

    // All writes and reads of these intermediates are on the ordered DIRECT queue.
    // The presenter only sees FG's own copies, never the rotating intermediates.
    return hdr_targets[HdrFlags().ring ? hdr_next++ % 3 : 0];
}

static bool HdrCompose(Pipeline& pipe, bool pq, ID3D12Resource* dst, bool direct, bool batch)
{
    const auto& f = HdrFlags();
    const auto desc = dst->GetDesc();
    const UINT w = UINT(desc.Width), height = desc.Height;
    const bool bypass = !lfHdr.apply_nr;
    const auto rest = direct ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_COMMON;
    if (!CmdOpen()) return false;
    // CmdOpen retires the allocator's fence before its descriptor page is reused.
    const int slot = lfCore.ring_slot;
    const bool linearLook=!bypass && lfHdr.linearLook;
    // Bits 8..15 use the existing output constants. No extra list or fence.
    const int sharp=linearLook ? std::clamp(LiveNr::postSharpness.load(),0,100) : -1;
    const bool paged=HdrPagedViews() || linearLook;
    const UINT page = paged ? UINT(slot)+1 : 0;
    auto& view = hdr_views[page];
    const UINT step_bytes = lfCore.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu_at = hdr_heap->GetCPUDescriptorHandleForHeapStart();
    cpu_at.ptr += SIZE_T(page) * 7 * step_bytes;
    auto gpu_at = hdr_heap->GetGPUDescriptorHandleForHeapStart();
    gpu_at.ptr += UINT64(page) * 7 * step_bytes;

    auto* borrowed=bypass ? nullptr : (linearLook ? lfHdr.linearLook : lfHdr.edited);
    const bool fused=borrowed && lfHdr.reduced;
    ID3D12Resource *inputs[] = {lfCap.bridge12, lfCap.rgba, borrowed ? borrowed : pipe.picture.gpu_tex,
        fused ? lfHdr.reduced : nullptr, fused ? lfHdr.guide : nullptr};
    // Immutable views may be shared until the binding changes. Never cache a
    // direct UAV because FG can recreate its history at the same address.
    const bool synchronousTable = !paged && !batch && !f.async;
    if (borrowed || synchronousTable || direct || view.dst != dst || view.src != inputs[0] ||
        view.proxy != inputs[1] || view.edited != inputs[2]) {
        if (!paged && hdr_last_slot >= 0) {
            const auto mark = lfCore.allocator_mark[hdr_last_slot];
            if (mark && lfCore.timeline->GetCompletedValue() < mark) {
                const double start = PhaseClock();
                if (!AwaitMark(lfCore.timeline, mark, 30000)) {
                    lfCore.cmd->Close();
                    return false;
                }
                hdr_stats.viewWaitMs += PhaseClock() - start;
            }
        }
        ++hdr_stats.rewrites;
        view = {inputs[0], inputs[1], inputs[2], (direct || borrowed) ? nullptr : dst};
        for (UINT i=0;i<5;++i)
        {
            auto* input=inputs[i];
            D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
            srv.Format = input ? input->GetDesc().Format : (i==4 ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM);
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            lfCore.device->CreateShaderResourceView(input, &srv, cpu_at);
            cpu_at.ptr += step_bytes;
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav_view = {};
        uav_view.Format = dst->GetDesc().Format;
        uav_view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        lfCore.device->CreateUnorderedAccessView(dst, nullptr, &uav_view, cpu_at);
        cpu_at.ptr+=step_bytes;
        uav_view.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        lfCore.device->CreateUnorderedAccessView(fused ? lfHdr.resolved : nullptr,nullptr,&uav_view,cpu_at);
    }
    constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if (borrowed) { auto b=Barrier(borrowed,write,read); lfCore.cmd->ResourceBarrier(1,&b); }
    if (!paged) hdr_last_slot = slot;
    D3D12_RESOURCE_BARRIER barriers_in[] = {
        Barrier(dst, rest, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        Barrier(lfCap.bridge12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)};
    auto proxyIn = Barrier(lfCap.rgba, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    lfCore.cmd->ResourceBarrier(2, barriers_in);
    lfCore.cmd->ResourceBarrier(1, &proxyIn);
    lfCore.cmd->SetDescriptorHeaps(1, &hdr_heap);
    lfCore.cmd->SetComputeRootSignature(hdr_root);
    lfCore.cmd->SetPipelineState(hdr_pso);
    lfCore.cmd->SetComputeRootDescriptorTable(0, gpu_at);
    struct { float white; UINT bypass, split, hdr; } constants = {
        lfHdr.paper_white, bypass ? 1u : 0u,
        (linearLook && lfHdr.native_pq && lfHdr.comparePct) ? w*lfHdr.comparePct/100u : UINT_MAX,
        (lfHdr.keep ? 1u : 0u) | (pq ? 2u : 0u) | (lfHdr.native_pq ? 8u : 0u) | (fused ? 16u : 0u) | (linearLook ? 32u : 0u) |
        (sharp>0 ? UINT(sharp)<<8 : 0u)};
    lfCore.cmd->SetComputeRoot32BitConstants(1, 4, &constants, 0);
    lfCore.cmd->Dispatch((w+7)/8, (height+7)/8, 1);
    if (LiveNr::effectiveSharpness.exchange(sharp)!=sharp)
        Trace("[HDR-sharp] postNR=%d linear=%d adapter=%08X",sharp,int(linearLook),unsigned(lfCore.device->GetAdapterLuid().LowPart));
    if (borrowed) { auto b=Barrier(borrowed,read,write); lfCore.cmd->ResourceBarrier(1,&b); }
    if (fused) {
        D3D12_RESOURCE_BARRIER sync{};
        sync.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        sync.UAV.pResource=lfHdr.resolved;
        lfCore.cmd->ResourceBarrier(1,&sync);
    }
    D3D12_RESOURCE_BARRIER barriers_out[] = {
        Barrier(dst, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, rest),
        Barrier(lfCap.bridge12, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON)};
    auto proxyOut = Barrier(lfCap.rgba, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    lfCore.cmd->ResourceBarrier(1, &proxyOut);
    lfCore.cmd->ResourceBarrier(2, barriers_out);
    // In batch mode FG closes and signals this list.
    if (!batch) {
        const UINT64 mark = CmdSubmit();
        if (!mark) return false;
        if (!f.async) {
            const double start = PhaseClock();
            if (!AwaitMark(lfCore.timeline, mark, 30000)) return false;
            hdr_stats.waitMs += PhaseClock() - start;
            ++hdr_stats.waits;
        }
    }
    hdr_stats.direct += direct;
    hdr_stats.batches += batch;
    if (++hdr_stats.frames == 120) {
        Trace("[HDR-sync] n=120 cpuWaitMs=%.3f waits=%u descriptorWaitMs=%.3f writes=%u batched=%u direct=%u",
              hdr_stats.waitMs/120, hdr_stats.waits, hdr_stats.viewWaitMs/120,
              hdr_stats.rewrites, hdr_stats.batches, hdr_stats.direct);
        hdr_stats = {};
    }
    return true;
}

// DLSS MFG takes HDR10/PQ; without it the picture goes out as scRGB.
static bool ShowHdr(Pipeline &pipe)
{
    const bool pq = lfHdr.keep && (lfHdr.native_pq || FgRequested());
    if (!ShowFormatReady(true, pq)) return false;
    auto color = HdrSelectTarget(pipe, pq);
    if (!color) return false;
    const bool fg = FgRequested();
    const bool defer = fg && pq && (HdrFlags().batch || HdrFlags().direct);
    if (!defer && !HdrCompose(pipe, pq, color, false, false)) return false;
    if (fg && FgPresent(pipe, color, D3D12_RESOURCE_STATE_COMMON, defer)) return true;
    // If FG failed, the intermediate may not have been composed yet.
    if (defer && !HdrCompose(pipe, pq, color, false, false)) return false;
    winrt::com_ptr<ID3D12Resource> back_buffer;
    if (FAILED(ShowBackBuffer(IID_PPV_ARGS(back_buffer.put()))) || !CmdOpen()) return false;
    D3D12_RESOURCE_BARRIER before[] = {
        Barrier(color, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE),
        Barrier(back_buffer.get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST)};
    lfCore.cmd->ResourceBarrier(2, before);
    ShowBlit(lfCore.cmd, back_buffer.get(), color);
    ShowProof(lfCore.cmd, back_buffer.get(), true);
    CounterStamp(lfCore.cmd, back_buffer.get());
    BannerStamp(lfCore.cmd, back_buffer.get());
    D3D12_RESOURCE_BARRIER after[] = {
        Barrier(color, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON),
        Barrier(back_buffer.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT)};
    lfCore.cmd->ResourceBarrier(2, after);
    if (!CmdSubmitShow(2000)) return false;

    const bool ok = ShowResult(ShowPresentNow(), "hdr output");
    if (ok) ShowRevealOnce();
    return ok;
}
