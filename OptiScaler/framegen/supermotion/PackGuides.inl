    // Included inside DualFrameRelay. Never borrow game resources past ValidNow.
    Ptr<ID3D12RootSignature> guideRoot;
    Ptr<ID3D12PipelineState> guidePipe;
    bool textureMV=false, fusedGuides=false;
    bool setupGuidePack() {
        static constexpr char program[]=R"GUIDE(
#ifdef DIRECT_GUIDE
Texture2D<float2> motionIn : register(t0);
#else
ByteAddressBuffer motionIn : register(t0);
#endif
Texture2D<float> depthIn : register(t1);
RWByteAddressBuffer wireOut : register(u0);
cbuffer Dimensions : register(b0) { uint mw,mh,pitch,zw,zh,zOffset; };
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID) {
    uint x=id.x*4, y=id.y;
    if(x<mw && y<mh) {
#ifdef DIRECT_GUIDE
        uint4 v;
        [unroll] for(uint i=0;i<4;i++) {
            uint2 h=f32tof16(motionIn.Load(int3(x+i,y,0)));
            v[i]=h.x|(h.y<<16);
        }
#else
        uint4 v=motionIn.Load4(y*pitch+4*x);
#endif
        v=((v>>4)&4095)|((v>>20)<<12);
        wireOut.Store3((y*mw+x)*3,uint3(v.x|(v.y<<24),(v.y>>8)|(v.z<<16),(v.z>>16)|(v.w<<8)));
    }
#ifdef FUSE_GUIDES
    if(x<zw && y<zh) {
        uint4 d;
        [unroll] for(uint j=0;j<4;j++) d[j]=f32tof16(depthIn.Load(int3(x+j,y,0)));
        wireOut.Store2(zOffset+2*(y*zw+x),d.xz|(d.yw<<16));
    }
#endif
}
)GUIDE";
        D3D_SHADER_MACRO defs[3]{};
        unsigned i=0;
        if(textureMV) defs[i++]={"DIRECT_GUIDE","1"};
        if(fusedGuides) defs[i++]={"FUSE_GUIDES","1"};
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,2}};
        D3D12_ROOT_PARAMETER args[2]{};
        args[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        args[0].DescriptorTable={2,ranges};
        args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        args[1].Constants={0,0,6};
        D3D12_ROOT_SIGNATURE_DESC rs{2,args,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        Ptr<ID3DBlob> bytes,cs;
        if (FAILED(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,nullptr)) ||
            FAILED(game->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),IID_PPV_ARGS(&guideRoot))) ||
            FAILED(D3DCompile(program,sizeof(program)-1,"plane-pack",defs,nullptr,"main","cs_5_0",0,0,&cs,nullptr))) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
        p.pRootSignature=guideRoot.Get(); p.CS={cs->GetBufferPointer(),cs->GetBufferSize()};
        return SUCCEEDED(game->CreateComputePipelineState(&p,IID_PPV_ARGS(&guidePipe)));
    }

    bool packGuides(Slot& g,ID3D12GraphicsCommandList* cmd,UINT pitch,UINT offset) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,3,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
        if (!g.guideViews && FAILED(game->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&g.guideViews)))) return false;
        auto cpu=g.guideViews->GetCPUDescriptorHandleForHeapStart();
        const UINT step=game->GetDescriptorHandleIncrementSize(hd.Type);
        D3D12_SHADER_RESOURCE_VIEW_DESC mv{};
        mv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(textureMV) {
            mv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            mv.Format=DXGI_FORMAT_R16G16_FLOAT; mv.Texture2D.MipLevels=1;
        } else {
            mv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            mv.Format=DXGI_FORMAT_R32_TYPELESS; mv.Buffer.Flags=D3D12_BUFFER_SRV_FLAG_RAW;
            mv.Buffer.NumElements=UINT(g.capacity/4);
        }
        game->CreateShaderResourceView(textureMV?g.source[1].Get():g.packed.Get(),&mv,cpu);
        cpu.ptr+=step;
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.Format=g.source[2]->GetDesc().Format==DXGI_FORMAT_R16_FLOAT ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        z.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D; z.Texture2D.MipLevels=1;
        game->CreateShaderResourceView(g.source[2].Get(),&z,cpu);
        cpu.ptr+=step;
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format=DXGI_FORMAT_R32_TYPELESS; u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
        u.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW; u.Buffer.NumElements=UINT(g.wire.capacity/4);
        game->CreateUnorderedAccessView(g.wire.encoded.Get(),nullptr,&u,cpu);
        auto* heap=g.guideViews.Get();
        cmd->SetDescriptorHeaps(1,&heap);
        cmd->SetComputeRootSignature(guideRoot.Get()); cmd->SetPipelineState(guidePipe.Get());
        cmd->SetComputeRootDescriptorTable(0,heap->GetGPUDescriptorHandleForHeapStart());
        const auto m=g.source[1]->GetDesc(), d=g.source[2]->GetDesc();
        const UINT sizes[]={UINT(m.Width),m.Height,pitch,UINT(d.Width),d.Height,offset};
        cmd->SetComputeRoot32BitConstants(1,6,sizes,0);
        const UINT w=fusedGuides?(std::max)(sizes[0],sizes[3]):sizes[0];
        cmd->Dispatch((w+255)/256,fusedGuides?(std::max)(m.Height,d.Height):m.Height,1);
        return true;
    }
