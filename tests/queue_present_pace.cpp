#include "../OptiScaler/framegen/supermotion/QueuePresentPace.h"
#include <cassert>
#include <cmath>

int main() {
    using namespace NodixQueuePace;
    const auto close = [](double a,double b){return std::abs(a-b)<1e-9;};
    // Submission precedes actual FG completion. A delayed watcher is optional.
    assert(close(Ready(1.023,1.001,1.024),1.023));
    assert(close(Ready(0,1.001,1.024),1.024));
    assert(close(Ready(1.026,1.001,1.024),1.024));
    assert(close(Ready(1.000,1.001,1.024),1.000));
    const double span=1./37.5, step=span/2.;
    assert(!Stale(1.005,1.,span,true));
    assert(!Stale(1.040,1.,span,false));
    assert(Stale(1.040,1.,span,true));
    assert(close(RealDue(1.,0.,step),1.));
    assert(close(RealDue(1.,1.002,step),1.002+step/2.));
    assert(close(RealDue(1.1,1.,step),1.+step));
    // A single late phase must not accumulate delay on subsequent pairs.
    assert(GateSeconds(1,1.,span)==0.);
    assert(close(GateSeconds(2,0.,span),.002));
    assert(close(GateSeconds(3,.2,span),.016));
    assert(CanQueue(0,false) && !CanQueue(1,false));
    assert(CanQueue(1,true) && !CanQueue(2,true));
    assert(Pressure(1,3) && Pressure(3,1) && Pressure(0,0));
    assert(!Pressure(2,2));
    assert(close(Grace(step,2,1,0),.004));
    assert(Grace(step,3,1,0)==0. && Grace(step,2,2,0)==0. && Grace(step,1,1,2)==0.);
    assert(!Stale(1.+span+.002,1.+Grace(step,1,1,0),span,true));
    assert(Stale(1.+span+.005,1.+Grace(step,1,1,0),span,true));
    assert(close(Recover(1.+step,1.,1.,step),1.+step));
    assert(close(Recover(1.,1.,1.,step),1.+step*.55));
    assert(close(Recover(1.,1.,1.1,step),1.));
    Margin margin;
    for(int i=0;i<100;++i) {
        const double a=margin.update(0.,step);
        assert(a>0. && a<=.0025);
    }
    assert(close(margin.advance,step*.18));
    assert(margin.update(step*2,step)==0.);
    double previous=0.;
    for(int i=0;i<375;++i) {
        const double target=1.+i*span;
        const double sent=target+(i==100 ? .009 : 0.);
        const double real=RealDue(target+step,sent,step);
        assert(sent>previous && real>sent && real<target+span);
        if(i!=100) assert(close(real,target+step));
        previous=real;
    }
}
