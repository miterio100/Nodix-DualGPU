// Receiver only. The reduced NR path drains its previous frame before reuse.
// Never call OptiScaler's game-side feature dispatcher from this path.
struct LocalSuperResolution {
    NVSDK_NGX_Handle* handle{};
    NVSDK_NGX_Parameter* p{};
    ID3D12Resource *depth{}, *motion{};
    bool inverted{}, failed{}, history{};
    ULONGLONG last{};
    unsigned frames{};

    void clear() {
        if (handle) sm_real_ngx::Release(handle);
        if (p) sm_real_ngx::Destroy(p);
        if (depth) depth->Release();
        if (motion) motion->Release();
        *this=LocalSuperResolution{};
        LiveNr::activeLocal=0;
    }

    NVSDK_NGX_Result invoke(bool create) {
        __try {
            if (create) return sm_real_ngx::Create(lfCore.cmd,NVSDK_NGX_Feature_SuperSampling,p,&handle);
            return sm_real_ngx::Evaluate(lfCore.cmd,handle,p,nullptr);
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            return NVSDK_NGX_Result_Fail;
        }
    }

    bool reject(const char* step,NVSDK_NGX_Result code=NVSDK_NGX_Result_Fail) {
        failed=true;
        Trace("[LocalSR] %s failed 0x%08X; using normal NR resolve until Apply",step,unsigned(code));
        return false;
    }

    bool prepare(bool reverseZ) {
        if (failed) return false;
        if (handle && inverted==reverseZ) return true;
        clear();
        inverted=reverseZ;
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        depth=MakeTex(g.nw,g.nh,DXGI_FORMAT_R32_FLOAT,true,read);
        motion=MakeTex(g.nw,g.nh,DXGI_FORMAT_R16G16_FLOAT,true,read);
        if (!depth || !motion) return reject("guide textures");
        auto result=sm_real_ngx::Allocate(&p);
        if (NVSDK_NGX_FAILED(result) || !p) return reject("parameters",result);
        p->Set(NVSDK_NGX_Parameter_Width,g.nw);
        p->Set(NVSDK_NGX_Parameter_Height,g.nh);
        p->Set(NVSDK_NGX_Parameter_OutWidth,g.pic_w);
        p->Set(NVSDK_NGX_Parameter_OutHeight,g.pic_h);
        p->Set(NVSDK_NGX_Parameter_PerfQualityValue,int(NVSDK_NGX_PerfQuality_Value_MaxQuality));
        int flags=NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        if (reverseZ) flags|=NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
        p->Set(NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags,flags);
        p->Set(NVSDK_NGX_Parameter_CreationNodeMask,1u);
        p->Set(NVSDK_NGX_Parameter_VisibilityNodeMask,1u);
        if (!CmdOpen()) return reject("command list");
        result=invoke(true);
        const auto mark=CmdSubmit();
        if (!mark || !AwaitMark(lfCore.timeline,mark,10000)) {
            g.last_fence=mark;
            return reject("creation fence");
        }
        const auto luid=lfCore.device->GetAdapterLuid();
        Trace("[LocalSR] create LUID=%08X:%08X %ux%u -> %ux%u result=0x%08X",
              unsigned(luid.HighPart),luid.LowPart,g.nw,g.nh,g.pic_w,g.pic_h,unsigned(result));
        if (NVSDK_NGX_FAILED(result) || !handle) return reject("DLSS SR",result);
        return true;
    }

    void guides(ID3D12Resource* mv,ID3D12Resource* z,UINT zw,UINT zh,D3D12_RESOURCE_STATES state,const SuperMotionNativeFrameData* original) {
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        D3D12_RESOURCE_BARRIER b[3]={Barrier(depth,read,write),Barrier(motion,read,write)};
        UINT n=2;
        if (!(state & read)) b[n++]=Barrier(z,state,read);
        lfCore.cmd->ResourceBarrier(n,b);
        DispatchResize(z,zw,zh,depth,g.nw,g.nh,z->GetDesc().Format,DXGI_FORMAT_R32_FLOAT,1,1);
        if (original && original->velocity && original->velocityWidth==g.nw && original->velocityHeight==g.nh &&
            original->velocity->GetDesc().Width>=g.nw && original->velocity->GetDesc().Height>=g.nh) {
            DispatchResize(original->velocity,g.nw,g.nh,motion,g.nw,g.nh,original->velocity->GetDesc().Format,
                           DXGI_FORMAT_R16G16_FLOAT,2,5,original->mvScaleX,original->mvScaleY);
        } else {
            DispatchResize(mv,g.pic_w,g.pic_h,motion,g.nw,g.nh,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16_FLOAT,2,2);
        }
        for (UINT i=0;i<n;++i) std::swap(b[i].Transition.StateBefore,b[i].Transition.StateAfter);
        lfCore.cmd->ResourceBarrier(n,b);
    }

    bool run(UINT mode,ID3D12Resource* color,bool reset,ID3D12Resource* anchor,bool fused) {
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const auto now=GetTickCount64();
        const auto elapsed=last ? now-last : 17ULL;
        last=now;
        auto* target=mode>=2 ? g.raw : g.result;
        const float jx=mode==3 ? dualPreSr->jitterX : 0.f;
        const float jy=mode==3 ? dualPreSr->jitterY : 0.f;
        p->Reset();
        p->Set(NVSDK_NGX_Parameter_Color,color);
        p->Set(NVSDK_NGX_Parameter_Output,target);
        p->Set(NVSDK_NGX_Parameter_Depth,depth);
        p->Set(NVSDK_NGX_Parameter_MotionVectors,motion);
        p->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width,g.nw);
        p->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height,g.nh);
        // Only the original game samples carry temporal jitter.
        p->Set(NVSDK_NGX_Parameter_Jitter_Offset_X,jx);
        p->Set(NVSDK_NGX_Parameter_Jitter_Offset_Y,jy);
        p->Set(NVSDK_NGX_Parameter_MV_Scale_X,1.0f);
        p->Set(NVSDK_NGX_Parameter_MV_Scale_Y,1.0f);
        p->Set(NVSDK_NGX_Parameter_FrameTimeDeltaInMsec,std::clamp(float(elapsed),1.f,200.f));
        p->Set(NVSDK_NGX_Parameter_Reset,int(reset || !history || elapsed>200));
        auto b=Barrier(color,write,read);
        lfCore.cmd->ResourceBarrier(1,&b);
        const auto result=invoke(false);
        b=Barrier(color,read,write);
        lfCore.cmd->ResourceBarrier(1,&b);
        D3D12_RESOURCE_BARRIER sync{};
        sync.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        sync.UAV.pResource=target;
        lfCore.cmd->ResourceBarrier(1,&sync);
        if (NVSDK_NGX_FAILED(result)) return reject("evaluate",result);
        if (mode>=2 && !fused) {
            b=Barrier(target,write,read);
            lfCore.cmd->ResourceBarrier(1,&b);
            ScaleResolve(0,anchor,g.net_in,target,g.result,depth,g.nw,g.nh,true,mode==3,jx,jy);
            b=Barrier(target,read,write);
            lfCore.cmd->ResourceBarrier(1,&b);
        }
        history=true;
        if (++frames==1 || frames%120==0)
            Trace("[LocalSR] mode=%u evaluated=%u NR=%u %ux%u -> %ux%u",mode,frames,LiveNr::accepted.load(),g.nw,g.nh,g.pic_w,g.pic_h);
        return true;
    }
};
static LocalSuperResolution receiverSr;
static void ClearLocalSr() { receiverSr.clear(); }
