// Render-only ground contact for W1. The simulation owns the collision
// queries. Only projected corners and faded opacity cross threads.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace amr { namespace vita {
struct ContactShadow {
    float corners[4][3]{};
    float opacity = 0.f;
};

// W1 has at most two visible combat pawns on the route. Leave an extra
// slot for the meeting actor. Slot zero follows the player's visibility.
struct ContactFrame {
    static constexpr int capacity = 4;
    ContactShadow slots[capacity]{};
    int count = 1;
    void add(const ContactShadow& other) {
        if (count < capacity && other.opacity > 0.f) slots[count++] = other;
    }
};

constexpr int kContactSize = 32;
constexpr float kContactReach = 100.f;

// Black radial decal with a flat zero border, bilinear filtered on device.
inline uint8_t contact_alpha(int x, int y) {
    const float u = (2.f*x + 1.f - kContactSize) / (kContactSize - 2);
    const float v = (2.f*y + 1.f - kContactSize) / (kContactSize - 2);
    const float r = std::max(0.f, 1.f - u*u - v*v);
    return uint8_t(255.f * r*r*r + 0.5f);
}

inline ContactShadow project_contact(const float hit[3], const float normal[3],
                                     float sole_z, float radius) {
    ContactShadow result;
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite(hit[k]) || !std::isfinite(normal[k])) return result;
    // Reject walls, ledges above the capsule base and floors far below it.
    const float gap = sole_z - hit[2];
    if (!(normal[2] >= .7f && normal[2] <= 1.001f && gap >= -16.f &&
          gap < kContactReach && radius > 0.f && radius < 200.f)) return result;
    const float fade = 1.f - std::max(0.f, gap) / kContactReach;
    result.opacity = .34f * fade * fade;
    const float half = std::min(radius * (1.85f - .35f * fade), 70.f);
    for (int i = 0; i < 4; ++i) {
        const float x = i == 0 || i == 3 ? -half : half;
        const float y = i < 2 ? -half : half;
        result.corners[i][0] = hit[0] + x;
        result.corners[i][1] = hit[1] + y;
        // Project onto the hit plane, with a small bias for depth precision.
        result.corners[i][2] = hit[2] + 1.5f - (normal[0]*x + normal[1]*y) / normal[2];
    }
    return result;
}
}} // namespace amr::vita
