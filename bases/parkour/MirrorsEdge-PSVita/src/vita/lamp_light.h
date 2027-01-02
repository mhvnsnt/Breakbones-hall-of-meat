#pragma once
// A lamp that a scene switches, moves or fades, on the walls and floors in its reach. The PC draws these surfaces once more
// for each such lamp. Ours adds the strongest one to the baked light in the same pixel program, so a surface that no lamp
// reaches costs nothing. No GXM here: the host tests use the same numbers.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/me_light.h"
#include "vita/scene_qualification.h"

namespace amr { namespace vita {

// scene_lamps.flag
inline bool scene_lamps = false;
// The step ddy of the pixel program goes to the next line below. If a console picture shows lamps that light only the walls
// turned away from them, it goes up: scene_lamps_turned.flag. It costs no instruction, the signs of the constants do it.
inline bool scene_lamps_turned = false;

// What the programs tex_lit_lamp_* and tex_vc_lamp_* take.
struct LampTerms {
    float place[4];   // where it hangs, and one over its reach
    float colour[4];  // linear, brightness included, and the power of its fall
    float cone[4];    // dot(xyz, towards the lamp) + w is 0 on the rim of the cone and 1 where it is full

    explicit LampTerms(const me::PlacedLight& l, bool turned = scene_lamps_turned)
        : place{l.origin.x, l.origin.y, l.origin.z, (turned ? -1 : 1) / l.radius},
          colour{l.color[0], l.color[1], l.color[2], l.falloff}, cone{0, 0, 0, 1} {
        if (l.kind != me::PlacedLight::Kind::Spot) return;
        const float band = 1 / std::max(1e-4f, l.inner - l.outer), side = turned ? band : -band;
        cone[0] = l.direction.x * side;
        cone[1] = l.direction.y * side;
        cone[2] = l.direction.z * side;
        cone[3] = -l.outer * band;
    }

    // The programs, line for line. `across` and `down` are the steps of the surface from one pixel to the next; the
    // screen has x to the right and y down, so their product points to the eye.
    void shade(const float at[3], const float across[3], const float down[3], float out[3]) const {
        float d[3], x[3], y[3];
        for (int k = 0; k < 3; ++k) {
            d[k] = (place[k] - at[k]) * place[3];
            x[k] = -across[k] * place[3];
            y[k] = -down[k] * place[3];
        }
        const float n[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
        const float far = d[0] * d[0] + d[1] * d[1] + d[2] * d[2], one = 1 / std::sqrt(far);
        const float size = 1 / std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        const float facing = clamp((n[0] * d[0] + n[1] * d[1] + n[2] * d[2]) * one * size);
        const float ring = clamp((cone[0] * d[0] + cone[1] * d[1] + cone[2] * d[2]) * one + cone[3]);
        const float gain = std::pow(clamp(1 - far), colour[3]) * ring * ring * facing;
        for (int k = 0; k < 3; ++k) out[k] = colour[k] * gain;
    }

private:
    static float clamp(float v) { return std::min(std::max(v, 0.f), 1.f); }
};

// The most that a lamp can give to any point of a box, whatever way the surface turns.
inline float lamp_most(const me::PlacedLight& l, const SceneBounds& box) {
    const float at[3] = {l.origin.x, l.origin.y, l.origin.z}, way[3] = {l.direction.x, l.direction.y, l.direction.z};
    float near = 0, half = 0, along = 0, square = 0;
    for (int k = 0; k < 3; ++k) {
        const float out = std::max({box.lo[k] - at[k], at[k] - box.hi[k], 0.f});
        const float side = .5f * (box.hi[k] - box.lo[k]), to = .5f * (box.hi[k] + box.lo[k]) - at[k];
        near += out * out;
        half += side * side;
        along += to * way[k];
        square += to * to;
    }
    const float reach = l.radius * l.radius;
    if (near >= reach) return 0;
    if (l.kind == me::PlacedLight::Kind::Spot && square > half) {
        // The ball around the box against the cone: how far its centre is from the side of the cone.
        const float across = std::sqrt(std::max(0.f, square - along * along));
        const float sine = std::sqrt(std::max(0.f, 1 - l.outer * l.outer));
        if (across * l.outer - along * sine > std::sqrt(half)) return 0;
    }
    return std::max({l.color[0], l.color[1], l.color[2]}) * std::pow(1 - near / reach, l.falloff);
}

// Less light than this moves a white surface in the dark by less than two steps of the picture.
constexpr float kLampLeast = 2 / 1023.f;

// The strongest lamp on the boxes of a draw, or none. `channels`: the lighting channels of its surface.
struct LampChoice {
    int lamp = -1;
    float most = kLampLeast;
    // The draw `i` of a stream. One group can hold a material all over a level, so each cluster that shows is asked.
    template<class Stream>
    LampChoice(const std::vector<me::PlacedLight>& lamps, Stream& stream, size_t i, uint32_t channels) {
        LampChoice near;
        near.see(lamps, stream.group_box(i), channels);
        if (near.lamp >= 0) stream.shown_clusters(i, [&](const SceneBounds& box) { see(lamps, box, channels); });
    }
    LampChoice() = default;
    void see(const std::vector<me::PlacedLight>& lamps, const SceneBounds& box, uint32_t channels) {
        for (size_t i = 0; i < lamps.size(); ++i) {
            if (!(lamps[i].channels & channels)) continue;
            const float gives = lamp_most(lamps[i], box);
            if (gives > most) { most = gives; lamp = int(i); }
        }
    }
};
inline int lamp_of(const std::vector<me::PlacedLight>& lamps, const SceneBounds& box, uint32_t channels) {
    LampChoice c;
    c.see(lamps, box, channels);
    return c.lamp;
}

}}  // namespace amr::vita
