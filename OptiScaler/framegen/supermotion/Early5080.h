#pragma once
#include <wrl/client.h>
#include <mutex>
#include <proxies/Dxgi_Proxy.h>
#include <proxies/D3D12_Proxy.h>

// The original entry point is required here: going through the game hook
// would register the neural device as the renderer in OptiScaler.
namespace Dual5080 {
inline std::mutex guard;
inline Microsoft::WRL::ComPtr<ID3D12Device> early;
inline void prime(D3d12Proxy::PFN_D3D12CreateDevice create)
{
    static thread_local bool busy=false;
    if (!create || busy) return;
    busy=true;
    struct Clear { bool& flag; ~Clear(){ flag=false; } } clear{busy};
    std::unique_lock lock(guard,std::try_to_lock);
    if (!lock || early) return;
    ScopedSkipSpoofingThread realNames{};
    const auto factoryFn=DxgiProxy::CreateDxgiFactory1_();
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (!factoryFn || FAILED(factoryFn(__uuidof(IDXGIFactory1), factory.GetAddressOf()))) return;
    for (UINT i=0;;++i) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> a;
        if (FAILED(factory->EnumAdapters1(i,&a))) return;
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(a->GetDesc1(&d)) || d.VendorId!=0x10de || !wcsstr(d.Description,L"RTX 5080")) continue;
        HRESULT hr=create(a.Get(),D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&early));
        LOG_INFO("[DualGPU] Early 5080 creation HRESULT={:08X} LUID={:08X}", (UINT)hr,d.AdapterLuid.LowPart);
        return;
    }
}
inline Microsoft::WRL::ComPtr<ID3D12Device> take(LUID id)
{
    std::lock_guard lock(guard);
    if (early) {
        auto actual=early->GetAdapterLuid();
        if (actual.LowPart==id.LowPart && actual.HighPart==id.HighPart)
            return std::move(early);
    }
    return {};
}
}
