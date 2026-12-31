#pragma once
#include <Config.h>
#include <algorithm>

// Freeze the experiment for the resource lifetime. Menu edits are for the
// next launch. An explicit 0 or 1 overrides a saved switch for one run.
struct NodixDualProfile {
    bool gate, deferPresent, retire, decision, overlap;
    bool directGuide, fuseGuide, earlyGuide, chunks, schedulePcie;
    bool paired, selective, barriers, adaptive, independent;
    bool motionRing, groupPasses, reuseScratch, lastReader, stateBatch;
    bool menu;
    int passes, first, second, third;
    bool separateScales() const { return menu && (passes == 2 || passes == 3); }
};

inline const NodixDualProfile& DualStartup()
{
    static const auto selected = [] {
        auto* c = Config::Instance();
        auto flag = [](const char* name, bool saved) {
            char v[3]{};
            if (GetEnvironmentVariableA(name, v, sizeof(v)) == 1 && (v[0]=='0' || v[0]=='1'))
                return v[0]=='1';
            return saved;
        };
        return NodixDualProfile{
            flag("NODIX_ADAPTIVE_GATE", c->DualAdaptiveGate.value_or_default()),
            flag("NODIX_DEFERRED_PRESENT", c->DualDeferredPresent.value_or_default()),
            flag("NODIX_EARLY_RETIREMENT", c->DualEarlyRetirement.value_or_default()),
            flag("NODIX_ASYNC_DECISION", c->DualAsyncDecision.value_or_default()),
            flag("NODIX_TRANSFER_OVERLAP", c->DualTransferOverlap.value_or_default()),
            flag("NODIX_DIRECT_GUIDE_CAPTURE", c->DualDirectGuideCapture.value_or_default()),
            flag("NODIX_FUSED_GUIDE_PACK", c->DualFusedGuidePack.value_or_default()),
            flag("NODIX_EARLY_GUIDE_EXPORT", c->DualEarlyGuideExport.value_or_default()),
            flag("NODIX_CHUNKED_COLOR", c->DualChunkedColor.value_or_default()),
            flag("NODIX_PCIE_SCHEDULING", c->DualPcieScheduling.value_or_default()),
            flag("NODIX_PAIRED_CAPTURE", c->DualPairedCapture.value_or_default()),
            flag("NODIX_SELECTIVE_COPY", c->DualSelectiveCopy.value_or_default()),
            flag("NODIX_BATCH_BARRIERS", c->DualBatchBarriers.value_or_default()),
            flag("NODIX_ADAPTIVE_PCIE", c->DualAdaptivePcie.value_or_default()),
            flag("NODIX_INDEPENDENT_SLOTS", c->DualIndependentSlots.value_or_default()),
            flag("NODIX_GITC_MOTION_RING", c->DualGitcMotionRing.value_or_default()),
            flag("NODIX_GITC_GROUP_PASSES", c->DualGitcGroupPasses.value_or_default()),
            flag("NODIX_GITC_REUSE_SCRATCH", c->DualGitcReuseScratch.value_or_default()),
            flag("NODIX_GITC_LAST_READER", c->DualGitcLastReader.value_or_default()),
            flag("NODIX_GITC_STATE_BATCH", c->DualGitcStateBatch.value_or_default()),
            c->DualUseMenu.value_or_default(),
            std::clamp(c->DualPasses.value_or_default(), 1, 6),
            std::clamp(c->DualPass1.value_or_default(), 25, 100),
            std::clamp(c->DualPass2.value_or_default(), 25, 100),
            std::clamp(c->DualPass3.value_or_default(), 25, 100)};
    }();
    return selected;
}
