// DualGPU: transfer the frame before NR and FG. Based on lf_show_relay.inl.
// The game packs on DIRECT, optionally exports on COPY, then consumes on SuperMotion's
// direct queue. No render-device pointers escape into the neural renderer.
#pragma once
#include <wrl/client.h>
#include <d3dcompiler.h>
#include "SuperMotionSwapChain.h"

class DualFrameRelay
{
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    using Texture = ID3D12Resource;
    static constexpr unsigned Count = 3, Channels = 5;
    HRESULT lastError = E_FAIL;
    static HRESULT check(HRESULT hr, const char* op, int line, HRESULT* error)
    {
        if (FAILED(hr)) {
            if (error) *error = hr;
            LOG_ERROR("[DualGPU] Relay line {} {} hr=0x{:08X}", line, op, (UINT)hr);
        }
        return hr;
    }
#define RELAY_FAILED(expr) FAILED(check((expr), #expr, __LINE__, &lastError))
#define RELAY_OK(expr) SUCCEEDED(check((expr), #expr, __LINE__, &lastError))
    struct Commands
    {
        Ptr<ID3D12CommandAllocator> alloc;
        Ptr<ID3D12GraphicsCommandList> list;
        bool begin(ID3D12Device* dev, HRESULT& lastError, D3D12_COMMAND_LIST_TYPE type = D3D12_COMMAND_LIST_TYPE_DIRECT)
        {
            if (!alloc) {
                if (RELAY_FAILED(dev->CreateCommandAllocator(type, IID_PPV_ARGS(&alloc)))) return false;
                return RELAY_OK(dev->CreateCommandList(0,type,alloc.Get(),nullptr,IID_PPV_ARGS(&list)));
            }
            return list && RELAY_OK(alloc->Reset()) && RELAY_OK(list->Reset(alloc.Get(), nullptr));
        }
        void run(ID3D12CommandQueue* q)
        {
            ID3D12CommandList* items[] = {list.Get()};
            q->ExecuteCommandLists(1, items);
        }
    };
    struct Slot
    {
        Ptr<Texture> motion;
        Ptr<ID3D12DescriptorHeap> views;
        Commands send, receive, copy;
        Ptr<Texture> packed, ticks;
        Ptr<ID3D12QueryHeap> queries;
        Ptr<ID3D12Heap> heaps[2];
        Ptr<Texture> buffer[2], local[Channels], source[Channels];
        UINT64 capacity = 0, mark = 0;
    } slots[Count];
    Ptr<ID3D12Device> game, neural;
    Ptr<ID3D12Fence> ready, opened, consumed;
    UINT64 seq = 0;
    Ptr<ID3D12CommandQueue> copier;
    Ptr<ID3D12Fence> packedReady, rendered;
    UINT64 frequency = 0;
    unsigned samples = 0;
    double packMs = 0;
    bool asyncCopy = false;
    // Read only after the receiver retired this slot. No CPU query wait.
    bool prepareTiming(Slot& s, ID3D12CommandQueue* producer)
    {
        if (!rendered) return true;
        if (!frequency && RELAY_FAILED(producer->GetTimestampFrequency(&frequency))) return false;
        if (!s.queries) {
            D3D12_QUERY_HEAP_DESC q{};
            q.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP; q.Count=2;
            D3D12_HEAP_PROPERTIES h{}; h.Type=D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; d.Width=16;
            d.Height=d.DepthOrArraySize=d.MipLevels=d.SampleDesc.Count=1;
            d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            return RELAY_OK(game->CreateQueryHeap(&q,IID_PPV_ARGS(&s.queries))) &&
                RELAY_OK(game->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&d,
                    D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&s.ticks)));
        }
        void* p=nullptr;
        D3D12_RANGE read{0,16}, none{};
        if (RELAY_FAILED(s.ticks->Map(0,&read,&p))) return false;
        const auto* t=static_cast<const UINT64*>(p);
        if (frequency && t[1]>=t[0]) {
            packMs+=1000.0*double(t[1]-t[0])/double(frequency);
            ++samples;
        }
        s.ticks->Unmap(0,&none);
        if (samples>=120) {
            LOG_INFO("[DualGPU] direct send GPU avg {} ms (local packing only when COPY enabled), COPY={}",packMs/samples,asyncCopy);
            samples=0; packMs=0;
        }
        return true;
    }
    bool broken = false;
    bool hadDepth = false, hadVelocity = false;
    template<typename T> bool share(T* obj, Ptr<T>& other)
    {
        HANDLE h = nullptr;
        if (RELAY_FAILED(game->CreateSharedHandle(obj,nullptr,GENERIC_ALL,nullptr,&h))) return false;
        bool ok = RELAY_OK(neural->OpenSharedHandle(h,IID_PPV_ARGS(&other)));
        CloseHandle(h);
        return ok;
    }
    bool reserve(Slot& s, UINT64 size)
    {
        if (s.capacity >= size) return true;
        s.capacity = 0;
        for (auto& b : s.buffer) b.Reset();
        D3D12_HEAP_DESC h{};
        h.SizeInBytes = (size + 65535) & ~UINT64(65535);
        h.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        h.Flags = D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER; // Match the native show relay.
        LOG_INFO("[DualGPU] Sharing {} bytes across adapters", h.SizeInBytes);
        if (RELAY_FAILED(game->CreateHeap(&h,IID_PPV_ARGS(&s.heaps[0]))) || !share(s.heaps[0].Get(),s.heaps[1])) return false;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = h.SizeInBytes; d.Height = d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;
        for (unsigned i=0; i<2; ++i)
            if (RELAY_FAILED((i ? neural : game)->CreatePlacedResource(s.heaps[i].Get(),0,&d,D3D12_RESOURCE_STATE_COMMON,
                                                              nullptr,IID_PPV_ARGS(&s.buffer[i])))) return false;
        if (asyncCopy) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_DEFAULT;
            d.Flags=D3D12_RESOURCE_FLAG_NONE;
            if (RELAY_FAILED(game->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,
                D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&s.packed)))) return false;
        }
        s.capacity = h.SizeInBytes;
        return true;
    }
    static void transition(ID3D12GraphicsCommandList* list, Texture* t, D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b)
    {
        if (a == b) return;
        D3D12_RESOURCE_BARRIER bar{};
        bar.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        bar.Transition = {t,0,a,b};
        list->ResourceBarrier(1,&bar);
    }
    static bool complete(ID3D12Fence* f, UINT64 mark, HRESULT& lastError)
    {
        if (!mark) return true;
        if (f->GetCompletedValue() < mark) {
            HANDLE ev = CreateEventW(nullptr,FALSE,FALSE,nullptr);
            if (!ev) { lastError=HRESULT_FROM_WIN32(GetLastError()); return false; }
            if (RELAY_FAILED(f->SetEventOnCompletion(mark,ev))) { CloseHandle(ev); return false; }
            DWORD wait = WaitForSingleObject(ev,5000);
            if (wait != WAIT_OBJECT_0)
                lastError=HRESULT_FROM_WIN32(wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError());
            CloseHandle(ev);
            if (wait != WAIT_OBJECT_0) {
                LOG_ERROR("[DualGPU] Fence wait failed mark={} result={}",mark,wait);
                return false;
            }
        }
        return f->GetCompletedValue()!=UINT64_MAX;
    }
    Ptr<ID3D12RootSignature> root;
    Ptr<ID3D12PipelineState> pso;
    bool setupMotion()
    {
        if (pso) return true;
        static constexpr char shader[] = R"(
Texture2D<float2> src : register(t0);
RWTexture2D<float2> dst : register(u0);
cbuffer Size : register(b0) { uint2 inputSize; uint2 outputSize; float2 scale; };
[numthreads(8,8,1)]
void main(uint3 p : SV_DispatchThreadID) {
    if (any(p.xy >= outputSize)) return;
    uint2 at = min(uint2((float2(p.xy)+0.5)*inputSize/outputSize),inputSize-1);
    float2 mv = src.Load(int3(at,0)) * scale * outputSize / inputSize;
    dst[p.xy] = all(isfinite(mv)) ? mv : float2(0,0);
})";
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        ranges[0].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[1].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ranges[0].NumDescriptors=ranges[1].NumDescriptors=1;
        ranges[1].OffsetInDescriptorsFromTableStart=1;
        D3D12_ROOT_PARAMETER args[2]{};
        args[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        args[0].DescriptorTable={2,ranges};
        args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        args[1].Constants={0,0,6};
        D3D12_ROOT_SIGNATURE_DESC desc{};
        desc.NumParameters=2; desc.pParameters=args;
        Ptr<ID3DBlob> sig,code;
        if (RELAY_FAILED(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&sig,nullptr)) ||
            RELAY_FAILED(neural->CreateRootSignature(0,sig->GetBufferPointer(),sig->GetBufferSize(),IID_PPV_ARGS(&root))) ||
            RELAY_FAILED(D3DCompile(shader,sizeof(shader)-1,"dual-motion",nullptr,nullptr,"main","cs_5_0",0,0,&code,nullptr)))
            return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pipe{};
        pipe.pRootSignature=root.Get();
        pipe.CS={code->GetBufferPointer(),code->GetBufferSize()};
        return RELAY_OK(neural->CreateComputePipelineState(&pipe,IID_PPV_ARGS(&pso)));
    }
    bool motion(Slot& s, const SuperMotionNativeFrameData& frame)
    {
        // Keep FG's native low-res vectors intact. NR consumes full-size pixel displacements.
        if (!frame.velocity || frame.isJitteredMV) return true;
        auto v=frame.velocity->GetDesc();
        if (v.Format!=DXGI_FORMAT_R16G16_FLOAT && v.Format!=DXGI_FORMAT_R32G32_FLOAT) return true;
        if (!setupMotion()) return false;
        auto d=s.local[0]->GetDesc();
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (!s.motion) {
            d.Format=DXGI_FORMAT_R16G16_FLOAT;
            d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; hd.NumDescriptors=2;
            if (RELAY_FAILED(neural->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,read,nullptr,IID_PPV_ARGS(&s.motion))) ||
                RELAY_FAILED(neural->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&s.views)))) return false;
        }
        auto cpu=s.views->GetCPUDescriptorHandleForHeapStart();
        neural->CreateShaderResourceView(s.local[1].Get(),nullptr,cpu);
        cpu.ptr+=neural->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        neural->CreateUnorderedAccessView(s.motion.Get(),nullptr,nullptr,cpu);
        auto* list=s.receive.list.Get();
        auto* heap=s.views.Get();
        list->SetDescriptorHeaps(1,&heap);
        list->SetComputeRootSignature(root.Get());
        list->SetPipelineState(pso.Get());
        list->SetComputeRootDescriptorTable(0,heap->GetGPUDescriptorHandleForHeapStart());
        struct Params {UINT w,h,x,y; float sx,sy;} params{
            frame.velocityWidth && frame.velocityWidth<=v.Width ? frame.velocityWidth : UINT(v.Width),
            frame.velocityHeight && frame.velocityHeight<=v.Height ? frame.velocityHeight : v.Height,
            UINT(d.Width),d.Height,frame.mvScaleX,frame.mvScaleY};
        list->SetComputeRoot32BitConstants(1,6,&params,0);
        transition(list,s.motion.Get(),read,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->Dispatch((params.x+7)/8,(params.y+7)/8,1);
        transition(list,s.motion.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,read);
        nrMotion=s.motion.Get();
        return true;
    }
public:
    // Opt-in per process. Keep the tested path unchanged unless explicitly selected.
    static bool enabled(const char* name)
    {
        char value[2]{};
        return GetEnvironmentVariableA(name, value, sizeof(value)) == 1 && value[0] == '1';
    }
    Texture* nrMotion=nullptr;
    static bool drain(ID3D12CommandQueue* q, HRESULT& lastError)
    {
        if (!q) return true;
        Ptr<ID3D12Device> d;
        Ptr<ID3D12Fence> f;
        return RELAY_OK(q->GetDevice(IID_PPV_ARGS(&d))) &&
            RELAY_OK(d->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&f))) &&
            RELAY_OK(q->Signal(f.Get(),1)) && complete(f.Get(),1,lastError);
    }
    static bool drain(ID3D12CommandQueue* q)
    {
        HRESULT error = E_FAIL;
        return drain(q,error);
    }
    HRESULT failure() const { return lastError; }
    bool failed() const { return broken; }
    bool init(ID3D12Device* src, ID3D12Device* dst)
    {
        game=src; neural=dst;
        if (enabled("NODIX_SPLIT_FENCES") &&
            RELAY_FAILED(src->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&rendered)))) return false;
        // COPY is the dual-GPU default. Explicit 0 keeps the direct control path.
        char copyFlag[2]{};
        if (GetEnvironmentVariableA("NODIX_COPY_QUEUE", copyFlag, sizeof(copyFlag)) == 0 ||
            enabled("NODIX_COPY_QUEUE")) {
            D3D12_COMMAND_QUEUE_DESC d{}; d.Type=D3D12_COMMAND_LIST_TYPE_COPY;
            asyncCopy=SUCCEEDED(src->CreateCommandQueue(&d,IID_PPV_ARGS(&copier))) &&
                SUCCEEDED(src->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&packedReady)));
            if (!asyncCopy) LOG_WARN("[DualGPU] COPY unavailable, using direct queue");
        }
        LOG_INFO("[DualGPU] split={} copy={} tripleLuma={} P95={} adaptive={}",rendered.Get()!=nullptr,
            asyncCopy,enabled("NODIX_TRIPLE_LUMA"),enabled("NODIX_PACE_P95"),enabled("NODIX_ADAPTIVE_PRESENT"));
        return RELAY_OK(src->CreateFence(0,D3D12_FENCE_FLAG_SHARED | D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER,
                                         IID_PPV_ARGS(&ready))) && share(ready.Get(),opened) &&
            RELAY_OK(dst->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&consumed)));
    }
    bool drainCopy() { return drain(copier.Get(),lastError); }
    bool renderPending() const { return rendered && seq>1 && rendered->GetCompletedValue()<seq-1; }
    bool sendPending() const { return seq>1 && ready->GetCompletedValue()<seq-1; }
    bool splitActive() const { return rendered.Get()!=nullptr; }
    void reset()
    {
        for (auto& slot : slots) slot = Slot{};
        nrMotion=nullptr;
        hadDepth=hadVelocity=false;
    }
    bool transfer(ID3D12CommandQueue* producer, ID3D12CommandQueue* consumer, ID3D12CommandQueue* display,
                  Texture* color, Texture* bridge, Texture*& picture, SuperMotionNativeFrameData& data)
    {
        if (broken) return false;
        broken=true;
        lastError=E_FAIL;
        Slot& s=slots[seq%Count];
        Slot& prev=slots[(seq+Count-1)%Count];
        // Completion on the receiver implies the game list completed too. CPU
        // waits only on ring exhaustion. Local textures remain queue-ordered.
        if (!complete(consumed.Get(),s.mark,lastError)) return false;
        if (!data.valid) data={};
        Texture* input[Channels]={color,data.velocity,data.depth,data.hudless,data.ui};
        D3D12_RESOURCE_STATES states[Channels]={D3D12_RESOURCE_STATE_PRESENT,data.velocityState,data.depthState,
                                               data.hudlessState,data.uiState};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[Channels]{};
        UINT64 total=0;
        bool drained=false;
        for (unsigned i=0;i<Channels;++i) {
            s.source[i]=input[i];
            if (!input[i]) continue;
            auto d=input[i]->GetDesc();
            if (d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.SampleDesc.Count!=1 ||
                d.DepthOrArraySize!=1 || (d.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) {
                LOG_ERROR("[DualGPU] Unsupported texture lane {} format {}", i, (UINT)d.Format);
                return false;
            }
            d.Flags=D3D12_RESOURCE_FLAG_NONE; d.Alignment=0; d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN; d.MipLevels=1;
            // The receive list and SwizzleIntoPicture are ordered on the same direct queue.
            // Only the color lane can use the persistent bridge: motion/depth need history.
            if (i==0 && bridge) {
                const auto dst=bridge->GetDesc();
                if (dst.Width==d.Width && dst.Height==d.Height && dst.Format==d.Format &&
                    dst.Dimension==d.Dimension && dst.SampleDesc.Count==1 && dst.DepthOrArraySize==1 &&
                    dst.MipLevels==1 && !(dst.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) {
                    if (s.local[0].Get()!=bridge) {
                        s.motion.Reset();
                        s.views.Reset();
                        s.local[0]=bridge;
                    }
                }
            }
            auto old=s.local[i] ? s.local[i]->GetDesc() : D3D12_RESOURCE_DESC{};
            if (old.Width!=d.Width || old.Height!=d.Height || old.Format!=d.Format) {
                if (s.local[i] && !drained) {
                    if (!drain(consumer,lastError) || !drain(display,lastError)) return false;
                    drained=true;
                }
                if (i==0) { s.motion.Reset(); s.views.Reset(); }
                D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_DEFAULT;
                if (RELAY_FAILED(neural->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,
                    i ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&s.local[i])))) return false;
            }
            UINT64 bytes=0;
            game->GetCopyableFootprints(&d,0,1,0,&fp[i],nullptr,nullptr,&bytes);
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT remoteLayout{};
            neural->GetCopyableFootprints(&d,0,1,0,&remoteLayout,nullptr,nullptr,nullptr);
            if (!bytes || bytes==UINT64_MAX || fp[i].Footprint.RowPitch!=remoteLayout.Footprint.RowPitch) {
                LOG_ERROR("[DualGPU] Invalid layout lane={} format={} bytes={} pitches={}/{}",
                          i,(UINT)d.Format,bytes,fp[i].Footprint.RowPitch,remoteLayout.Footprint.RowPitch);
                lastError=E_INVALIDARG;
                return false;
            }
            fp[i].Offset=total;
            total+=(bytes+511)&~UINT64(511);
        }
        if (!reserve(s,total) || !s.send.begin(game.Get(),lastError) || !s.receive.begin(neural.Get(),lastError)) return false;
        if (!prepareTiming(s,producer)) return false;
        auto out=s.send.list.Get(); auto in=s.receive.list.Get();
        if (rendered) out->EndQuery(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        for (unsigned i=0;i<Channels;++i) {
            if (!input[i]) continue;
            D3D12_TEXTURE_COPY_LOCATION tex{}, shared{};
            tex.pResource=input[i]; tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            shared.pResource=asyncCopy ? s.packed.Get() : s.buffer[0].Get(); shared.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            shared.PlacedFootprint=fp[i];
            transition(out,input[i],states[i],D3D12_RESOURCE_STATE_COPY_SOURCE);
            out->CopyTextureRegion(&shared,0,0,0,&tex,nullptr);
            transition(out,input[i],D3D12_RESOURCE_STATE_COPY_SOURCE,states[i]);
            shared.pResource=s.buffer[1].Get(); tex.pResource=s.local[i].Get();
            const auto rest=i ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON;
            transition(in,tex.pResource,rest,D3D12_RESOURCE_STATE_COPY_DEST);
            in->CopyTextureRegion(&tex,0,0,0,&shared,nullptr);
            transition(in,tex.pResource,D3D12_RESOURCE_STATE_COPY_DEST,rest);
        }
        nrMotion=nullptr;
        if (!motion(s,data)) return false;
        if (rendered) {
            out->EndQuery(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
            out->ResolveQueryData(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,s.ticks.Get(),0);
        }
        if (RELAY_FAILED(out->Close()) || RELAY_FAILED(in->Close())) return false;
        // The producer restores all game textures before COPY can touch the
        // private snapshot. Buffers decay to COMMON between submissions.
        if (asyncCopy) {
            if (!s.copy.begin(game.Get(),lastError,D3D12_COMMAND_LIST_TYPE_COPY)) return false;
            s.copy.list->CopyBufferRegion(s.buffer[0].Get(),0,s.packed.Get(),0,total);
            if (RELAY_FAILED(s.copy.list->Close())) return false;
        }
        ++seq;
        if (rendered && RELAY_FAILED(producer->Signal(rendered.Get(),seq))) return false;
        s.send.run(producer);
        auto* sender=producer;
        if (asyncCopy) {
            if (RELAY_FAILED(producer->Signal(packedReady.Get(),seq)) ||
                RELAY_FAILED(copier->Wait(packedReady.Get(),seq))) return false;
            sender=copier.Get();
            s.copy.run(sender);
        }
        if (RELAY_FAILED(sender->Signal(ready.Get(),seq)) || RELAY_FAILED(consumer->Wait(opened.Get(),seq))) return false;
        s.receive.run(consumer);
        if (RELAY_FAILED(consumer->Signal(consumed.Get(),seq))) return false;
        s.mark=seq;
        picture=s.local[0].Get();
        auto current=[&](unsigned i)->Texture* { return input[i]?s.local[i].Get():nullptr; };
        data.velocity=current(1); data.depth=current(2); data.hudless=current(3); data.ui=current(4);
        data.velocityState=data.depthState=data.hudlessState=data.uiState=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        auto history=[&](unsigned i,bool valid)->Texture* {
            if (!valid || data.reset || !current(i) || !prev.local[i]) return nullptr;
            auto a=current(i)->GetDesc(), b=prev.local[i]->GetDesc();
            return a.Width==b.Width && a.Height==b.Height && a.Format==b.Format ? prev.local[i].Get() : nullptr;
        };
        data.velocityBefore=history(1,hadVelocity); data.depthBefore=history(2,hadDepth);
        hadVelocity=data.velocity!=nullptr; hadDepth=data.depth!=nullptr;
        if (seq==1 || seq%300==0)
            LOG_INFO("[DualGPU] frame {} bytes {} directColor={} motion={} depth={} HUDless={} UI={}", seq,total,picture==bridge,
                     hadVelocity,hadDepth,data.hudless!=nullptr,data.ui!=nullptr);
        broken=false;
        return true;
    }
};
#undef RELAY_FAILED
#undef RELAY_OK
