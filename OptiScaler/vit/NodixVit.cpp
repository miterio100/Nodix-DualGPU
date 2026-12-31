// GPL-3.0. Adapted from janblade/OptiScaler-F5-DLSSNR-Multipass 05f8611,
// DlssNrNative.cpp. Only filter an explicitly scoped receiver NR evaluation.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include "VitCopyApi.h"
#include <map>
#include <cstring>
#include <stdexcept>
#include <nvapi.h>
#include "NodixVit.h"
#include "DlssNrVitReuse.h"
#include "DlssNrVitCopyKernel.h"

namespace NodixVit {
using namespace DlssNrVitReuse;
using Microsoft::WRL::ComPtr;
using LaunchParams = NVAPI_CU_KERNEL_LAUNCH_PARAMS;
using Handle = NVDX_ObjectHandle;
struct Image {
    ComPtr<ID3D12Resource> gpu;
    uint64_t address=0, bytes=0;
};
struct CopyApi {
    decltype(&NvAPI_D3D12_CreateCuModule) module=nullptr;
    decltype(&NvAPI_D3D12_CreateCuFunction) function=nullptr;
    decltype(&NvAPI_D3D12_DestroyCuFunction) releaseFunction=nullptr;
    decltype(&NvAPI_D3D12_DestroyCuModule) releaseModule=nullptr;
};
struct State : CopyApi {
    CopyApi copyApi;
    std::atomic<bool> copyReady{false};
    int copyStatus=0;
    std::recursive_mutex mutex;
    Filter filter;
    std::map<Handle,std::pair<Role,KernelSet>> roles;
    struct Label { Handle module; unsigned family; };
    std::map<Handle,Label> labels;
    std::map<const void*,Image> snapshots;
    decltype(&NvAPI_D3D12_LaunchCuKernelChain) launch=nullptr;
    ComPtr<ID3D12Device> device;
    Handle copyModule=nullptr,copyFunction=nullptr;
    uint64_t calls=0, saves=0, restores=0;
};
static State& S(){static auto* state=new State;return *state;}
static thread_local ID3D12GraphicsCommandList* active=nullptr;

static thread_local ID3D12GraphicsCommandList* samplingList=nullptr;
static thread_local Evidence evidence{};
void StartSample(ID3D12GraphicsCommandList* list){ evidence={}; samplingList=list; }
Evidence FinishSample(){ samplingList=nullptr; return evidence; }

static unsigned Family(const char* name){
    if(!name || !std::strstr(name,"_fp8")) return 0;
    if(std::strstr(name,"cc_vit_1d_")) return 1;
    if(std::strstr(name,"swin_")) return 2;
    if(std::strstr(name,"cc_dec_input_")) return 3;
    return 0;
}
unsigned Mode(){
    static const unsigned mode=[]{
        char value[8]{};
        if(GetEnvironmentVariableA("NODIX_VIT_MODE",value,sizeof(value))!=1) return 0u;
        return value[0]=='1'?1u:value[0]=='2'?2u:0u;
    }();
    return mode;
}

void Begin(ID3D12GraphicsCommandList* list,const void* feature,unsigned frame,bool reset){
    auto& s=S();
    if(s.filter.Disabled()) return;
    if(Mode()==2 && !s.copyReady.load()){
        // Keep driver queries out of the launch callback and outside our lock.
        CopyApi api;
        {
            std::lock_guard guard(s.mutex);
            api=static_cast<const CopyApi&>(s);
        }
        const auto missing=ResolveCopy(api,QueryOriginal);
        std::lock_guard guard(s.mutex);
        if(!s.copyReady.load()){
            if(missing){s.filter.Disable(missing);return;}
            s.copyApi=api;
            s.copyReady.store(true);
        }
    }
    active=list;
    // Direct reuse is FP8 only. Plain FP16 can alias the decoder and needs a copy.
    s.filter.Begin(feature,reset,2,frame,Mode()==2?2:1,Mode()==2?CopySets(false,true):0);
}
void End(bool success){
    if(!active) return;
    active=nullptr;
    auto& f=S().filter;
    if(!f.End() || !success) f.Disable("evaluation failed or incomplete ViT sequence");
}
void Report(char* buffer,unsigned capacity){
    auto& s=S();std::lock_guard guard(s.mutex);
    const auto set=s.filter.LastSet();
    snprintf(buffer,capacity,"mode=%u kernels=%zu chains=%llu set=%s saves=%llu restores=%llu %s copyApi=%d nvStatus=%d",
        Mode(),s.roles.size(),s.calls,set==KernelSet::Fp8?"FP8":set==KernelSet::Plain?"FP16":"unknown",
        s.saves,s.restores,s.filter.Status().c_str(),int(s.copyReady.load()),s.copyStatus);
}
// Called only on the drained feature teardown path.
void Clear(){
    if(!Mode()) return;
    auto& s=S();std::lock_guard guard(s.mutex);
    s.filter.Clear();s.snapshots.clear();
}
void Close(){
    if(!Mode()) return;
    Clear();
    auto& s=S();std::lock_guard guard(s.mutex);
    if(s.copyFunction && s.copyApi.releaseFunction) s.copyApi.releaseFunction(s.device.Get(),s.copyFunction);
    if(s.copyModule && s.copyApi.releaseModule) s.copyApi.releaseModule(s.device.Get(),s.copyModule);
    s.copyFunction=s.copyModule=nullptr;
    s.copyReady.store(false);
    s.copyApi={};
    s.copyStatus=0;
    s.device.Reset();
}
static NvAPI_Status __cdecl Create(ID3D12Device* dev,Handle module,const char* name,Handle* out){
    auto& s=S();
    auto result=s.function(dev,module,name,out);
    if(result==NVAPI_OK && out && *out){
        std::lock_guard guard(s.mutex);
        s.labels[*out]={module,Family(name)};
        const auto role=RoleOf(name);
        if(role==Role::None) s.roles.erase(*out);
        else s.roles[*out]={role,SetOf(name)};
    }
    return result;
}
static NvAPI_Status __cdecl Destroy(ID3D12Device* dev,Handle fn){
    auto& s=S();
    {std::lock_guard guard(s.mutex);s.labels.erase(fn);if(s.roles.erase(fn)) s.filter.Clear();}
    return s.releaseFunction(dev,fn);
}
static NvAPI_Status __cdecl DestroyModule(ID3D12Device* dev,Handle module){
    auto& s=S();
    {std::lock_guard guard(s.mutex);s.filter.Clear();
        for(auto it=s.labels.begin();it!=s.labels.end();){
            if(it->second.module==module){s.roles.erase(it->first);it=s.labels.erase(it);}
            else ++it;
        }
    }
    return s.releaseModule(dev,module);
}
static void Sync(ID3D12GraphicsCommandList* list){
    D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
    list->ResourceBarrier(1,&b);
}
static const char* Record(State& s,Copy kind,const LaunchParams& end){
    uint64_t dst=0,bytes=0;
    auto grid=end.gridDim,block=end.blockDim;
    const uint64_t threads=uint64_t(grid.x)*grid.y*grid.z*block.x*block.y*block.z;
    if(auto reason=CheckOutput(end.pParams,end.paramSize,threads,s.filter.LastSet(),dst,bytes)) return reason;
    ComPtr<ID3D12Device> dev;
    if(FAILED(active->GetDevice(IID_PPV_ARGS(&dev)))) return "missing receiver device";
    if(!s.copyFunction){
        if(!s.copyReady.load()) return "copy API not ready";
        Handle mod=nullptr,fn=nullptr;
        s.copyStatus=s.copyApi.module(dev.Get(),DlssNrVitCopyKernel::fatbin,sizeof DlssNrVitCopyKernel::fatbin,&mod);
        if(s.copyStatus!=NVAPI_OK || !mod) return "CreateCuModule failed";
        s.copyStatus=s.copyApi.function(dev.Get(),mod,"nr_vit_copy16",&fn);
        if(s.copyStatus!=NVAPI_OK || !fn){
            s.copyApi.releaseModule(dev.Get(),mod);
            return "CreateCuFunction failed";
        }
        s.device=dev;
        s.copyModule=mod;
        s.copyFunction=fn;
    }
    if(s.device.Get()!=dev.Get()) return "device changed";
    auto& image=s.snapshots[s.filter.Feature()];
    const bool save=kind==Copy::Save;
    if(!image.gpu && save){
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=bytes;d.Height=1;
        d.DepthOrArraySize=1; d.MipLevels=1; d.SampleDesc.Count=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12_HEAP_PROPERTIES h{};h.Type=D3D12_HEAP_TYPE_DEFAULT;
        if(FAILED(dev->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nullptr,IID_PPV_ARGS(&image.gpu)))) return "snapshot allocation failed";
        image.bytes=bytes;
    }
    if(!image.gpu || bytes!=image.bytes || (!save && image.address!=dst)) return "snapshot layout changed";
    const auto gpu=image.gpu->GetGPUVirtualAddress();
    struct {uint64_t to,from,count;} p{save?gpu:dst,save?dst:gpu,bytes/16};
    LaunchParams k{};k.hFunction=s.copyFunction;k.pParams=&p;k.paramSize=sizeof p;
    k.gridDim={unsigned(std::min<uint64_t>((p.count+255)/256,1024)),1,1};k.blockDim={256,1,1};
    if((s.copyStatus=s.launch(active,&k,1))!=NVAPI_OK) return "copy dispatch failed";
    image.address=dst;
    if(save) ++s.saves; else ++s.restores;
    return nullptr;
}
static uint64_t Signature(const LaunchParams& l){
    uint64_t hash=1469598103934665603ull;
    auto mix=[&](const void* p,size_t n){
        const auto* data=static_cast<const unsigned char*>(p);
        for(size_t i=0;i<n;++i) hash=(hash^data[i])*1099511628211ull;
    };
    if(l.pParams) mix(l.pParams,l.paramSize);
    mix(&l.gridDim,sizeof l.gridDim);mix(&l.blockDim,sizeof l.blockDim);
    return hash;
}
static NvAPI_Status __cdecl Launch(ID3D12GraphicsCommandList* list,const LaunchParams* k,NvU32 count){
    auto& s=S();
    const bool sample=samplingList && list==samplingList;
    const bool filtering=active && list==active && !s.filter.Disabled();
    if((!sample && !filtering) || !k || !count) return s.launch(list,k,count);
    std::lock_guard guard(s.mutex);
    auto submit=[&](const LaunchParams* batch,NvU32 n){
        const auto rc=s.launch(list,batch,n);
        if(sample && rc==NVAPI_OK) for(NvU32 i=0;i<n;++i){
            const auto it=s.labels.find(batch[i].hFunction);
            switch(it==s.labels.end()?0u:it->second.family){
                case 1: ++evidence.vit; break;
                case 2: ++evidence.swin; break;
                case 3: ++evidence.decoder; break;
                default: ++evidence.other; break;
            }
        }
        return rc;
    };
    if(!filtering) return submit(k,count);
    ++s.calls;
    if(s.roles.empty()) return submit(k,count);
    auto role=[&](const LaunchParams& item){
        auto it=s.roles.find(item.hFunction);
        return it==s.roles.end()?std::pair{Role::None,KernelSet::Unknown}:it->second;
    };
    thread_local std::vector<LaunchParams> kept;
    kept.clear();
    ptrdiff_t gap=-1,at=-1,from=-1;
    Copy copy=Copy::None;
    if(!s.filter.Split(k,count,role,Signature,kept,gap,copy,at,from)) return submit(k,count);
    const ptrdiff_t cut=copy==Copy::None?gap:at;
    if(cut>=0){
        if(cut>0){
            auto rc=submit(kept.data(),NvU32(cut));
            if(rc!=NVAPI_OK) return rc;
        }
        Sync(list);
        if(copy!=Copy::None){
            if(auto reason=Record(s,copy,k[from])){
                s.filter.Disable(reason);
                // Never decode from an unvalidated address after a failed restore.
                if(copy==Copy::Restore) return NVAPI_ERROR;
            }
            Sync(list);
        }
    }
    const size_t start=cut<0?0:size_t(cut);
    return start<kept.size()?submit(kept.data()+start,NvU32(kept.size()-start)):NVAPI_OK;
}
void* Wrap(unsigned id,void* raw){
    if(!raw || !Mode()) return raw;
    auto& s=S();std::lock_guard guard(s.mutex);
    switch(id){
    case CreateModuleId: if(!s.module) s.module=decltype(s.module)(raw); break;
    case CreateFunctionId: if(!s.function) s.function=decltype(s.function)(raw); return (void*)&Create;
    case 0x24973538: if(!s.launch) s.launch=decltype(s.launch)(raw); return (void*)&Launch;
    case DestroyModuleId: if(!s.releaseModule) s.releaseModule=decltype(s.releaseModule)(raw); return (void*)&DestroyModule;
    case DestroyFunctionId: if(!s.releaseFunction) s.releaseFunction=decltype(s.releaseFunction)(raw); return (void*)&Destroy;
    }
    return raw;
}
}
