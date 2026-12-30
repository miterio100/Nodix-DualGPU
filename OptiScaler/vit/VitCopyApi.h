#pragma once

namespace NodixVit {
inline constexpr unsigned CreateModuleId = 0xad1a677d;
inline constexpr unsigned CreateFunctionId = 0xe2436e22;
inline constexpr unsigned DestroyModuleId = 0x41c65285;
inline constexpr unsigned DestroyFunctionId = 0xdf295ea6;

// Resolve only missing entries. NGX can defer querying destructors until shutdown.
template<class Table, class Query>
const char* ResolveCopy(Table& t, Query query) {
    if (!t.module) t.module = reinterpret_cast<decltype(t.module)>(query(CreateModuleId));
    if (!t.function) t.function = reinterpret_cast<decltype(t.function)>(query(CreateFunctionId));
    if (!t.releaseFunction) t.releaseFunction = reinterpret_cast<decltype(t.releaseFunction)>(query(DestroyFunctionId));
    if (!t.releaseModule) t.releaseModule = reinterpret_cast<decltype(t.releaseModule)>(query(DestroyModuleId));
    if (!t.module) return "missing NvAPI_D3D12_CreateCuModule";
    if (!t.function) return "missing NvAPI_D3D12_CreateCuFunction";
    if (!t.releaseFunction) return "missing NvAPI_D3D12_DestroyCuFunction";
    if (!t.releaseModule) return "missing NvAPI_D3D12_DestroyCuModule";
    return nullptr;
}
}
