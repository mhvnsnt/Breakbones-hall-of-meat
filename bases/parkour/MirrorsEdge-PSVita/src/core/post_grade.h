// The scene colour grade the cooked packages apply to Chapter1_L1, and the
// reference implementation the fragment programs mirror.
//
// Source (read from the cooked packages, never guessed):
//   Chapter1_L1_Minge_World.TheWorld.PersistentLevel.PostProcessVolume_1
//   bEnabled 1, Priority 1 (the highest-priority volume that contains the
//   whole checkpoint route; PostProcessVolume_2, Priority 0, also covers it),
//   brush world box (33218.6, 1143.5, 103004.5) .. (37021.7, 2744.7, 129203.5).
//   Settings: Scene_Desaturation 0.35, Scene_MidTones (1.25, 1.25, 1.15),
//   Scene_HighLights (0.5, 0.5, 1.0), Scene_Shadows (0.0015, 0.0005,
//   -0.00005), Scene_InterpolationDuration 1.5 s, ColorGrading_LookupTable
//   None.
//   WorldInfo_4/_10 DefaultPostProcessSettings on the same route are neutral
//   (desaturation 0, midtones/highlights 1, shadows 0, no LUT), so the volume
//   is the only grade that applies.
//
// The three vectors are the engine's three-way colour correct. Midtone and
// highlight values are gains (they are all positive and one is above 1). The
// shadow vector is not usable as a gain: it is effectively zero and its blue
// term is negative, so it is the black-level offset the engine adds to the
// darkest end. That reading is the model documented in docs/LIGHTING.md; the
// engine's own shader is not in the cook and is not reproduced here.
//
// The grade is applied after the Xbox PWL transfer - i.e. on the encoded
// display value - exactly where the fragment programs already put their
// encode step. Its constants are shared by the level, character and unlit
// scene programs so every draw is graded the same way.
#pragma once

#include <cmath>

namespace amr {
namespace grade {

struct SceneGrade {
    float desaturation = 0.0f;
    float midtones[3] = {1.0f, 1.0f, 1.0f};
    float highlights[3] = {1.0f, 1.0f, 1.0f};
    float shadows[3] = {0.0f, 0.0f, 0.0f};
    float interpolation = 0.0f;  // seconds; UE3 Scene_InterpolationDuration
};

// What the checkpoint route resolves to (see the header comment).
inline const SceneGrade& chapter1_l1() {
    static const SceneGrade g = [] {
        SceneGrade s;
        s.desaturation = 0.35f;
        s.midtones[0] = 1.25f; s.midtones[1] = 1.25f; s.midtones[2] = 1.15f;
        s.highlights[0] = 0.5f; s.highlights[1] = 0.5f; s.highlights[2] = 1.0f;
        s.shadows[0] = 0.0015f; s.shadows[1] = 0.0005f; s.shadows[2] = -0.00005f;
        s.interpolation = 1.5f;
        return s;
    }();
    return g;
}

// The volume brush that supplies it, in world units (UE3, Z up).
struct Box {
    float min[3];
    float max[3];
};

inline const Box& chapter1_l1_volume() {
    static const Box b = {{33218.6f, 1143.5f, 103004.5f}, {37021.7f, 2744.7f, 129203.5f}};
    return b;
}

inline bool box_contains(const Box& b, const float p[3]) {
    return p[0] >= b.min[0] && p[0] <= b.max[0] && p[1] >= b.min[1] && p[1] <= b.max[1] &&
           p[2] >= b.min[2] && p[2] <= b.max[2];
}

// UE3 interpolates the resolved settings over Scene_InterpolationDuration
// when the desired volume (or the WorldInfo default) changes. `t` is the
// fraction already elapsed, 0 = previous, 1 = new.
inline SceneGrade blend(const SceneGrade& from, const SceneGrade& to, float t) {
    if (t <= 0.0f) return from;
    if (t >= 1.0f) return to;
    SceneGrade out;
    out.desaturation = from.desaturation + (to.desaturation - from.desaturation) * t;
    for (int i = 0; i < 3; ++i) {
        out.midtones[i] = from.midtones[i] + (to.midtones[i] - from.midtones[i]) * t;
        out.highlights[i] = from.highlights[i] + (to.highlights[i] - from.highlights[i]) * t;
        out.shadows[i] = from.shadows[i] + (to.shadows[i] - from.shadows[i]) * t;
    }
    out.interpolation = to.interpolation;
    return out;
}

inline float luminance(const float c[3]) {
    return c[0] * 0.2126f + c[1] * 0.7152f + c[2] * 0.0722f;
}

inline float saturate(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// One encoded RGB triple -> graded encoded RGB. Same expression order as the
// Cg programs (shaders/tex_lit_f.cg etc.); the unit tests pin both.
inline void apply(const SceneGrade& g, const float in[3], float out[3]) {
    const float l = luminance(in);
    const float a = (1.0f - l) * (1.0f - l);
    const float b = 2.0f * l * (1.0f - l);
    const float d = l * l;
    float c[3];
    for (int i = 0; i < 3; ++i) {
        const float gain = a * 1.0f + b * g.midtones[i] + d * g.highlights[i];
        c[i] = in[i] * gain + a * g.shadows[i];
    }
    const float n = luminance(c);
    for (int i = 0; i < 3; ++i) {
        const float desaturated = c[i] * (1.0f - g.desaturation) + n * g.desaturation;
        out[i] = saturate(desaturated);
    }
}

inline void apply_chapter1_l1(const float in[3], float out[3]) { apply(chapter1_l1(), in, out); }

}  // namespace grade
}  // namespace amr
