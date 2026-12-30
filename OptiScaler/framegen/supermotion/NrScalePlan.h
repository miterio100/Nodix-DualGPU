#pragma once
#include <algorithm>
namespace NrScalePlan {
struct Size { unsigned w,h; };
inline unsigned Axis(unsigned n, unsigned percent) {
    return std::clamp(((n * std::clamp(percent, 25u, 100u) + 100u) / 200u) * 2u, 64u, n);
}
inline Size Dimensions(unsigned w, unsigned h, unsigned pct, bool asymmetric, unsigned vertical) {
    return {Axis(w,pct), Axis(h,asymmetric ? vertical : pct)};
}
inline bool Same(Size a, Size b) { return a.w==b.w && a.h==b.h; }
}
