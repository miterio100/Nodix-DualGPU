// Ordered receiver queue. Each allocator slot owns its descriptors until
// its fence retires. Output and metering textures stay on this queue.
#include "meter.generated.h"
#include "compose.generated.h"

struct NrLook {
    ID3D12Resource *out=nullptr, *exposure=nullptr;
    ID3D12RootSignature* root=nullptr;
    ID3D12DescriptorHeap* views=nullptr;
    ID3D12PipelineState *meter=nullptr,*look=nullptr;
    bool failed=false, fresh=true;
    UINT w=0,h=0;
    ULONGLONG last=0;

    void clear() {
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
            args[1].Constants={0,0,16};
            D3D12_ROOT_SIGNATURE_DESC rs{2,args,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
            Microsoft::WRL::ComPtr<ID3DBlob> blob;
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,12*GpuCore::kRing,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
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

    ID3D12Resource* compose(UINT mode,bool reset) {
        auto* cmd=lfCore.cmd;
        auto* dev=lfCore.device;
        const auto step=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto cpu=views->GetCPUDescriptorHandleForHeapStart();
        auto gpu=views->GetGPUDescriptorHandleForHeapStart();
        const UINT offset=UINT(lfCore.ring_slot)*12*step;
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
        srv(g.source_copy); srv(g.result); srv(nullptr); srv(nullptr); srv(automatic?exposure:nullptr,DXGI_FORMAT_R32G32B32A32_FLOAT); uav(out);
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
        gpu.ptr+=UINT64(6)*step;
        cmd->SetPipelineState(look);
        cmd->SetComputeRootDescriptorTable(0,gpu);
        struct Shape {
            UINT width,height,mode,pad;
            float amount,colour,detail,tone,split,pad2,ev,automatic;
        } shape{w,h,mode,0,
                LiveNr::strength.load()*.01f,LiveNr::colour.load()*.01f,
                LiveNr::detail.load()*.01f,LiveNr::tone.load()*.01f,
                LiveNr::split.load()*.01f,0.f,
                LiveNr::exposure.load()*.01f,automatic ? 0.5f : 0.f};
        static_assert(sizeof(shape)==48);
        cmd->SetComputeRoot32BitConstants(1,12,&shape,0);
        cmd->Dispatch((w+7)/8,(h+7)/8,1);
        for(auto& b:transitions) std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
        cmd->ResourceBarrier(count,transitions);
        return out;
    }
};
static NrLook nrLook;
static void ClearNrLook() { nrLook.clear(); }
