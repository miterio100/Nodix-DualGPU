#pragma once
#include "InputProbe.h"
#include <algorithm>

struct RelayTimeline {
    InputProbe probe;
    struct Window { UINT64 input, captured, rr, stop; };
    Window windows[32]{};
    unsigned cursor=0, unmatched=0, ambiguous=0;
    double beforeInput=0, inputGpu=0, prepGpu=0, afterRR=0;
    void collect(UINT64 hz) {
        if (!pre || !hz) return;
        probe.collect([&](const UINT64* t,const InputProbe::Entry& e) {
            windows[cursor++%32]={t[0],t[1],t[2],t[3]};
            if (cursor%120==1)
                LOG_INFO("[NodixDual] GPU input sample={} list={} batch={} lastTrackedPSO={} fence={} captureMs={} prepMs={} evalMs={}",
                         e.serial,reinterpret_cast<uintptr_t>(e.list),e.batch,e.pso,e.fence,
                         (t[1]-t[0])*1000./hz,(t[2]-t[1])*1000./hz,(t[3]-t[2])*1000./hz);
        });
    }
    bool overlap=false, pre=false, calibrated=false;
    UINT64 directTick=0,copyTick=0,lastA=0,lastB=0;
    UINT64 holeA=0,holeB=0;
    double rrOverlap=0, rrDuration=0;
    unsigned rrN=0;
    double shift=0,preSum=0,overlapSum=0,tailSum=0;
    unsigned preN=0,overlapN=0;

    void calibrate(ID3D12CommandQueue* direct,ID3D12CommandQueue* copy) {
        calibrated=false;
        UINT64 a=0,b=0;
        LARGE_INTEGER rate{};
        if (!copy || !QueryPerformanceFrequency(&rate) ||
            FAILED(direct->GetClockCalibration(&directTick,&a)) ||
            FAILED(copy->GetClockCalibration(&copyTick,&b))) return;
        shift=(double(b)-double(a))*1000.0/double(rate.QuadPart);
        calibrated=true;
    }
    void sample(UINT64 begin,UINT64 end,UINT64 freq,UINT64 copyFreq) {
        UINT64 first=end, finish=0;
        if (pre) {
            const Window* match=nullptr;
            unsigned n=0;
            for(const auto& w:windows) {
                if (w.input>=begin && w.stop<=end && w.stop>w.rr) { ++n; match=&w; }
            }
            if (n==1) {
                first=match->rr; finish=match->stop;
                const double ms=1000.0/freq;
                beforeInput+=(match->input-begin)*ms;
                inputGpu+=(match->captured-match->input)*ms;
                prepGpu+=(first-match->captured)*ms;
                afterRR+=(end-finish)*ms;
                preSum+=(first-begin)*ms;
                rrDuration+=(finish-first)*ms;
                ++preN;
            } else if (n) ++ambiguous;
            else ++unmatched;
        }
        // Compare the previous export with the NEXT game frame interval.
        // This is a wall-time intersection, not a measure of shader occupancy.
        if (!overlap || !calibrated || !lastA || !copyFreq) return;
        const double scale=1000.0/freq;
        const double a=(double(begin)-double(directTick))*scale;
        const double b=(double(end)-double(directTick))*scale;
        const double x=(double(lastA)-double(copyTick))*1000.0/copyFreq+shift;
        const double y=(double(lastB)-double(copyTick))*1000.0/copyFreq+shift;
        const double cutA=holeA?(double(holeA)-double(copyTick))*1000.0/copyFreq+shift:y;
        const double cutB=holeB?(double(holeB)-double(copyTick))*1000.0/copyFreq+shift:y;
        auto active=[&](double lo,double hi) {
            return (std::max)(0.0,(std::min)(hi,cutA)-(std::max)(lo,x))+
                   (std::max)(0.0,(std::min)(hi,y)-(std::max)(lo,cutB));
        };
        overlapSum+=active(a,b);
        tailSum+=active(b,y);
        if (finish) {
            rrOverlap+=active((double(first)-double(directTick))*scale,(double(finish)-double(directTick))*scale);

            ++rrN;
        }
        ++overlapN;
    }
    void report() {
        if (overlap || pre)
            LOG_INFO("[DualGPU] timeline ms preDLSS={} n={} COPY during next game interval={} past interval={} n={} (-1 unavailable)",
                preN?preSum/preN:-1.0,preN,overlapN?overlapSum/overlapN:-1.0,overlapN?tailSum/overlapN:-1.0,overlapN);
        if (pre) {
            LOG_INFO("[NodixDual] DIRECT intervals ms beforeInputsInclIdle={} capture={} preparation={} eval={} afterEvalInclIdle={} valid={} missing={} ambiguous={} probeLossTotal={}",
                     preN?beforeInput/preN:-1.,preN?inputGpu/preN:-1.,preN?prepGpu/preN:-1.,
                     preN?rrDuration/preN:-1.,preN?afterRR/preN:-1.,preN,unmatched,ambiguous,probe.missed.load());
            beforeInput=inputGpu=prepGpu=afterRR=0;
            unmatched=ambiguous=0;
        }
        if (pre && overlap) {
            LOG_INFO("[DualGPU] measured SR/RR window ms={} concurrent COPY ms={} matched={} (-1 unavailable)",
                preN?rrDuration/preN:-1.0,rrN?rrOverlap/rrN:-1.0,rrN);
            rrDuration=rrOverlap=0; rrN=0;
        }
        rrDuration=0;
        preSum=overlapSum=tailSum=0; preN=overlapN=0;
    }
};
