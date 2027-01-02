// The scene grade the level ships, checked against the values read from the
// cooked packages (src/core/post_grade.h) and against the expansion the
// fragment programs use.
#include "core/post_grade.h"

#include "test.h"

using namespace amr::grade;

namespace {

// The fragment programs carry the expanded form:
//   gain = 1 + l*A + l^2*B,  A = 2*(MT-1), B = 1 - 2*MT + HL
// with the shadow vector added at the (1-l)^2 weight. This is the same
// function as apply(), and the tests below require them to agree.
void apply_expanded(const SceneGrade& g, const float in[3], float out[3]) {
    const float l = in[0] * 0.2126f + in[1] * 0.7152f + in[2] * 0.0722f;
    const float l2 = l * l;
    float c[3];
    for (int i = 0; i < 3; ++i) {
        const float a_coef = 2.0f * (g.midtones[i] - 1.0f);
        const float b_coef = 1.0f - 2.0f * g.midtones[i] + g.highlights[i];
        const float gain = 1.0f + l * a_coef + l2 * b_coef;
        c[i] = in[i] * gain + (1.0f - l) * (1.0f - l) * g.shadows[i];
    }
    const float n = c[0] * 0.2126f + c[1] * 0.7152f + c[2] * 0.0722f;
    for (int i = 0; i < 3; ++i)
        out[i] = saturate(c[i] * (1.0f - g.desaturation) + n * g.desaturation);
}

bool close(float a, float b, float eps) { return (a - b) <= eps && (b - a) <= eps; }

}  // namespace

TEST(post_grade_chapter1_constants) {
    const SceneGrade& g = chapter1_l1();
    CHECK(close(g.desaturation, 0.35f, 1e-6f));
    CHECK(close(g.midtones[0], 1.25f, 1e-6f));
    CHECK(close(g.midtones[1], 1.25f, 1e-6f));
    CHECK(close(g.midtones[2], 1.15f, 1e-6f));
    CHECK(close(g.highlights[0], 0.5f, 1e-6f));
    CHECK(close(g.highlights[1], 0.5f, 1e-6f));
    CHECK(close(g.highlights[2], 1.0f, 1e-6f));
    CHECK(close(g.shadows[0], 0.0015f, 1e-8f));
    CHECK(close(g.shadows[1], 0.0005f, 1e-8f));
    CHECK(close(g.shadows[2], -0.00005f, 1e-8f));
    CHECK(close(g.interpolation, 1.5f, 1e-6f));
}

TEST(post_grade_expansion_matches) {
    const SceneGrade& g = chapter1_l1();
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const float in[3] = {float(r) / 7.0f, float(c) / 7.0f, float((r + c) % 8) / 7.0f};
            float a[3], b[3];
            apply(g, in, a);
            apply_expanded(g, in, b);
            for (int k = 0; k < 3; ++k) CHECK(close(a[k], b[k], 2e-6f));
        }
    }
}

TEST(post_grade_neutral_is_identity) {
    SceneGrade neutral;
    for (int i = 0; i < 6; ++i) {
        const float in[3] = {0.05f + i * 0.18f, 0.9f - i * 0.15f, i * 0.16f};
        float out[3];
        apply(neutral, in, out);
        for (int k = 0; k < 3; ++k) CHECK(close(out[k], in[k], 1e-6f));
    }
}

TEST(post_grade_darkens_highlights_and_desaturates) {
    const SceneGrade& g = chapter1_l1();
    // A bright warm highlight: stable by construction when the grade is off.
    const float white[3] = {1.0f, 1.0f, 1.0f};
    float out[3];
    apply(g, white, out);
    // gain at l=1 is the highlight vector (0.5, 0.5, 1.0): red and green are
    // halved, blue is kept, so a white highlight turns blue. The 0.35
    // desaturation then pulls every channel toward the mean of (0.5,0.5,1.0).
    const float n = 0.5f * 0.2126f + 0.5f * 0.7152f + 1.0f * 0.0722f;
    CHECK(close(out[0], 0.5f * 0.65f + n * 0.35f, 1e-5f));
    CHECK(close(out[1], 0.5f * 0.65f + n * 0.35f, 1e-5f));
    CHECK(close(out[2], 1.0f * 0.65f + n * 0.35f, 1e-5f));
    CHECK(out[2] > out[0] + 0.2f);
    // A warm midtone loses saturation (its channels move toward their mean).
    const float warm[3] = {0.5f, 0.35f, 0.2f};
    float mid[3];
    apply(g, warm, mid);
    const float spread_in = warm[0] - warm[2];
    const float spread_out = mid[0] - mid[2];
    CHECK(spread_out < spread_in);
    CHECK(spread_out > 0.0f);
    // Black stays black: the shadow offset is below one code.
    const float black[3] = {0.0f, 0.0f, 0.0f};
    apply(g, black, out);
    CHECK(out[0] < 0.01f && out[1] < 0.01f && out[2] < 0.01f);
}

TEST(post_grade_volume_contains_route) {
    const Box& b = chapter1_l1_volume();
    // The checkpoint pawn, the route's extremes and the four BK cameras.
    const float inside[][3] = {
        {35915.65f, 1735.99f, 116783.0f}, {34856.17f, 2144.45f, 116783.0f},
        {34997.95f, 1454.26f, 116783.0f}, {34870.0f, 2150.0f, 116880.0f},
        {35406.0f, 1700.0f, 116860.0f},   {35250.0f, 2000.0f, 116830.0f},
        {34872.0f, 1900.0f, 116800.0f},
    };
    for (const auto& p : inside) CHECK(box_contains(b, p));
    // A hall camera outside the orphanage interior box.
    const float outside[3] = {40000.0f, 1735.99f, 116783.0f};
    CHECK(!box_contains(b, outside));
}

TEST(post_grade_interpolation) {
    SceneGrade a;
    a.desaturation = 0.0f;
    SceneGrade b = chapter1_l1();
    // At t=0 the previous settings stand, at t=1 the new volume's.
    const SceneGrade start = blend(a, b, 0.0f);
    const SceneGrade end = blend(a, b, 1.0f);
    CHECK(close(start.desaturation, 0.0f, 1e-6f));
    CHECK(close(end.desaturation, 0.35f, 1e-6f));
    // Half way through the 1.5 s interpolation the grade is half applied.
    const SceneGrade half = blend(a, b, 0.5f);
    CHECK(close(half.desaturation, 0.175f, 1e-6f));
    CHECK(close(half.midtones[0], 1.125f, 1e-6f));
    CHECK(close(half.highlights[2], 1.0f, 1e-6f));
    CHECK(close(half.interpolation, 1.5f, 1e-6f));
}

// A nonlinear grade cannot commute with even ordinary source-alpha blending.
// This guards the fidelity limitation of the opt-in full-screen experiment.
TEST(post_grade_does_not_commute_with_translucency) {
    const float black[3]={0,0,0}, white[3]={1,1,1}, middle[3]={.5f,.5f,.5f};
    float a[3],b[3],post[3];
    apply_chapter1_l1(black,a); apply_chapter1_l1(white,b);
    apply_chapter1_l1(middle,post);
    CHECK(std::fabs(post[0]-(a[0]+b[0])*.5f)>2.f/255.f);
    CHECK(std::fabs(post[1]-(a[1]+b[1])*.5f)>2.f/255.f);
}

// CX: independent scalar anchors for the recovered PC resolve. Legacy
// fragment modes above deliberately retain the old model for comparisons.
#include "vita/pc_post_math.h"
TEST(pc_post_resolve_stage_order_and_profile_gamma) {
    const float encoded[3] = {.5f,.5f,.5f};
    float nominal[3], profile[3];
    amr::vita::pc_post(encoded, nominal, 2.2f);
    amr::vita::pc_post(encoded, profile, 3.2752f);
    // Numeric fixture evaluated from the SM3 instructions, not the helper.
    const float expected[3] = {0.673233804f, 0.674234951f, 0.557123619f};
    for (int k=0;k<3;++k) {
        CHECK(close(nominal[k],expected[k],2.e-6f));
        CHECK(close(profile[k],std::pow(nominal[k],2.2f/3.2752f),2.e-6f));
        CHECK(profile[k]>nominal[k]);
    }
    const float black[3]={0,0,0};
    amr::vita::pc_post(black,nominal);
    for(float x:nominal) CHECK(std::isfinite(x) && x>=0 && x<.01f);
}

#include "vita/post_lut.h"
TEST(post_lut_matches_pc_and_rebuilds_gamma) {
    amr::vita::PostLut lut;
    for(float gamma : {1.f,2.2f,3.2752f,4.f}) {
        CHECK(lut.rebuild(gamma)); CHECK(!lut.rebuild(gamma));
        for(int i=0;i<4096;++i) {
            float c[3]={i/4095.f, ((i*17)%4096)/4095.f,((i*137)%4096)/4095.f},a[3],b[3];
            amr::vita::pc_post(c,a,gamma);lut.apply(c,b);
            for(int k=0;k<3;++k) CHECK(std::fabs(a[k]-b[k])*255.f < .15f);
        }
    }
    CHECK(!lut.rebuild(0.f)); CHECK(lut.gamma==4.f);
}

TEST(post_w1_combat_resolves_its_own_volume_and_lut) {
    using namespace amr::vita;
    constexpr auto w1 = PostVolume::W1Combat;
    CHECK(post_volume_for_scene("ux0:data/amr-ps3/W1Combat.vsc") == w1);
    CHECK(post_volume_for_scene("ux0:data/amr/W1Combat.vsc") == w1);
    CHECK(post_volume_for_scene("W1Combat.vsc") == w1);
    CHECK(post_volume_for_scene("ux0:data/amr/Chapter1_L1.vsc") == PostVolume::London);
    CHECK(post_volume_for_scene("OtherW1Combat.vsc") == PostVolume::London);
    CHECK(post_volume_for_scene("W1Combat.vsc.vsl") == PostVolume::London);
    CHECK_NEAR(post_settings(w1).desaturation, 0.f, 1.e-6f);
    CHECK_NEAR(post_settings(w1).highlights[2], .6f, 1.e-6f);
    PostLut lut;
    CHECK(lut.rebuild(2.2f));
    for (float gamma : {2.2f, 1.f, 3.2752f, 4.f}) {
        CHECK(lut.rebuild(gamma, w1));
        CHECK(!lut.rebuild(gamma, w1));
        for (int i=0; i<4096; ++i) {
            float c[3]={i/4095.f, ((i*17)%4096)/4095.f, ((i*137)%4096)/4095.f};
            float ref[3], actual[3];
            pc_post(c, ref, gamma, w1);
            lut.apply(c, actual);
            for (int k=0; k<3; ++k)
                CHECK(std::fabs(ref[k]-actual[k])*255.f < .07f);
        }
    }
    CHECK(lut.rebuild(4.f, PostVolume::London));
}
