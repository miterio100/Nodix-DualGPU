#pragma once
#include <atomic>
#include <wrl/client.h>
#include <mutex>
#include <d3d12.h>
// One outstanding early submission per swap chain. A missed, reset or
// ambiguous list is harmless: the normal Present snapshot remains available.
struct PlaneTap {
    using List = ID3D12CommandList;
    using Resource = ID3D12Resource;
    using Submit = void(*)(void*,Resource*,Resource*,UINT64);
    static inline std::recursive_mutex mutex;
    static inline std::atomic<ID3D12CommandQueue*> target{nullptr};
    static inline void* owner=nullptr;
    static inline Submit submit=nullptr;
    static inline std::atomic<List*> list{nullptr};
    static inline int slot=-1;
    static inline Microsoft::WRL::ComPtr<Resource> mv, depth;
    static inline UINT64 generation=0;
    static void clear() { list=nullptr; mv.Reset(); depth.Reset(); slot=-1; }
    static void reset(List* cmd) {
        if (list.load()!=cmd) return;
        std::lock_guard lock(mutex);
        if (cmd==list) clear();
    }
    static UINT64 record(void* who,int index,List* cmd,Resource* copy,bool isDepth) {
        if (!target.load()) return 0;
        std::lock_guard lock(mutex);
        if (who!=owner) return 0;
        if (list!=cmd || slot!=index || (isDepth?depth:mv).Get()) clear();
        if (!list) { list=cmd; slot=index; }
        (isDepth?depth:mv)=copy;
        return mv && depth ? ++generation : 0;
    }
    static void submitted(ID3D12CommandQueue* queue,UINT count,List* const* lists) {
        auto* expected=list.load();
        if (!expected || target.load()!=queue) return;
        UINT index=0;
        while (index<count && lists[index]!=expected) ++index;
        if (index==count) return;
        std::lock_guard lock(mutex);
        if (target.load()!=queue || list.load()!=expected || !submit) return;
        for (UINT i=0;i<count;i++) if (lists[i]==list) {
            auto v=mv; auto z=depth;
            clear();
            if (v && z) submit(owner,v.Get(),z.Get(),generation);
            return;
        }
    }
};