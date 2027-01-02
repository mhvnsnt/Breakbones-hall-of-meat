#pragma once

#include <algorithm>
#include <cmath>

#include "core/skelmesh.h"

namespace amr {

// GOG v536 uses N-1 intervals for a one-shot, N for a loop. The other
// package family uses N in both cases. Node times and notifies stay in seconds.
struct AnimKeys {
    size_t first, second;
    float fraction;
};

inline AnimKeys anim_keys(size_t count, float t, float length, bool loop, bool pc) {
    if (count < 2 || length <= 1.e-9f) return {0, 0, 0.f};
    if (pc && t <= 0.f) return {0, 0, 0.f};
    if (pc && !loop && t >= length) return {count - 1, count - 1, 0.f};
    float u = t / length * float(pc && !loop ? count - 1 : count);
    if (loop)
        u -= std::floor(u / float(count)) * float(count);
    else
        u = std::max(0.f, std::min(u, float(count) - 1.e-6f));
    const auto k = std::min(size_t(std::floor(u)), count - 1);
    return {k, k + 1 < count ? k + 1 : (loop ? 0 : k), u - float(k)};
}

inline Quat anim_rotation(Quat a, Quat b, float t, bool pc) {
    if (!pc) return quat_slerp(a, b, t);
    // 0x00d08092: take the shortest arc, linearly blend and normalize.
    const float s = 1.f - t;
    if (a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w < 0.f) t = -t;
    return quat_normalize({s*a.x + t*b.x, s*a.y + t*b.y, s*a.z + t*b.z, s*a.w + t*b.w});
}

// Shared by live AnimTrees, Matinee, extracted motion and VAN1 playback.
// An absent channel leaves the caller's reference transform intact.
template<class Track>
inline void sample_anim_keys(const Track& track, float time, float length, bool loop,
                             bool pc, bool conjugate, Vec3* pos, Quat* rot) {
    AnimKeys keys{};
    if (!track.pos.empty()) {
        keys = anim_keys(track.pos.size(), time, length, loop, pc);
        const auto a = track.pos[keys.first], b = track.pos[keys.second];
        const float f = keys.fraction;
        *pos = {a.x + (b.x - a.x)*f, a.y + (b.y - a.y)*f, a.z + (b.z - a.z)*f};
    }
    if (!track.rot.empty()) {
        if (track.rot.size() != track.pos.size())
            keys = anim_keys(track.rot.size(), time, length, loop, pc);
        const auto q = anim_rotation(track.rot[keys.first], track.rot[keys.second], keys.fraction, pc);
        *rot = conjugate ? Quat{-q.x, -q.y, -q.z, q.w} : q;
    }
}

}  // namespace amr
