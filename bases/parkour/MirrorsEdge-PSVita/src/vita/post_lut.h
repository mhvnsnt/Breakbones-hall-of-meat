// Separable PC resolve: PWL decode, tone and levels are tabled; luminance
// mixing and final display exponent remain exact for London. W1Combat has
// no cross-channel mixing and folds display gamma into the half-float table.
#pragma once
#include "core/me_fade.h"
#include "core/me_post.h"
#include "vita/pc_post_math.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
namespace amr { namespace vita {
// table_shift_off.flag: the last pass scales the colour to the big table in each pixel, as before.
inline bool table_shift = true;

class PostLut {
public:
    static constexpr unsigned size = 4096;
    using Row = std::array<uint16_t,4>;
    std::array<Row,size> data{};
    float gamma = 0;
    PostVolume volume = PostVolume::London;
    bool me_curves = false;
    float contrast = 1.f;  // 1 is the default of the options
    static uint16_t half(float x) { return positive_half(x); }
    static float unhalf(uint16_t h) {
        // The grade stores positive halves. Rebase the exponent directly
        // instead of calling ldexp for every channel of every table entry.
        if (h < 1024) return float(h) * 0x1p-24f;
        const uint32_t bits = (uint32_t(h) << 13) + (112u << 23);
        float value;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }
    MePostVolumeEvaluator camera;
    MePostSettings cached;
    uint64_t last_us = 0;

    // Linear A8B8G8R8 target retired by Renderer::wait_previous_frame.
    // Approximate the PC downsample with 144 stratified reads before the
    // resolve. Remove the previous frame's uniform gain, including headroom.
    // Clipped UNORM samples are only lower bounds on the HDR scene.
    struct SceneSample {
        const void* pixels;
        int width, height;
        // The light that the last pass added to it, as square roots of linear light (added_light.h). Null without it.
        const void* light;
        int light_width, light_height;
        bool light_moved;  // it holds places in the table, LightTable::code
        bool fogged;  // its alpha is what the fog leaves of the scene, HeightFogTerms
        // The PC measures in its tone mapping (0x012d64e0 calls 0x012d37e0), after the slow time has changed the colours.
        const float* tint;  // null: none

        std::array<float, 3> average(float gain) const {
            constexpr std::array<float, 3> neutral{.25f, .25f, .25f};
            if (!pixels || width <= 0 || height <= 0 || !(gain > 0)) return neutral;
            float sum[3]{};
            if (light && light_moved && !fogged) direct_sum(sum);
            else sample_sum(sum);
            // SM3 0x6a0575e substitutes neutral 0.25 for an empty red sample.
            if (tint) for (int k = 0; k < 3; ++k) sum[k] *= tint[k];
            if (sum[0] == 0) return neutral;
            const float scale = 144 * gain;
            return {sum[0] / scale, sum[1] / scale, sum[2] / scale};
        }

        float luminance(float gain) const {
            const auto rgb = average(gain);
            return (rgb[1]*.59f + rgb[2]*.11f) + rgb[0]*.3f;
        }

        void sample_sum(float sum[3]) const {
            const auto* rgba = static_cast<const uint8_t*>(pixels);
            for (int j = 0; j < 9; ++j) {
                const size_t y = size_t(2*j+1) * height / 18;
                for (int i = 0; i < 16; ++i) {
                    const size_t x = size_t(2*i+1) * width / 32;
                    // One 32-bit read: the target is uncached video memory.
                    uint32_t word;
                    std::memcpy(&word, rgba + (y*width + x)*4, sizeof word);
                    uint32_t over = 0;
                    if (light) std::memcpy(&over, static_cast<const uint8_t*>(light) + ((y*light_height/height)*light_width + x*light_width/width)*4, sizeof over);
                    const float left = fogged ? float(over >> 24) / 255 : 1;
                    for (int k = 0; k < 3; ++k)
                        sum[k] += xbox_gamma_to_linear_fast(((word >> (8*k)) & 255) / 255.f * left);
                    if (!light) continue;
                    for (int k = 0; k < 3; ++k) {
                        float root = ((over >> (8*k)) & 255) / 255.f;
                        if (light_moved) root = std::max(0.f, (root * 64 - .5f) / 63);
                        sum[k] += root * root;
                    }
                }
            }
        }

        // Every input to these two curves is a byte when the cheap grade
        // is active without fog. Preserve the order of the two additions.
        void direct_sum(float sum[3]) const {
            struct Curves {
                float scene[256], added[256];
                Curves() {
                    for (int i = 0; i < 256; ++i) {
                        scene[i] = xbox_gamma_to_linear_fast(i / 255.f);
                        const float root = std::max(0.f, (i / 255.f * 64 - .5f) / 63);
                        added[i] = root * root;
                    }
                }
            };
            static const Curves curves;
            size_t x[16], lx[16];
            for (int i = 0; i < 16; ++i) {
                x[i] = size_t(2*i+1) * width / 32;
                lx[i] = x[i] * light_width / width;
            }
            for (int j = 0; j < 9; ++j) {
                const size_t y = size_t(2*j+1) * height / 18;
                const auto* row = static_cast<const uint8_t*>(pixels) + y * width * 4;
                const auto* extra = static_cast<const uint8_t*>(light) + y * light_height / height * light_width * 4;
                for (int i = 0; i < 16; ++i) {
                    uint32_t word, over;
                    std::memcpy(&word, row + x[i]*4, sizeof word);
                    std::memcpy(&over, extra + lx[i]*4, sizeof over);
                    for (int k = 0; k < 3; ++k) {
                        sum[k] += curves.scene[(word >> (8*k)) & 255];
                        sum[k] += curves.added[(over >> (8*k)) & 255];
                    }
                }
            }
        }
    };

    // Storage headroom for the effects that read the scene before tone mapping.
    // me_level applies the SM3 saturation independently of this storage range.
    static float range(const MePostSettings& s) {
        float peak = 1;
        for (int k = 0; k < 3; ++k)
            peak = std::max(peak, s.highlights[k] * (1 + s.shadows[k]));
        return peak;
    }
    // Above 0: the scene is stored low enough to hold this much light before the exposure, whatever the exposure is. The
    // glare needs it. The table then follows the exposure in steps.
    float room = 0, peak = 1;
    // The fade of the camera. The PC mixes it between the levels and the display gamma, before anything is cut at white.
    MeCameraFade fade, faded;  // asked for, and in the table

    // When only a volume's slopes and intercepts move, all 4096 inputs
    // to the piecewise curve stay identical. Only the render owner uses this.
    struct Levels {
        std::array<float, 5> key{};
        std::array<float, size> values;
    };

    bool rebuild_me(const MePostSettings& s, float g, Levels* levels = nullptr) {
        if (!(g >= 1 && g <= 4) || !s.valid()) return false;
        const float need = room * camera.exposure();
        // Preserve the scene storage scale during fades. Only the grade sees
        // the exposed scene clipped at white, before the overlay.
        const bool fades = fade.amount > 0;
        const float white = range(s) / std::max(1 - fade.amount, 1 / 16.f);
        const bool fits = !(room > 0) || (need <= peak && peak <= std::max(white, need * 1.12f));
        const bool tints = fade.tints();  // the slow time: into the table as well
        const bool same_fade = fade.amount == faded.amount && (!fades || std::equal(fade.color, fade.color + 3, faded.color)) &&
                               std::equal(fade.scene, fade.scene + 3, faded.scene);
        if (me_curves && gamma == g && built_contrast_ == contrast && fits && same_fade && same_grade(s, cached)) {
            cached.desaturation = s.desaturation;
            return false;
        }
        // All 633 WorldInfos and 168 campaign volumes have zero desaturation.
        // The separable GXM resolve cannot mix channels (see me_grade).
        peak = std::max(white, need * 1.04f);
        // Share the expensive exponent across channels with identical levels.
        const auto same_levels = [&](int k) {
            return s.highlights[k] == s.highlights[0] && s.midtones[k] == s.midtones[0] &&
                   s.shadows[k] == s.shadows[0] && (!fades || fade.color[k] == fade.color[0]) && fade.scene[k] == fade.scene[0];
        };
        const bool shared[] = {false, same_levels(1), same_levels(2)};
        // 012D2A59..012D2BBD: the contrast of the options is added to each slope, before the repair of the curve.
        auto shown = s;
        for (auto& slope : shown.slope)
            for (float& m : slope) m += contrast - 1.f;
        const MePostCurve curve(shown);
        // Says too which channels are cut, at black or at white: a line may not cross the bend there.
        const auto row = [&](unsigned i, float out[3]) {
            unsigned cut = 0;
            const float linear = xbox_gamma_to_linear_fast(float(i) / (size - 1)) * peak;
            float first = 0;
            for (int k = 0; k < 3; ++k) {
                float x = first;
                if (!shared[k]) {
                    x = me_level(s, linear * fade.scene[k], k);
                    if (fades) x = x * (1 - fade.amount) + fade.color[k] * fade.amount;
                    cut |= (x >= 1 ? 1u : x <= .0001f ? 2u : 0u) << (2 * k);
                    x = std::pow(std::clamp(x, .0001f, 1.f), 1.f / g);
                }
                if (k == 0) first = x;
                out[k] = curve.evaluate(x, k);
            }
            return cut;
        };
        const auto store = [&](unsigned i, const float value[3]) {
            for (int k = 0; k < 3; ++k) data[i][k] = half(value[k]);
            data[i][3] = half(1.f);
        };
        // A fade makes a new table in each frame: every entry in the dark, every eighth above it.
        const unsigned fine = fades || tints ? 256 : size;
        float at[3], next[3], mid[3];
        if (levels && !fades && !tints && shared[1] && shared[2]) {
            const std::array<float, 5> key{peak, g, s.highlights[0], s.shadows[0], s.midtones[0]};
            if (levels->key != key) {
                for (unsigned i = 0; i < size; ++i) {
                    const float linear = xbox_gamma_to_linear_fast(float(i) / (size - 1)) * peak;
                    levels->values[i] = std::pow(std::clamp(me_level(s, linear, 0), .0001f, 1.f), 1.f / g);
                }
                levels->key = key;
            }
            for (unsigned i = 0; i < size; ++i) {
                for (int k = 0; k < 3; ++k) at[k] = curve.evaluate(levels->values[i], k);
                store(i, at);
            }
        } else {
            for (unsigned i = 0; i < fine; ++i) row(i, at), store(i, at);
        }
        for (unsigned i = fine, cut = fine < size ? row(fine, at) : 0; i < size; i += 8) {
            const unsigned after = row(std::min(i + 8, size - 1), next);
            const bool line = after == cut && i + 8 < size;
            store(i, at);
            for (unsigned j = 1; j < 8; ++j) {
                if (line) for (int k = 0; k < 3; ++k) mid[k] = at[k] + (next[k] - at[k]) * (float(j) / 8);
                else row(i + j, mid);
                store(i + j, mid);
            }
            std::copy_n(next, 3, at);
            cut = after;
        }
        faded = fade;
        cached = s;
        gamma = g;
        built_contrast_ = contrast;
        me_curves = true;
        return true;
    }
    static bool same_grade(const MePostSettings& a, const MePostSettings& b) {
        // Compare with the last upload, so a series of small changes accumulates.
        auto close = [](float x, float y) { return std::abs(x-y) < 1.f / 8192; };
        for (int k = 0; k < 3; ++k) {
            if (!close(a.highlights[k], b.highlights[k]) || !close(a.midtones[k], b.midtones[k]) ||
                std::abs(a.shadows[k]-b.shadows[k]) > 1.e-7f) return false;
            for (int i = 0; i <= MePost::segments; ++i)
                if (!close(a.slope[i][k], b.slope[i][k]) ||
                    !close(a.intercept[i][k], b.intercept[i][k])) return false;
        }
        return true;
    }
    void build_me(const MePost& post, float g) {
        last_us = 0;
        camera.reset(post);
        rebuild_me(camera.settings(), g);
    }
    void build_me(const MePost& post, float g, float& linear_gain, float& vertex_gain) {
        build_me(post, g);
        linear_gain = camera.exposure() / peak;
        vertex_gain = std::pow(linear_gain, 1.f / 2.2f);
    }
    bool update_me(float x, float y, float z, uint64_t now_us, float g,
                   float& linear_gain, float& vertex_gain, SceneSample frame = {nullptr,0,0}) {
        camera.select_camera(x, y, z);
        return adapt_me(now_us, g, linear_gain, vertex_gain, frame);
    }
    // Render-owner half of update_me. The caller has already selected the volume.
    bool adapt_me(uint64_t now_us, float g,
                  float& linear_gain, float& vertex_gain, SceneSample frame = {nullptr,0,0}, Levels* levels = nullptr, float source_gain = -1) {
        const float dt = last_us && now_us > last_us ? float(now_us-last_us) * 1.e-6f : 0;
        last_us = now_us;
        if (dt > 0) camera.adapt_rgb(dt, frame.average(source_gain < 0 ? linear_gain : source_gain));
        else camera.adapt(dt);
        const bool changed = rebuild_me(camera.settings(), g, levels);
        const float gain = camera.exposure() / peak;
        if (gain != linear_gain) {
            linear_gain = gain;
            vertex_gain = std::pow(gain, 1.f/2.2f);
        }
        return changed;
    }
    bool rebuild(float g, PostVolume next = PostVolume::London) {
        if (!(g>=1.f && g<=4.f) || (!me_curves && gamma==g && volume==next)) return false;
        me_curves = false;
        const auto& s=post_settings(next);
        for(unsigned i=0;i<size;++i) {
            float tone=1.f-std::exp2(-1.7f*xbox_gamma_to_linear_fast(float(i)/(size-1)));
            for(int k=0;k<3;++k) {
                const float level=grade::saturate(tone-s.shadows[k])/s.highlights[k];
                float q=std::pow(std::max(std::fabs(level),1.e-6f),s.midtones[k]);
                if (next==PostVolume::W1Combat)
                    q=std::pow(std::max(grade::saturate(q),1.e-6f),1.f/g);
                data[i][k]=half(q);
            }
            data[i][3]=half(1.f);
        }
        volume=next; gamma=g; return true;
    }
    // The table for a scene of 8 bits that is read pixel by pixel: columns 2k-1 and 2k hold what the big table gives for
    // level k. A bilinear read at k / 255 falls in the middle between the two, so the program need not scale the colour.
    static constexpr unsigned direct_size = 510;
    void direct(Row* out) const {
        for (unsigned j = 0; j < direct_size;) {
            const float x = float((j + 1) / 2) / 255 * (size - 1);
            const unsigned a = unsigned(x), b = std::min(a + 1, size - 1);
            Row row = data[a];
            if (x > a) for (int k = 0; k < 4; ++k) row[k] = half(unhalf(data[a][k]) * (1 - (x - a)) + unhalf(data[b][k]) * (x - a));
            out[j++] = row;
            // Each interior input level supplies both sides of a texel boundary.
            if (j > 1 && j < direct_size) out[j++] = row;
        }
    }
    // One bilinear read as the GPU makes it, with 8 bits between two columns: for the host.
    static float read(const Row* row, unsigned width, float u, int channel) {
        const float x = std::clamp(u * width - .5f, 0.f, width - 1.f);
        const unsigned a = unsigned(x), b = std::min(a + 1, width - 1);
        const float f = std::round((x - a) * 256) / 256;
        return unhalf(row[a][channel]) * (1 - f) + unhalf(row[b][channel]) * f;
    }
    // The last pass without effects, for one level of the scene: the table with the sum in the program, or without it.
    float last_pass(const Row* direct_rows, float stored, int channel) const {
        return direct_rows ? read(direct_rows, direct_size, stored, channel)
                           : read(data.data(), size, stored * (4095.f / 4096) + .5f / 4096, channel);
    }
    void apply(const float in[3],float out[3]) const {
        float q[3];
        for(int k=0;k<3;++k) {
            float x=grade::saturate(in[k])*(size-1);unsigned a=unsigned(x),b=std::min(a+1,size-1);float f=x-a;
            q[k]=unhalf(data[a][k])*(1-f)+unhalf(data[b][k])*f;
        }
        if (me_curves && cached.desaturation > 0) {
            float linear[3];
            for (int k = 0; k < 3; ++k)
                linear[k] = xbox_gamma_to_linear_fast(in[k]) * peak;
            me_grade(cached, linear, out, gamma);
            return;
        }
        if (me_curves || volume==PostVolume::W1Combat) {
            std::copy_n(q,3,out);
            return;
        }
        float gray=(q[0]*.3f+q[1]*.59f+q[2]*.11f)*.35f;
        for(int k=0;k<3;++k) out[k]=std::pow(std::max(grade::saturate(gray+q[k]*.65f),1.e-6f),1.f/gamma);
    }

private:
    float built_contrast_ = 1.f;
};
}}
