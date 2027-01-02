// What a hit does to the finished scene: the blur of the lens, then the full-screen materials of the wound, the blow, the
// fall and the flash. The PC draws these after the grade, on the colours of the screen. Each of them only takes a part of a
// pixel away, a part that changes slowly over the screen: a coarse grid of vertices holds it, and the last pass multiplies
// what comes out of the colour table by it. Only the taser moves the picture and adds light: taser_picture.h. No GXM here:
// the host tools use the same numbers.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/me_fade.h"
#include "vita/taser_picture.h"

namespace amr { namespace vita {
// The materials of Startup_INT, M_FX_FullScreenFX_*, on the colours of the screen, after the grade. u and v go from 0 at
// the top left to 1.
struct HitMaterials {
    static constexpr float pivot = .05f;  // the grey that the contrast of a wound does not move
    // Health: how much of the picture is left toward its border, 1 in the middle.
    static float clear(float health, float u, float v) {
        const float x = 1.4f * u - .7f, y = 1.4f * v - .7f;
        return std::pow(std::max(0.f, 1 - (x * x + y * y)), std::clamp((1 - health) * 1.5f, 0.f, 5.f));
    }
    static float contrast(float health) { return 1 + (1 - health) * .25f; }
    static float grey(float health) { return std::clamp(1 - health, 0.f, .85f); }

    // The part of the colour that stays, for each channel. The square of the scene in the dark border of a light wound is
    // left out: at most .02 of the colour.
    struct Once {  // the same for the whole screen
        float across, down, side, dark;
        explicit Once(const MeHitPicture& hit) : across(.5f * std::sin(6.28318531f * hit.melee_side) + .5f),
            down(.5f * std::cos(6.28318531f * hit.melee_side) - .5f), side(std::clamp(3 * hit.melee, 0.f, .95f)),
            dark(.2f + .8f * hit.fall * std::sqrt(hit.fall)) {}
    };
    static void left(const MeHitPicture& hit, float u, float v, float out[3]) {
        left(hit, Once(hit), u, v, clear(hit.health, u, v), out);
    }
    static void left(const MeHitPicture& hit, const Once& once, float u, float v, float all, float out[3]) {
        out[0] = out[1] = out[2] = 1;
        if (hit.health < 1) {
            const float red = hit.beat * (1 - all);
            for (int k = 0; k < 3; ++k) out[k] = all;
            if (hit.health <= .4f) out[0] += (1 - all) * red * red;
        }
        if (hit.melee > 0) {
            const float x = .5f * (.9f * u - once.across), y = .5f * (.9f * v + once.down);
            const float t = (1 - std::sqrt(x * x + y * y)) * once.side, stays = 1 - t * std::sqrt(t);
            out[1] *= stays, out[2] *= stays;
        }
        if (hit.fall > 0) {
            const float k = std::clamp(5 * hit.fall, 0.f, 1.f);
            const float up = once.dark + .6f * v;
            const float other = std::max(0.f, 1 - k + .3f * k * (1 - 5 * std::clamp(k * up * up, 0.f, 1.f)));
            out[0] *= 1 - .7f * k, out[1] *= other, out[2] *= other;
        }
    }
    static float flash(float amount) { return (1 + amount) * (99 * amount + 1); }

    // One pixel as the PC draws it, for the host. The lens and the taser are not in it.
    static void apply(const MeHitPicture& hit, float u, float v, float rgb[3]) {
        if (hit.health < 1) {
            const float all = clear(hit.health, u, v), much = contrast(hit.health), pale = grey(hit.health);
            float x[3], border[3];
            for (int k = 0; k < 3; ++k) {
                x[k] = (rgb[k] - pivot) * much + pivot;
                border[k] = hit.health > .4f ? .15f * rgb[k] : k ? 0 : hit.beat * (1 - all);
            }
            const float light = x[0] * .3f + x[1] * .59f + x[2] * .11f;
            for (int k = 0; k < 3; ++k)
                rgb[k] = std::clamp((border[k] * border[k] * (1 - all) + all) * (x[k] + (light - x[k]) * pale), 0.f, 35.f);
        }
        MeHitPicture other = hit;
        other.health = 1;
        float part[3];
        left(other, u, v, part);
        for (int k = 0; k < 3; ++k) {
            rgb[k] *= part[k];
            if (hit.fall > 0) rgb[k] = std::min(rgb[k], 1.f);
            if (hit.flash > 0) rgb[k] = std::min(rgb[k] * flash(hit.flash), 1.f);
        }
    }
};

// The screen as a grid. A corner holds what stays of the colour.
struct HitGrid {
    static constexpr int columns = 32, rows = 16, points = (columns + 1) * (rows + 1), corners = columns * rows * 6;
    struct Vertex { float x, y; uint8_t part[4]; };

    static void indices(uint16_t* out) {
        for (int y = 0; y < rows; ++y) for (int x = 0; x < columns; ++x) {
            const int a = y * (columns + 1) + x, b = a + columns + 1;
            for (int i : {a, b, b + 1, a, b + 1, a + 1}) *out++ = uint16_t(i);
        }
    }
    static void fill(const MeHitPicture& hit, Vertex* out, const TaserPicture* taser = nullptr) {
        static_assert(TaserPicture::columns == columns && TaserPicture::rows == rows, "one light for each corner");
        const HitMaterials::Once once(hit);
        const TaserTerms moves = taser ? TaserTerms(hit, *taser) : TaserTerms();
        // The border of a wound is the same in the four quarters of the screen.
        float clear[rows / 2 + 1][columns / 2 + 1];
        for (int y = 0; y <= rows / 2; ++y) for (int x = 0; x <= columns / 2; ++x)
            clear[y][x] = hit.health < 1 ? HitMaterials::clear(hit.health, float(x) / columns, float(y) / rows) : 1;
        for (int y = 0; y <= rows; ++y) for (int x = 0; x <= columns; ++x) {
            const float u = float(x) / columns, v = float(y) / rows;
            float part[3];
            float all = clear[std::min(y, rows - y)][std::min(x, columns - x)];
            // The border of a wound is under the taser: it moves with the picture.
            if (taser && hit.health < 1) all = HitMaterials::clear(hit.health, u - u * moves.cloud(*taser, 0, u, v) * moves.mix[0],
                                                                   v - v * moves.cloud(*taser, 1, u, v) * moves.mix[0]);
            HitMaterials::left(hit, once, u, v, all, part);
            Vertex to{u * 2 - 1, 1 - v * 2, {}};
            for (int k = 0; k < 3; ++k) to.part[k] = uint8_t(std::min(1.f, part[k]) * 255 + .5f);
            to.part[3] = taser ? taser->round[size_t(y) * (columns + 1) + x] : 0;
            *out++ = to;
        }
    }
};

// What the last pass does to a colour that comes out of the table, before the part of the grid: scale and offset of each
// channel, and what the grey of the picture adds to all three.
struct HitMix {
    float mix[2], grey[3];

    explicit HitMix(const MeHitPicture& hit) {
        const float much = hit.health < 1 ? HitMaterials::contrast(hit.health) : 1;
        const float pale = hit.health < 1 ? HitMaterials::grey(hit.health) : 0;
        const float gain = hit.flash > 0 ? HitMaterials::flash(hit.flash) : 1;
        mix[0] = much * (1 - pale) * gain;
        mix[1] = HitMaterials::pivot * (1 - much) * gain;
        const float weight[3] = {.3f, .59f, .11f};
        for (int k = 0; k < 3; ++k) grey[k] = weight[k] * much * pale * gain;
    }
};

// The lens: DOFAndBloomEffect of FX_PostProcess. What is far from the distance of the focus gets blurred, with the blur of
// the glare (GlareTerms). A small picture holds the blurred scene times its share, and the share.
struct LensTerms {
    static constexpr float sharp = 400, power = 2;  // FocusInnerRadius and FalloffExponent of the class DOFEffect
    float depth[4]{};   // far / (far - near), the same times near, the focus, one over the range that stays sharp
    float amount[4]{};  // one pixel of the scene, the most of the blur before and behind the focus

    LensTerms() = default;
    LensTerms(const MeHitPicture& hit, float znear, float zfar, int width = 960, int height = 544) {
        depth[0] = zfar / (zfar - znear), depth[1] = depth[0] * znear;
        depth[2] = hit.focus, depth[3] = 1 / sharp;
        amount[0] = 1.f / width, amount[1] = 1.f / height;
        amount[2] = hit.near_blur, amount[3] = hit.blur;
    }
    static float share(const MeHitPicture& hit, float along) {
        const float off = std::min(1.f, std::fabs(along - hit.focus) / sharp);
        return std::min(along > hit.focus ? hit.blur : hit.near_blur, off * off);
    }
};

}}  // namespace amr::vita
