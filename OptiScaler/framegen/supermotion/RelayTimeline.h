#pragma once
#include <atomic>
#include <algorithm>

struct RelayTimeline {
    static inline std::atomic<UINT64> starts[32]{};
    static inline std::atomic<unsigned> cursor{0};
    static void publish(UINT64 tick) {
        starts[cursor.fetch_add(1,std::memory_order_relaxed)%32].store(tick,std::memory_order_relaxed);
    }
    bool overlap=false, pre=false, calibrated=false;
    UINT64 directTick=0,copyTick=0,lastA=0,lastB=0;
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
        if (pre) {
            UINT64 first=end;
            for(auto& v:starts) {
                const auto t=v.load(std::memory_order_relaxed);
                if(t>=begin && t<first) first=t;
            }
            if(first<end) {
                preSum+=double(first-begin)*1000.0/freq;
                ++preN;
            }
        }
        // Compare the previous export with the NEXT game frame interval.
        // This is a wall-time intersection, not a measure of shader occupancy.
        if (!overlap || !calibrated || !lastA || !copyFreq) return;
        const double scale=1000.0/freq;
        const double a=(double(begin)-double(directTick))*scale;
        const double b=(double(end)-double(directTick))*scale;
        const double x=(double(lastA)-double(copyTick))*1000.0/copyFreq+shift;
        const double y=(double(lastB)-double(copyTick))*1000.0/copyFreq+shift;
        overlapSum+=(std::max)(0.0,(std::min)(b,y)-(std::max)(a,x));
        tailSum+=(std::max)(0.0,y-(std::max)(b,x));
        ++overlapN;
    }
    void report() {
        if (overlap || pre)
            LOG_INFO("[DualGPU] timeline ms preDLSS={} n={} COPY during next game interval={} past interval={} n={} (-1 unavailable)",
                preN?preSum/preN:-1.0,preN,overlapN?overlapSum/overlapN:-1.0,overlapN?tailSum/overlapN:-1.0,overlapN);
        preSum=overlapSum=tailSum=0; preN=overlapN=0;
    }
};
