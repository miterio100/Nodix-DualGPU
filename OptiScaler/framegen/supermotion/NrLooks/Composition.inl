// Ordered receiver queue. Each allocator slot owns its descriptors until
// its fence retires. Output and metering textures stay on this queue.
#include "meter.generated.h"
#include "compose.generated.h"
#include "probe.generated.h"

// INI-only configuration is immutable until the next process launch.
struct PhotoSettings {
    bool enabled;
    float intensity[6];
    float skin,contrast,roll,bloom,vignette,grain;
};
static const PhotoSettings& PhotoProfile() {
    static const PhotoSettings profile=[] {
        auto* cfg=Config::Instance();
        auto pct=[](int v){ return std::clamp(v,0,100)*.01f; };
        return PhotoSettings{cfg->GitcPhotorealistic.value_or_default(),
            {pct(cfg->PhotoIntensity1.value_or_default()),
             pct(cfg->PhotoIntensity2.value_or_default()),
             pct(cfg->PhotoIntensity3.value_or_default()),
             pct(cfg->PhotoIntensity4.value_or_default()),
             pct(cfg->PhotoIntensity5.value_or_default()),
             pct(cfg->PhotoIntensity6.value_or_default())},
            pct(cfg->PhotoFaceProtection.value_or_default()),
            pct(cfg->PhotoLocalContrast.value_or_default()),
            pct(cfg->PhotoHighlightRollOff.value_or_default()),
            pct(cfg->PhotoBloom.value_or_default()),
            pct(cfg->PhotoVignette.value_or_default()),
            pct(cfg->PhotoGrain.value_or_default())};
    }();
    return profile;
}

struct NrLook {
    ID3D12Resource *out=nullptr, *exposure=nullptr;
    ID3D12RootSignature* root=nullptr;
    ID3D12DescriptorHeap* views=nullptr;
    ID3D12PipelineState *meter=nullptr,*look=nullptr;
    bool failed=false, fresh=true;
    UINT w=0,h=0;
    ULONGLONG last=0;

    ID3D12Resource* sceneOut=nullptr;
#include "Inspect.inl"
    void clear() {
        if (sceneOut) sceneOut->Release();
        if (probe) probe->Release();
        if (previewTex) previewTex->Release();
        if (deltaTex) deltaTex->Release();
        if (readback) readback->Release();
        if (out) out->Release();
        if (exposure) exposure->Release();
        if (views) views->Release();
        if (meter) meter->Release();
        if (look) look->Release();
        if (root) root->Release();
        *this={};
    }

    bool setup(UINT width,UINT height) {
        if (w!=width || h!=height) { clear(); w=width; h=height; }
        if (failed) return false;
        const auto fmt=DXGI_FORMAT_R8G8B8A8_UNORM;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        if (!look) {
            failed=true;
            auto* dev=lfCore.device;
            D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,5,0,0,0},
                                             {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,5}};
            D3D12_ROOT_PARAMETER args[2]{};
            args[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            args[0].DescriptorTable={2,ranges};
            args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            args[1].Constants={0,0,40};
            D3D12_ROOT_SIGNATURE_DESC rs{2,args,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
            Microsoft::WRL::ComPtr<ID3DBlob> blob;
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,54*GpuCore::kRing,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
            if (FAILED(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
                FAILED(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root))) ||
                FAILED(dev->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)))) return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
            ps.pRootSignature=root;
            ps.CS={kLookMeter,sizeof(kLookMeter)};
            if (FAILED(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&meter)))) return false;
            ps.CS={kLookCompose,sizeof(kLookCompose)};
            if (FAILED(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&look)))) return false;
            out=MakeTex(w,h,fmt,true,write);
            exposure=MakeTex(2,1,DXGI_FORMAT_R32G32B32A32_FLOAT,true,write);
            if (!out || !exposure) return false;
            failed=false;
        }
        return true;
    }

    bool readyHalf() {
        if (!sceneOut) sceneOut=MakeTex(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,true,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        return sceneOut!=nullptr;
    }

    // Read HDR10 directly on the receiver. The RGBA8 motion proxy stays separate.
    void encodeModel(UINT curve) {
        auto* cmd=lfCore.cmd;
        auto* dev=lfCore.device;
        auto cpu=views->GetCPUDescriptorHandleForHeapStart();
        auto gpu=views->GetGPUDescriptorHandleForHeapStart();
        const UINT step=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const UINT offset=(UINT(lfCore.ring_slot)*54+48)*step;
        cpu.ptr+=offset; gpu.ptr+=offset;
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels=1;
        sd.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        for(UINT i=0;i<5;++i) {
            sd.Format=i ? DXGI_FORMAT_R16G16B16A16_FLOAT : lfCap.bridge12->GetDesc().Format;
            dev->CreateShaderResourceView(i ? nullptr : lfCap.bridge12,&sd,cpu);
            cpu.ptr+=step;
        }
        dev->CreateUnorderedAccessView(g.source_copy,nullptr,nullptr,cpu);
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER barriers[]={Barrier(lfCap.bridge12,D3D12_RESOURCE_STATE_COMMON,read),
            Barrier(g.source_copy,read,D3D12_RESOURCE_STATE_UNORDERED_ACCESS)};
        cmd->ResourceBarrier(2,barriers);
        cmd->SetDescriptorHeaps(1,&views);
        cmd->SetComputeRootSignature(root);
        cmd->SetComputeRootDescriptorTable(0,gpu);
        cmd->SetPipelineState(look);
        UINT args[40]={w,h,99,1};
        args[31]=curve;
        cmd->SetComputeRoot32BitConstants(1,40,args,0);
        cmd->SetComputeRoot32BitConstants(1,1,&lfHdr.paper_white,9);
        cmd->Dispatch((w+7)/8,(h+7)/8,1);
        for(auto& b:barriers) std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
        cmd->ResourceBarrier(2,barriers);
    }

    ID3D12Resource* compose(UINT mode,bool reset,bool photo) {
        const bool native=lfHdr.native_pq && lfHdr.keep && lfCap.bridge12 &&
            lfCap.bridge12->GetDesc().Width==w && lfCap.bridge12->GetDesc().Height==h;
        if (native && !sceneOut)
            sceneOut=MakeTex(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,true,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const bool hdr=native && sceneOut;
        if (LiveNr::hdrActive.exchange(hdr)!=hdr || reset)
            Trace("[NR-HDR] look=%u linearFP16=%d compare=%u",mode,int(hdr),captured);
        LiveNr::previewActive=captured;
        finishInspect();
        auto* cmd=lfCore.cmd;
        auto* dev=lfCore.device;
        const auto step=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto cpu=views->GetCPUDescriptorHandleForHeapStart();
        auto gpu=views->GetGPUDescriptorHandleForHeapStart();
        const UINT offset=UINT(lfCore.ring_slot)*54*step;
        cpu.ptr+=offset;
        gpu.ptr+=offset;
        auto srv=[&](ID3D12Resource* t,DXGI_FORMAT nullFmt=DXGI_FORMAT_R8G8B8A8_UNORM) {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format=t?t->GetDesc().Format:nullFmt;
            sd.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels=1;
            sd.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            dev->CreateShaderResourceView(t,&sd,cpu); cpu.ptr+=step;
        };
        auto uav=[&](ID3D12Resource* t) {
            dev->CreateUnorderedAccessView(t,nullptr,nullptr,cpu); cpu.ptr+=step;
        };
        const bool automatic=LiveNr::meter.load();
        srv(g.source_copy); srv(nullptr); srv(nullptr,DXGI_FORMAT_R32_FLOAT); srv(nullptr); srv(nullptr); uav(exposure);
        srv(g.source_copy); srv(g.result); srv(hdr?lfCap.bridge12:nullptr); srv(captured?previewTex:nullptr);
        srv(automatic?exposure:nullptr,DXGI_FORMAT_R32G32B32A32_FLOAT); uav(hdr?sceneOut:out);
        cmd->SetDescriptorHeaps(1,&views);
        cmd->SetComputeRootSignature(root);
        if (automatic) {
            cmd->SetPipelineState(meter);
            cmd->SetComputeRootDescriptorTable(0,gpu);
            const auto now=GetTickCount64();
            struct MeterData {
                UINT encoding,primaries; float scale; UINT x,y,width,height,snap,smooth;
                float up,down,seconds; UINT probe,game; float factor,weight;
            } m{2,1,1.f,0,0,w,h,UINT(fresh || reset),1,3.f,2.f,float(now-last)*.001f,0,0,1.f,0.f};
            static_assert(sizeof(m)==64);
            fresh=false; last=now;
            cmd->SetComputeRoot32BitConstants(1,16,&m,0);
            cmd->Dispatch(1,1,1);
        } else fresh=true;
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        D3D12_RESOURCE_BARRIER transitions[]={Barrier(g.result,write,read),Barrier(exposure,write,read)};
        const UINT count=automatic?2u:1u;
        cmd->ResourceBarrier(count,transitions);
        if (hdr) {
            auto b=Barrier(lfCap.bridge12,D3D12_RESOURCE_STATE_COMMON,read);
            cmd->ResourceBarrier(1,&b);
        }
        gpu.ptr+=UINT64(6)*step;
        cmd->SetPipelineState(look);
        cmd->SetComputeRootDescriptorTable(0,gpu);
        struct Shape {
            UINT width,height,mode,pad;
            float amount,colour,detail,tone,split,pad2,ev,automatic;
            float highlights,shadows,divider,reserved;
            UINT pw,ph,pass,pad3;
            float halo,brighten,darken,hue,chroma,low,mid,high,up,down,limit; UINT curve;
            float photographic,skin,contrast,roll,bloom,vignette,grain,padding;
        } shape{w,h,mode,UINT(hdr),
                LiveNr::strength.load()*.01f,LiveNr::colour.load()*.01f,
                LiveNr::detail.load()*.01f,LiveNr::tone.load()*.01f,
                LiveNr::split.load()*.01f,lfHdr.paper_white,
                LiveNr::exposure.load()*.01f,automatic ? 0.5f : 0.f,
                LiveNr::highlights.load()*.01f,LiveNr::shadows.load()*.01f,
                LiveNr::divider.load()*.01f,0.f,pw,ph,captured,0,
                LiveNr::halo.load()*.01f,LiveNr::brighten.load()*.01f,LiveNr::darken.load()*.01f,LiveNr::hue.load()*.01f,
                LiveNr::saturation.load()*.01f,LiveNr::lowBand.load()*.01f,LiveNr::midBand.load()*.01f,LiveNr::highBand.load()*.01f,
                LiveNr::maxUp.load()*.01f,LiveNr::maxDown.load()*.01f,LiveNr::maxChroma.load()*.01f,g.modelCurve};
        if (photo && hdr) {
            const auto& cfg=PhotoProfile();
            shape.photographic=1.f;
            shape.skin=cfg.skin; shape.contrast=cfg.contrast; shape.roll=cfg.roll;
            shape.bloom=cfg.bloom; shape.vignette=cfg.vignette; shape.grain=cfg.grain;
            shape.amount=1.25f; shape.colour=.75f; shape.tone=1.2f; shape.detail=1.1f;
            shape.highlights=.7f; shape.shadows=.3f; shape.halo=.65f;
            shape.brighten=1.1f; shape.darken=.9f; shape.chroma=.85f; shape.hue=.65f;
            shape.low=1.1f; shape.mid=1.3f; shape.high=.8f;
        }
        static_assert(sizeof(shape)==160);
        cmd->SetComputeRoot32BitConstants(1,40,&shape,0);
        cmd->Dispatch((w+7)/8,(h+7)/8,1);
        for(auto& b:transitions) std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
        cmd->ResourceBarrier(count,transitions);
        if (hdr) {
            auto b=Barrier(lfCap.bridge12,read,D3D12_RESOURCE_STATE_COMMON);
            cmd->ResourceBarrier(1,&b);
            // The FG motion check keeps its 8-bit proxy. Only HDR composition reads sceneOut.
            return g.result;
        }
        return out;
    }
};
static NrLook nrLook;
static void ClearNrLook() { nrLook.clear(); }
