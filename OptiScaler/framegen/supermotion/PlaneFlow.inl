    // Plane exports have a lifetime distinct from the consumer's local history.
    // A released export may be overwritten while NR reads the receiver's copy.
    struct PlaneExport {
        Slot gpu;
        Wire4090::Frame layout;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[2]{};
        UINT64 ticket=0, upload=0, retired=0, bytes=0;
    } exports[8]; // Only metadata until stage() actually uses an entry.
    bool growGuides=false, lastReader=false;
    unsigned inputReleases=0, earlyReclaims=0, highWater=0;
    unsigned exportCount=Count;
    bool adaptivePcie=false, stripeActive=false, batchTransitions=false;
    double dmaAverage=0;
    unsigned dmaSamples=0, striped=0, slotStalls=0, extraSlots=0;
    // Use only retired COPY timestamps. A missing sample keeps the unsplit path.
    void observeUpload(Slot& s) {
        if (!adaptivePcie || !s.planeSample) return;
        const double ms=s.uploadTime.read();
        if (!(ms>0 && ms<100)) return;
        dmaAverage=dmaSamples ? dmaAverage+(ms-dmaAverage)/8.0 : ms;
        if (++dmaSamples%12==0) {
            if (dmaAverage>1.35) stripeActive=true;
            else if (dmaAverage<1.05) stripeActive=false;
        }
    }
    bool planes=false, advance=false, releaseEarly=false, splitPlanes=false, decodeEarly=false;
    Ptr<ID3D12CommandQueue> receiver;
    ID3D12CommandQueue* producerQueue=nullptr;
    Ptr<ID3D12Fence> packedPlanes, planeDone, planeOpen, downloaded, colorLocal;
    UINT64 uploadId=0;
    unsigned hits=0, usedPlanes=0, skipped=0;
    Ptr<ID3D12Fence> stripeReady, stripeOpen, credit, creditWriter;
    UINT64 lastCredit=0;
    unsigned gatedExports=0, directHits=0, fusedHits=0;
    struct PlaneStat {
        double sum=0;
        unsigned n=0;
        void record(Span& span) {
            const double ms=span.read();
            if (ms>=0.) { sum+=ms; ++n; }
        }
        double finish() {
            const double result=n ? sum/n : -1.;
            n=0; sum=0; return result;
        }
    };
    PlaneStat guidePack,guideDma,colourDma,guideFetch,colourFetch,guideDecode;
    unsigned planeSamples=0;
    void readPlanes(Slot& s) {
        if (!s.planeSample) return;
        observeUpload(s);
        s.planeSample=false;
        if (!profile) return;
        colourDma.record(s.uploadTime); guideFetch.record(s.guideTime);
        if (receiver) colourFetch.record(s.colorTime);
        guideDecode.record(s.decodeTime);
        if (++planeSamples==120) {
            LOG_INFO("[NodixDual] plane ms n=120 pack4090={} guides4090={} colour4090={} guides5080={} colour5080={} decode5080={} (-1 unavailable)",
                guidePack.finish(),guideDma.finish(),colourDma.finish(),
                guideFetch.finish(),colourFetch.finish(),guideDecode.finish());
            planeSamples=0;
        }
    }
    bool chunkColor=false, paceUploads=false;
    bool initPlanes() {
        const auto& cfg=DualStartup();
        advance=enabled("NODIX_EARLY_AUX_DMA") || cfg.earlyGuide;
        releaseEarly=enabled("NODIX_EARLY_SLOT_RELEASE") || cfg.independent;
        growGuides=cfg.motionRing;
        lastReader=cfg.lastReader;
        if (cfg.independent || growGuides) exportCount=4;
        // No change to local motion history or presentation queue depth.
        releaseEarly |= lastReader;
        batchTransitions=cfg.barriers;
        splitPlanes=enabled("NODIX_SPLIT_PLANE_FENCE");
        decodeEarly=enabled("NODIX_EARLY_GUIDE_DECODE");
        const bool copy=enabled("NODIX_RECEIVER_COPY_QUEUE");
        const bool pipeline=copy && DualStartup().overlap;
        // The receiver COPY queue can fetch the guides against their own
        // cross-adapter fence while the producer is preparing colour.
        splitPlanes |= pipeline || advance;
        decodeEarly |= pipeline || advance;
        if (!(advance || releaseEarly || splitPlanes || decodeEarly || copy || enabled("NODIX_PLANE_CONTROL"))) return true;
        if (!asyncCopy || !codec.ready || !codec.z || !codec.mv || codec.rgb ||
            earlyColor || splitColor || nativeColor || directCopy || directMV || batch) {
            LOG_WARN("[DualGPU] guide path unavailable: use COPY + Z16 + MV24 without color experiments");
            return true;
        }
        if (copy) {
            D3D12_COMMAND_QUEUE_DESC desc{};
            desc.Type=D3D12_COMMAND_LIST_TYPE_COPY;
            if (RELAY_FAILED(neural->CreateCommandQueue(&desc,IID_PPV_ARGS(&receiver)))) return false;
        }
        if (RELAY_FAILED(game->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&packedPlanes))) ||
            RELAY_FAILED(game->CreateFence(0,D3D12_FENCE_FLAG_SHARED | D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER,
                                          IID_PPV_ARGS(&planeDone))) || !share(planeDone.Get(),planeOpen) ||
            RELAY_FAILED(neural->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&downloaded))) ||
            RELAY_FAILED(neural->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&colorLocal)))) return false;
        textureMV=cfg.directGuide;
        fusedGuides=cfg.fuseGuide;
        if ((textureMV || fusedGuides) && !setupGuidePack()) {
            LOG_WARN("[NodixDual] guide shader unavailable; retaining original wire encoder");
            guidePipe.Reset(); textureMV=fusedGuides=false;
        }
        const auto sharedFlags=D3D12_FENCE_FLAG_SHARED | D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER;
        auto fencePair=[&](Ptr<ID3D12Fence>& a,Ptr<ID3D12Fence>& b) {
            return SUCCEEDED(game->CreateFence(0,sharedFlags,IID_PPV_ARGS(&a))) && share(a.Get(),b);
        };
        chunkColor=copy && (cfg.chunks || cfg.adaptive) && fencePair(stripeReady,stripeOpen);
        adaptivePcie=chunkColor && cfg.adaptive;
        LOG_INFO("[NodixDual] paired={} selective={} barriers={} adaptivePCIe={} independent={} exportSlots={}",
                 cfg.paired,cfg.selective,batchTransitions,adaptivePcie,cfg.independent,exportCount);
        paceUploads=copy && cfg.schedulePcie && fencePair(credit,creditWriter);
        if (chunkColor) splitPlanes=true;
        LOG_INFO("[NodixDual] directGuide={} fused={} early={} chunks={} schedule={} timing={}",
                 textureMV,fusedGuides,advance,chunkColor,paceUploads,timing);
        LOG_INFO("[NodixDual] GITC ring={} group={} scratch={} timeline={} states={} slots={}",
                 growGuides,cfg.groupPasses,cfg.reuseScratch,lastReader,cfg.stateBatch,exportCount);
        if (growGuides) historyCount=4;
        directZ=planes=true;
        LOG_INFO("[DualGPU] guide path early={} receiverCOPY={} release={} split={} decode={}",
                 advance,copy,releaseEarly,splitPlanes,decodeEarly);
        return true;
    }
    static bool compatible(Texture* mv,Texture* z) {
        if (!mv || !z) return false;
        const auto m=mv->GetDesc(), d=z->GetDesc();
        auto plain=[](const D3D12_RESOURCE_DESC& a) {
            return a.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && a.SampleDesc.Count==1 &&
                a.DepthOrArraySize==1 && a.MipLevels==1 && !(a.Width%4) && a.Width<=8192 && a.Height<=8192;
        };
        return plain(m) && plain(d) && m.Format==DXGI_FORMAT_R16G16_FLOAT &&
            (d.Format==DXGI_FORMAT_R32G8X24_TYPELESS || (DualStartup().paired && d.Format==DXGI_FORMAT_R16_FLOAT)) && !(d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
    }
    bool stage(PlaneExport& job,Texture* mv,Texture* z,UINT64 ticket) {
        auto& g=job.gpu;
        // Export storage may retire earlier than the receiver's local history.
        if (profile && job.upload) {
            guidePack.record(g.packTime);
            guideDma.record(g.uploadTime);
        }
        if(stages() && job.upload) LOG_INFO("[stage] guides4090 upload={} packMs={} copyMs={} retired={} done={}",job.upload,g.packTime.read(),g.uploadTime.read(),job.retired,retirement()->GetCompletedValue());
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
        constexpr auto dst=D3D12_RESOURCE_STATE_COPY_DEST;
        const auto m=mv->GetDesc(), d=z->GetDesc();
        const UINT motionBytes=UINT(m.Width*m.Height*3);
        const UINT payload=motionBytes+UINT(d.Width*d.Height*2);
        auto& f=job.layout;
        f={}; f.enabled=true; f.depthWritten=true;
        f.guidesOnly=true; // byte zero starts the vector plane
        f.prefix=payload;
        UINT64 size=0;
        for (int i=0;i<2;i++) {
            auto desc=i?d:m;
            if (i) desc.Format=DXGI_FORMAT_R32_FLOAT;
            desc.Flags=D3D12_RESOURCE_FLAG_NONE; desc.Alignment=0;
            UINT64 n=0;
            game->GetCopyableFootprints(&desc,0,1,0,&job.fp[i],nullptr,nullptr,&n);
            if (!n || n==UINT64_MAX) return false;
            job.fp[i].Offset=size;
            f.lanes[i+1]={UINT(size),job.fp[i].Footprint.RowPitch,UINT(desc.Width),desc.Height,
                          i?motionBytes:0u,i?1u:2u,0};
            size+=(n+511)&~UINT64(511);
        }
        job.bytes=size;
        const bool direct=textureMV && !(m.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
        // Storage::capacity covers the shared heap. Never infer the size
        // of an older optional staging buffer from a direct-only allocation.
        if (direct) g.packed.Reset();
        else if (!g.packed) g.capacity=0;
        if (!reserve(g,size,!direct)) return false;
        if (g.wire.capacity<payload) {
            if (!Wire4090::make(game.Get(),g.wire.encoded,payload)) return false;
            g.wire.capacity=payload;
        }
        g.source[1]=mv; g.source[2]=z;
        if (!g.send.begin(game.Get(),lastError) ||
            !g.copy.begin(game.Get(),lastError,D3D12_COMMAND_LIST_TYPE_COPY)) return false;
        auto* cmd=g.send.list.Get();
        g.packTime.start(game.Get(),producerQueue,cmd);
        g.uploadTime.start(game.Get(),copier.Get(),g.copy.list.Get());
        // A denied SRV cannot be sampled. Keep the original two-step path.
        const bool custom=guidePipe.Get()!=nullptr && (!textureMV || direct);
        directHits+=direct; fusedHits+=custom && fusedGuides;
        if (!(custom && fusedGuides) && !depth(g,cmd,read,job.fp[1],&f.lanes[2])) return false;
        if (!direct) {
            D3D12_TEXTURE_COPY_LOCATION to{},from{};
            to.pResource=g.packed.Get(); to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; to.PlacedFootprint=job.fp[0];
            from.pResource=mv; from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            transition(cmd,mv,read,src);
            cmd->CopyTextureRegion(&to,0,0,0,&from,nullptr);
            transition(cmd,mv,src,read);
            transition(cmd,g.packed.Get(),dst,read);
        }
        transition(cmd,g.wire.encoded.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (custom) {
            if (!packGuides(g,cmd,job.fp[0].Footprint.RowPitch,motionBytes)) return false;
        } else codec.encoder.run(cmd,g.packed.Get(),g.wire.encoded.Get(),f,true);
        transition(cmd,g.wire.encoded.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
        g.copy.list->CopyBufferRegion(g.buffer[0].Get(),0,g.wire.encoded.Get(),0,payload);
        g.packTime.end(cmd);
        g.uploadTime.end(g.copy.list.Get());
        if (RELAY_FAILED(cmd->Close()) || RELAY_FAILED(g.copy.list->Close())) return false;
        job.upload=++uploadId; job.ticket=ticket; job.retired=0;
        g.send.run(producerQueue);
        if (RELAY_FAILED(producerQueue->Signal(packedPlanes.Get(),job.upload)) ||
            RELAY_FAILED(copier->Wait(packedPlanes.Get(),job.upload))) return false;
        // Admit a new export only after the previous colour has reached
        // private receiver memory. Its signal was queued on the prior frame,
        // never behind this upload. No CPU or render queue wait.
        if (paceUploads && lastCredit && credit->GetCompletedValue()<lastCredit) {
            if (RELAY_FAILED(copier->Wait(credit.Get(),lastCredit))) return false;
            ++gatedExports;
        }
        g.copy.run(copier.Get());
        return RELAY_OK(copier->Signal(planeDone.Get(),job.upload));
    }
    ID3D12Fence* retirement() const { return releaseEarly?downloaded.Get():consumed.Get(); }
    PlaneExport* available() {
        auto a=planeDone->GetCompletedValue(), b=retirement()->GetCompletedValue();
        if (a==UINT64_MAX || b==UINT64_MAX) return nullptr;
        // Source textures are read by DIRECT pack only. Keep a pending early
        // ticket intact until Present has matched it to the correct frame.
        const UINT64 packed=lastReader ? packedPlanes->GetCompletedValue() : 0;
        if (packed==UINT64_MAX) return nullptr;
        PlaneExport* best=nullptr;
        unsigned busy=0;
        for (unsigned i=0;i<exportCount;++i) {
            auto& j=exports[i];
            if (lastReader && j.retired && j.upload<=packed && j.gpu.source[1]) {
                j.gpu.source[1].Reset();
                j.gpu.source[2].Reset();
                ++inputReleases;
            }
            if (j.upload>a || j.retired>b) { ++busy; continue; }
            if (!best || best->upload>j.upload) best=&j;
        }
        highWater=(std::max)(busy,highWater);
        if (!best && growGuides && exportCount==4) {
            // Grow once on actual pressure. Populate slots lazily, in order.
            exportCount=8;
            best=&exports[4];
            LOG_INFO("[NodixDual] guide ring 4->8 upload={} packed={} copied={} retired={}",
                     uploadId,packed,a,b);
        }
        if (best && best>=&exports[Count]) ++extraSlots;
        if (lastReader && best && best->retired && best->retired>consumed->GetCompletedValue()) ++earlyReclaims;
        return best;
    }
    void ahead(Texture* mv,Texture* z,UINT64 ticket) {
        if (broken || !ticket || !compatible(mv,z)) return;
        // Multiple submissions can report the same guide pair before Present.
        for (const auto& j:exports)
            if (!j.retired && j.ticket==ticket && j.gpu.source[1].Get()==mv &&
                j.gpu.source[2].Get()==z) return;
        auto* job=available();
        if (!job) { ++skipped; return; }
        if (!stage(*job,mv,z,ticket)) broken=true;
    }
    bool sendPlanes(Slot& s,SuperMotionNativeFrameData& data,ID3D12CommandQueue* consumer,
                    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& color,UINT64 colorBytes) {
        PlaneExport* job=nullptr;
        if (data.planeTicket) for (auto& j:exports) {
            if (!j.retired && j.ticket==data.planeTicket && j.gpu.source[1].Get()==data.velocity &&
                j.gpu.source[2].Get()==data.depth) { job=&j; ++hits; break; }
        }
        if (!job) {
            job=available();
            if (!job) {
                ++slotStalls;
                job=&exports[uploadId%exportCount];
                if (!complete(planeDone.Get(),job->upload,lastError) ||
                    !complete(retirement(),job->retired,lastError)) return false;
            }
            if (!stage(*job,data.velocity,data.depth,0)) return false;
        }
        // stage() owns both sources through packedPlanes. The host slot
        // otherwise pins them through the entire consumer fence as well.
        if (lastReader) { s.source[1].Reset(); s.source[2].Reset(); }
        ++usedPlanes;
        const auto bytes=job->layout.prefix;
        // The second colour footprint shares the final frame's upload, COPY
        // fences and slot. No second queue signal, and no reuse of old inputs.
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT preFp{};
        const auto finalBytes=colorBytes;
        if (data.preColor) {
            auto desc=data.preColor->GetDesc();
            UINT64 extra=0;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT remote{};
            game->GetCopyableFootprints(&desc,0,1,0,&preFp,nullptr,nullptr,&extra);
            neural->GetCopyableFootprints(&desc,0,1,0,&remote,nullptr,nullptr,nullptr);
            const auto old=s.preLocal ? s.preLocal->GetDesc() : D3D12_RESOURCE_DESC{};
            const auto full=color.Footprint;
            bool valid=extra && extra<=UINT64(512)*1024*1024 &&
                preFp.Footprint.RowPitch==remote.Footprint.RowPitch &&
                desc.Width<full.Width && desc.Height<full.Height &&
                desc.Width==data.depthWidth && desc.Height==data.depthHeight;
            if (valid && (old.Width!=desc.Width || old.Height!=desc.Height || old.Format!=desc.Format)) {
                // consumed only includes transport. NR reads later on this queue.
                if (s.preLocal && !drain(consumer)) return false;
                D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
                Ptr<Texture> fresh;
                valid=SUCCEEDED(neural->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&fresh)));
                if(valid) s.preLocal.Swap(fresh);
            }
            if (valid) {
                preFp.Offset=colorBytes;
                colorBytes+=(extra+511)&~UINT64(511);
                s.preSource=data.preColor;
                data.preColor=s.preLocal.Get();
            } else {
                data.preColor=nullptr;
                if (usedPlanes%120==1) LOG_WARN("[PreSR] unmatched color={}x{} depth={}x{}",desc.Width,desc.Height,data.depthWidth,data.depthHeight);
            }
        }
        if (!reserve(s,colorBytes)) return false;
        if (s.planeSize<job->bytes) {
            if (!Wire4090::make(neural.Get(),s.guideIn,job->bytes) ||
                !Wire4090::make(neural.Get(),s.guideOut,job->bytes)) return false;
            s.planeSize=job->bytes;
        }
        if (receiver && s.colorSize<colorBytes) {
            if (!Wire4090::make(neural.Get(),s.colorIn,colorBytes)) return false;
            s.colorSize=colorBytes;
        }
        // Different resources for simultaneous cross-adapter reads and writes.
        // Fences cover the first stripe and the complete frame independently.
        // Move the first stripe to receiver COPY sooner on a slow link.
        // Keep the fixed half split for the legacy chunks-only experiment.
        const bool splitNow=chunkColor && (DualStartup().chunks || stripeActive);
        const UINT divisor=adaptivePcie && stripeActive && dmaAverage>1.8 ? 3u : 2u;
        const UINT64 cut=splitNow ? ((colorBytes/divisor)&~UINT64(65535)) : 0;
        if (cut) ++striped;
        const UINT64 head=cut?cut:colorBytes;
        if (cut && (!reserve(s.tail,colorBytes-cut,false,true) ||
            !s.sendTail.begin(game.Get(),lastError,D3D12_COMMAND_LIST_TYPE_COPY) ||
            !s.fetchTail.begin(neural.Get(),lastError,D3D12_COMMAND_LIST_TYPE_COPY))) return false;
        auto* down=receiver?receiver.Get():consumer;
        const auto type=receiver?D3D12_COMMAND_LIST_TYPE_COPY:D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (!s.send.begin(game.Get(),lastError) || !s.copy.begin(game.Get(),lastError,D3D12_COMMAND_LIST_TYPE_COPY) ||
            !s.download.begin(neural.Get(),lastError,type) || !s.receive.begin(neural.Get(),lastError) ||
            (receiver && !s.fetchColor.begin(neural.Get(),lastError,type)) ||
            (decodeEarly && !s.decode.begin(neural.Get(),lastError))) return false;
        constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
        constexpr auto dst=D3D12_RESOURCE_STATE_COPY_DEST;
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        D3D12_TEXTURE_COPY_LOCATION tex{},buf{};
        tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; tex.pResource=s.source[0].Get();
        buf.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; buf.PlacedFootprint=color; buf.pResource=s.packed.Get();
        auto* out=s.send.list.Get();
        s.hadConversion=false;
        s.timedParts=false;
        if(s.queries) out->EndQuery(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        if(s.copyQueries) s.copy.list->EndQuery(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        s.packTime.start(game.Get(),producerQueue,out);
        s.uploadTime.start(game.Get(),copier.Get(),s.copy.list.Get(),adaptivePcie);
        s.guideTime.start(neural.Get(),down,s.download.list.Get());
        if(receiver)s.colorTime.start(neural.Get(),down,s.fetchColor.list.Get());
        transition(out,tex.pResource,common,src);
        out->CopyTextureRegion(&buf,0,0,0,&tex,nullptr);
        transition(out,tex.pResource,src,common);
        if (data.preColor) {
            tex.pResource=s.preSource.Get();
            buf.PlacedFootprint=preFp;
            transition(out,tex.pResource,read,src);
            out->CopyTextureRegion(&buf,0,0,0,&tex,nullptr);
            transition(out,tex.pResource,src,read);
        }
        s.copy.list->CopyBufferRegion(s.buffer[0].Get(),0,s.packed.Get(),0,head);
        if(cut) {
            s.sendTail.list->CopyBufferRegion(s.tail.buffer[0].Get(),0,s.packed.Get(),cut,colorBytes-cut);
            s.fetchTail.list->CopyBufferRegion(s.colorIn.Get(),cut,s.tail.buffer[1].Get(),0,colorBytes-cut);
        }
        s.download.list->CopyBufferRegion(s.guideIn.Get(),0,job->gpu.buffer[1].Get(),0,bytes);
        if (receiver) s.fetchColor.list->CopyBufferRegion(s.colorIn.Get(),0,s.buffer[1].Get(),0,head);
        auto* in=s.receive.list.Get();
        s.packTime.end(out);
        if(s.queries) {
            out->EndQuery(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
            out->ResolveQueryData(s.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,s.ticks.Get(),0);
        }
        auto* uploadEnd=cut?s.sendTail.list.Get():s.copy.list.Get();
        s.uploadTime.end(uploadEnd);
        if(s.copyQueries) {
            uploadEnd->EndQuery(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
            uploadEnd->ResolveQueryData(s.copyQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,s.copyTicks.Get(),0);
        }
        s.guideTime.end(s.download.list.Get());
        if(receiver)s.colorTime.end(cut?s.fetchTail.list.Get():s.fetchColor.list.Get());
        auto* decode=decodeEarly?s.decode.list.Get():in;
        auto readPlane=[](ID3D12GraphicsCommandList* list,Texture* from,Texture* to,
                       D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint,D3D12_RESOURCE_STATES rest) {
            D3D12_TEXTURE_COPY_LOCATION a{},b{};
            a.pResource=from; a.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint=footprint;
            b.pResource=to; b.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            transition(list,to,rest,D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyTextureRegion(&b,0,0,0,&a,nullptr);
            transition(list,to,D3D12_RESOURCE_STATE_COPY_DEST,rest);
        };
        readPlane(in,receiver?s.colorIn.Get():s.buffer[1].Get(),s.local[0].Get(),color,common);
        if (data.preColor) {
            readPlane(in,receiver?s.colorIn.Get():s.buffer[1].Get(),s.preLocal.Get(),preFp,read);
            if (usedPlanes%120==1)
                LOG_INFO("[PreSR] relay frame={} bytes={} jitter=({}, {}) receiverCOPY={}",
                         data.frameId,colorBytes-finalBytes,data.jitterX,data.jitterY,bool(receiver));
        }
        s.decodeTime.start(neural.Get(),consumer,decode);
        if (batchTransitions) {
            D3D12_RESOURCE_BARRIER b[2]{};
            b[0].Transition={s.guideIn.Get(),0,common,read};
            b[1].Transition={s.guideOut.Get(),0,common,D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
            decode->ResourceBarrier(2,b);
        } else {
            transition(decode,s.guideIn.Get(),common,read);
            transition(decode,s.guideOut.Get(),common,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        codec.decoder.run(decode,s.guideIn.Get(),s.guideOut.Get(),job->layout,false);
        if (batchTransitions) {
            D3D12_RESOURCE_BARRIER b[3]{};
            b[0].Transition={s.guideOut.Get(),0,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,src};
            for(int i=0;i<2;++i) b[i+1].Transition={s.local[i+1].Get(),0,read,D3D12_RESOURCE_STATE_COPY_DEST};
            decode->ResourceBarrier(3,b);
            for(int i=0;i<2;++i) {
                D3D12_TEXTURE_COPY_LOCATION a{},dest{};
                a.pResource=s.guideOut.Get(); a.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                a.PlacedFootprint=job->fp[i];
                dest.pResource=s.local[i+1].Get(); dest.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                decode->CopyTextureRegion(&dest,0,0,0,&a,nullptr);
                b[i+1].Transition={dest.pResource,0,D3D12_RESOURCE_STATE_COPY_DEST,read};
            }
            decode->ResourceBarrier(2,b+1);
        } else {
            transition(decode,s.guideOut.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,src);
            for (int i=0;i<2;i++) readPlane(decode,s.guideOut.Get(),s.local[i+1].Get(),job->fp[i],read);
        }
        s.decodeTime.end(decode);
        s.traced=stages();
        s.planeSample=profile || adaptivePcie;
        nrMotion=nullptr;
        // Motion reads only local guides. Keep the colour wait before its first consumer.
        static const bool deferColor=enabled("NODIX_DEFER_COLOR_WAIT");
        const bool earlyMotion=deferColor && receiver && splitPlanes && decodeEarly;
        if (!motion(s,data,earlyMotion ? decode : nullptr) || RELAY_FAILED(out->Close()) || RELAY_FAILED(s.copy.list->Close()) ||
            RELAY_FAILED(s.download.list->Close()) || RELAY_FAILED(in->Close()) ||
            (cut && (RELAY_FAILED(s.sendTail.list->Close()) || RELAY_FAILED(s.fetchTail.list->Close()))) ||
            (receiver && RELAY_FAILED(s.fetchColor.list->Close())) ||
            (decodeEarly && RELAY_FAILED(s.decode.list->Close()))) return false;
        if (earlyMotion && nrMotion && (seq<2 || seq%600==0))
            LOG_INFO("[DualGPU] motion before color wait seq={}",seq+1);
        ++seq;
        if (rendered && RELAY_FAILED(producerQueue->Signal(rendered.Get(),seq))) return false;
        const bool pipeline=receiver && DualStartup().overlap;
        auto fetchGuides=[&]() -> bool {
            if (RELAY_FAILED(down->Wait(splitPlanes?planeOpen.Get():opened.Get(),
                                        splitPlanes?job->upload:seq))) return false;
            s.download.run(down);
            if (RELAY_FAILED(down->Signal(downloaded.Get(),seq))) return false;
            job->retired=seq;
            if (decodeEarly) {
                if (receiver && RELAY_FAILED(consumer->Wait(downloaded.Get(),seq))) return false;
                s.decode.run(consumer);
            }
            return true;
        };
        // planeDone was submitted by stage() before this point. Never
        // submit the colour wait early: that producer signal is still pending.
        if (pipeline && !fetchGuides()) return false;
        s.send.run(producerQueue);
        if (RELAY_FAILED(producerQueue->Signal(packedReady.Get(),seq)) ||
            RELAY_FAILED(copier->Wait(packedReady.Get(),seq))) return false;
        s.copy.run(copier.Get());
        if(cut) {
            if(RELAY_FAILED(copier->Signal(stripeReady.Get(),seq))) return false;
            s.sendTail.run(copier.Get());
        }
        if (RELAY_FAILED(copier->Signal(ready.Get(),seq))) return false;
        const bool independent=splitPlanes;
        if (!pipeline && !fetchGuides()) return false;
        if(stages()) LOG_INFO("[stage] frame={} upload={} ready={} downloaded={} receiver={}",seq,job->upload,ready->GetCompletedValue(),downloaded->GetCompletedValue(),bool(receiver));
        if (independent && RELAY_FAILED(down->Wait(cut?stripeOpen.Get():opened.Get(),seq))) return false;
        if (receiver) {
            s.fetchColor.run(down);
            if(cut) {
                if(RELAY_FAILED(down->Wait(opened.Get(),seq))) return false;
                s.fetchTail.run(down);
            }
            if(paceUploads) {
                if(RELAY_FAILED(down->Signal(creditWriter.Get(),seq))) return false;
                lastCredit=seq;
            }
            if (RELAY_FAILED(down->Signal(colorLocal.Get(),seq)) ||
                RELAY_FAILED(consumer->Wait(colorLocal.Get(),seq))) return false;
        }
        s.receive.run(consumer);
        if (RELAY_FAILED(consumer->Signal(consumed.Get(),seq))) return false;
        s.mark=seq;
        if (usedPlanes%120==1) {
            LOG_INFO("[NodixDual] guideSlots={} historySlots={} peakBusy={} inputReleases={} reusedBeforeConsume={} slotStalls={}",
                     exportCount,historyCount,highWater,inputReleases,earlyReclaims,slotStalls);
            LOG_INFO("[NodixDual] dmaEWMA={} samples={} striped={} extraSlotUses={} slotStalls={} batchBarriers={}",
                     dmaAverage,dmaSamples,striped,extraSlots,slotStalls,batchTransitions);
            LOG_INFO("[NodixDual] plane frame={} colour={} head={} guideBytes={} creditWaits={} earlyHits={} directHits={} fusedHits={}",
                     seq,colorBytes,head,bytes,gatedExports,hits,directHits,fusedHits);
            LOG_INFO("[DualGPU] plane frames={} prePresentHits={} noFreeSlot={} payload={} releaseEarly={} separateWait={} decodeEarly={}",
                     usedPlanes,hits,skipped,bytes,releaseEarly,independent,decodeEarly);
        }
        return true;
    }
