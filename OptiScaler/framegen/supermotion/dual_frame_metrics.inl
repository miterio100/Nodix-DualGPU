// Controls are read once. Only the in-process dual GPU swap chain opts in.
static int DualAllocatorCount()
{
    static const int count = [] {
        char value[8] = {};
        if (GetEnvironmentVariableA("NODIX_ALLOCATOR_RING", value, sizeof(value)) == 1)
        {
            if (value[0] == '6') return 6;
            if (value[0] == '8') return 8;
        }
        return 3;
    }();
    return count;
}

static bool DualBatchLuma()
{
    static const bool batch = DualFrameRelay::enabled("NODIX_BATCH_LUMA");
    return batch;
}

// Present thread only. CPU stages partition capture -> FG slot publication.
// Waits are nested costs. GPU timestamps retire independently of CPU samples.
struct DualFrameStats
{
    double capture, converted, preNr, postNr, ready;
    double allocator, luma, nr, fg, allocatorByStage[4];
    unsigned waits, lists;
    bool batch, nrDouble, nrOverlap, nrSlotWait;
    bool fgDouble, fgPending, fgReuseWait, nrTriple, fgTriple;
};
static thread_local DualFrameStats dualSample{};
static thread_local bool dualMeasuring = false;

struct DualFrameWindow
{
    unsigned nrDouble, nrOverlap, nrSlotWait;
    unsigned fgDouble, fgPending, fgReuseWait, nrTriple, fgTriple;
    unsigned count, batches, waits, lists, gpuColors, gpuLumas;
    double total, peak, convert, prep, neural, generate;
    double allocator, luma, nr, fg, colorGpu, lumaGpu, allocatorByStage[4];

    void add(const DualFrameStats& f)
    {
        if (!f.capture || !f.converted || !f.preNr || !f.postNr || !f.ready) return;
        const double elapsed = f.ready - f.capture;
        total += elapsed;
        if (elapsed > peak) peak = elapsed;
        convert += f.converted - f.capture;
        prep += f.preNr - f.converted;
        neural += f.postNr - f.preNr;
        generate += f.ready - f.postNr;
        allocator += f.allocator;
        for (int i = 0; i < 4; ++i) allocatorByStage[i] += f.allocatorByStage[i];
        luma += f.luma;
        nr += f.nr;
        fg += f.fg;
        waits += f.waits;
        lists += f.lists;
        batches += f.batch ? 1u : 0u;
        nrDouble += f.nrDouble ? 1u : 0u;
        nrOverlap += f.nrOverlap ? 1u : 0u;
        nrSlotWait += f.nrSlotWait ? 1u : 0u;
        fgDouble += f.fgDouble ? 1u : 0u;
        fgPending += f.fgPending ? 1u : 0u;
        fgReuseWait += f.fgReuseWait ? 1u : 0u;
        nrTriple += f.nrTriple ? 1u : 0u;
        fgTriple += f.fgTriple ? 1u : 0u;
        if (++count < 120) return;
        const double n = count;
        Trace("[DualGPU] capture->ready CPU ms n=%u ring=%d batched=%u lists/frame=%.2f avg=%.3f peak=%.3f convert+luma=%.3f prep=%.3f NR=%.3f FG=%.3f",
              count, DualAllocatorCount(), batches, lists/n, total/n, peak, convert/n, prep/n, neural/n, generate/n);
        Trace("[DualGPU] nested waits ms/frame allocator=%.3f (%u waits) luma=%.3f prevNR=%.3f prevFG=%.3f; GPU ms color=%.3f (%u) luma=%.3f (%u)",
              allocator/n, waits, luma/n, nr/n, fg/n, gpuColors ? colorGpu/gpuColors : 0.0, gpuColors,
              gpuLumas ? lumaGpu/gpuLumas : 0.0, gpuLumas);
        Trace("[DualGPU] allocator waits ms/frame convert+luma=%.3f prep=%.3f NR=%.3f FG=%.3f",
              allocatorByStage[0]/n, allocatorByStage[1]/n, allocatorByStage[2]/n, allocatorByStage[3]/n);
        Trace("[DualGPU] NR double buffered=%u/%u prior pending=%u slot waits=%u", nrDouble, count, nrOverlap, nrSlotWait);
        Trace("[DualGPU] FG double buffered=%u/%u prior pending=%u reuse waits=%u", fgDouble, count, fgPending, fgReuseWait);
        Trace("[DualGPU] triple buffered frames NR=%u/%u FG=%u/%u (included in async totals)", nrTriple,count,fgTriple,count);
        *this = {};
    }
};
static thread_local DualFrameWindow dualWindow{};

struct DualMeasureScope
{
    explicit DualMeasureScope(bool enabled)
    {
        dualMeasuring = enabled;
        if (enabled) dualSample = {};
    }
    ~DualMeasureScope()
    {
        if (!dualMeasuring) return;
        dualMeasuring = false;
        dualWindow.add(dualSample);
    }
};
