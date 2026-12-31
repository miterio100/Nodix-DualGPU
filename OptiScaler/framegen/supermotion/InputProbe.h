#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <wrl/client.h>
#include <d3d12.h>

// Probe the game's DIRECT list, not an extra queue. Read only after a signal
// following ExecuteCommandLists. Missing/reset lists never become zero samples.
struct InputProbe {
    static constexpr unsigned Count=16, Width=4;
    struct Entry {
        ID3D12CommandList* list=nullptr;
        UINT64 fence=0, serial=0;
        unsigned markers=0, batch=0;
        uintptr_t pso=0;
    } ring[Count]{};
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> queries;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    Microsoft::WRL::ComPtr<ID3D12Fence> done;
    ID3D12CommandQueue* queue=nullptr;
    UINT64 issued=0, submission=0;
    std::atomic<unsigned> missed{0};
    static inline std::mutex guard;
    static inline std::atomic<InputProbe*> active{nullptr};
    static inline thread_local ID3D12GraphicsCommandList* lastList=nullptr;
    static inline thread_local uintptr_t lastPso=0;

    static void pipeline(ID3D12GraphicsCommandList* list, ID3D12PipelineState* pso) {
        if (active.load(std::memory_order_relaxed)) {
            lastList=list;
            lastPso=reinterpret_cast<uintptr_t>(pso);
        }
    }
    bool attach(ID3D12Device* dev,ID3D12CommandQueue* q) {
        D3D12_QUERY_HEAP_DESC d{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,Count*Width,0};
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC b{};
        b.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width=Count*Width*sizeof(UINT64);
        b.Height=b.MipLevels=b.DepthOrArraySize=b.SampleDesc.Count=1;
        b.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(dev->CreateQueryHeap(&d,IID_PPV_ARGS(&queries))) ||
            FAILED(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&b,
                D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback))) ||
            FAILED(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&done)))) return false;
        std::lock_guard lock(guard);
        if (active.load()) return false;
        queue=q;
        active.store(this);
        return true;
    }
    void detach() {
        std::lock_guard lock(guard);
        if (active.load()==this) active.store(nullptr);
    }
    static void reset(ID3D12GraphicsCommandList* cmd) {
        if (!active.load()) return;
        if (lastList==cmd) lastList=nullptr;
        std::lock_guard lock(guard);
        if (auto* p=active.load()) for(auto& e:p->ring)
            if (e.list==cmd && !e.fence) { e={}; ++p->missed; }
    }
    static void mark(ID3D12GraphicsCommandList* cmd,unsigned point) {
        if (!active.load() || !cmd || cmd->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT) return;
        std::lock_guard lock(guard);
        auto* p=active.load();
        if (!p) return;
        if (!point) {
            Microsoft::WRL::ComPtr<ID3D12Device> dev, expected;
            if (FAILED(cmd->GetDevice(IID_PPV_ARGS(&dev))) ||
                FAILED(p->queue->GetDevice(IID_PPV_ARGS(&expected))) || dev.Get()!=expected.Get()) return;
        }
        for(unsigned i=0;i<Count;++i) {
            auto& e=p->ring[i];
            if (!point) {
                if (e.list) continue;
                e.list=cmd;
                e.serial=++p->issued;
                e.pso=lastList==cmd ? lastPso : 0;
            } else if (e.list!=cmd || e.fence || e.markers!=point) continue;
            cmd->EndQuery(p->queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i*Width+point);
            if (++e.markers==Width)
                cmd->ResolveQueryData(p->queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i*Width,Width,
                                      p->readback.Get(),i*Width*sizeof(UINT64));
            return;
        }
        if (!point) ++p->missed;
    }
    static void submitted(ID3D12CommandQueue* q, UINT count, ID3D12CommandList* const* lists) {
        if (!active.load()) return;
        std::lock_guard lock(guard);
        auto* p=active.load();
        if (!p || p->queue!=q) return;
        UINT64 value=0;
        for(auto& e:p->ring) {
            if (!e.list || e.fence) continue;
            for(UINT k=0;k<count;++k) if (lists[k]==e.list) {
                if (!value) {
                    value=++p->submission;
                    if (FAILED(q->Signal(p->done.Get(),value))) { active.store(nullptr); return; }
                }
                e.fence=value;
                e.batch=count;
                break;
            }
        }
    }
    template<class Publish> void collect(Publish publish) {
        if (active.load()!=this) return;
        std::lock_guard lock(guard);
        const auto retired=done->GetCompletedValue();
        if (retired==UINT64_MAX) return;
        D3D12_RANGE range{0,Count*Width*sizeof(UINT64)}, none{};
        void* raw=nullptr;
        if (FAILED(readback->Map(0,&range,&raw))) return;
        for(unsigned i=0;i<Count;++i) {
            auto& e=ring[i];
            if (!e.fence || e.fence>retired) continue;
            const auto* t=static_cast<const UINT64*>(raw)+i*Width;
            if (e.markers==Width && t[0] && t[0]<=t[1] && t[1]<=t[2] && t[2]<t[3]) publish(t,e);
            else ++missed;
            e={};
        }
        readback->Unmap(0,&none);
    }
};
