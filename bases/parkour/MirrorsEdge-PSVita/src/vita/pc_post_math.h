// Render-only PC SM3 post reference; bytecode offsets/provenance: LIGHTING.md.
#pragma once
#include "core/post_grade.h"
#include "vita/lightmap_math.h"
#include "core/me_post.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
namespace amr { namespace vita {
// Shared, nonnegative half packing for the post table and vertex lighting.
// Round to nearest even instead of truncating the irradiance toward black.
inline uint16_t positive_half(float x) {
    uint32_t u; std::memcpy(&u,&x,4);
    int e=int((u>>23)&255)-127+15;
    if(e<=0) {
        if(e < -10) return 0;
        unsigned shift=unsigned(14-e),m=(u&0x7fffff)|0x800000;
        return uint16_t((m+((1u<<(shift-1))-1)+((m>>shift)&1))>>shift);
    }
    // Round to nearest even, including mantissa carry into the exponent.
    return uint16_t(((u+0xfffu+((u>>13)&1))>>13)-((127-15)<<10));
}

// FTdToneMappingPixelShader, SM3 cache 0x6a061c8. mul_sat_pp clips the
// exposed scene BEFORE mad with c2 and -c0. The log reads max(abs(mad), c1.z).
inline float me_level(const MePostSettings& s, float linear, int k) {
    const float level = std::clamp(linear, 0.f, 1.f) * (1.f / s.highlights[k]) - s.shadows[k];
    const float x = std::max(.0001f, std::fabs(level));
    return s.midtones[k] == 1 ? x : std::pow(x, s.midtones[k]);
}

inline void me_grade(const MePostSettings& s, const float linear[3], float out[3], float gamma) {
    float q[3];
    for (int k = 0; k < 3; ++k) q[k] = me_level(s, linear[k], k);
    const float gray = (q[0]*.3f + q[1]*.59f + q[2]*.11f) * s.desaturation;
    const MePostCurve curve(s);
    for (int k = 0; k < 3; ++k) {
        const float value = q[k] * (1-s.desaturation) + gray;
        out[k] = curve.evaluate(std::pow(std::clamp(value, .0001f, 1.f), 1.f/gamma), k);
    }
}

enum class PostVolume { London, W1Combat };

// Only this staged scene has a single verified W1 grade along the route.
// Other VoT volumes in the same level have their own settings.
inline PostVolume post_volume_for_scene(const std::string& path) {
    const auto slash = path.find_last_of("/\\:");
    const auto start = slash == std::string::npos ? 0 : slash + 1;
    return path.compare(start, std::string::npos, "W1Combat.vsc") == 0
        ? PostVolume::W1Combat : PostVolume::London;
}

inline const grade::SceneGrade& post_settings(PostVolume volume) {
    // Chapter1_W1_VoT_World.TheWorld.PersistentLevel.PostProcessVolume_0.
    static const grade::SceneGrade w1 = {
        0.0f, {1.30f, 1.30f, 1.20f}, {0.50f, 0.50f, 0.60f},
        {0.005f, 0.001f, 0.001f}, 1.5f
    };
    return volume == PostVolume::W1Combat ? w1 : grade::chapter1_l1();
}

// Zero bloom/DOF specialization of UberPostProcessBlend_t. The existing
// RGBA8 scene stores Xbox-PWL encoded colour, so undo that storage transfer
// before evaluating the PC linear scene -> back-buffer operations.
// Exposure is deliberately 1: no captured adaptation state is available.
inline void pc_post(const float encoded[3], float out[3], float display_gamma = 2.2f,
                    PostVolume volume = PostVolume::London) {
    const auto& g = post_settings(volume);
    float q[3];
    for (int k=0;k<3;++k) {
        const float linear = xbox_gamma_to_linear_fast(encoded[k]);
        const float tone = 1.0f - std::exp2(-1.7f * linear);
        const float level = grade::saturate(tone - g.shadows[k]) / g.highlights[k];
        q[k] = std::pow(std::max(std::fabs(level), 1.e-6f), g.midtones[k]);
    }
    const float gray = (q[0]*.3f + q[1]*.59f + q[2]*.11f)*g.desaturation;
    for (int k=0;k<3;++k)
        out[k] = std::pow(std::max(grade::saturate(gray + q[k]*(1-g.desaturation)),1.e-6f),
                          1.0f/display_gamma);
}
}} // namespace amr::vita
