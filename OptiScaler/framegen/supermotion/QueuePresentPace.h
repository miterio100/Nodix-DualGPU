#pragma once
#include <algorithm>
#include <cmath>

// Fixed 2x only. All clock values are seconds on the presenter's clock.
namespace NodixQueuePace {
inline double AdmissionBudget(double seconds, bool healthy, unsigned timeouts) {
    if (!healthy || timeouts < 3) return seconds;
    return std::min(seconds, timeouts >= 8 ? 0.001 : 0.0025);
}
// Extra time is only for a single ready successor with spare queue space.
inline double Grace(double step, unsigned waiting, unsigned ready, unsigned held) {
    if (step <= 0. || waiting > 2 || ready != 1 || held >= 2) return 0.;
    return std::min(.004, step * .30);
}

// Shorten spacing only while late. Never accumulate the previous pair's
// delay or send a burst of overdue phases back-to-back.
inline double Recover(double nominal, double previous, double now, double step) {
    if (step <= 0. || previous <= 0. || now < previous ||
        now - previous >= 4.*step || nominal >= previous + step) return nominal;
    const double debt = previous + step - nominal;
    const double gap = step - std::min(step * .45, debt * .60);
    return std::max(nominal, previous + gap);
}

// Only reuse a retired allocator. If all are busy wait on the oldest mark.
template<class T>
inline int RecycleSlot(const T* marks, int head, int count, T done) {
    int oldest = head;
    for (int i = 0; i < count; ++i) {
        const int slot = (head + i) % count;
        if (marks[slot] <= done) return slot;
        if (marks[slot] < marks[oldest]) oldest = slot;
    }
    return oldest;
}

inline unsigned StableDepth(unsigned frames, double dt, double period, bool busy, bool trouble) {
    if (!busy || trouble || period < .020 || period > .033 ||
        dt < .65 * period || dt > 1.25 * period) return 0;
    return std::min(60u, frames + 1);
}

// Spend at most 2 ms per flip of excess latency, preserving phase spacing.
inline double FastDue(double due, double previous, double now, double step, double excess) {
    if (previous <= 0. || step <= 0. || now < previous || due <= now || excess <= 0.) return due;
    const double early = std::min({.002, step * .15, excess});
    return std::min(due, std::max(previous + step * .80, due - early));
}

inline bool CanQueue(unsigned held, bool twoPairs) {
    return held < (twoPairs ? 2u : 1u);
}
inline bool Pressure(unsigned freeReal, unsigned freeSlots) {
    return freeReal <= 1 || freeSlots <= 1;
}

// Count unfinished compute marks, not displayed slots still held by DXGI.
inline double GateSeconds(unsigned pending, double age, double period)
{
    if (pending < 2 || period <= 0.) return 0.;
    const double excess = std::max(0., age - 1.5 * period);
    return std::min(0.016, (pending >= 3 ? 0.008 : 0.002) + 0.5 * excess);
}

// Cap how far we pull the two deadlines forward. A noisy clock or a
// discontinuity cancels the advance; don't add debt to the next pair.
struct Margin {
    double advance = 0., jitter = 0.;
    double update(double residual, double step) {
        if (step <= 0. || std::abs(residual) >= step) {
            advance = jitter = 0.;
            return 0.;
        }
        jitter += 0.125 * (std::abs(residual) - jitter);
        const double wanted = std::max(0., std::min(0.0025, step * 0.18) - jitter);
        advance += std::clamp(wanted - advance, -0.0005, 0.0001);
        return advance;
    }
};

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
