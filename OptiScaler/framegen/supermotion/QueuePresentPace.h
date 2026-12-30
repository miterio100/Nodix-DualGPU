#pragma once

// Fixed 2x only. All clock values are seconds on the presenter's clock.
namespace NodixQueuePace {
inline double Ready(double reported, double submitted, double observed)
{
    // The event watcher can lag the fence readback. Never clip completion
    // to the CPU submission time when the GPU was still working.
    if (reported > 0.0 && reported <= observed) return reported;
    return observed > submitted ? observed : submitted;
}

inline bool Stale(double now, double realDue, double span, bool successorReady)
{
    // A pending submission isn't evidence of a newer finished pair.
    return successorReady && span > 0.0 && now >= realDue + span;
}

inline double RealDue(double nominal, double syntheticSent, double step)
{
    if (syntheticSent <= 0.0 || step <= 0.0) return nominal;
    // Recover locally from phase jitter without extending subsequent pairs.
    // Allow catch-up but don't send both frames on top of one another.
    const double earliest = syntheticSent + 0.5 * step;
    const double latest = syntheticSent + step;
    return nominal < earliest ? earliest : nominal > latest ? latest : nominal;
}
}
