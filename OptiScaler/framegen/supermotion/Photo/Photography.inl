// Included inside dlss5 after CreateOneFeature. One serialized receiver frame
// owns these descriptors. Gameplay never records commands against them.
#include "meter.generated.h"
#include "compose.generated.h"

struct Photography {
    NVSDK_NGX_Handle* twin=nullptr;
    ID3D12Resource *first=nullptr, *safe=nullptr, *out=nullptr, *exposure=nullptr;
    ID3D12RootSignature* root=nullptr;
    ID3D12DescriptorHeap* views=nullptr;
    ID3D12PipelineState *meter=nullptr,*look=nullptr;
    bool failed=false, twinFailed=false, continuous=false, fresh=true;
    UINT w=0,h=0;
    ULONGLONG last=0;

    void clear() {
        ReleaseNrHandle(twin);
        for(auto* t:{first,safe,out,exposure}) if(t) t->Release();
        if (views) views->Release();
        if (meter) meter->Release();
        if (look) look->Release();
        if (root) root->Release();
        *this={};
    }

    bool setup(UINT width,UINT height,bool faces) {
        if (w!=width || h!=height) { clear(); w=width; h=height; }
        if (failed) return false;
        const auto fmt=DXGI_FORMAT_R8G8B8A8_UNORM;
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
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
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,12,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
            if (FAILED(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
                FAILED(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root))) ||
                FAILED(dev->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)))) return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
            ps.pRootSignature=root;
            ps.CS={kPhotoMeter,sizeof(kPhotoMeter)};
            if (FAILED(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&meter)))) return false;
            ps.CS={kPhotoCompose,sizeof(kPhotoCompose)};
            if (FAILED(dev->CreateComputePipelineState(&ps,IID_PPV_ARGS(&look)))) return false;
            out=MakeTex(w,h,fmt,true,write);
            exposure=MakeTex(2,1,DXGI_FORMAT_R32G32B32A32_FLOAT,true,write);
            if (!out || !exposure) return false;
            failed=false;
        }
        if (!faces) continuous=false;
        if (faces && !twin && !twinFailed) {
            first=MakeTex(w,h,fmt,false,read);
            safe=MakeTex(w,h,fmt,true,write);
            twinFailed=!first || !safe || !CreateOneFeature(w,h,0,&twin);
            Trace("[Photography] face feature ready=%d",int(!twinFailed));
        }
        return true;
    }

    bool protect(ID3D12Resource* normal,bool reset,bool& exception) {
        if (!twin || twinFailed) return false;
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        D3D12_RESOURCE_BARRIER copy[]={Barrier(normal,write,D3D12_RESOURCE_STATE_COPY_SOURCE),
                                      Barrier(first,read,D3D12_RESOURCE_STATE_COPY_DEST)};
        lfCore.cmd->ResourceBarrier(2,copy);
        lfCore.cmd->CopyResource(first,normal);
        for(auto& b:copy) std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
        lfCore.cmd->ResourceBarrier(2,copy);
        g.params->Set("DLSSNR.Output",safe);
        g.params->Set("DLSSNR.UseAutoMask",1u);
        g.params->Set("DLSSNR.SkinStructureStrength",NodixPhoto::skin.load()*0.01f);
        g.params->Set("DLSSNR.Reset",reset || !continuous ? 1u:0u);
        NVSDK_NGX_Result result=NVSDK_NGX_Result_Fail;
        const bool ok=EvaluateGuarded(g.evaluate,lfCore.cmd,twin,g.params,&result);
        g.params->Set("DLSSNR.Output",normal);
        g.params->Set("DLSSNR.UseAutoMask",0u);
        g.params->Set("DLSSNR.SkinStructureStrength",1.0f);
        exception=!ok;
        continuous=ok && !NVSDK_NGX_FAILED(result);
        if (!continuous) {
            twinFailed=true;
            Trace("[Photography] protected evaluation failed 0x%08X",unsigned(result));
        }
        return continuous;
    }

    ID3D12Resource* compose(bool faces,bool reset) {
        auto* cmd=lfCore.cmd;
        auto* dev=lfCore.device;
        const auto step=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto cpu=views->GetCPUDescriptorHandleForHeapStart();
        auto gpu=views->GetGPUDescriptorHandleForHeapStart();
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
        srv(g.source_copy); srv(nullptr); srv(nullptr,DXGI_FORMAT_R32_FLOAT); srv(nullptr); srv(nullptr); uav(exposure);
        srv(g.source_copy); srv(g.result); srv(faces?first:nullptr); srv(faces?safe:nullptr); srv(exposure); uav(out);
        cmd->SetDescriptorHeaps(1,&views);
        cmd->SetComputeRootSignature(root);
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
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        D3D12_RESOURCE_BARRIER transitions[]={Barrier(exposure,write,read),Barrier(g.result,write,read),
                                               Barrier(faces?safe:out,write,read)};
        const UINT count=faces?3u:2u;
        cmd->ResourceBarrier(count,transitions);
        gpu.ptr+=UINT64(6)*step;
        cmd->SetPipelineState(look);
        cmd->SetComputeRootDescriptorTable(0,gpu);
        struct Shape {
            UINT width,height,protect,show;
            float amount,colour,detail,tone,split,threshold,ev,automatic;
        } shape{w,h,UINT(faces),UINT(NodixPhoto::preview.load()),
                NodixPhoto::strength.load()*.01f,NodixPhoto::colour.load()*.01f,
                NodixPhoto::detail.load()*.01f,NodixPhoto::tone.load()*.01f,
                NodixPhoto::split.load()*.01f,NodixPhoto::threshold.load()/255.f,
                NodixPhoto::exposure.load()*.01f,NodixPhoto::meter.load() ? 0.5f : 0.f};
        static_assert(sizeof(shape)==48);
        cmd->SetComputeRoot32BitConstants(1,12,&shape,0);
        cmd->Dispatch((w+7)/8,(h+7)/8,1);
        for(auto& b:transitions) std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
        cmd->ResourceBarrier(count,transitions);
        return out;
    }
};
static Photography photo;
static void ClearPhotography() { photo.clear(); }
