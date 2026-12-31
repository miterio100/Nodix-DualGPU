#pragma once
#include <windows.h>
#include <cstring>
#include <cstdlib>
#include <cstdio>

// Translate only supported switches into this process's existing Win32 readers.
// Called once after parsing the first dual-GPU INI, before any frame work.
namespace NodixStartup {
struct Result { unsigned applied=0, inherited=0, rejected=0; bool detail=false; };
inline Result result{};
inline bool valid(const char* key,const char* value) {
    if (!strcmp(key,"LF_FG_TRACE")) return !*value;
    if (!strcmp(key,"NODIX_NR_MODEL")) return !_stricmp(value,"A") || !_stricmp(value,"B");
    if (!*value || strlen(value)>5 || strspn(value,"0123456789")!=strlen(value)) return false;
    const int v=atoi(value);
    if (!strcmp(key,"NODIX_ALLOCATOR_RING")) return v==3 || v==6 || v==8;
    if (!strcmp(key,"NODIX_NR_BANKS")) return v>=1 && v<=3;
    if (!strcmp(key,"NODIX_NR_PASSES")) return v>=1 && v<=4;
    if (!strcmp(key,"NODIX_VIT_MODE") || !strcmp(key,"LF_NGX_LOG")) return v<=2;
    if (!strcmp(key,"NODIX_EXPIRY_GRACE_PERCENT")) return v<=100;
    if (!strcmp(key,"NODIX_PENDING_COOLDOWN")) return v<=10000;
    if (!strcmp(key,"NODIX_PENDING_MIN") || !strcmp(key,"NODIX_PENDING_MAX")) return v>=1 && v<=6;
    if (!strcmp(key,"SM_DLSS5_FG_MAX_H")) return v<=8192;
    if (strstr(key,"NODIX_NR_PASS") == key && key[13]>='1' && key[13]<='6') return v>=25 && v<=100;
    return value[1]==0 && v<=1;
}
template<class Ini> Result load(const Ini& ini) {
    static constexpr const char* keys[]={
        "NODIX_HDR_ASYNC",
        "NODIX_NR_DIRECT_INPUT",
        "NODIX_NR_DIRECT_OUTPUT",
        "NODIX_HDR_FUSED_RESIDUAL",
        "NODIX_DEFER_COLOR_WAIT",
        "NODIX_HDR_RING",
        "NODIX_HDR_DESCRIPTOR_RING",
        "NODIX_HDR_BATCH_FG",
        "NODIX_HDR_DIRECT_RESOLVE",
        "NODIX_4090_TIMING",
        "NODIX_ADAPTIVE_PENDING",
        "NODIX_ADAPTIVE_PRESENT",
        "NODIX_ALLOCATOR_RING",
        "NODIX_ASYNC_FG",
        "NODIX_ASYNC_LUMA",
        "NODIX_ASYNC_MULTIPASS",
        "NODIX_ASYNC_NR",
        "NODIX_BATCH_CAPTURE",
        "NODIX_BATCH_LUMA",
        "NODIX_COLOR_COPY",
        "NODIX_COPY_QUEUE",
        "NODIX_DIRECT_COLOR",
        "NODIX_DIRECT_MV",
        "NODIX_DYNAMIC_GATE",
        "NODIX_EARLY_AUX_DMA",
        "NODIX_EARLY_COLOR",
        "NODIX_EARLY_GUIDE_DECODE",
        "NODIX_EARLY_SLOT_RELEASE",
        "NODIX_EXPIRY_GRACE",
        "NODIX_EXPIRY_GRACE_PERCENT",
        "NODIX_LAYOUT_CACHE",
        "NODIX_NATIVE_COLOR",
        "NODIX_NR_BANKS",
        "NODIX_NR_MODEL",
        "NODIX_NR_PASSES",
        "NODIX_NR_EDIT_CACHE",
        "NODIX_VIT_MODE",
        "NODIX_NR_PINGPONG",
        "NODIX_PACE_P95",
        "NODIX_PACK_DEPTH",
        "NODIX_PENDING_COOLDOWN",
        "NODIX_PENDING_HYSTERESIS",
        "NODIX_PENDING_MAX",
        "NODIX_PENDING_MIN",
        "NODIX_PLANE_CONTROL",
        "NODIX_PRE_DLSS",
        "NODIX_PRESERVE_REAL",
        "NODIX_PROFILE_COPY",
        "NODIX_QUEUE_OVERLAP",
        "NODIX_RECEIVER_COPY_QUEUE",
        "NODIX_REAL_FIFO",
        "NODIX_ASYNC_RESCUE",
        "NODIX_REQUIRE_NEXT_READY",
        "NODIX_REUSE_GUIDES",
        "NODIX_SPLIT_COLOR",
        "NODIX_SPLIT_FENCES",
        "NODIX_SPLIT_PLANE_FENCE",
        "NODIX_TRIPLE_FG",
        "NODIX_TRIPLE_LUMA",
        "NODIX_TRIPLE_NR",
        "NODIX_WIRE_COLOR",
        "NODIX_WIRE_MV24",
        "NODIX_WIRE_Z16",
        "SM_PRESENT_CLEAR",
        "SM_SERIAL",
        "NODIX_FG_COLLECT_READY",
        "NODIX_FG_DISPLAY_PRIORITY",
        "NODIX_FG_FULL_GATE",
        "NODIX_FG_QUEUE_PRESENT",
        "NODIX_FG_REAL_PREFLIGHT",
        "NODIX_NR_FULL_SCALE",
        "NODIX_QP_ADMISSION",
        "NODIX_QP_DEPTH",
        "NODIX_QP_MARGIN",
        "NODIX_QP_SPLIT",
        "NODIX_QP_WATCH",
        "NODIX_QP_ASYNC_SHOW",
        "NODIX_QP_GUARD",
        "NODIX_QP_PERSISTENT",
        "NODIX_QP_TELEMETRY",
        "NODIX_QP_TWO_PAIRS",
        "NODIX_NR_ASYMMETRIC",
        "NODIX_NR_DEPTH_RESOLVE",
        "NODIX_NR_PASS1",
        "NODIX_NR_PASS2",
        "NODIX_NR_PASS2_Y",
        "NODIX_NR_PASS3",
        "NODIX_NR_PASS3_Y",
        "NODIX_NR_PER_PASS",
        "NODIX_NR_PROFILE_CACHE",
        "NODIX_NR_SCALED_ASYNC",
        "SM_DLSS5_FG_MAX_H",
        "LF_FG_TRACE",
        "LF_PHASE",
        "SM_DIAG",
        "NODIX_NR_PASS_TIMING",
        "NODIX_NR_CADENCE",
        "NODIX_STAGE_TRACE",
        "NODIX_PLAY_DETAIL",
        "NODIX_QP_DIAGNOSTICS",
        "LF_NGX_LOG",
    };
    Result r;
    char mode[8]{};
    r.detail=GetEnvironmentVariableA("NODIX_PLAY_DETAIL",mode,sizeof(mode))==1 ?
        mode[0]=='1' : ini.GetBoolValue("NodixDiagnostics","Enabled",false);
    for (const char* key:keys) {
        if (GetEnvironmentVariableA(key,nullptr,0)) { ++r.inherited; continue; }
        char field[96]{};
        const char* value=nullptr;
        if(r.detail) {
            sprintf_s(field,"Debug.%s",key);
            value=ini.GetValue("NodixDiagnostics",field,nullptr);
        }
        if(!value) {
            sprintf_s(field,"Play.%s",key);
            value=ini.GetValue("NodixStartup",field,nullptr);
        }
        if (!value) continue;
        if (!valid(key,value)) { ++r.rejected; continue; }
        if (!*value) continue;
        if (SetEnvironmentVariableA(key,value)) ++r.applied;
        else ++r.rejected;
    }
    return r;
}
}
