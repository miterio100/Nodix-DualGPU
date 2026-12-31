#pragma once
#include <atomic>

// Controls are session-local. Only the presentation thread latches a profile.
// Do not overwrite any gameplay INI or environment overrides.
namespace NodixPhoto {
inline std::atomic<bool> requested{false}, active{false}, keep{true}, preview{false}, meter{true};
inline std::atomic<int> passes{6}, skin{25}, strength{100}, colour{100}, detail{100},
                        tone{100}, split{0}, threshold{4}, exposure{0};
inline std::atomic<int> accepted{0};
inline std::atomic<bool> facesActive{false}, lookActive{false};
}
