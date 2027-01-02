#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

namespace amr {
class Linker;
class Vm;
struct Object;

// The light that the air sends back from the side of the sun, on everything that is far (TdDirectionalHazePostProcess).
struct MeHaze {
    float color[3]{};
    float angle_curve = 0, angle_start = 0, distance_curve = 0, distance_divider = 1;
    float angle_high = 0, close_high = 0, far_high = 0, far_distance = 0, multiplier = 0, low = 0;
    float sun[3]{};  // a place in the world, not a direction
    bool on = false;

    bool shown() const;  // 0x012cd960
    // From the eye to the sun, 0x012d3cf0.
    void toward_sun(const float eye[3], float out[3]) const;
    // What the pixel gains before the exposure. `facing`: the cosine between the ray of the pixel and the sun. `distance`:
    // along that ray, in units.
    void light(float facing, float distance, float out[3]) const;
};
// height_fog.flag: draw the fog of the level. Off, the level is not even asked for it.
inline bool height_fog = false;

// The fog of a level (HeightFog): air under a height that takes light away and gives its own.
struct MeFogLayer {
    float height = 0, density = 0, light[3]{};
    float reach = 0, start = 0;  // ExtinctionDistance: nothing is left of what lies behind so much fog. StartDistance.
};
struct MeHeightFog {
    static constexpr int most = 4;
    MeFogLayer layer[most];  // the highest first
    int count = 0;

    void add(const MeFogLayer& fog);
    // One layer for the eye of the frame: its two ends as heights over the eye, and its light at full thickness.
    struct Term {
        float top = 0, low = 0, scale = 0, light[3]{}, reach = 0, start = 0;
        // What is left of a point `along` deep in the view and `up` over the eye, 0x0104d540's pixel program.
        float left(float along, float up) const;
    };
    // 0x0104d0e0. The furthest layer first: each one covers those before it.
    int terms(float eye_z, Term out[most]) const;
};
// The blur of a fast run: TdMotionBlurPostProcess in Startup_INT.FX_PostProcess. It does not have bUseWorldSettings, so
// the chain (0x00ce2784) hands it no settings of the map: these numbers hold in every chapter.
struct MeSpeedBlurSettings {
    float amount = .6f, start_speed = 400;
    // A script can hold the blur in one direction (TdHudEffectManager.ActivateForcedMotionBlur).
    bool forced = false;
    float forced_way[3]{}, forced_amount = 0;
};
// The gamma of the picture. Mirror's Edge: SetGamma 0x011c2a80 makes 1.25 + 1.5 * Brightness / 10, and the profile
// starts with Brightness 5. The other game keeps 2.2.
constexpr float kMeDisplayGamma = 2.f;
#ifdef ME_VITA
constexpr float kDisplayGamma = kMeDisplayGamma;
#else
constexpr float kDisplayGamma = 2.2f;
#endif

struct MePostSettings {
    static constexpr int segments = 15;
    float slope[segments + 1][3]{};
    float intercept[segments + 1][3]{};
    float low = 1, high = 1, speed_up = 0, speed_down = 0, manual = 1;
    float duration = 1, desaturation = 0;
    float highlights[3]{1,1,1}, midtones[3]{1,1,1}, shadows[3]{};
    MeHaze haze;

    bool valid() const;
    float bound(float x) const {
        // Subway_MoPu #7099 has low=1 and high=.7. PC MAX then MIN also
        // defines the result while the interpolated bounds cross.
        return std::min(high, std::max(low, x));
    }
};

// The curve on the screen. The PC repairs the blended pairs before each upload
// (012D304C..012D3250): no segment may go below the highest start so far.
// Authored curves do fall: the roofs of Flight go from .98 to 0 before white.
class MePostCurve {
public:
    explicit MePostCurve(const MePostSettings& s) {
        for (int k = 0; k < 3; ++k) {
            float top = 0;
            for (int i = 0; i < segments; ++i) {
                const float x0 = i * (1.f / segments), x1 = (i + 1) * (1.f / segments);
                float& m = slope_[i][k] = s.slope[i][k];
                float& b = intercept_[i][k] = s.intercept[i][k];
                const float start = m * x0 + b, end = m * x1 + b;
                top = std::max(top, start);
                if (top <= start && top <= end) continue;
                m = std::max(0.f, end - top) / (x1 - x0);
                b = top - m * x0;
            }
        }
    }

    // FTdToneMappingPixelShader point samples 16 texels at x * 15/16. The PC
    // copies texel 14 into texel 15 (012D3322), so the last stored pair is never seen.
    float evaluate(float x, int channel) const {
        x = std::isfinite(x) ? std::clamp(x, 0.f, 1.f) : 0.f;
        const int i = std::min(int(x * segments), segments - 1);
        return std::clamp(slope_[i][channel] * x + intercept_[i][channel], 0.f, 1.f);
    }

private:
    static constexpr int segments = MePostSettings::segments;
    float slope_[segments][3], intercept_[segments][3];
};

// 0x012d42a0, the values without the drawing. One step per picture.
// speed_blur.flag: draw the blur of a fast run. Off, its values are not even computed.
inline bool speed_blur = false;

struct MeSpeedBlur {
    float last[3]{};     // where the eye was
    float heading[3]{};  // the blur flees the point there, a direction from the eye
    float strength = 0;  // 0 to 1, follows the speed late
    float facing = 0;    // below zero when she moves away from what she looks at

    // `seconds`: WorldInfo.DeltaSeconds x TdTimeDilation. `ahead`: where the camera looks.
    void step(const MeSpeedBlurSettings& s, const float eye[3], const float ahead[3], float seconds);
    // What the shader takes.
    float amount(const MeSpeedBlurSettings& s) const {
        return s.forced ? s.forced_amount * facing : s.amount * facing * strength;
    }
};

struct MePost : MePostSettings {
    // Borrowed from the owning session. World creation follows map loading.
    Vm* vm = nullptr;
};

struct MePostVolume {
    const MePostSettings* settings;
    float priority;
    bool enabled, inside;
};

// Per view. The actor list is refreshed only at registration changes.
// No spatial blend shell in v536. Entry/exit use the destination duration.
class MePostVolumeEvaluator {
public:
    void reset(const MePost& post);
    // Reads the live World, its name table and the volume shape cache. Call on
    // the simulation thread while no frame is in flight. The render owner may
    // overlap the next tick, so it must never call this.
    void select_camera(float x, float y, float z);
    // Uses only the state copied by select_camera. Safe on the render owner.
    void adapt_rgb(float dt, std::array<float, 3> rgb) { advance(target_, target_key_, dt, rgb); }
    void adapt(float dt, float luminance = .25f) { adapt_rgb(dt, scalar_sample(luminance)); }
    void update_camera(float x, float y, float z, float dt, float luminance = .25f) {
        select_camera(x, y, z);
        adapt(dt, luminance);
    }
    void update(const MePostVolume* volumes, size_t count, float dt, float luminance = .25f);
    const MePostSettings& settings() const { return current_; }
    float exposure() const { return gain_; }
    const MeHeightFog& fog() const { return fog_; }  // of the levels that show, by the last select_camera
private:
    // The scalar interface accepts missing measurements. Keep that fallback
    // separate from the EXE's handling of an actual RGB feedback texel.
    static std::array<float, 3> scalar_sample(float light) {
        if (!std::isfinite(light)) light = .25f;
        return {light, light, light};
    }
    void advance(const MePostSettings& target, const void* key, float dt, std::array<float, 3> rgb);
    MePost world_;
    MePostSettings current_, target_;
    const void* target_key_ = nullptr; // identity only, never dereferenced
    const void* selected_ = nullptr;
    float elapsed_ = 0, gain_ = 1;
    uint64_t revision_ = ~uint64_t(0);
    uint32_t generation_ = 0;
    std::array<Object*, 32> actors_{}; // campaign peak 28 per chapter
    size_t count_ = 0;
    struct Fog { Object *actor, *component; MeFogLayer layer; };
    std::array<Fog, 8> fogs_{};  // chapter 2 has 5
    size_t fog_count_ = 0;
    MeHeightFog fog_;
};

bool read_me_post(Linker& linker, const std::string& level, MePost& out, std::string& error);
}  // namespace amr
