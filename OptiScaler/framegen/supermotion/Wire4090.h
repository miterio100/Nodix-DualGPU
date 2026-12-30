#pragma once
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

// Inputs and outputs are the relay's original placed footprints. Only the
// cross-adapter representation changes. No floating point color conversion.
struct Wire4090 {
    template<class T> using Ref = Microsoft::WRL::ComPtr<T>;
    using List = ID3D12GraphicsCommandList;
    using Buffer = ID3D12Resource;
    struct Slot {
        Ref<Buffer> encoded, received, decoded, flag;
        UINT64 capacity=0;
        UINT lastPrefix=0, lastTail=0;
    };
    struct Params { UINT start, pitch, width, height, wire, mode, tail; };
    struct Frame {
        Params lanes[3]{};
        UINT prefix=16, extra=0;
        bool enabled=false;
        bool depthWritten=false, guidesOnly=false;
        // Native color uses the placed footprint, with its original row padding.
        UINT colorBytes=0;
        bool directRead=false, splitRead=false, early=false;
    };
    struct Pipe {
        Ref<ID3D12RootSignature> root;
        Ref<ID3D12PipelineState> pso;
        bool init(ID3D12Device* dev, bool decode) {
            static constexpr char shader[]=R"(
ByteAddressBuffer src : register(t0);
RWByteAddressBuffer dst : register(u0);
cbuffer Params : register(b0) { uint startByte, pitch, width, height, wire, mode, tail; };
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID) {
    if (mode==9) {
        if(id.x==0) dst.Store4(0,uint4(0,0,src.Load(0)>>24,0));
        return;
    }
    uint x=id.x*4;
    if (x>=width || id.y>=height) return;
    uint pos=startByte+pitch*id.y+4*x;
    uint addr=wire+(id.y*width+x)*(mode==0?4:mode==1?2:3);
    uint alpha=tail+id.y*width+x;
#ifdef DECODE
    uint4 v;
    if (mode==0) v=src.Load4(addr);
    else if (mode==1) {
        uint2 z=src.Load2(addr);
        v=asuint(f16tof32(uint4(z.x&65535,z.x>>16,z.y&65535,z.y>>16)));
    } else {
        uint3 q=src.Load3(addr);
        v=uint4(q.x,(q.x>>24)|(q.y<<8),(q.y>>16)|(q.z<<16),q.z>>8)&0xffffff;
        if (mode==2) v=((v&4095)<<4)|((v>>12)<<20);
        else {
            uint a=src.Load(8)*0x01010101u;
            [branch] if(src.Load(0)!=0) a=src.Load(alpha);
            v|=(uint4(a,a>>8,a>>16,a>>24)&255)<<24;
        }
    }
    dst.Store4(pos,v);
#else
    uint4 v=src.Load4(pos);
    if (mode==0) dst.Store4(addr,v);
    else if (mode==1) {
        uint4 h=f32tof16(asfloat(v));
        dst.Store2(addr,h.xz|(h.yw<<16));
    } else {
        if(mode==2) v=((v>>4)&4095)|((v>>20)<<12);
        else {
            uint4 a=v>>24;
            dst.Store(alpha,a.x|(a.y<<8)|(a.z<<16)|(a.w<<24));
            if(any(a!=(src.Load(0)>>24))) dst.InterlockedOr(0,1);
            v&=0xffffff;
        }
        dst.Store3(addr,uint3(v.x|(v.y<<24),(v.y>>8)|(v.z<<16),(v.z>>16)|(v.w<<8)));
    }
#endif
})";
            D3D_SHADER_MACRO defines[]={{"DECODE","1"},{nullptr,nullptr}};
            Ref<ID3DBlob> code,sig,errors;
            D3D12_ROOT_PARAMETER args[3]{};
            args[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
            args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
            args[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            args[2].Constants={0,0,7};
            D3D12_ROOT_SIGNATURE_DESC desc{3,args,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
            if (FAILED(D3DCompile(shader,sizeof(shader)-1,"relay-wire",decode?defines:nullptr,nullptr,
                "main","cs_5_0",0,0,&code,&errors))) {
                LOG_WARN("[DualGPU] wire shader unavailable: {}",errors ? static_cast<const char*>(errors->GetBufferPointer()) : "unknown");
                return false;
            }
            if (FAILED(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&sig,nullptr)) ||
                FAILED(dev->CreateRootSignature(0,sig->GetBufferPointer(),sig->GetBufferSize(),IID_PPV_ARGS(&root)))) return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature=root.Get(); pd.CS={code->GetBufferPointer(),code->GetBufferSize()};
            return SUCCEEDED(dev->CreateComputePipelineState(&pd,IID_PPV_ARGS(&pso)));
        }
        void run(List* cmd,Buffer* src,Buffer* dst,const Frame& frame,bool encode) {
            cmd->SetComputeRootSignature(root.Get()); cmd->SetPipelineState(pso.Get());
            cmd->SetComputeRootShaderResourceView(0,src->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(1,dst->GetGPUVirtualAddress());
            if (encode && frame.extra) {
                Params init{}; init.mode=9;
                cmd->SetComputeRoot32BitConstants(2,7,&init,0);
                cmd->Dispatch(1,1,1);
                D3D12_RESOURCE_BARRIER b{}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
                b.UAV.pResource=dst; cmd->ResourceBarrier(1,&b);
            }
            for (const auto& p:frame.lanes) {
                if ((frame.guidesOnly || frame.colorBytes) && &p==&frame.lanes[0]) continue;
                // Depth already occupies its final byte range. The receiver
                // must still decode all three lanes, including depth.
                if (encode && frame.depthWritten && &p==&frame.lanes[2]) continue;
                cmd->SetComputeRoot32BitConstants(2,7,&p,0);
                cmd->Dispatch((p.width+255)/256,p.height,1);
            }
        }
    } encoder,decoder;
    bool z=false,mv=false,rgb=false,ready=false;
    void init(ID3D12Device* a,ID3D12Device* b,bool depth,bool motion,bool color) {
        z=depth; mv=motion; rgb=color;
        ready=(z||mv||rgb) && encoder.init(a,false) && decoder.init(b,true);
    }
    static bool make(ID3D12Device* dev,Ref<Buffer>& res,UINT64 size,bool readback=false) {
        D3D12_HEAP_PROPERTIES h{}; h.Type=readback?D3D12_HEAP_TYPE_READBACK:D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{}; d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; d.Width=size;
        d.Height=d.DepthOrArraySize=d.MipLevels=d.SampleDesc.Count=1; d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!readback) d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return SUCCEEDED(dev->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&d,
            readback?D3D12_RESOURCE_STATE_COPY_DEST:D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&res)));
    }
    Frame plan(Slot& s,ID3D12Device* a,ID3D12Device* b,UINT64 size,const D3D12_PLACED_SUBRESOURCE_FOOTPRINT* fp) {
        Frame f{};
        if (!ready || size>0x7fffffff || fp[3].Footprint.Width || fp[4].Footprint.Width) return {};
        auto fmt=fp[0].Footprint.Format;
        if (fmt!=DXGI_FORMAT_R8G8B8A8_UNORM && fmt!=DXGI_FORMAT_B8G8R8A8_UNORM &&
            fmt!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && fmt!=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB &&
            fmt!=DXGI_FORMAT_R10G10B10A2_UNORM) return {};
        if(fp[1].Footprint.Format!=DXGI_FORMAT_R16G16_FLOAT || fp[2].Footprint.Format!=DXGI_FORMAT_R32_FLOAT) return {};
        for (unsigned i=0;i<3;i++) {
            auto& d=fp[i].Footprint;
            if(!d.Width || (d.Width%4) || !d.Height) return {};
            UINT mode=i==0?(rgb?3u:0u):i==1?(mv?2u:0u):(z?1u:0u);
            f.lanes[i]={UINT(fp[i].Offset),d.RowPitch,d.Width,d.Height,f.prefix,mode,0};
            f.prefix+=d.Width*d.Height*(mode==0?4:mode==1?2:3);
        }
        f.lanes[0].tail=f.prefix;
        if(rgb) f.extra=f.lanes[0].width*f.lanes[0].height;
        if(s.capacity<size+16) {
            s={};
            if(!make(a,s.encoded,size+16)||!make(b,s.received,size+16)||!make(b,s.decoded,size)||
               !make(a,s.flag,16,true)) { s={}; return {}; }
            s.capacity=size+16;
        }
        f.enabled=true;
        return f;
    }
};
