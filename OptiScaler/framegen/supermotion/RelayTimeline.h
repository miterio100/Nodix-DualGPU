#pragma once
#include <atomic>
#include <algorithm>

struct RelayTimeline {
    static inline std::atomic<UINT64> starts[32]{};
    static inline std::atomic<unsigned> cursor{0};
    static inline std::atomic<UINT64> ends[32]{};
    static void publish(UINT64 tick, UINT64 end) {
        const auto i=cursor.fetch_add(1,std::memory_order_relaxed)%32;
        starts[i].store(0);
        ends[i].store(end);
        starts[i].store(tick);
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
            for(unsigned i=0;i<32;i++) {
                const auto t=starts[i].load();
                const auto stop=ends[i].load();
                if(t>=begin && t<first && stop>t && stop<=end && starts[i].load()==t) {
                    first=t; finish=stop;
                }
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
            rrDuration+=double(finish-first)*scale;
            ++rrN;
        }
        ++overlapN;
    }
    void report() {
        if (overlap || pre)
            LOG_INFO("[DualGPU] timeline ms preDLSS={} n={} COPY during next game interval={} past interval={} n={} (-1 unavailable)",
                preN?preSum/preN:-1.0,preN,overlapN?overlapSum/overlapN:-1.0,overlapN?tailSum/overlapN:-1.0,overlapN);
        if (pre && overlap) {
            LOG_INFO("[DualGPU] measured SR/RR window ms={} concurrent COPY ms={} matched={} (-1 unavailable)",
                rrN?rrDuration/rrN:-1.0,rrN?rrOverlap/rrN:-1.0,rrN);
            rrDuration=rrOverlap=0; rrN=0;
        }
        preSum=overlapSum=tailSum=0; preN=overlapN=0;
    }
};
