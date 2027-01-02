#pragma once
#include <atomic>

namespace amr::vita {
// Called on the display queue. Only the game thread changes zones, after the
// previous scene has drained. Keep the last timestamp across a renderer swap.
inline std::atomic<unsigned> route_gap{0};
inline std::atomic<bool> route_active{false};
inline void route_present(unsigned now) {
    static unsigned previous = 0;
    if (!route_active.load()) return;
    if (previous && now-previous > route_gap.load()) route_gap.store(now-previous);
    previous = now;
}
} // namespace amr::vita
