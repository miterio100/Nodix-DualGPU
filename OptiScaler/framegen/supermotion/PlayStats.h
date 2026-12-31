#pragma once
// Presenter-thread only. Successful presents, not a second timing pass.
struct NodixPlayStats {
    double start=0,lastReal=0,maxGap=0,sum=0,peak=0,lastAlert=0;
    unsigned real=0,gen=0,valid=0,hitches=0;
    unsigned hist[257]{};
    UINT64 lastSequence=0,missing=0;
    void report(double now) {
        const double dt=now-start;
        if (!start || dt<=0 || !(real+gen)) return;
        unsigned p95=0,seen=0;
        if (valid) for (;p95<256;++p95) {
            seen+=hist[p95];
            if (seen*100>=valid*95) break;
        }
        Trace("[Play] sec=%.2f realFPS=%.2f outputFPS=%.2f real=%u generated=%u sourceToPresentMs=%.2f p95BucketMs=%d peakMs=%.2f samples=%u maxRealGapMs=%.2f hitches=%u sequenceGaps=%llu",
              dt,real/dt,(real+gen)/dt,real,gen,valid?sum/valid:-1.,valid?int(p95):-1,peak,valid,maxGap,hitches,missing);
        start=now;
        real=gen=valid=hitches=0;
        maxGap=sum=peak=0;
        missing=0;
        memset(hist,0,sizeof(hist));
    }
    void present(double now,bool synthetic,double source,UINT64 seq) {
        if (!start) { start=now; lastReal=synthetic?0:now; lastSequence=synthetic?0:seq; return; }
        if (synthetic) ++gen;
        else {
            ++real;
            const double gap=lastReal ? (now-lastReal)*1000. : 0.;
            lastReal=now;
            if (gap>maxGap) maxGap=gap;
            if (lastSequence && seq>lastSequence && seq-lastSequence>1) missing+=seq-lastSequence-1;
            lastSequence=seq;
            const double ms=(now-source)*1000.;
            if (source>0 && ms>=0 && ms<60000) {
                sum+=ms;
                ++valid;
                if (ms>peak) peak=ms;
                ++hist[ms>=256 ? 256u : unsigned(ms)];
            }
            if (gap>40.) {
                ++hitches;
                if (now-lastAlert>1.) {
                    Trace("[Play] hitch sequence=%llu gapMs=%.2f sourceToPresentMs=%.2f",seq,gap,source>0 ? ms : -1.);
                    lastAlert=now;
                }
            }
        }
        if (now-start>=5.) report(now);
    }
};
