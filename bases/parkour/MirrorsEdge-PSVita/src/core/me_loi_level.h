#pragma once

#include <algorithm>

namespace amr {

// TdLOIAddOnObject after the proximity query. Kismet retains its own timer.
// MirrorsEdge.exe RVA 0x00BFADE0 (VA 0x00FFADE0), publishes via RVA 0x00BFA6B0.
struct MeLoiLevel {
    float target, actual, timer, look, proximity;
    bool active;

    bool step(bool kismet, float dt, float look_delay, float proximity_delay, float fade_in, float fade_out) {
        if (!kismet) {
            if (!active) {
                look = std::min(look_delay, look + dt);
                proximity = std::min(proximity_delay, proximity + dt);
                return false;
            }
            timer -= dt;
            look = proximity = 0;
        }
        if (actual < target) actual = std::min(target, actual + fade_in * dt);
        else if (actual > target) actual = std::max(target, actual - fade_out * dt);
        target = timer > 0 ? 1.f : 0.f;
        if (actual <= 0) {
            actual = 0;
            active = false;
        }
        return true;
    }
};

}  // namespace amr
