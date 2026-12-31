// DualGPU: transfer the frame before NR and FG. Based on lf_show_relay.inl.
// The game packs on DIRECT, optionally exports on COPY, then consumes on SuperMotion's
// direct queue. No render-device pointers escape into the neural renderer.
#pragma once
#include <chrono>
#include <cstring>
#include <wrl/client.h>
#include <d3dcompiler.h>
#include "SuperMotionSwapChain.h"
#include "Wire4090.h"
#include "PlaneTap.h"
#include "RelayTimeline.h"
#include "NodixDualProfile.h"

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
    RelayTimeline clockStats;
    Wire4090 codec;
    struct Storage {
        Ptr<ID3D12Heap> heaps[2];
        Ptr<Texture> buffer[2], packed;
        UINT64 capacity=0;
    };
    static bool stages() {
        static const bool active=enabled("NODIX_STAGE_TRACE");
        return active;
    }
    static double traceClock() {
        return stages()?std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count():0.;
    }
    struct Span {
        Ptr<ID3D12QueryHeap> q;
        Ptr<Texture> back;
        UINT64 hz=0;
        bool tried=false;
        void start(ID3D12Device* dev, ID3D12CommandQueue* queue, ID3D12GraphicsCommandList* list, bool required=false) {
            static const bool profilePlanes=enabled("NODIX_PROFILE_COPY");
            if (!required && !stages() && !profilePlanes) return;
            if (!tried) {
                tried=true;
                D3D12_QUERY_HEAP_DESC desc{};
                desc.Count=2; desc.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
                if(queue->GetDesc().Type==D3D12_COMMAND_LIST_TYPE_COPY){
                    D3D12_FEATURE_DATA_D3D12_OPTIONS3 opts{};
                    if(FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3,&opts,sizeof(opts))) || !opts.CopyQueueTimestampQueriesSupported)return;
                    desc.Type=D3D12_QUERY_HEAP_TYPE_COPY_QUEUE_TIMESTAMP;
                }
                D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC d{}; d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
                d.Width=16; d.Height=d.DepthOrArraySize=d.MipLevels=d.SampleDesc.Count=1;
                d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                if(FAILED(queue->GetTimestampFrequency(&hz)) || !hz ||
                    FAILED(dev->CreateQueryHeap(&desc,IID_PPV_ARGS(&q))) ||
                    FAILED(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&back)))) return;
            }
            if(back) list->EndQuery(q.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        }
        void end(ID3D12GraphicsCommandList* list){
            if(!back)return;
            list->EndQuery(q.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
            list->ResolveQueryData(q.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,back.Get(),0);
        }
        double read(){
            UINT64* t=nullptr; D3D12_RANGE r{0,16},none{};
            if(!back || FAILED(back->Map(0,&r,reinterpret_cast<void**>(&t))))return -1;
            double ms=t[1]>=t[0]?1000.*(t[1]-t[0])/hz:-1.;
            back->Unmap(0,&none);
            return ms;
        }
    };
    struct Slot : Storage
    {
        Span packTime,uploadTime,guideTime,colorTime,decodeTime;
        bool traced=false, planeSample=false;
        Storage color;
        Commands download, fetchColor, decode;
        Ptr<Texture> guideIn,guideOut,colorIn;
        UINT64 planeSize=0,colorSize=0;
        Commands snapshot, exportColor, importColor;
        bool timedParts=false;
        Wire4090::Slot wire;
        Ptr<Texture> motion;
        Ptr<ID3D12DescriptorHeap> views;
        Commands send, receive, copy, convert;
        Ptr<Texture> zTemp, mvTemp;
        Ptr<ID3D12DescriptorHeap> zViews, guideViews;
        Storage tail;
        Commands sendTail, fetchTail;
        Ptr<Texture> ticks;
        Ptr<ID3D12QueryHeap> queries, copyQueries;
        Ptr<Texture> copyTicks;
        bool hadConversion=false;
        Ptr<Texture> local[Channels], source[Channels];
        Ptr<Texture> preSource, preLocal;
        UINT64 mark = 0;
    } slots[8];
    unsigned historyCount=Count, previousSlot=0;
    // Pick by submission mark instead of seq % capacity. Modulo changes
    // at growth can select the previous picture as the write target.
    unsigned historySlot() {
        if (!growGuides || !planes) return unsigned(seq%Count);
        unsigned oldest=0;
        for (unsigned i=1;i<historyCount;++i)
            if (slots[i].mark<slots[oldest].mark) oldest=i;
        if (historyCount==4 && slots[oldest].mark) {
            const UINT64 done=consumed->GetCompletedValue();
            if (done!=UINT64_MAX && done<slots[oldest].mark) {
                historyCount=8;
                LOG_INFO("[NodixDual] relay history 4->8 seq={} oldest={} completed={}",seq,slots[oldest].mark,done);
                return 4;
            }
        }
        return oldest;
    }
    Ptr<ID3D12Device> game, neural;
    Ptr<ID3D12Fence> ready, opened, consumed;
    UINT64 seq = 0;
    Ptr<ID3D12CommandQueue> copier;
    Ptr<ID3D12Fence> packedReady, rendered;
    UINT64 frequency = 0;
    unsigned samples = 0;
    double packMs = 0, depthMs=0, renderGap=0, exportMs=0;
    UINT64 previousEnd=0, copyRate=0;
    double colorMs=0, guideMs=0, copyGap=0;
    unsigned partsN=0;
    unsigned depthN=0, gapN=0, copyN=0;
    bool asyncCopy = false;
    bool nativeColor=false, directCopy=false, splitColor=false, earlyColor=false, profile=false;
    Ptr<ID3D12Fence> snapshotDone, colorReady, colorOpened;
    // Read only after the receiver retired this slot. No CPU query wait.
    bool prepareTiming(Slot& s, ID3D12CommandQueue* producer)
    {
        if (!rendered) return true;
        if (!frequency && RELAY_FAILED(producer->GetTimestampFrequency(&frequency))) return false;
        clockStats.collect(frequency);
        if (!s.queries) {
            D3D12_QUERY_HEAP_DESC q{};
            q.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP; q.Count=3;
            D3D12_HEAP_PROPERTIES h{}; h.Type=D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; d.Width=24;
            d.Height=d.DepthOrArraySize=d.MipLevels=d.SampleDesc.Count=1;
            d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (copyRate) {
                auto cq=q; cq.Count=4; d.Width=32; cq.Type=D3D12_QUERY_HEAP_TYPE_COPY_QUEUE_TIMESTAMP;
                if (FAILED(game->CreateQueryHeap(&cq,IID_PPV_ARGS(&s.copyQueries))) ||
                    FAILED(game->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&d,
                        D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&s.copyTicks)))) {
                    s.copyQueries.Reset(); s.copyTicks.Reset();
                    LOG_WARN("[DualGPU] COPY timing unavailable");
                }
            }
            return RELAY_OK(game->CreateQueryHeap(&q,IID_PPV_ARGS(&s.queries))) &&
                RELAY_OK(game->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&d,
                    D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&s.ticks)));
        }
        void* p=nullptr;
        D3D12_RANGE read{0,24}, none{};
        if (RELAY_FAILED(s.ticks->Map(0,&read,&p))) return false;
        const auto* t=static_cast<const UINT64*>(p);
        if (frequency && t[0] && t[1]>=t[0]) {
            packMs+=1000.0*double(t[1]-t[0])/double(frequency);
            if (!samples && clockStats.overlap) clockStats.calibrate(producer,copier.Get());
            if (previousEnd && t[0]>=previousEnd) {
                clockStats.sample(previousEnd,t[0],frequency,copyRate);
                renderGap+=1000.0*double(t[0]-previousEnd)/frequency;
                ++gapN;
            }
            previousEnd=t[1];
            if (s.hadConversion && t[2]>=t[0] && t[2]<=t[1]) {
                depthMs+=1000.0*double(t[2]-t[0])/frequency;
                ++depthN;
            }
            ++samples;
        }
        s.ticks->Unmap(0,&none);
        clockStats.lastA=clockStats.holeA=clockStats.holeB=0;
        read.End=s.timedParts?32:16;
        if (s.copyQueries && SUCCEEDED(s.copyTicks->Map(0,&read,&p))) {
            const auto* stamps=static_cast<const UINT64*>(p);
            if (stamps[1]>=stamps[0]) {
                clockStats.lastA=stamps[0]; clockStats.lastB=stamps[1];
                exportMs+=1000.0*double(stamps[1]-stamps[0])/copyRate;
                if (s.timedParts && stamps[0]<=stamps[2] && stamps[2]<=stamps[3] && stamps[3]<=stamps[1]) {
                    const double ms=1000.0/copyRate;
                    colorMs+=(stamps[2]-stamps[0])*ms;
                    guideMs+=(stamps[1]-stamps[3])*ms;
                    copyGap+=(stamps[3]-stamps[2])*ms;
                    clockStats.holeA=stamps[2]; clockStats.holeB=stamps[3];
                    ++partsN;
                }
                ++copyN;
            }
            s.copyTicks->Unmap(0,&none);
        }
        if (samples>=120) {
            clockStats.report();
            if (partsN) {
                LOG_INFO("[DualGPU] COPY ms color={} guides={} gap={} n={}",colorMs/partsN,guideMs/partsN,copyGap/partsN,partsN);
                colorMs=guideMs=copyGap=0; partsN=0;
            }
            if (timing) LOG_INFO("[DualGPU] 4090 ms between sends (render incl RR + idle)={} send={} depth inside send={} n={} COPY={} n={} (-1 unavailable)",
                gapN?renderGap/gapN:-1.0,packMs/samples,depthN?depthMs/depthN:-1.0,depthN,copyN?exportMs/copyN:-1.0,copyN);
            renderGap=depthMs=exportMs=0; gapN=depthN=copyN=0;
            LOG_INFO("[DualGPU] direct send GPU avg {} ms (local packing only when COPY enabled), COPY={}",packMs/samples,asyncCopy);
            samples=0; packMs=0;
        }
        return true;
    }
    bool directMV=false, directZ=false, batch=false, cache=false, timing=false;
    bool reuseGuides=false;
    Ptr<ID3D12RootSignature> zRoot;
    Ptr<ID3D12PipelineState> zPipe;
    bool setupZ()
    {
        static const char shader[]=R"(
Texture2D<float> src : register(t0);
#ifdef PACKED
RWByteAddressBuffer dst : register(u0);
#else
RWTexture2D<float> dst : register(u0);
#endif
cbuffer Layout : register(b0) { uint width,height,offsetBytes,pitch; };
[numthreads(8,8,1)]
void main(uint3 p:SV_DispatchThreadID) {
    if(p.x>=width || p.y>=height) return;
#ifdef PACKED
    // A zero pitch selects the tight Z16 wire lane. Each thread owns
    // one DWORD, with the same pixel order as Wire4090's half encoder.
    if (pitch==0) {
        uint x=p.x*2;
        if(x>=width) return;
        uint lo=f32tof16(src.Load(int3(x,p.y,0)));
        uint hi=f32tof16(src.Load(int3(x+1,p.y,0)));
        dst.Store(offsetBytes+(p.y*width+x)*2,lo|(hi<<16));
        return;
    }
#endif
    float z=src.Load(int3(p.xy,0));
#ifdef PACKED
    dst.Store(offsetBytes+p.y*pitch+p.x*4,asuint(z));
#else
    dst[p.xy]=z;
#endif
})";
        D3D_SHADER_MACRO macros[]={{"PACKED","1"},{nullptr,nullptr}};
        D3D12_DESCRIPTOR_RANGE ranges[2]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,1}};
        D3D12_ROOT_PARAMETER args[2]{};
        args[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        args[0].DescriptorTable={2,ranges};
        args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        args[1].Constants={0,0,4};
        D3D12_ROOT_SIGNATURE_DESC desc{2,args,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        Ptr<ID3DBlob> sig,code;
        if (FAILED(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&sig,nullptr)) ||
            FAILED(game->CreateRootSignature(0,sig->GetBufferPointer(),sig->GetBufferSize(),IID_PPV_ARGS(&zRoot))) ||
            FAILED(D3DCompile(shader,sizeof(shader)-1,"relay-depth",directZ?macros:nullptr,nullptr,"main","cs_5_0",0,0,&code,nullptr))) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature=zRoot.Get(); d.CS={code->GetBufferPointer(),code->GetBufferSize()};
        return SUCCEEDED(game->CreateComputePipelineState(&d,IID_PPV_ARGS(&zPipe)));
    }
    bool scratch(Ptr<Texture>& dst,D3D12_RESOURCE_DESC desc,bool uav)
    {
        if (dst) {
            const auto old=dst->GetDesc();
            if (old.Width==desc.Width && old.Height==desc.Height && old.Format==desc.Format) return true;
        }
        dst.Reset();
        D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_DEFAULT;
        desc.Flags=uav?D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS:D3D12_RESOURCE_FLAG_NONE;
        desc.Alignment=0; desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        return RELAY_OK(game->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_COPY_SOURCE,nullptr,IID_PPV_ARGS(&dst)));
    }
    bool depth(Slot& s,ID3D12GraphicsCommandList* cmd,D3D12_RESOURCE_STATES state,
               const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp, const Wire4090::Params* z16)
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,2,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,0};
        if (!s.zViews && RELAY_FAILED(game->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&s.zViews)))) return false;
        auto* src=s.source[2].Get();
        auto cpu=s.zViews->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=src->GetDesc().Format==DXGI_FORMAT_R16_FLOAT ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels=1;
        game->CreateShaderResourceView(src,&srv,cpu);
        cpu.ptr+=game->GetDescriptorHandleIncrementSize(hd.Type);
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        if (directZ) {
            u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER; u.Format=DXGI_FORMAT_R32_TYPELESS;
            u.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;
            u.Buffer.NumElements=UINT((z16?s.wire.capacity:s.capacity)/4);
        } else {
            if (!scratch(s.zTemp,s.local[2]->GetDesc(),true)) return false;
            u.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D; u.Format=DXGI_FORMAT_R32_FLOAT;
        }
        auto* dst=z16?s.wire.encoded.Get():(directZ?s.packed.Get():s.zTemp.Get());
        game->CreateUnorderedAccessView(dst,nullptr,&u,cpu);
        const auto rest=directZ?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_COPY_SOURCE;
        transition(cmd,src,state,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(cmd,dst,rest,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        ID3D12DescriptorHeap* heaps[]={s.zViews.Get()};
        cmd->SetDescriptorHeaps(1,heaps);
        cmd->SetComputeRootSignature(zRoot.Get()); cmd->SetPipelineState(zPipe.Get());
        cmd->SetComputeRootDescriptorTable(0,s.zViews->GetGPUDescriptorHandleForHeapStart());
        const UINT sizes[]={fp.Footprint.Width,fp.Footprint.Height,z16?z16->wire:UINT(fp.Offset),z16?0u:fp.Footprint.RowPitch};
        cmd->SetComputeRoot32BitConstants(1,4,sizes,0);
        const UINT threadsX=z16?sizes[0]/2:sizes[0];
        cmd->Dispatch((threadsX+7)/8,(sizes[1]+7)/8,1);
        transition(cmd,dst,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,rest);
        transition(cmd,src,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,state);
        return true;
    }
    struct LayoutEntry {
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT64 bytes=0;
    } layouts[Channels];
    void transport(Slot& s,const Wire4090::Frame& f,ID3D12GraphicsCommandList* out,ID3D12GraphicsCommandList* in)
    {
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
        constexpr auto dst=D3D12_RESOURCE_STATE_COPY_DEST;
        constexpr auto pred=D3D12_RESOURCE_STATE_PREDICATION;
        auto* a=s.wire.encoded.Get(); auto* b=s.wire.received.Get(); auto* c=s.wire.decoded.Get();
        transition(out,s.packed.Get(),dst,read);
        const bool inEncoded=f.colorBytes && !f.early && !f.directRead;
        transition(out,a,inEncoded?dst:common,write);
        codec.encoder.run(out,s.packed.Get(),a,f,true);
        // The header predicate is nonzero only for a nonuniform high byte.
        // Predication is on DIRECT. COPY transfers just the fixed prefix.
        if (f.extra) {
            transition(out,a,write,pred);
            out->SetPredication(a,0,D3D12_PREDICATION_OP_EQUAL_ZERO);
            transition(out,a,pred,src);
            out->CopyBufferRegion(s.buffer[0].Get(),f.prefix,a,f.prefix,f.extra);
            out->SetPredication(nullptr,0,D3D12_PREDICATION_OP_EQUAL_ZERO);
            out->CopyBufferRegion(s.wire.flag.Get(),0,a,0,16);
            transition(out,a,src,common);
        } else transition(out,a,write,common);
        const UINT start=(f.directRead || f.splitRead)?f.colorBytes:0;
        in->CopyBufferRegion(b,start,s.buffer[1].Get(),start,f.prefix-start);
        if (f.extra) {
            transition(in,b,dst,pred);
            in->SetPredication(b,0,D3D12_PREDICATION_OP_EQUAL_ZERO);
            transition(in,b,pred,dst);
            in->CopyBufferRegion(b,f.prefix,s.buffer[1].Get(),f.prefix,f.extra);
            in->SetPredication(nullptr,0,D3D12_PREDICATION_OP_EQUAL_ZERO);
        }
        transition(in,b,dst,read);
        transition(in,c,common,write);
        codec.decoder.run(in,b,c,f,false);
        transition(in,c,write,src);
    }
    std::atomic<bool> broken{false};
    bool hadDepth = false, hadVelocity = false;
    template<typename T> bool share(T* obj, Ptr<T>& other)
    {
        HANDLE h = nullptr;
        if (RELAY_FAILED(game->CreateSharedHandle(obj,nullptr,GENERIC_ALL,nullptr,&h))) return false;
        bool ok = RELAY_OK(neural->OpenSharedHandle(h,IID_PPV_ARGS(&other)));
        CloseHandle(h);
        return ok;
    }
    bool reserve(Storage& s, UINT64 size, bool local=true, bool shared=true)
    {
        if (s.capacity >= size) return true;
        s.capacity = 0;
        for (auto& b : s.buffer) b.Reset();
        D3D12_HEAP_DESC h{};
        h.SizeInBytes = (size + 65535) & ~UINT64(65535);
        h.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        h.Flags = D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER; // Match the native show relay.
        if (shared) {
            LOG_INFO("[DualGPU] Sharing {} bytes across adapters", h.SizeInBytes);
            if (RELAY_FAILED(game->CreateHeap(&h,IID_PPV_ARGS(&s.heaps[0]))) || !share(s.heaps[0].Get(),s.heaps[1])) return false;
        }
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = h.SizeInBytes; d.Height = d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;
        if (shared) for (unsigned i=0; i<2; ++i)
            if (RELAY_FAILED((i ? neural : game)->CreatePlacedResource(s.heaps[i].Get(),0,&d,D3D12_RESOURCE_STATE_COMMON,
                                                              nullptr,IID_PPV_ARGS(&s.buffer[i])))) return false;
        if (asyncCopy && local) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_DEFAULT;
            d.Flags=directZ?D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS:D3D12_RESOURCE_FLAG_NONE;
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
    bool motion(Slot& s, const SuperMotionNativeFrameData& frame, ID3D12GraphicsCommandList* earlyList=nullptr)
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
        auto* list=earlyList ? earlyList : s.receive.list.Get();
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
#include "PackGuides.inl"
#include "PlaneFlow.inl"
public:
    bool guidePlanesActive() const { return planes; }
    bool attachPlanes(ID3D12CommandQueue* q) {
        producerQueue=q;
        if (q->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT) return false;
        const bool trace=clockStats.pre && clockStats.probe.attach(game.Get(),q);
        if (clockStats.pre) LOG_INFO("[NodixDual] fence-backed DIRECT input probe={}",trace);
        if (!planes || !advance) return trace;
        std::lock_guard lock(PlaneTap::mutex);
        if (PlaneTap::owner) return trace;
        PlaneTap::owner=this;
        PlaneTap::submit=[](void* self,Texture* mv,Texture* z,UINT64 ticket) {
            static_cast<DualFrameRelay*>(self)->ahead(mv,z,ticket);
        };
        PlaneTap::target.store(q);
        return true;
    }
    void detachPlanes() {
        clockStats.probe.detach();
        std::lock_guard lock(PlaneTap::mutex);
        if (PlaneTap::owner==this) {
            PlaneTap::target.store(nullptr);
            PlaneTap::clear();
            PlaneTap::submit=nullptr;
            PlaneTap::owner=nullptr;
        }
    }
    // Opt-in per process. Keep the tested path unchanged unless explicitly selected.
    static bool enabled(const char* name)
    {
        char value[2]{};
        const auto n=GetEnvironmentVariableA(name,value,sizeof(value));
        if(!n && (!strcmp(name,"NODIX_RECEIVER_COPY_QUEUE") || !strcmp(name,"NODIX_COPY_QUEUE") ||
                  !strcmp(name,"NODIX_WIRE_Z16") || !strcmp(name,"NODIX_WIRE_MV24"))) return true;
        return n==1 && value[0]=='1';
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
        profile=enabled("NODIX_PROFILE_COPY");
        nativeColor=enabled("NODIX_NATIVE_COLOR");
        directCopy=enabled("NODIX_COLOR_COPY");
        splitColor=enabled("NODIX_SPLIT_COLOR");
        earlyColor=enabled("NODIX_EARLY_COLOR");
        clockStats.pre=profile || enabled("NODIX_PRE_DLSS");
        clockStats.overlap=profile || enabled("NODIX_QUEUE_OVERLAP");
        timing=enabled("NODIX_4090_TIMING") || clockStats.pre || clockStats.overlap;
        cache=enabled("NODIX_LAYOUT_CACHE");
        directMV=enabled("NODIX_DIRECT_MV");
        if ((timing || enabled("NODIX_SPLIT_FENCES")) &&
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
        if (asyncCopy && earlyColor && RELAY_FAILED(src->CreateFence(0,D3D12_FENCE_FLAG_NONE,
                IID_PPV_ARGS(&snapshotDone)))) return false;
        if (asyncCopy && splitColor && (RELAY_FAILED(src->CreateFence(0,
                D3D12_FENCE_FLAG_SHARED | D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER,
                IID_PPV_ARGS(&colorReady))) || !share(colorReady.Get(),colorOpened))) return false;
        if (asyncCopy && timing) {
            D3D12_FEATURE_DATA_D3D12_OPTIONS3 opt{};
            if (SUCCEEDED(src->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3,&opt,sizeof(opt))) &&
                opt.CopyQueueTimestampQueriesSupported && FAILED(copier->GetTimestampFrequency(&copyRate))) copyRate=0;
            if (!copyRate) LOG_WARN("[DualGPU] No COPY timestamps supported");
        }
        if (asyncCopy) codec.init(src,dst,enabled("NODIX_WIRE_Z16"),enabled("NODIX_WIRE_MV24"),enabled("NODIX_WIRE_COLOR"));
        directZ=asyncCopy && enabled("NODIX_PACK_DEPTH");
        batch=asyncCopy && enabled("NODIX_BATCH_CAPTURE");
        // Preserve the independent legacy experiments. Otherwise use the
        // receiver's existing history instead of a second Present snapshot.
        char reuseFlag[8]{};
        reuseGuides=asyncCopy && codec.ready && codec.z && !directMV && !directZ && !batch &&
            (!GetEnvironmentVariableA("NODIX_REUSE_GUIDES",reuseFlag,sizeof(reuseFlag)) ||
             enabled("NODIX_REUSE_GUIDES"));
        if (reuseGuides) directZ=true;
        if (!initPlanes()) return false;
        if ((directZ || batch) && !setupZ()) {
            planes=false;
            LOG_WARN("[DualGPU] Depth pipeline unavailable, restoring legacy capture");
            reuseGuides=directZ=batch=false;
        }
        LOG_INFO("[DualGPU] split={} copy={} tripleLuma={} P95={} adaptive={}",rendered.Get()!=nullptr,
            asyncCopy,enabled("NODIX_TRIPLE_LUMA"),enabled("NODIX_PACE_P95"),enabled("NODIX_ADAPTIVE_PRESENT"));
        return RELAY_OK(src->CreateFence(0,D3D12_FENCE_FLAG_SHARED | D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER,
                                         IID_PPV_ARGS(&ready))) && share(ready.Get(),opened) &&
            RELAY_OK(dst->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&consumed)));
    }
    void plan(SuperMotionNativeFrameData& data) const
    {
        if (planes) {
            if (data.ownedGuides && compatible(data.velocity,data.depth)) {
                data.planeFlow=true;
                data.relayMotion=data.relayDepth=data.relayBatch=true;
            }
            return;
        }
        if (!asyncCopy || !(directMV || directZ || batch)) return;
        if (reuseGuides && !data.ownedGuides) return;
        const auto v=data.velocity->GetDesc(), d=data.depth->GetDesc();
        if (v.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || v.SampleDesc.Count!=1 ||
            v.DepthOrArraySize!=1 || v.MipLevels!=1 ||
            (v.Format!=DXGI_FORMAT_R16G16_FLOAT && v.Format!=DXGI_FORMAT_R32G32_FLOAT)) return;
        data.relayMotion=directMV;
        if (d.Format!=DXGI_FORMAT_R32G8X24_TYPELESS || d.SampleDesc.Count!=1 ||
            d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.MipLevels!=1 ||
            d.DepthOrArraySize!=1 || (d.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) return;
        data.relayDepth=directZ;
        data.relayBatch=batch || reuseGuides;
        if (reuseGuides) data.relayMotion=true;
    }
    bool drainCopy() { return drain(copier.Get(),lastError) && drain(receiver.Get(),lastError); }
    bool renderPending() const { return rendered && seq>1 && rendered->GetCompletedValue()<seq-1; }
    bool sendPending() const { return seq>1 && ready->GetCompletedValue()<seq-1; }
    bool splitActive() const { return rendered.Get()!=nullptr; }
    void reset()
    {
        previousEnd=0;
        for (auto& slot : slots) slot = Slot{};
        historyCount=growGuides && planes ? 4u : Count;
        previousSlot=0;
        nrMotion=nullptr;
        hadDepth=hadVelocity=false;
    }
    bool transfer(ID3D12CommandQueue* producer, ID3D12CommandQueue* consumer, ID3D12CommandQueue* display,
                  Texture* color, Texture* bridge, Texture*& picture, SuperMotionNativeFrameData& data)
    {
        std::unique_lock<std::recursive_mutex> captureLock(PlaneTap::mutex,std::defer_lock);
        if (planes && advance) {
            captureLock.lock();
            if (PlaneTap::owner==this) PlaneTap::clear();
        }
        if (broken) return false;
        broken=true;
        lastError=E_FAIL;
        const unsigned slotIndex=historySlot();
        Slot& s=slots[slotIndex];
        Slot& prev=slots[previousSlot];
        // Completion on the receiver implies the game list completed too. CPU
        // waits only on ring exhaustion. Local textures remain queue-ordered.
        const UINT64 expectedConsumed = s.mark;
        const UINT64 completedBeforeReuse = stages() && consumed ? consumed->GetCompletedValue() : 0;
        const double slotWaitStart = traceClock();
        if (!complete(consumed.Get(),s.mark,lastError)) {
            LOG_ERROR("[DualGPU][stage] slot-retire failed seq={} slot={} fence={} completed={} hr=0x{:08X}",
                      seq, slotIndex, expectedConsumed, completedBeforeReuse, (UINT)lastError);
            return false;
        }
        const double slotWaitMs = (traceClock() - slotWaitStart) * 1000.0;
        if (slotWaitMs >= 0.25) {
            LOG_INFO("[DualGPU][stage] slot-retire seq={} slot={} waitCpuMs={:.3f} fence={} completedBefore={} completedAfter={}",
                     seq, slotIndex, slotWaitMs, expectedConsumed, completedBeforeReuse,
                     consumed ? consumed->GetCompletedValue() : 0);
        }
        readPlanes(s);
        if(s.traced){
            LOG_INFO("[stage] frame={} slot={} consumed={} waitMs={} pack4090={} color4090={} guides5080={} color5080={} decode5080={}",s.mark,slotIndex,completedBeforeReuse,slotWaitMs,s.packTime.read(),s.uploadTime.read(),s.guideTime.read(),s.colorTime.read(),s.decodeTime.read());
            s.traced=false;
        }
        if (!data.valid) data={};
        const bool convertZ=data.relayDepth || data.relayBatch;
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
            if (i==2 && convertZ) { d.Format=DXGI_FORMAT_R32_FLOAT; d.Flags=D3D12_RESOURCE_FLAG_NONE; }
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
            // All other descriptor fields are normalized above. The offset
            // depends on earlier lanes, so always recompute it on this frame.
            auto& entry=layouts[i];
            const auto& layout=entry.fp.Footprint;
            UINT64 bytes=entry.bytes;
            if (cache && bytes && layout.Width==d.Width && layout.Height==d.Height && layout.Format==d.Format) {
                fp[i]=entry.fp;
            } else {
                game->GetCopyableFootprints(&d,0,1,0,&fp[i],nullptr,nullptr,&bytes);
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT remoteLayout{};
                neural->GetCopyableFootprints(&d,0,1,0,&remoteLayout,nullptr,nullptr,nullptr);
                if (!bytes || bytes==UINT64_MAX || fp[i].Footprint.RowPitch!=remoteLayout.Footprint.RowPitch) {
                    LOG_ERROR("[DualGPU] Invalid layout lane={} format={} bytes={} pitches={}/{}",
                              i,(UINT)d.Format,bytes,fp[i].Footprint.RowPitch,remoteLayout.Footprint.RowPitch);
                    lastError=E_INVALIDARG;
                    return false;
                }
                if (cache) entry={fp[i],bytes};
            }
            fp[i].Offset=total;
            total+=(bytes+511)&~UINT64(511);
        }
        // s.mark is retired on both adapters. Collect exactly once, even
        // across transitions between the loading screen and plane transport.
        if (!prepareTiming(s,producer)) return false;
        s.preSource.Reset();
        if (!(data.planeFlow && planes)) data.preColor=nullptr;
        if (data.planeFlow && planes) {
            if (!sendPlanes(s,data,consumer,fp[0],fp[1].Offset)) return false;
        } else {
        // Both the producer and receiver are finished with this slot.
        if (s.wire.lastTail && seq%120==0) {
            D3D12_RANGE rr{0,4},none{};
            void* ptr=nullptr;
            if (SUCCEEDED(s.wire.flag->Map(0,&rr,&ptr))) {
                const bool varied=*static_cast<const UINT*>(ptr)!=0;
                s.wire.flag->Unmap(0,&none);
                LOG_INFO("[DualGPU] sampled wire bytes={} high byte varied={}",s.wire.lastPrefix+(varied?s.wire.lastTail:0), varied);
            }
        }
        auto wire=codec.plan(s.wire,game.Get(),neural.Get(),total,fp);
        // Offset zero is aligned on both adapters. Rebase the compressed guides
        // after the padded color footprint. The RGB predicate header is absent.
        if (wire.enabled && !codec.rgb && asyncCopy && (nativeColor || directCopy || splitColor || earlyColor)) {
            const UINT64 start=fp[1].Offset;
            const UINT64 end=start+(wire.prefix-wire.lanes[1].wire);
            if (start && end<=total && end<=0xffffffffULL) {
                wire.colorBytes=static_cast<UINT>(start);
                wire.lanes[2].wire=wire.colorBytes+(wire.lanes[2].wire-wire.lanes[1].wire);
                wire.lanes[1].wire=wire.colorBytes;
                wire.prefix=static_cast<UINT>(end);
                wire.directRead=directCopy;
                wire.splitRead=splitColor;
                wire.early=earlyColor;
                if ((splitColor || earlyColor) && !reserve(s.color,start,earlyColor,splitColor)) return false;
            }
        }
        if (seq%300==0) LOG_INFO("[DualGPU] nativeColor={} directCOPY={} split={} early={} profile={} colorBytes={} guideBytes={}",
            nativeColor,wire.directRead,wire.splitRead,wire.early,profile,wire.colorBytes,wire.prefix-wire.colorBytes);
        wire.depthWritten=reuseGuides && data.relayDepth && wire.enabled && wire.lanes[2].mode==1;
        if (reuseGuides && (seq==0 || seq%300==0))
            LOG_INFO("[DualGPU] guide reuse: owned={} skipPresent={} fusedZ16={}",
                     data.ownedGuides,data.relayMotion && data.relayDepth,wire.depthWritten);
        s.wire.lastPrefix=wire.prefix;
        s.wire.lastTail=wire.extra;
        if (seq%300==0 && (codec.z || codec.mv || codec.rgb))
            LOG_INFO("[DualGPU] wire active={} Z16={} MV24={} color={} raw={} prefix={} optional={}",
                wire.enabled,codec.z,codec.mv,codec.rgb,total,wire.prefix,wire.extra);
        if (!reserve(s,total+(wire.enabled?16:0)) || !s.send.begin(game.Get(),lastError) || !s.receive.begin(neural.Get(),lastError)) return false;
        auto out=s.send.list.Get(); auto in=s.receive.list.Get();
        s.hadConversion=convertZ;
        const bool separate=convertZ && !data.relayBatch;
        if (separate && !s.convert.begin(game.Get(),lastError)) return false;
        auto* capture=separate?s.convert.list.Get():out;
        if (wire.early && !s.snapshot.begin(game.Get(),lastError)) return false;
        if (rendered) (wire.early?s.snapshot.list.Get():capture)->EndQuery(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        if (convertZ) {
            if (!depth(s,capture,states[2],fp[2],wire.depthWritten?&wire.lanes[2]:nullptr)) return false;
            if (!data.relayDepth) {
                input[2]=s.zTemp.Get();
                states[2]=D3D12_RESOURCE_STATE_COPY_SOURCE;
            }
        }
        if (rendered) capture->EndQuery(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,2);
        if (separate && RELAY_FAILED(capture->Close())) return false;
        if (data.relayBatch && !data.relayMotion) {
            if (!scratch(s.mvTemp,input[1]->GetDesc(),false)) return false;
            constexpr auto read=D3D12_RESOURCE_STATE_COPY_SOURCE;
            transition(out,input[1],states[1],read);
            transition(out,s.mvTemp.Get(),read,D3D12_RESOURCE_STATE_COPY_DEST);
            out->CopyResource(s.mvTemp.Get(),input[1]);
            transition(out,s.mvTemp.Get(),D3D12_RESOURCE_STATE_COPY_DEST,read);
            transition(out,input[1],read,states[1]);
            input[1]=s.mvTemp.Get(); states[1]=read;
        }
        for (unsigned i=0;i<Channels;++i) {
            if (!input[i]) continue;
            D3D12_TEXTURE_COPY_LOCATION tex{}, shared{};
            tex.pResource=input[i]; tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            shared.pResource=asyncCopy ? s.packed.Get() : s.buffer[0].Get(); shared.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            shared.PlacedFootprint=fp[i];
            if (i!=2 || !data.relayDepth) {
                auto* list=out;
                if (i==0 && wire.colorBytes) {
                    if (wire.early) {
                        list=s.snapshot.list.Get();
                        shared.pResource=s.color.packed.Get();
                    } else if (!wire.directRead) shared.pResource=s.wire.encoded.Get();
                }
                transition(list,input[i],states[i],D3D12_RESOURCE_STATE_COPY_SOURCE);
                list->CopyTextureRegion(&shared,0,0,0,&tex,nullptr);
                transition(list,input[i],D3D12_RESOURCE_STATE_COPY_SOURCE,states[i]);
            }
        }
        if (wire.early && RELAY_FAILED(s.snapshot.list->Close())) return false;
        if (wire.splitRead && !s.importColor.begin(neural.Get(),lastError)) return false;
        if (wire.enabled) transport(s,wire,out,in);
        for (unsigned i=0;i<Channels;++i) {
            if (!input[i]) continue;
            D3D12_TEXTURE_COPY_LOCATION tex{}, shared{};
            tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            shared.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            shared.PlacedFootprint=fp[i];
            shared.pResource=wire.enabled?s.wire.decoded.Get():s.buffer[1].Get();
            auto* receive=in;
            if (i==0 && wire.colorBytes) {
                if (wire.splitRead) {
                    receive=s.importColor.list.Get();
                    if (!wire.directRead)
                        receive->CopyBufferRegion(s.wire.received.Get(),0,s.color.buffer[1].Get(),0,wire.colorBytes);
                }
                shared.pResource=wire.directRead?(wire.splitRead?s.color.buffer[1].Get():s.buffer[1].Get()):s.wire.received.Get();
                if (wire.splitRead && !wire.directRead)
                    transition(receive,shared.pResource,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COPY_SOURCE);
                if (!wire.directRead && !wire.splitRead)
                    transition(receive,shared.pResource,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE);
            }
            tex.pResource=s.local[i].Get();
            const auto rest=i ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON;
            transition(receive,tex.pResource,rest,D3D12_RESOURCE_STATE_COPY_DEST);
            receive->CopyTextureRegion(&tex,0,0,0,&shared,nullptr);
            transition(receive,tex.pResource,D3D12_RESOURCE_STATE_COPY_DEST,rest);
        }
        if (wire.splitRead && RELAY_FAILED(s.importColor.list->Close())) return false;
        nrMotion=nullptr;
        if (!motion(s,data)) return false;
        if (rendered) {
            out->EndQuery(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
            out->ResolveQueryData(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,3,s.ticks.Get(),0);
        }
        if (RELAY_FAILED(out->Close()) || RELAY_FAILED(in->Close())) return false;
        // The producer restores all game textures before COPY can touch the
        // private snapshot. Buffers decay to COMMON between submissions.
        if (asyncCopy) {
            if (!s.copy.begin(game.Get(),lastError,D3D12_COMMAND_LIST_TYPE_COPY)) return false;
            const bool separateExport=wire.splitRead || wire.early;
            if (separateExport && !s.exportColor.begin(game.Get(),lastError,D3D12_COMMAND_LIST_TYPE_COPY)) return false;
            auto* first=separateExport?s.exportColor.list.Get():s.copy.list.Get();
            if (s.copyQueries) first->EndQuery(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
            // Native alone has a single contiguous export. Leave it as one
            // hardware copy unless the timing profile needs the boundary.
            const bool partition=separateExport || wire.directRead || (s.copyQueries && profile);
            const UINT cut=wire.colorBytes?(partition?wire.colorBytes:0):
                ((s.copyQueries && profile && wire.enabled && !wire.extra)?wire.lanes[1].wire:0);
            s.timedParts=s.copyQueries && profile && cut;
            if (cut != 0) {
                auto* colorSrc=wire.early?s.color.packed.Get():(wire.directRead?s.packed.Get():s.wire.encoded.Get());
                first->CopyBufferRegion(wire.splitRead?s.color.buffer[0].Get():s.buffer[0].Get(),0,
                                        colorSrc,0,cut);
                if (s.timedParts) first->EndQuery(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,2);
                if (separateExport && RELAY_FAILED(first->Close())) return false;
                if (s.timedParts) s.copy.list->EndQuery(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,3);
            }
            s.copy.list->CopyBufferRegion(s.buffer[0].Get(),cut,wire.enabled?s.wire.encoded.Get():s.packed.Get(),
                                          cut,(wire.enabled?wire.prefix:total)-cut);
            if (s.copyQueries) {
                s.copy.list->EndQuery(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
                s.copy.list->ResolveQueryData(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,s.timedParts?4:2,s.copyTicks.Get(),0);
            }
            if (RELAY_FAILED(s.copy.list->Close())) return false;
        }
        ++seq;
        const double submitStart = traceClock();
        if (rendered && RELAY_FAILED(producer->Signal(rendered.Get(),seq))) return false;
        // Each slot retires only after the receiver has consumed both stages.
        // An early snapshot is private: COPY never touches the game's back buffer.
        auto exportFirst=[&]() -> bool {
            s.exportColor.run(copier.Get());
            if (wire.splitRead) {
                if (RELAY_FAILED(copier->Signal(colorReady.Get(),seq)) ||
                    RELAY_FAILED(consumer->Wait(colorOpened.Get(),seq))) return false;
                s.importColor.run(consumer);
            }
            return true;
        };
        if (wire.early) {
            s.snapshot.run(producer);
            if (RELAY_FAILED(producer->Signal(snapshotDone.Get(),seq)) ||
                RELAY_FAILED(copier->Wait(snapshotDone.Get(),seq)) || !exportFirst()) return false;
        }
        if (separate) s.convert.run(producer);
        s.send.run(producer);
        auto* sender=producer;
        if (asyncCopy) {
            if (RELAY_FAILED(producer->Signal(packedReady.Get(),seq)) ||
                RELAY_FAILED(copier->Wait(packedReady.Get(),seq))) return false;
            sender=copier.Get();
            if (wire.splitRead && !wire.early && !exportFirst()) return false;
            s.copy.run(sender);
        }
        if (RELAY_FAILED(sender->Signal(ready.Get(),seq)) || RELAY_FAILED(consumer->Wait(opened.Get(),seq))) return false;
        const double queueHandoffMs = (traceClock() - submitStart) * 1000.0;
        if (queueHandoffMs >= 0.25) {
            LOG_INFO("[DualGPU][stage] handoff-submit seq={} slot={} cpuMs={:.3f} producerQ={} senderQ={} consumerQ={} ready={} opened={}",
                     seq, slotIndex, queueHandoffMs, (void*)producer, (void*)sender,
                     (void*)consumer, ready->GetCompletedValue(), opened->GetCompletedValue());
        }
        s.receive.run(consumer);
        if (RELAY_FAILED(consumer->Signal(consumed.Get(),seq))) return false;
        s.mark=seq;
        }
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
        previousSlot=slotIndex;
        hadVelocity=data.velocity!=nullptr; hadDepth=data.depth!=nullptr;
        if (seq==1 || seq%300==0)
            LOG_INFO("[DualGPU] producer frame={} directMV={} packedDepth={} batch={} layoutCache={} timing={}",
                seq,data.relayMotion,data.relayDepth,data.relayBatch,cache,timing);
        if (seq==1 || seq%300==0)
            LOG_INFO("[DualGPU] frame {} bytes {} directColor={} motion={} depth={} HUDless={} UI={}", seq,total,picture==bridge,
                     hadVelocity,hadDepth,data.hudless!=nullptr,data.ui!=nullptr);
        broken=false;
        return true;
    }
};
#undef RELAY_FAILED
#undef RELAY_OK
