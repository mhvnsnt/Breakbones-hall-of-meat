// The picture of the sign while the game saves, against the expressions of its material worked out for each pixel.
// The three pictures here are drawn by the test with the sizes of the ones of the game: none of its data is in here.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "core/ui/save_sign.h"
#include "test.h"

using namespace amr::ui;

namespace {
constexpr int kSize = 192;  // pixels a side; the sign itself is about 38 of the console
float one(float v) { return std::clamp(v, 0.f, 1.f); }
float from_middle(float u, float v) { return std::hypot(u - .5f, v - .5f) * 128.f; }
float ring(float u, float v) {
    const float r = from_middle(u, v);
    return std::min(one((r - 34.f) / 1.8f), one((57.6f - r) / 2.f));
}
float disc(float u, float v) { return one(43.f - from_middle(u, v)); }
float arrow(float u, float v) {  // wide above, a point below; the picture repeats
    const float x = std::abs((u - std::floor(u)) * 128.f - 64.f), y = (v - std::floor(v)) * 128.f;
    return y < 51.f || y > 97.f ? 0.f : one((97.f - y) * .65f - x + .5f);
}
struct Colour { float light[3], left; };  // what is added, and the part of the ground that stays
Colour over(Colour under, const float* rgb, float a) {
    for (int i = 0; i < 3; ++i) under.light[i] = under.light[i] * (1.f - a) + rgb[i] * a;
    under.left *= 1.f - a;
    return under;
}
const float kWhite[3] = {1, 1, 1}, kBlue[3] = {0, .31f, .51f};

// `soft`: on a soft edge of the white or of the shadow. There the material mixes the two colours first and the opacity after, the pieces
// the other way round, so only the opacity is compared.
Colour expressions(float x, float y, float seconds, bool& soft) {
    const float u = x * 1.05f, v = y * 1.05f, su = u - .04f, sv = v - .04f;
    const float face = arrow(u, v - seconds) * disc(one(u), one(v)) + ring(one(u), one(v));
    const float under = one(arrow(su, sv - seconds) * disc(one(su), one(sv)) + ring(one(su), one(sv))), shadow = (1.f - face) * under;
    soft = (face > .01f && face < .99f) || (under > .01f && under < .99f);
    float rgb[3];
    for (int i = 0; i < 3; ++i) rgb[i] = one(1.f + (kBlue[i] - 1.f) * shadow);
    return over({{0, 0, 0}, 1}, rgb, one(face + .5f * shadow));
}
Colour pieces(const std::vector<SignPiece>& all, float x, float y) {
    Colour c{{0, 0, 0}, 1};
    for (const auto& p : all) {
        if (x < p.x0 || x >= p.x1 || y < p.y0 || y >= p.y1) continue;
        const float u = p.u0 + (p.u1 - p.u0) * (x - p.x0) / (p.x1 - p.x0), v = p.v0 + (p.v1 - p.v0) * (y - p.y0) / (p.y1 - p.y0);
        c = over(c, p.shadow ? kBlue : kWhite, (p.arrow ? arrow(u, v) : ring(u, v)) * (p.shadow ? .5f : 1.f));
    }
    return c;
}
}  // namespace

TEST(the_sign_of_a_save_is_the_picture_of_its_material) {
    std::vector<SignPiece> all;
    size_t most = 0;
    for (const float seconds : {0.f, .1f, .25f, .4f, .5f, .55f, .7f, .85f, .97f, 1234.3f}) {
        all.clear();
        save_sign(seconds, all);
        most = std::max(most, all.size());
        double sum = 0;
        int far_off = 0, edge = 0;
        for (int py = 0; py < kSize; ++py)
            for (int px = 0; px < kSize; ++px) {
                const float x = (float(px) + .5f) / kSize, y = (float(py) + .5f) / kSize;
                bool soft = false;
                const auto a = expressions(x, y, seconds, soft), b = pieces(all, x, y);
                float worst = std::abs(a.left - b.left);
                for (int i = 0; i < 3 && !soft; ++i) worst = std::max(worst, std::abs(a.light[i] - b.light[i]));
                sum += worst;
                far_off += worst > .1f;
                edge += soft;
            }
        std::printf("save sign %.2f s: %zu pieces, mean difference %.5f, %d of %d pixels over .1, %d on a soft edge\n", seconds, all.size(),
                    sum / (kSize * kSize), far_off, kSize * kSize, edge);
        CHECK(sum / (kSize * kSize) < .0006);
        CHECK(far_off < 50);
        for (const auto& p : all)
            CHECK(p.u0 >= 0 && p.v0 >= -.0001f && p.u1 <= 1 && p.v1 <= 1.0001f && p.x0 >= 0 && p.y0 >= 0 && p.x1 <= 1 && p.y1 <= 1);
    }
    CHECK(most <= 6);
}
