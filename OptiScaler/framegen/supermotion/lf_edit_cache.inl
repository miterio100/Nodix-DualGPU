// Interval-two/three temporal edit cache inspired by janblade's DlssNrEditCache.
// History lives on the receiving DIRECT queue, independent of the NR banks.
static constexpr char kEditHlsl[] = R"EC(
cbuffer Args : register(b0) { uint2 sizePx; uint2 zSize; uint mode; uint fade; uint inverted; };
Texture2D<float4> baseTex : register(t0);
Texture2D<float2> motionTex : register(t1);
Texture2D<float> depthTex : register(t2);
Texture2D<float4> historyTex : register(t3);
Texture2D<float4> auxTex : register(t4);
Texture2D<float4> answerTex : register(t5);
RWTexture2D<float4> editOut : register(u0);
RWTexture2D<float4> auxOut : register(u1);
RWTexture2D<float4> resultTex : register(u2);
RWTexture2D<float2> composed : register(u3);
SamplerState clampSampler : register(s0);
[numthreads(8,8,1)]
void CSMain(uint3 tid : SV_DispatchThreadID) {
    uint2 p=tid.xy;
    if(any(p>=sizePx)) return;
    float2 uv=(float2(p)+0.5)/sizePx;
    float2 mv=motionTex[p];
    bool finiteMV=all(isfinite(mv));
    if(!finiteMV) mv=0;
    float2 prev=uv+mv/sizePx;
    bool inside=finiteMV && all(prev>0) && all(prev<1);
    if(mode==2) {
        float2 older=auxTex.SampleLevel(clampSampler,prev,0).xy;
        composed[p]=(inside && all(isfinite(older))) ? mv+older : mv;
        return;
    }
    float4 src=baseTex[p];
    float3 light=src.rgb*src.rgb;
    float z=depthTex[min(uint2(uv*zSize),zSize-1)];
    float logZ=log2(max(inverted!=0 ? z : 1.0-z,0.000001));
    float lum=dot(light,float3(.2126,.7152,.0722));
    const float eps=.0005;
    float3 change=0;
    float trust=0;
    float2 toAnchor=mv;
    if(mode==1 || mode==3 || fade!=0) {
        float4 hist=historyTex.SampleLevel(clampSampler,prev,0);
        float4 aux=auxTex.SampleLevel(clampSampler,prev,0);
        float oldLum=aux.z;
        float oldZ=aux.w;
        trust=inside && isfinite(z) ? 1.0 : 0.0;
        trust*=1-smoothstep(.06,.30,abs(logZ-oldZ));
        trust*=1-smoothstep(.15,.65,abs(lum-oldLum)/(.05+max(lum,oldLum)));
        trust*=1-smoothstep(.012,.055,length(mv/sizePx));
        change=hist.rgb*trust;
        if(mode==3) {
            // Sample the preceding displacement at the reprojected position.
            // Keep motion independent of colour rejection for the next NGX call.
            if(inside && all(isfinite(aux.xy))) toAnchor+=aux.xy;
            float2 anchorUV=uv+toAnchor/sizePx;
            if(any(anchorUV<0) || any(anchorUV>1) || hist.a<=0) {
                trust=0;
                change=0;
            }
        }
    }
    auxOut[p]=float4(toAnchor,lum,logZ);
    if(mode==0) {
        float4 answer=answerTex[p];
        float3 fresh=clamp(log2((answer.rgb*answer.rgb+eps)/(light+eps)),-4.0,4.0);
        editOut[p]=float4(fresh,1);
        if(fade!=0) {
            float3 mixed=fresh*(1-.5*trust)+.5*change;
            resultTex[p]=float4(sqrt(saturate((light+eps)*exp2(mixed)-eps)),answer.a);
        }
    } else {
        editOut[p]=float4(change,trust);
        resultTex[p]=float4(sqrt(saturate((light+eps)*exp2(change)-eps)),src.a);
    }
}
)EC";

struct EditCache {
    using Tex = ID3D12Resource;
    ID3D12RootSignature* root=nullptr;
    ID3D12PipelineState* pso=nullptr;
    ID3D12DescriptorHeap* heap=nullptr;
    Tex *anchor=nullptr, *metadata=nullptr, *carried=nullptr, *previous=nullptr, *combined=nullptr;
    UINT width=0,height=0,last=0,refreshes=0,hits=0;
    UINT zw=0,zh=0,inverted=0;
    int settings[5]{};
    bool valid=false, disabled=false;
    UINT skipped=0;
    static UINT interval() {
        static const UINT value=[] {
            char v[4]{};
            return GetEnvironmentVariableA("NODIX_NR_CACHE_INTERVAL",v,sizeof(v))==1 && v[0]=='3' ? 3u : 2u;
        }();
        return value;
    }
    bool updateSettings() {
        const int current[]={int(smOpt.dlss5_style.load()), int(smOpt.dlss5_intensity.load()),
            int(smOpt.dlss5_tone.load()),int(smOpt.dlss5_structure.load()),int(smOpt.dlss5_skin.load())};
        const bool same=memcmp(settings,current,sizeof(settings))==0;
        memcpy(settings,current,sizeof(settings));
        return same;
    }
    static bool enabled() {
        static const bool on=[] {
            char v[16]{};
            return !GetEnvironmentVariableA("NODIX_NR_EDIT_CACHE",v,sizeof(v)) || v[0]=='1';
        }();
        return on;
    }
    void clear() {
        for(auto t:{&anchor,&metadata,&carried,&previous,&combined})
            if(*t){ (*t)->Release(); *t=nullptr; }
        width=height=0;
        valid=false;
        skipped=0;
    }
    bool ensure(UINT w,UINT h) {
        if(!pso || !heap || disabled) return false;
        if(width==w && height==h) return true;
        // Resolution changes drain through EnsurePipelineAndFeatures.
        clear();
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        for(auto t:{&anchor,&metadata,&carried,&previous})
            *t=MakeTex(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,true,read);
        combined=MakeTex(w,h,DXGI_FORMAT_R16G16_FLOAT,true,read);
        if(!anchor || !metadata || !carried || !previous || !combined){
            clear(); disabled=true; Trace("[EditCache] allocation failed, full NR"); return false;
        }
        width=w; height=h;
        Trace("[EditCache] receiver %ux%u interval=%u depth/motion guard enabled",w,h,interval());
        return true;
    }
    // 0 capture, 1 first reuse, 2 compose current -> last evaluated motion,
    // 3 second reuse (read carried, overwrite the old anchor, then exchange).
    void dispatch(UINT mode,Tex* base,Tex* mv,Tex* depth,Tex* answer,Tex* output,bool blend) {
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        Tex* a=mode==1 ? carried : anchor;
        Tex* b=mode==1 ? previous : metadata;
        auto cmd=lfCore.cmd;
        auto transition=[&](Tex* t,auto from,auto to){
            auto barrier=Barrier(t,from,to); cmd->ResourceBarrier(1,&barrier);
        };
        if(mode==2) transition(combined,read,write);
        else {transition(a,read,write);transition(b,read,write);}
        if(answer) transition(answer,write,read);
        auto cpu=heap->GetCPUDescriptorHandleForHeapStart();
        auto gpu=heap->GetGPUDescriptorHandleForHeapStart();
        const UINT stride=lfCore.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const UINT offset=(lfCore.ring_slot*2+(mode==2 ? 1 : 0))*10*stride;
        cpu.ptr+=offset; gpu.ptr+=offset;
        for(Tex* t:{base,mv,depth,mode==1?anchor:carried,mode==1?metadata:previous,answer?answer:base}){
            lfCore.device->CreateShaderResourceView(t,nullptr,cpu);cpu.ptr+=stride;
        }
        auto uav=[&](Tex* t,DXGI_FORMAT fmt){
            D3D12_UNORDERED_ACCESS_VIEW_DESC desc{};
            desc.Format=fmt;desc.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
            lfCore.device->CreateUnorderedAccessView(t,nullptr,&desc,cpu);cpu.ptr+=stride;
        };
        uav(mode==2?nullptr:a,DXGI_FORMAT_R16G16B16A16_FLOAT);
        uav(mode==2?nullptr:b,DXGI_FORMAT_R16G16B16A16_FLOAT);
        uav(output,DXGI_FORMAT_R8G8B8A8_UNORM);
        uav(mode==2?combined:nullptr,DXGI_FORMAT_R16G16_FLOAT);
        UINT args[]={width,height,zw,zh,mode,UINT(blend),inverted};
        cmd->SetDescriptorHeaps(1,&heap);
        cmd->SetComputeRootSignature(root);
        cmd->SetComputeRoot32BitConstants(0,7,args,0);
        cmd->SetComputeRootDescriptorTable(1,gpu);
        cmd->SetPipelineState(pso);
        cmd->Dispatch((width+7)/8,(height+7)/8,1);
        if(answer) transition(answer,read,write);
        if(mode==2) transition(combined,write,read);
        else {transition(a,write,read);transition(b,write,read);}
        if(mode==3) {
            // Descriptors already recorded in the ring retain their resources.
            // Both compose and refresh now read the second carried frame.
            std::swap(anchor,carried);
            std::swap(metadata,previous);
        }
    }
};
static EditCache editCache;
