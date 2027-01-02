#pragma once
#include <cmath>
#include <string>

#include "host.h"

// A small ground for the walks of the guards: eight strips along x, each with a height and a slope, the same model on
// both sides (`Ground` in cases.py). It answers every sweep and every ray of a case that names its heights.
namespace pcbench {
struct Ground {
    static bool here() { return current->given("high0") != nullptr; }
    static int strip(float x) {
        const float at = std::floor((x + 800.f) / 200.f);
        return at < 0.f ? 0 : at > 7.f ? 7 : int(at);
    }
    static float high(float x) { return current->number("high" + std::to_string(strip(x))); }

    static bool sweep(amr::Vec3 from, amr::Vec3 to, amr::Vec3 half, amr::SweepHit& hit) {
        ++current->loose("sweeps");
        hit.source = amr::CollisionSource::StaticMesh;
        const float bottom = from.z - half.z;
        // A case of a tight place also names a ceiling over each strip and a wall at both sides.
        const auto roof = [&](float x) { return current->number("roof" + std::to_string(strip(x))); };
        const bool tight = current->given("roof0") != nullptr;
        if (tight && from.x == to.x && from.y == to.y && to.z > from.z) {
            const float head = from.z + half.z, end = to.z + half.z, r = roof(from.x);
            if (!(end > r)) return false;
            hit.time = head >= r ? 0.f : (r - head) / (end - head);
            hit.location = {from.x, from.y, head >= r ? from.z : r - half.z};
            hit.normal = {0.f, 0.f, -1.f};
            return true;
        }
        if (from.x == to.x && from.y == to.y) {
            const float top = high(from.x), end = to.z - half.z;
            if (!(to.z < from.z) || !(end < top)) return false;
            hit.time = bottom <= top ? 0.f : (bottom - top) / (bottom - end);
            hit.location = {from.x, from.y, bottom <= top ? from.z : top + half.z};
            hit.normal = {0.f, 0.f, current->number("slope" + std::to_string(strip(from.x)))};
            return true;
        }
        const float head = from.z + half.z - .05f;
        const auto shut = [&](amr::Vec3 at) {
            return high(at.x) > bottom + .05f || (tight && (roof(at.x) < head || std::fabs(at.y) > current->number("side")));
        };
        if (!shut(to)) return false;
        hit.time = shut(from) ? 0.f : .5f;
        hit.location = {from.x + (to.x - from.x) * hit.time, from.y + (to.y - from.y) * hit.time, from.z};
        hit.normal = {};
        return true;
    }
    static bool ray(amr::Vec3 from, amr::Vec3 to) {
        ++current->loose("rays");
        for (int k = 1; k <= 8; ++k) {
            const float t = float(k) * .125f, x = from.x + (to.x - from.x) * t, z = from.z + (to.z - from.z) * t;
            if (high(x) > z) return true;
        }
        return false;
    }
};
}  // namespace pcbench
