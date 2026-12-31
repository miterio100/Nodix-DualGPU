// Included inside NrLook. No readback, copy or extra evaluation unless requested.
ID3D12Resource *previewTex=nullptr,*deltaTex=nullptr,*readback=nullptr;
ID3D12PipelineState* probe=nullptr;
UINT wanted=0, captured=0, pw=0, ph=0, measured=0, submitted=0, phase=0;
UINT64 pendingMark=0;
bool sampling=false;
void beginInspect() {
    wanted=UINT(LiveNr::preview.load());
    captured=measured=0;
    sampling=false;
    constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if (wanted && !previewTex)
        previewTex=MakeTex(w,h,g.source_copy->GetDesc().Format,false,read);
    // On FP16 collect a sparse diagnostic even with the panel closed.
    // Always drain an existing readback before reusing its destination.
    const bool continuous=LiveNr::measure.load();
    if (pendingMark) {
        const auto done=lfCore.timeline->GetCompletedValue();
        if (done==UINT64_MAX || done<pendingMark) return;
        void* data=nullptr;
        D3D12_RANGE range{0,SIZE_T(submitted)*16};
        if (SUCCEEDED(readback->Map(0,&range,&data))) {
            auto* samples=static_cast<const float*>(data);
            for (UINT i=0;i<submitted;++i) {
                LiveNr::meanDelta[i]=samples[4*i]*100.f;
                LiveNr::peakDelta[i]=samples[4*i+1]*100.f;
                Trace("[NR-delta] pass=%u meanRGB=%.4f%% peakChannel=%.4f%% samples=4096",
                      i+1,samples[4*i]*100.f,samples[4*i+1]*100.f);
            }
            D3D12_RANGE none{0,0};
            readback->Unmap(0,&none);
            LiveNr::samplesReady=submitted;
        }
        pendingMark=0;
    }
    if (!continuous && !g.modelCurve) { LiveNr::samplesReady=0; return; }
    if (g_inproc_real_count%(continuous ? 30u : 300u)) return;
    if (!probe) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
        ps.pRootSignature=root;
        ps.CS={kLookProbe,sizeof(kLookProbe)};
        if (FAILED(lfCore.device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&probe)))) return;
    }
    if (!deltaTex) deltaTex=MakeTex(6,1,DXGI_FORMAT_R32G32B32A32_FLOAT,true,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (!readback) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=256; d.Height=1; d.DepthOrArraySize=1; d.MipLevels=1;
        d.SampleDesc.Count=1; d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_READBACK;
        if (FAILED(lfCore.device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)))) return;
    }
    sampling=deltaTex!=nullptr;
    ++phase;
}
void inspect(UINT index,ID3D12Resource* src,ID3D12Resource* dst,UINT width,UINT height) {
    const bool copy=previewTex && wanted==index+1 && width<=w && height<=h;
    if ((!copy && !sampling) || index>=6 || !src || !dst) return;
    auto* cmd=lfCore.cmd;
    constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (sampling && index==measured) {
        auto* dev=lfCore.device;
        auto cpu=views->GetCPUDescriptorHandleForHeapStart();
        auto gpu=views->GetGPUDescriptorHandleForHeapStart();
        const auto step=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const UINT offset=(UINT(lfCore.ring_slot)*54+12+6*index)*step;
        cpu.ptr+=offset; gpu.ptr+=offset;
        ID3D12Resource* inputs[5]={src,dst};
        for (auto* t:inputs) {
            D3D12_SHADER_RESOURCE_VIEW_DESC s{};
            s.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            s.Format=t ? t->GetDesc().Format : DXGI_FORMAT_R8G8B8A8_UNORM;
            s.Texture2D.MipLevels=1; s.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            dev->CreateShaderResourceView(t,&s,cpu); cpu.ptr+=step;
        }
        dev->CreateUnorderedAccessView(deltaTex,nullptr,nullptr,cpu);
        auto b=Barrier(dst,write,read);
        cmd->ResourceBarrier(1,&b);
        cmd->SetDescriptorHeaps(1,&views);
        cmd->SetComputeRootSignature(root);
        cmd->SetComputeRootDescriptorTable(0,gpu);
        cmd->SetPipelineState(probe);
        UINT args[]={width,height,index,phase};
        cmd->SetComputeRoot32BitConstants(1,4,args,0);
        cmd->Dispatch(1,1,1);
        b=Barrier(dst,read,write); cmd->ResourceBarrier(1,&b);
        ++measured;
    }
    if (copy) {
        D3D12_RESOURCE_BARRIER barriers[]={Barrier(dst,write,D3D12_RESOURCE_STATE_COPY_SOURCE),
            Barrier(previewTex,read,D3D12_RESOURCE_STATE_COPY_DEST)};
        cmd->ResourceBarrier(2,barriers);
        D3D12_TEXTURE_COPY_LOCATION a{},b{};
        a.pResource=dst; b.pResource=previewTex;
        a.Type=b.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_BOX box{0,0,0,width,height,1};
        cmd->CopyTextureRegion(&b,0,0,0,&a,&box);
        for(auto& x:barriers) std::swap(x.Transition.StateBefore,x.Transition.StateAfter);
        cmd->ResourceBarrier(2,barriers);
        captured=index+1; pw=width; ph=height;
    }
}
void finishInspect() {
    if (!measured) return;
    auto b=Barrier(deltaTex,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
    lfCore.cmd->ResourceBarrier(1,&b);
    D3D12_TEXTURE_COPY_LOCATION from{},to{};
    from.pResource=deltaTex; from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.pResource=readback; to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint={DXGI_FORMAT_R32G32B32A32_FLOAT,6,1,1,256};
    lfCore.cmd->CopyTextureRegion(&to,0,0,0,&from,nullptr);
    std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
    lfCore.cmd->ResourceBarrier(1,&b);
}
