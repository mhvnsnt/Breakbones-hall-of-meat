#pragma once

#include <array>
#include <cmath>

#include "vita/alice_file.h"

namespace amr::vita {

// The visible aircraft uses one rigid bone for all of its windows.
// Motion is driven by WorldInfo.TimeSeconds and survives zone switches.
struct MeAircraftSurface {
    Mat4 glass_bone;
    std::array<float, 4> tail{}, main{}, swat{};

    const std::array<float, 4>& motion(uint32_t flags) const {
        return flags & kMeRotorPan ? tail : flags & kMeRotorSpeedTwo ? swat : main;
    }

    // The coordinates of the main rotor turn at the Speed of its material.
    void update(double seconds, double speed = 3.) {
        swat = {float(std::cos(2. * seconds)), float(std::sin(2. * seconds)), 0.f, 0.f};
        const double u = -.5 * seconds;
        tail = {1.f, 0.f, float(u - std::floor(u)), 0.f};
        main = {float(std::cos(speed * seconds)), float(std::sin(speed * seconds)), 0.f, 0.f};
    }
};

}  // namespace amr::vita
