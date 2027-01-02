#include <fstream>
#include <iterator>
#include <cstdlib>
#include <limits>
#include <random>
#include "test.h"
#include "temp_dir.h"
#include "core/gxm_swizzle.h"
#include "core/vfs.h"
#include "core/me_exposure.h"
#include "core/me_sp01.h"
#include "core/mesh.h"
#include "vita/added_light.h"
#include "vita/fall_picture.h"
#include "vita/hit_picture.h"
#include "vita/camera.h"
#include "vita/decal.h"
#include "vita/gpu_small.h"
#include "vita/post_lut.h"
#include "vita/post_slots.h"
#include "vita/speed_mesh.h"
#include "../../tools/me_lightmaps.h"
#include "../../tools/me_mover_light.h"

namespace {
using namespace amr;
using namespace amr::vita;

MePost edge() {
    MePost p;
    for (auto& row : p.slope) std::fill_n(row,3,1.f);
    p.low = .5f;
    p.high = 1.5f;
    p.speed_up = 8;
    p.speed_down = 6;
    return p;
}

// The white door before the lift of Flight: one light per side, on a channel of its own.
TEST(me_transfer_moving_door_is_lit_by_its_own_channel) {
    using me::PlacedLight;
    PlacedLight front, back, room, sky;
    front.origin = {0, 100, 0}; front.radius = 200; front.falloff = 2; front.color = {2, 1, 0};
    front.composite = 32; front.shadows = true;
    back = front; back.origin = {0, -100, 0}; back.color = {.5f, .5f, .5f};
    room = front; room.composite = 8;
    const me::LitActor door{32, true, {0, 0, 0}};
    auto open = [](const PlacedLight&, const Vec3&) { return true; };
    auto shut = [](const PlacedLight&, const Vec3&) { return false; };
    // Half way: (1 - .25)^2.
    auto lit = me::mover_light({front, back, room}, door, {40, 0, 0}, {0, 1, 0}, open);
    CHECK_NEAR(lit[0], 2 * .5625, 1e-5);
    CHECK_NEAR(lit[1], .5625, 1e-5);
    lit = me::mover_light({front, back, room}, door, {40, 0, 0}, {0, -1, 0}, open);
    CHECK_NEAR(lit[2], .5 * .5625, 1e-5);
    CHECK_EQ(me::mover_light({front}, door, {}, {0, 1, 0}, shut)[0], 0.f);
    // Without a light environment the direct channels count, and each point has its own distance.
    front.channels = 64;
    const me::LitActor plain{64, false, {0, 0, 0}};
    CHECK_NEAR(me::mover_light({front}, plain, {0, 50, 0}, {0, 1, 0}, open)[1], .87890625, 1e-5);
    // The lamp of a lift hangs in the middle of the cabin and lights the walls all round it.
    PlacedLight lamp = front;
    lamp.origin = {0, 0, 0}; lamp.channels = lamp.composite = 32; lamp.shadows = false; lamp.movable = true;
    for (const float side : {-1.f, 1.f})
        CHECK_NEAR(me::mover_light({lamp}, door, {0, side*100, 0}, {0, -side, 0}, open)[1], .5625, 1e-5);
    lamp.channels = 8;
    CHECK_EQ(me::mover_light({lamp}, door, {0, 100, 0}, {0, -1, 0}, open)[1], 0.f);
    sky.kind = PlacedLight::Kind::Sky; sky.composite = 32; sky.color = {.4f, .4f, .4f}; sky.lower = {.2f, 0, 0};
    CHECK_NEAR(me::mover_light({sky}, door, {}, {1, 0, 0}, shut)[0], .3, 1e-6);
    // A light environment can glow by itself, the same on every side, with no lamp at all.
    const me::LitActor glowing{32, true, {0, 0, 0}, {.8f, .7f, .4f}};
    CHECK_NEAR(me::mover_light({}, glowing, {}, {0, 0, -1}, shut)[0], .8, 1e-6);
    CHECK_NEAR(me::mover_light({sky}, glowing, {}, {1, 0, 0}, shut)[0], 1.1, 1e-6);
    // A cheap environment keeps only the mean of its light, and gives it out like a sky.
    me::LitActor cheap = glowing;
    cheap.mean = true;
    CHECK_NEAR(me::mover_light({sky}, cheap, {}, {0, 0, 1}, shut)[0], .8 + (.4 + .2)/2, 1e-6);
    CHECK_NEAR(me::mover_light({sky}, cheap, {}, {1, 0, 0}, shut)[0], (.8 + (.4 + .2)/2)/2, 1e-6);
    CHECK_NEAR(me::mover_light({sky}, cheap, {}, {0, 0, -1}, shut)[0], 0, 1e-6);
    // A quarter of a lamp is its mean over all directions. The side that it comes from no longer counts.
    CHECK_NEAR(me::mover_light({front}, cheap, {}, {0, 0, 1}, open)[0], .8 + 2*.5625/4, 1e-6);
    CHECK(me::crosses({0, 0, -1}, {0, 0, 1}, {-1, -1, 0}, {1, -1, 0}, {0, 1, 0}));
    CHECK(!me::crosses({0, 0, -1}, {0, 0, -.5f}, {-1, -1, 0}, {1, -1, 0}, {0, 1, 0}));
    CHECK(!me::crosses({3, 0, -1}, {3, 0, 1}, {-1, -1, 0}, {1, -1, 0}, {0, 1, 0}));
}

// The outer walls and roofs of the Flight plaza got no light when the level was built.
TEST(me_transfer_surface_without_light_is_black) {
    const auto dark = me::black_light(2);
    vita::SceneVertex v;
    v.nx = v.ny = v.nz = 255;
    me::vertex_light(v, dark, 1);
    uint16_t light[4];
    std::memcpy(light, reinterpret_cast<const uint8_t*>(&v) + 16, sizeof light);
    for (int c = 0; c < 3; ++c) CHECK_EQ(light[c], 0);
    CHECK_EQ(light[3], float_to_half(1.f));
}

TEST(me_transfer_exposure_feedback_matches_pc_square_root_domain) {
    auto p = edge();
    MePostVolumeEvaluator camera;
    camera.reset(p);
    camera.update(nullptr, 0, 1, NAN);
    CHECK_EQ(camera.exposure(), 1);
    camera.update(nullptr, 0, .1f, 4.f);
    CHECK_NEAR(camera.exposure(), .925f * .925f, 1.e-6f);
    camera.reset(p);
    camera.update(nullptr, 0, .1f, 0.f);
    CHECK_NEAR(camera.exposure(), 1.0625f * 1.0625f, 1.e-6f);
    for (int i = 0; i < 1000; ++i) camera.update(nullptr, 0, .1f, 0.f);
    CHECK(camera.exposure() > 2.2f && camera.exposure() <= 2.25f);

    // Escape_p #3499 constrains the same target to [0.95,1].
    p.low = .95f;
    p.high = 1;
    camera.reset(p);
    camera.update(nullptr, 0, .1f, 0.f);
    CHECK_EQ(camera.exposure(), 1);
    camera.update(nullptr, 0, .1f, 50000.f);
    CHECK_NEAR(camera.exposure(), .99925f * .99925f, 1.e-6f);
}

TEST(me_transfer_exposure_bounds_the_roots_before_the_step) {
    auto p = edge();
    p.low = .5f;
    p.high = 2.f;
    const float previous = .25f / 64;
    // At a long frame boundary the signed squared step can exceed the
    // root interval. The next frame clamps that feedback on input.
    CHECK_EQ(me_exposure_texel(p, {0,0,0}, previous, 1), 2.75f * 2.75f / 64);
    CHECK_EQ(me_exposure_texel(p, {1,1,1}, 4.f / 64, 1), .25f * .25f / 64);
    CHECK_EQ(me_exposure_texel(p, {NAN,1,2}, 1.f / 64, 1), 1.f / 64);
    MePostVolumeEvaluator at;
    at.reset(p);
    at.adapt_rgb(1, {1,1,1});
    CHECK_EQ(at.exposure(), .75f * .75f);
    at.adapt_rgb(1, {0,0,0});
    CHECK_EQ(at.exposure(), 2.3125f * 2.3125f);
}

TEST(me_transfer_priority_first_tie_temporal_entry_exit_and_reversal) {
    auto p = edge();
    p.slope[0][0] = .35555598f;
    auto room = p;
    room.low = .8f;
    room.high = 1.65f;
    room.highlights[2] = .85f;
    room.slope[0][0] = 1;
    auto other = p;
    other.low = .6f;
    MePostVolume v[] = {{&other,0,true,true}, {&room,1,true,true},
                        {&other,1,true,true}, {&other,2,false,true}};
    MePostVolumeEvaluator camera;
    for (int hz : {30,60}) {
        camera.reset(p);
        const float dt = 1.f/hz;
        v[1].inside = true;
        for (int i = 0; i <= hz; ++i) {
            camera.update(v,4,dt);
            const float t = dt + (1-dt)*i/hz;
            CHECK_NEAR(camera.settings().low, .5f + .3f*t, .00001f);
            CHECK_NEAR(camera.settings().highlights[2], 1-.15f*t, .00001f);
            CHECK_NEAR(camera.settings().slope[0][0], .35555598f + .64444402f*t, .00001f);
        }
        v[1].inside = false;
        camera.update(v,4,0);
        CHECK_NEAR(camera.settings().low, .8f, .00001f);
        camera.update(v,4,.25f);
        CHECK_NEAR(camera.settings().low, .75f, .00001f);
        camera.update(nullptr,0,.1f);
        CHECK_NEAR(camera.settings().low, .725f, .00001f);
        camera.update(nullptr,0,1.3f);
        CHECK_EQ(camera.settings().low, p.low);
    }
}

TEST(me_transfer_invalid_volume_and_samples_fall_back) {
    auto p = edge();
    auto invalid = p;
    invalid.low = .85f;
    invalid.slope[5][2] = NAN;
    MePostVolume volumes[] = {{&invalid,1,true,true},{&p,NAN,true,true},{nullptr,2,true,true}};
    MePostVolumeEvaluator camera;
    camera.reset(p);
    camera.update(volumes,3,2,INFINITY);
    CHECK_EQ(camera.settings().low, .5f);
    CHECK_EQ(camera.exposure(), 1);
    invalid = p;
    invalid.highlights[1] = 0;
    CHECK(!invalid.valid());
    // A real reversed range in Subway_MoPu #7099 always resolves to high.
    invalid = p;
    invalid.low = 1;
    invalid.high = .7f;
    camera.update(volumes,3,2,0);
    CHECK_NEAR(camera.exposure(),.49f,.00001f);
    invalid = p;
    invalid.low = -1;
    camera.reset(invalid);
    camera.update(nullptr,0,NAN);
    CHECK(camera.settings().valid());
    CHECK_EQ(camera.exposure(), 1);
}

TEST(me_transfer_sm3_exposed_scene_clips_before_levels) {
    auto p = edge();
    std::mt19937 rand(0x6a061c8);
    std::uniform_real_distribution<float> input(-.25f, 4.f), high(.25f, 3.f), shadow(-.1f, .4f);
    for (int i = 0; i < 4096; ++i) {
        float linear[3], out[3];
        for (int k = 0; k < 3; ++k) {
            linear[k] = input(rand);
            p.highlights[k] = high(rand);
            p.midtones[k] = high(rand);
            p.shadows[k] = shadow(rand);
        }
        me_grade(p, linear, out, 2.f);
        for (int k = 0; k < 3; ++k) {
            const double mad = std::clamp(double(linear[k]), 0., 1.) / p.highlights[k] - p.shadows[k];
            const double q = std::pow(std::max(.0001, std::abs(mad)), p.midtones[k]);
            CHECK_NEAR(out[k], std::sqrt(std::clamp(q, .0001, 1.)), 2.e-5);
        }
    }
}

TEST(me_transfer_grade_order_primary_ramps_headroom_and_cache) {
    PostLut lut;
    static_assert(sizeof(lut.data) == 32768);
    auto p = edge();
    lut.build_me(p,2.2f);
    CHECK(!lut.rebuild_me(p,2.2f));
    p.low = .95f;
    p.high = 1;
    CHECK(!lut.rebuild_me(p,2.2f));
    for (int i = 0; i <= 255; ++i) {
        const float encoded = i/255.f;
        const float in[3] = {encoded,encoded,encoded};
        float out[3];
        lut.apply(in,out);
        CHECK_EQ(out[0],out[1]);
        CHECK_EQ(out[1],out[2]);
        CHECK_NEAR(out[0],std::pow(std::max(.0001f,xbox_gamma_to_linear_fast(encoded)),1/2.2f),.001f);
    }
    for (int k = 0; k < 3; ++k) {
        float in[3]{}, out[3];
        in[k] = 1;
        lut.apply(in,out);
        CHECK_EQ(out[k],1);
        CHECK(out[(k+1)%3] < .02f && out[(k+2)%3] < .02f);
    }
    p.highlights[0] = 2;
    p.midtones[0] = 1.5f;
    p.shadows[0] = .1f;
    CHECK(lut.rebuild_me(p,2.2f));
    CHECK_NEAR(PostLut::range(p),2.2f,.00001f);
    // mul_sat_pp is before the inverse highlights. A value above 1
    // cannot compensate for a highlight divisor of 2.
    for (float value : {0.f,.1f,.5f,1.f,1.3f,1.6f,2.f}) {
        const float in[] = {xbox_linear_to_gamma_fast(value/PostLut::range(p)),0,0};
        float out[3];
        lut.apply(in,out);
        CHECK_NEAR(out[0],std::pow(std::abs(std::min(value,1.f)/2-.1f),1.5f/2.2f),.01f);
    }
    p.slope[2][1] += .00001f;
    CHECK(!lut.rebuild_me(p,2.2f));
    p.slope[2][1] += .001f;
    CHECK(lut.rebuild_me(p,2.2f));
    CHECK(lut.rebuild_me(p,2.4f));
    CHECK(!lut.rebuild_me(p,2.4f));
    lut.contrast = 1.3f;  // the options: the slopes of the curve get the difference with 1
    CHECK(lut.rebuild_me(p,2.4f));
    CHECK(!lut.rebuild_me(p,2.4f));
    lut.contrast = 1;
    CHECK(lut.rebuild_me(p,2.4f));
}

// 012d64e0: the levels, saturate(L (1 - a) + color a), the display gamma, the curves.
TEST(me_transfer_camera_fade_is_in_the_colour_table) {
    PostLut plain, lut;
    auto p = edge();
    p.shadows[0] = .02f;
    p.highlights[1] = 1.3f;
    p.midtones[2] = 1.2f;
    plain.build_me(p, 2.2f);
    lut.build_me(p, 2.2f);
    const MePostCurve curve(p);
    const float colors[][3] = {{0,0,0},{1,1,1},{.6f,.2f,0}};
    float worst = 0;
    for (const auto& color : colors)
        for (float a : {.02f,.25f,.5f,.75f,.9f,.97f,1.f}) {
            lut.fade.amount = a;
            std::copy_n(color, 3, lut.fade.color);
            CHECK(lut.rebuild_me(p, 2.2f));
            CHECK(!lut.rebuild_me(p, 2.2f));
            // Up to the light that the table holds, far above white without a fade.
            for (int i = 0; i <= 2000; ++i) {
                const float light = lut.peak * i / 2000 * (i / 2000.f);
                const float e = xbox_linear_to_gamma_fast(light / lut.peak);
                const float in[3] = {e,e,e};
                float out[3];
                lut.apply(in, out);
                for (int k = 0; k < 3; ++k) {
                    const float x = std::clamp(me_level(p, light, k) * (1 - a) + color[k] * a, 0.f, 1.f);
                    worst = std::max(worst, std::fabs(out[k] - curve.evaluate(std::pow(std::max(.0001f, x), 1 / 2.2f), k)));
                }
            }
            // The input storage still has the same headroom during a fade.
            if (a <= .9f) CHECK(lut.peak * (1 - a) >= PostLut::range(p) * .999f);
        }
    std::printf("camera fade: worst %.3f of 255\n", worst * 255);
    CHECK(worst < 1.f / 255);  // .95 without a fade too
    // Without a fade the table is the one of before, bit for bit.
    lut.fade = {};
    CHECK(lut.rebuild_me(p, 2.2f));
    CHECK(lut.data == plain.data);
    CHECK_EQ(lut.peak, plain.peak);
}

// The channels do not mix, so 256 levels in three channels are the whole cube of colours.
TEST(me_transfer_table_of_256_levels_gives_the_same_picture) {
    PostLut lut;
    std::vector<PostLut::Row> direct(PostLut::direct_size);
    std::mt19937 random(7);
    const auto any = [&](float a, float b) { return a + (b - a) * float(random() >> 8) / float(1 << 24); };
    double sum = 0, exact = 0;
    int moved = 0, most = 0, count = 0;
    for (int n = 0; n < 200; ++n) {
        auto p = edge();
        for (int k = 0; k < 3; ++k) p.highlights[k] = any(.6f, 2), p.midtones[k] = any(.5f, 2), p.shadows[k] = any(-.05f, .1f);
        lut.rebuild_me(p, any(1.25f, 2.75f));
        lut.direct(direct.data());
        for (int i = 0; i < 256; ++i) for (int k = 0; k < 3; ++k, ++count) {
            const float a = lut.last_pass(nullptr, i / 255.f, k) * 255, b = lut.last_pass(direct.data(), i / 255.f, k) * 255;
            const int step = std::abs(int(a + .5f) - int(b + .5f));
            moved += step > 0, most = std::max(most, step);
            sum += std::fabs(a - b), exact = std::max(exact, double(std::fabs(a - b)));
        }
    }
    std::printf("table of 256 levels: %d colours, largest gap %.4f of 255, mean %.5f; %d stored one step apart, most %d\n",
                count, exact, sum / count, moved, most);
    CHECK(exact < .25);
    CHECK(most <= 1);
}

// The display stores 8 bits, so a table of 8 bits loses nothing where a level is read as it is.
TEST(me_transfer_last_table_in_8_bits_is_what_the_display_stores) {
    PostLut lut;
    std::vector<PostLut::Row> direct(PostLut::direct_size);
    std::vector<uint32_t> small(vita::SmallTable::size);
    std::mt19937 random(11);
    const auto any = [&](float a, float b) { return a + (b - a) * float(random() >> 8) / float(1 << 24); };
    int wrong = 0, uneven = 0;
    for (int n = 0; n < 200; ++n) {
        auto p = edge();
        for (int k = 0; k < 3; ++k) p.highlights[k] = any(.6f, 2), p.midtones[k] = any(.5f, 2), p.shadows[k] = any(-.05f, .1f);
        lut.rebuild_me(p, any(1.25f, 2.75f));
        lut.direct(direct.data());
        vita::SmallTable::build(direct.data(), small.data());
        for (int i = 0; i < 256; ++i) {
            const float x = std::clamp(i / 255.f * vita::SmallTable::size - .5f, 0.f, vita::SmallTable::size - 1.f);
            const unsigned a = unsigned(x), b = std::min(a + 1, vita::SmallTable::size - 1);
            uneven += small[a] != small[b] && std::fabs(x - std::round(x)) > .01f;
            for (int k = 0; k < 3; ++k)
                wrong += int((small[unsigned(std::lround(x))] >> (8 * k)) & 255) != int(lut.last_pass(direct.data(), i / 255.f, k) * 255 + .5f);
        }
        CHECK_EQ(small[0] >> 24, 255u);
    }
    CHECK_EQ(uneven, 0);
    CHECK_EQ(wrong, 0);
}

TEST(me_transfer_directional_planes_vertex_atlas_and_emission) {
    MeLightMap lm;
    lm.directional.resize(1);
    for (int plane = 0; plane < 3; ++plane)
        for (float& c : lm.scales[plane]) c = float(plane+1);
    for (unsigned i = 0; i < 256; ++i) {
        const float linear = std::pow(std::max(.0001f,i/255.f),2.2f);
        const auto code = uint8_t(i);
        const uint8_t samples[] = {code,code,code};
        for (auto& plane : lm.directional[0]) plane = i * 0x010101u;
        SceneVertex vertex{};
        me::vertex_light(vertex,lm,0,.125f);
        uint16_t color[4];
        std::memcpy(color,reinterpret_cast<uint8_t*>(&vertex)+16,sizeof color);
        const float v = std::pow(half_to_float(color[0]),2.2f);
        const float a = me::directional_light(samples,lm.scales,0,false,.125f);
        float decoded[3];
        decode_rgb9e5(encode_rgb9e5(a,a,a),decoded);
        CHECK_NEAR(v,linear*2+.125f,.003f);
        CHECK_NEAR(v,decoded[0],.02f);  // power 2.2 against sRGB
        CHECK_EQ(color[0],color[1]);
        CHECK_EQ(color[1],color[2]);
        if (i == 255) CHECK(v > 2 && decoded[0] > 2);
    }
    for (int p = 0; p < 3; ++p) {
        uint8_t impulse[3]{};
        impulse[p] = 255;
        CHECK_NEAR(me::directional_light(impulse,lm.scales,0,false,0),(p+1)/3.f,1.e-6f);
    }
}

TEST(me_transfer_light_chart_axis_keeps_every_sampled_texel) {
    // Within a page: one texel each, a border on both sides, clamped at the edges of the source.
    const me::ChartAxis one(5, 20, 1);
    CHECK_EQ(one.count, 18);
    CHECK_EQ(one.bias(), -4.f);
    for (int k = 1; k <= 16; ++k) CHECK_EQ(one.source(k, 1024), 4 + k);
    CHECK_EQ(one.source(0, 1024), 5);
    CHECK_EQ(one.source(17, 1024), 20);
    CHECK_EQ(me::ChartAxis(-1, 6, 1).source(0, 1024), 0);

    // S_SP09_ElevatorTower_02: 2,271 texels with the border, from 1,757 before the page.
    const int lo = -1757, hi = 511;
    CHECK_EQ(me::ChartAxis(lo, hi, 1).count, 2271);
    const me::ChartAxis tall(lo, hi, 3);
    CHECK(tall.count <= 1024);
    for (int x = lo; x <= hi; ++x) {
        const float at = (x + .5f) / 3 + tall.bias();
        const int packed = int(std::floor(at));
        CHECK(packed >= 1 && packed <= tall.count - 2);
        const int source = tall.source(packed, 1024);
        const int wrapped = ((x % 1024) + 1024) % 1024;
        const int apart = std::abs(source - wrapped);
        CHECK(std::min(apart, 1024 - apart) <= 1);
    }
}

TEST(me_transfer_render_owner_never_reads_the_world) {
    // The render job overlaps the next simulation tick. An unusable VM would
    // crash here if the adaptation half followed it.
    MePost post = edge();
    post.vm = reinterpret_cast<Vm*>(uintptr_t(8));
    PostLut lut;
    float gain = 0, vertex = 0;
    lut.build_me(post, 2.2f, gain, vertex);
    const float initial = gain;
    lut.adapt_me(10, 2.2f, gain, vertex);
    lut.adapt_me(100010, 2.2f, gain, vertex);
    CHECK_EQ(gain, initial);
    CHECK(vertex > 0);
}

// 0x011c2a80 and the tone mapping pass 0x012d0f70: the profile's brightness is an exponent of the table, nothing per pixel.
TEST(me_transfer_display_gamma_is_the_setting_of_the_pc) {
    CHECK_EQ(kMeDisplayGamma, 5 / 10.f * 1.5f + 1.25f);
    MePostSettings flat;
    for (int i = 0; i <= MePostSettings::segments; ++i) for (int k = 0; k < 3; ++k) flat.slope[i][k] = 1;
    for (int brightness = 0; brightness <= 10; ++brightness) {
        const float gamma = brightness / 10.f * 1.5f + 1.25f;
        PostLut lut;
        CHECK(lut.rebuild_me(flat, gamma));
        CHECK(!lut.rebuild_me(flat, gamma));  // no work while the setting rests
        for (float stored : {.2f, .5f, .75f, .95f}) {
            float in[3], out[3];
            std::fill_n(in, 3, stored);
            lut.apply(in, out);
            CHECK_NEAR(out[1], std::pow(xbox_gamma_to_linear_fast(stored), 1.f / gamma), .002f);
        }
    }
}

// The slow time changes the light of the scene colour by colour, before the levels and before the measure of the exposure.
TEST(me_transfer_slow_time_is_in_the_colour_table) {
    PostLut plain, lut;
    auto p = edge();
    p.shadows[0] = .02f;
    p.highlights[1] = 1.3f;
    plain.build_me(p, 2.f);
    lut.build_me(p, 2.f);
    const MePostCurve curve(p);
    float worst = 0;
    for (float slow : {.1f, .5f, .8f}) {
        lut.fade.scene[1] = 1 + .2f * slow, lut.fade.scene[2] = 1 + .75f * slow;
        CHECK(lut.rebuild_me(p, 2.f));
        CHECK(!lut.rebuild_me(p, 2.f));
        for (int i = 0; i <= 2000; ++i) {
            const float light = lut.peak * i / 2000 * (i / 2000.f), e = xbox_linear_to_gamma_fast(light / lut.peak);
            const float in[3] = {e, e, e};
            float out[3];
            lut.apply(in, out);
            for (int k = 0; k < 3; ++k)
                worst = std::max(worst, std::fabs(out[k] - curve.evaluate(std::pow(std::max(.0001f, me_level(p, light * lut.fade.scene[k], k)), 1 / 2.f), k)));
        }
    }
    std::printf("slow time: worst %.3f of 255\n", worst * 255);
    CHECK(worst < 1.f / 255);
    lut.fade = {};
    CHECK(lut.rebuild_me(p, 2.f));
    CHECK(lut.data == plain.data);
    std::vector<uint32_t> scene(32 * 18, 0xffffffffu);
    PostLut::SceneSample sample{scene.data(), 32, 18};
    const float tint[3] = {1, 1.2f, 1.75f};
    sample.tint = tint;
    CHECK_NEAR(sample.luminance(1), .3f + .59f * 1.2f + .11f * 1.75f, 1e-4f);
}

// The flash of a full slow time against the graph of M_FX_FullScreenFX_Reactiontime_01, one pixel after the other.
TEST(me_transfer_flash_of_a_full_slow_time) {
    CHECK(!ChargedTerms().seen() && !ChargedTerms(0, 1).seen());
    const auto unit = [](double x) { return std::clamp(x, 0., 1.); };
    double worst = 0, most = 0;
    for (float c : {.001f, .3f, 1.f}) for (float gain : {.3f, .9f}) {
        const ChargedTerms terms(c, gain);
        CHECK(terms.seen());
        for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
            const float u = (x + .5f) / kLightWidth, v = (y + .5f) / kLightHeight;
            const float scene[3] = {u, .5f, 1 - v}, before[4] = {.1f, 0, .2f, .8f};
            float got[4];
            terms.pixel(u, v, scene, before, got);
            const double off = std::pow((u - .5) * 1.777, 2) + std::pow(v - .5, 2);
            const double base = (1 - unit(1 + (15000 * off - 1) * c)) * c + unit(off) * .25 * c;
            double light[3], grey = 0;  // before the exposure, as the PC has it
            for (int k = 0; k < 3; ++k) light[k] = std::pow(scene[k] * .8, 2) / gain, grey += light[k] * (k == 0 ? .3 : k == 1 ? .59 : .11);
            const double low[3] = {.1, .25, .5}, high[3] = {1, 3, 15};
            for (int k = 0; k < 3; ++k) {
                const double add = (low[k] + (high[k] - low[k]) * grey) * base;
                worst = std::max(worst, std::fabs(got[k] - std::sqrt(unit(add * gain + before[k] * before[k]))));
                most = std::max(most, add);
            }
            CHECK_EQ(got[3], .8f);
        }
    }
    std::printf("flash: worst %.4f of 255, most light %.2f\n", worst * 255, most);
    CHECK(worst < .1 / 255);
}

// The picture of a long fall against the graph of M_FX_FullScreenFX_FalltoyourDeath_01, and the grid between its corners.
TEST(me_transfer_long_fall_pulls_the_picture) {
    TaserPicture picture;
    std::mt19937 random(3);
    float rough[TaserPicture::side + 1][TaserPicture::side + 1];
    for (auto& row : rough) for (float& v : row) v = float(random() >> 8) / float(1 << 24);
    for (int y = 0; y < TaserPicture::side; ++y) for (int x = 0; x < TaserPicture::side; ++x)
        picture.noise.push_back(uint8_t(rough[y / 8 * 8][x / 8 * 8] * 200));  // clouds, not grains
    for (auto& v : picture.ramp) v = uint8_t(random() >> 24);
    // The clouds of the game are softer than these: how good the grid is can only be told with them.
    bool real = false;
    if (const char* file = std::getenv("ME_TASER_FX")) {
        std::ifstream in(file, std::ios::binary);
        real = picture.read(std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {}));
        CHECK(real);
    }
    double worst = 0, between = 0, most = 0;
    for (float fast : {.05f, .5f, .99f}) for (double time : {.3, 17.77, 5000.1}) {
        const FallTerms terms(fast, time, picture);
        const auto wave = [&](double period) { return std::sin(2 * 3.14159265358979 * time / period); };
        const double jump = std::min(1., picture.beat(float(std::fmod(fast * time, 1.))) + std::clamp(wave(1) * wave(.78) * wave(1.2), .1, .25));
        const double beat = std::clamp(.5 + std::clamp(wave(.35) * wave(.25) * wave(.45), 0., .1), 0., 1.);
        const auto exact = [&](double u, double v, double out[2]) {
            const auto cloud = [&](double a, double b) { return picture.cloud(float(a - std::floor(a)), float(b - std::floor(b))); };
            out[0] = u * (1 - jump * cloud(u * .15 + .06 * time, v * .1 + .1 * time) * fast * beat);
            out[1] = v * (1 - jump * cloud(u * .24 - .2 * time, v * .18 + .02 * time) * fast * beat);
        };
        std::vector<FallGrid::Vertex> grid(FallGrid::points);
        FallGrid::fill(terms, picture, grid.data());
        for (int y = 0; y <= 100; ++y) for (int x = 0; x <= 100; ++x) {
            const float u = x / 100.f, v = y / 100.f;
            float got[2];
            double want[2];
            terms.place(picture, u, v, got);
            exact(u, v, want);
            for (int k = 0; k < 2; ++k) worst = std::max(worst, std::fabs(got[k] - want[k]));
            most = std::max(most, u - want[0]);
            // The two triangles of a cell, cut from the upper left to the lower right.
            const float a = std::min(u * FallGrid::columns, FallGrid::columns - .001f), b = std::min(v * FallGrid::rows, FallGrid::rows - .001f);
            const auto* at = &grid[size_t(int(b)) * (FallGrid::columns + 1) + size_t(int(a))];
            const auto &p00 = at[0], &p10 = at[1], &p01 = at[FallGrid::columns + 1], &p11 = at[FallGrid::columns + 2];
            const float fx = a - int(a), fy = b - int(b);
            const float cell = fx > fy ? p00.u + (p10.u - p00.u) * fx + (p11.u - p10.u) * fy : p00.u + (p01.u - p00.u) * fy + (p11.u - p01.u) * fx;
            between = std::max(between, std::fabs(cell - want[0]) * 960);
        }
    }
    std::printf("long fall: worst %.5f of the screen, the grid %.2f pixels, pulled by %.2f at most\n", worst, between, most);
    CHECK(worst < 1e-3);  // the speeds are floats, as on the PC
    if (real) CHECK(between < 4);
    CHECK(most > .1);
    CHECK_EQ(FallTerms(0, 3, picture).pull, 0.f);
    // The scope: clear in the middle, black at its round border and outside.
    CHECK_EQ(ScopePicture::glass(.5f, .5f), 1.f);
    CHECK_EQ(ScopePicture::glass(0, .5f), 0.f);
    CHECK_EQ(ScopePicture::glass(.5f, 0), 0.f);
    CHECK(ScopePicture::glass(.5f, .15f) > .9f);
    ScopePicture scope, back;
    scope.width = 16, scope.height = 4, scope.part.assign(64, 7);
    auto file = scope.write();
    CHECK(back.read(file) && back.part == scope.part && back.width == 16 && back.height == 4);
    file.pop_back();
    CHECK(!ScopePicture().read(file));
}

TEST(me_transfer_retired_frame_meter_and_desaturation) {
    PostLut lut;
    float gain = 0, vertex = 0;
    lut.build_me(edge(),2.2f,gain,vertex);
    uint8_t rgba[4*32*18];
    std::fill_n(rgba,sizeof rgba,255);
    PostLut::SceneSample frame{rgba,32,18};
    CHECK_NEAR(frame.luminance(.5f),2,.00001f);
    CHECK(!lut.update_me(0,0,0,10,2.2f,gain,vertex,frame));
    CHECK(!lut.update_me(0,0,0,100010,2.2f,gain,vertex,frame));
    CHECK_NEAR(gain,.925f*.925f,.00001f);
    CHECK_NEAR(std::pow(vertex,2.2f),gain,.00001f);
    std::fill_n(rgba,sizeof rgba,0);
    CHECK_EQ(frame.luminance(gain),.25f);
    uint8_t red[] = {255,0,0,255};
    frame = {red,1,1};
    CHECK_NEAR(frame.luminance(1),.3f,.0001f);
    auto s = edge();
    s.desaturation = 1;
    s.midtones[0] = 2;
    lut.rebuild_me(s,2.2f);
    float in[] = {.75f,0,0}, out[3];
    lut.apply(in,out);
    CHECK_NEAR(out[0],std::pow(.3f*std::pow(xbox_gamma_to_linear_fast(.75f),2.f),1/2.2f),.001f);
    CHECK_EQ(out[0],out[1]);
    CHECK_EQ(out[1],out[2]);
}

// The grade of the roofs of Flight falls from .98 to 0 in its last segment. The PC never shows a falling curve.
TEST(me_transfer_grade_curve_never_falls) {
    auto p = edge();
    p.slope[14][0] = -14;            // 14/15 at its start, 0 at white
    p.intercept[14][0] = 14;
    p.intercept[5][1] = -.1f;        // starts under the start of the segment before (4/15), ends over it
    PostLut lut;
    lut.build_me(p,2.2f);
    auto shown = [&](float x, int k) {
        const float encoded = xbox_linear_to_gamma_fast(std::pow(x,2.2f));
        const float in[] = {encoded,encoded,encoded};
        float out[3];
        lut.apply(in,out);
        return out[k];
    };
    for (float x : {.94f,.96f,.98f,1.f}) CHECK_NEAR(shown(x,0),14/15.f,.001f);
    CHECK_NEAR(shown(.9f,0),.9f,.004f);
    CHECK_NEAR(shown(.34f,1),4/15.f + .5f*(.34f - 1/3.f),.004f);
    CHECK_NEAR(shown(.395f,1),4/15.f + .5f*(.395f - 1/3.f),.004f);
    for (float x : {.2f,.36f,.97f,1.f}) CHECK_NEAR(shown(x,2),x,.004f);
    // Channel 1 keeps its step down from 1/3 to 4/15: the PC compares with the starts of segments, not with their ends.
    for (int k : {0,2})
        for (unsigned i = 1; i < PostLut::size; ++i) CHECK(lut.data[i][k] >= lut.data[i-1][k]);
}

TEST(me_transfer_alice_lut_round_trip) {
    PostLut lut;
    for (auto mode : {PostVolume::London, PostVolume::W1Combat}) {
        lut.rebuild(2.2f, mode);
        const auto expected = lut.data;
        lut.build_me(edge(),2.2f);
        CHECK(lut.rebuild(2.2f,mode));
        CHECK(lut.data == expected);
        CHECK(!lut.rebuild(2.2f,mode));
    }
}

TEST(me_transfer_retail_world_and_camera) {
    const char* data = std::getenv("ME_TRANSFER_DATA");
    if (!data) return;
    for (const char* chapter : {"SP01a","SP01b"}) {
        const bool rooftop = chapter[4]=='a';
        const char* plain = std::getenv(rooftop ? "ME_TRANSFER_EDGE" : "ME_TRANSFER_ESCAPE");
        if (!plain) continue;
        const auto& spec = *campaign::chapter_for_id(chapter);
        const auto& levels = spec.zones.front();
        MeRuntime rt;
        sp01::boot(rt,data,plain,levels,"INT");
        MePost post;
        std::string error;
        if (!read_me_post(rt.linker,spec.persistent,post,error)) throw std::runtime_error(error);
        CHECK(post.vm == rt.vm.get());
        CHECK_NEAR(post.low,rooftop ? .5f : .95f,.00001f);
        CHECK_NEAR(post.high,rooftop ? 1.5f : 1.f,.00001f);
        CHECK_NEAR(post.slope[0][0],rooftop ? .355556f : .753f,.001f);
        const MePostCurve curve(post);
        constexpr float edge_mid[] = {.477751f,.514843f,.612803f};
        constexpr float escape_mid[] = {.467157f,.444591f,.493893f};
        for (int k = 0; k < 3; ++k) {
            CHECK_NEAR(curve.evaluate(.5f,k),rooftop ? edge_mid[k] : escape_mid[k],.00001f);
            CHECK_NEAR(curve.evaluate(1.f,k),1,.00001f);
        }
        World w(rt.linker,*rt.vm);
        if (!w.adopt_levels(levels,&error)) throw std::runtime_error(error);
        w.capture_volume_model_bounds(w.actors());
        PostLut lut;
        lut.build_me(post,2.2f);
        float gain = 0, vertex = 0;
        lut.update_me(0,0,0,1,2.2f,gain,vertex);
        if (rooftop) {
            // Recorded eye path across Edge_Pt1-Pt2_Slc_Lgts #317.
            lut.update_me(-6806.222f,-2227.290f,5794.565f,100001,2.2f,gain,vertex);
            CHECK_EQ(lut.camera.settings().low,post.low);
            lut.update_me(-6817.155f,-2232.078f,5795.613f,133334,2.2f,gain,vertex);
            CHECK_NEAR(lut.camera.settings().low,.51f,.00001f);
            CHECK(lut.update_me(-8412.502f,-3128.767f,5987.557f,1500001,2.2f,gain,vertex));
            CHECK_NEAR(lut.camera.settings().low,.8f,.0001f);
            CHECK_NEAR(lut.camera.settings().highlights[2],.85f,.0001f);
            CHECK_NEAR(lut.camera.settings().slope[0][0],1,.0001f);
            CHECK(!lut.update_me(-8412.502f,-3128.767f,5987.557f,1600001,2.2f,gain,vertex));
            CHECK(lut.update_me(0,0,0,3100001,2.2f,gain,vertex));
            CHECK_EQ(lut.camera.settings().low,post.low);
        } else {
            // Escape_Intro-Off_Spt #2685 overlaps Escape_Ext_Lgts #25.
            // Live bEnabled changes must work without relinking the package.
            Object* inner = nullptr;
            for (auto* a : w.actors())
                if (a && a->package && a->package->name() == "Escape_Intro-Off_Spt" &&
                    a->export_index == 2684) inner = a;
            CHECK(inner);
            if (!inner) return;
            lut.update_me(6048,5696,11624,1500001,2.2f,gain,vertex);
            CHECK_NEAR(lut.camera.settings().slope[0][0],.807693f,.00001f);
            w.set_bool(inner,"bEnabled",false);
            lut.update_me(6048,5696,11624,3000001,2.2f,gain,vertex);
            CHECK_NEAR(lut.camera.settings().low,.8f,.00001f);
            CHECK_NEAR(lut.camera.settings().slope[0][0],.75327f,.00001f);
        }
    }
}

TEST(me_transfer_flight_office_receives_directional_haze_at_close_range) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    const auto& spec = *campaign::chapter_for_id("SP01b");
    const auto& levels = spec.zones.at(7);
    MeRuntime rt;
    sp01::boot(rt, data, std::string(stage) + "/E7/plain", levels, "INT");
    MePost post;
    std::string why;
    if (!read_me_post(rt.linker, spec.persistent, post, why)) throw std::runtime_error(why);
    World world(rt.linker, *rt.vm);
    if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
    world.capture_volume_model_bounds(world.actors());
    // tools/image_check/flight_end.tsv, st1_office. Horizontal FOV 90 degrees.
    Camera eye{10144,49750,4240,1.5708f,-.05f};
    constexpr float aspect = 640.f / 360;
    eye.fov_y = 2 * std::atan(1.f / aspect);
    MePostVolumeEvaluator at;
    at.reset(post);
    at.update_camera(eye.x, eye.y, eye.z, 2);
    const auto& haze = at.settings().haze;
    const SunHazeTerms terms(haze, eye, aspect, 1);
    CHECK(terms.seen);
    if (!terms.seen) return;
    // At equal depth the wash falls across the plants from the left.
    float left[3], right[3];
    terms.pixel(.1f, .5f, 250, left);
    terms.pixel(.9f, .5f, 250, right);
    CHECK(left[0] > right[0]);
    CHECK(left[2] > right[2]);
    auto off = haze;
    off.on = false;
    CHECK(!SunHazeTerms(off, eye, aspect, 1).seen);
}

TEST(me_transfer_added_light_matches_the_formula_of_the_haze) {
    MeHaze haze;
    haze.on = true;
    haze.sun[0] = 200000, haze.sun[1] = 30000, haze.sun[2] = 90000;
    haze.color[0] = 1, haze.color[1] = .8f, haze.color[2] = .5f;
    haze.angle_curve = 3, haze.angle_start = .2f, haze.angle_high = .9f;
    haze.distance_curve = .6f, haze.distance_divider = 20000;
    haze.close_high = .5f, haze.far_high = 2, haze.far_distance = 60000, haze.multiplier = .3f;
    Camera camera{100, -200, 300, .15f, .4f};
    camera.fov_y = 1;
    camera.zfar = 1000000;
    const float aspect = 960.f / 544, gain = .7f;
    const SunHazeTerms terms(haze, camera, aspect, gain);
    CHECK(terms.seen);
    const float eye[3] = {camera.x, camera.y, camera.z};
    float sun[3];
    haze.toward_sun(eye, sun);
    const auto axes = camera_axes(camera);
    for (float u : {.02f, .5f, .9f}) for (float v : {.1f, .6f}) for (float along : {50.f, 9000.f, 1000000.f}) {
        const float x = (2 * u - 1) * std::tan(.5f) * aspect, y = (1 - 2 * v) * std::tan(.5f), length = std::sqrt(x*x + y*y + 1);
        const float ray[3] = {axes.forward.x + axes.right.x * x + axes.up.x * y, axes.forward.y + axes.right.y * x + axes.up.y * y,
                              axes.forward.z + axes.right.z * x + axes.up.z * y};
        float want[3], got[3];
        haze.light((ray[0] * sun[0] + ray[1] * sun[1] + ray[2] * sun[2]) / length, along * length, want);
        terms.pixel(u, v, along, got);
        for (int k = 0; k < 3; ++k) CHECK_NEAR(got[k] * got[k], std::clamp(want[k] * gain, 0.f, 1.f), .0005f);
        // The shader finds the depth again from the buffer value of the scene.
        const float z = terms.depth[0] - terms.depth[1] / along;
        CHECK(z <= 1.f);
    }
    // Nothing is seen with the sun behind, or without the switch of the level.
    camera.yaw += 3.14159f;
    camera.pitch = -.4f;
    CHECK(!SunHazeTerms(haze, camera, aspect, gain).seen);
    haze.on = false;
    CHECK(!SunHazeTerms(haze, camera, aspect, gain).seen);
}

// The fog of a level, against the formula of the PC written in the other way: the length of a ray inside each layer.
TEST(me_transfer_fog_of_a_level_matches_its_formula) {
    const MeFogLayer sky{11000, 5.e-6f, {.33f, .42f, .57f}, 1.e6f, 10000};
    const MeFogLayer shaft{-8083, .001f, {0, 0, 0}, 9423.5f, 2000}, haze{-1200, 7.5e-5f, {.5f, .4f, .3f}, 1.e5f, 100};
    const MeFogLayer low{-9000, .002f, {.1f, .1f, .1f}, 5000, 0}, lost{-20000, .01f, {1, 1, 1}, 5000, 0};
    MeHeightFog fog;
    for (const auto& layer : {shaft, lost, sky, low, haze}) fog.add(layer);
    CHECK_EQ(fog.count, 4);  // the lowest of five is lost, as on the PC
    for (int i = 1; i < 4; ++i) CHECK(fog.layer[i - 1].height > fog.layer[i].height);
    const float aspect = 960.f / 544, gain = .7f;
    int checked = 0, black = 0;
    for (float eye : {20000.f, 3000.f, -5000.f, -8500.f, -15000.f}) for (float pitch : {-1.4f, -.3f, 0.f, .6f}) {
        MeHeightFog::Term terms[MeHeightFog::most];
        CHECK_EQ(fog.terms(eye, terms), 4);
        // Far to near: those under the eye from the lowest up, then those over it from the highest down.
        for (int i = 1; i < 4; ++i) CHECK(terms[i - 1].top > 0 ? terms[i].top > 0 && terms[i].top < terms[i - 1].top : terms[i].top > terms[i - 1].top);
        Camera camera{100, -200, eye, .4f, pitch};
        camera.fov_y = 1;
        camera.zfar = 1000000;
        const HeightFogTerms view(fog, camera, aspect, gain);
        const auto axes = camera_axes(camera);
        for (float u : {.02f, .5f, .9f}) for (float v : {.1f, .6f, .97f}) for (float along : {50.f, 4000.f, 30000.f, 1000000.f}) {
            const float x = (2 * u - 1) * std::tan(.5f) * aspect, y = (1 - 2 * v) * std::tan(.5f), deep = std::min(along, 65535.f);
            const double end = eye + double(deep) * (axes.forward.z + axes.right.z * x + axes.up.z * y);
            double left = 1, light[3]{};
            for (const auto& t : terms) {
                const double top = t.top + eye, bottom = t.low + eye, rise = end - eye;
                const double inside = std::max(0., std::min(std::max<double>(eye, end), top) - std::max(std::min<double>(eye, end), bottom)) / std::fabs(rise);
                const double way = std::max(0.f, deep - t.start) * inside, one = way < t.reach ? std::exp2(way * t.scale) : 0;
                left *= one;
                for (int k = 0; k < 3; ++k) light[k] = light[k] * one + t.light[k] * gain * (1 - one);
            }
            const float before[3] = {.1f, 0, .2f};
            float got[4];
            view.pixel(u, v, along, before, got);
            for (int k = 0; k < 3; ++k) CHECK_NEAR(got[k] * got[k], float(std::min(1., light[k] + before[k] * before[k])), .004f);
            CHECK_NEAR(got[3], float(std::max(1. / 255, std::min(std::sqrt(left), HeightFogTerms::dark * left))), .006f);
            ++checked;
            black += left == 0;
        }
    }
    CHECK(checked > 200 && black > 10);
}

TEST(me_transfer_fog_costs_nothing_where_it_is_not_seen) {
    MeHeightFog fog;
    Camera camera{0, 0, 0, 0, 1.2f};
    camera.fov_y = .8f;
    camera.zfar = 100000;
    CHECK(!HeightFogTerms(fog, camera, 1.76f, 1).seen());
    fog.add({-8000, .001f, {0, 0, 0}, 9423.5f, 2000});
    CHECK(!HeightFogTerms(fog, camera, 1.76f, 1).seen());  // it lies below, the camera looks up
    camera.pitch = -1.2f;
    CHECK(HeightFogTerms(fog, camera, 1.76f, 1).seen());
    // No layer that was left out can change a picture by a step.
    fog.add({500, 1.e-9f, {1, 1, 1}, 1.e8f, 0});
    CHECK_EQ(HeightFogTerms(fog, camera, 1.76f, 1).count, 1);
    // Three layers use the program of four: the one that is not there lets everything through.
    MeHeightFog three;
    for (float height : {-500.f, -2000.f, -4000.f}) three.add({height, 1.e-4f, {.2f, .2f, .2f}, 1.e8f, 0});
    const HeightFogTerms view(three, camera, 1.76f, 1);
    CHECK_EQ(view.count, 3);
    CHECK_EQ(view.layers(), 4);
    const float none[3]{};
    float got[4];
    view.pixel(.5f, .5f, 1000, none, got);
    CHECK(got[3] > .9f && got[3] < 1);
}

// Down the shaft of chapter 2, with the values of its three levels: what the last pass shows against the exact colour.
TEST(me_transfer_fog_hides_the_bottom_of_the_shaft) {
    MeHeightFog fog;
    const float grey = std::pow(.5f, 2.2f);
    fog.add({-8083.42f, .001f, {0, 0, 0}, 9423.5f, 2000});
    fog.add({-8044.58f, .0015f, {0, 0, 0}, 9423.5f, 2000});
    fog.add({-6431, 1.5e-5f, {.15f * std::pow(137 / 255.f, 2.2f), .15f * std::pow(141 / 255.f, 2.2f), .15f * std::pow(109 / 255.f, 2.2f)}, 12912, 2000});
    float worst = 0;
    for (float eye : {-6000.f, -7200.f}) {
        Camera camera{0, 0, eye, 0, -1.55f};
        camera.fov_y = .9f;
        camera.zfar = 100000;
        const HeightFogTerms view(fog, camera, 960.f / 544, 1);
        MeHeightFog::Term terms[MeHeightFog::most];
        const int count = fog.terms(eye, terms);
        float before = 1;
        for (float down : {1000.f, 2000.f, 2500.f, 3000.f, 4000.f, 6000.f, 9000.f, 14000.f}) {
            const float rise = .5f * (view.slope[0] + view.slope[1]) + view.slope[2], none[3]{};
            float exact[3] = {grey, grey, grey}, got[4];
            for (int i = 0; i < count; ++i) {
                const float left = terms[i].left(down, down * rise);
                for (int k = 0; k < 3; ++k) exact[k] = exact[k] * left + terms[i].light[k] * (1 - left);
            }
            view.pixel(.5f, .5f, down, none, got);
            const float want = xbox_linear_to_gamma_fast(exact[1]) * 255;
            const float stored = xbox_linear_to_gamma_fast(grey) * got[3];
            const float ours = xbox_linear_to_gamma_fast(xbox_gamma_to_linear_fast(stored) + got[1] * got[1]) * 255;
            std::printf("shaft, eye %.0f, %.0f down: exact %.1f, ours %.1f, without fog %.1f of 255\n", eye, down, want, ours, xbox_linear_to_gamma_fast(grey) * 255);
            worst = std::max(worst, std::fabs(want - ours));
            CHECK(want <= before * 255 + .01f);
            before = want / 255;
        }
        CHECK(before < .1f);  // the bottom is gone
    }
    CHECK(worst < 7);
}

TEST(me_transfer_fog_dims_the_stored_scene) {
    // One product for a curve of four lines: how far from the exact picture.
    float worst = 0, sum = 0, thin = 0;
    int thins = 0;
    for (int e = 0; e <= 200; ++e) for (int c = 0; c < 256; ++c) {
        const float left = e / 200.f, stored = c / 255.f;
        const float want = xbox_linear_to_gamma_fast(xbox_gamma_to_linear_fast(stored) * left);
        const float gap = 255 * std::fabs(stored * std::min(std::sqrt(left), HeightFogTerms::dark * left) - want);
        worst = std::max(worst, gap);
        sum += gap;
        if (left > .7f) thin += gap, ++thins;
    }
    std::printf("share of the fog: worst %.1f of 255, mean %.2f, %.2f where more than .7 is left\n", worst, sum / (201 * 256), thin / thins);
    CHECK(worst < 31 && sum / (201 * 256) < 4.6f && thin / thins < 2.1f);
    // The exposure measures the scene under the fog.
    std::vector<uint32_t> scene(32 * 18, 0xffffffffu), light(8 * 4, 0x01000000u);
    PostLut::SceneSample sample{scene.data(), 32, 18, light.data(), 8, 4};
    CHECK_NEAR(sample.luminance(1), 1.f, .001f);
    sample.fogged = true;
    CHECK(sample.luminance(1) < .001f);
}

// tex_lit_half_f and tex_lit_half_srgb_f against tex_lit_f_post_opaque: every sum rounded to half, then the 8 bits.
TEST(me_transfer_scene_in_half_gives_the_same_picture) {
    const auto half = [](float x) { return half_to_float(float_to_half(x)); };
    const auto exact = [](float x) { return x; };
    const auto pixel = [](auto r, bool srgb, float x, float tint, float light, float emitted) {
        const auto line = [&](float v, float gain, float add) { return r(r(v * r(gain)) + r(add)); };
        x = r(x);
        if (srgb) x = std::max({line(x, 255 / 1023.f, 0), line(x, 510 / 1023.f, -64 / 1023.f),
                                line(x, 387 * 255.f / (96 * 1023), -259 / 1023.f),
                                line(x, 508 * 255.f / (63 * 1023), 1 - 508 * 255.f / (63 * 1023))});
        x = r(r(x * r(tint)) * r(r(light) + r(emitted)));
        x = std::min({line(x, 1023 / 255.f, 0), line(x, 511.5f / 255, 32 / 255.f), line(x, 255.75f / 255, 64 / 255.f),
                      line(x, 127.875f / 255, 128 / 255.f)});
        return int(std::lround(std::clamp(x, 0.f, 1.f) * 255));
    };
    int worst = 0, moved = 0, count = 0;
    for (int srgb = 0; srgb < 2; ++srgb) for (int level = 0; level < 256; ++level)
        for (float tint = 1 / 16.f; tint <= 16; tint *= 1.37f) for (float light = 1 / 512.f; light <= 32; light *= 1.13f)
            for (float emitted : {0.f, .3f, 4.f}) {
                const int a = pixel(exact, srgb, level / 255.f, tint, light, emitted);
                const int b = pixel(half, srgb, level / 255.f, tint, light, emitted);
                worst = std::max(worst, std::abs(a - b));
                moved += a != b;
                ++count;
            }
    std::printf("scene in half: worst %d of 255, %.2f %% of %d one step apart\n", worst, 100. * moved / count, count);
    CHECK(worst <= 1);
}

TEST(me_transfer_post_level_cache_bit_exact) {
    // All half codes, including subnormals, against the former ldexp decoder.
    for (unsigned h = 0; h <= 65535; ++h) {
        const float ref = std::ldexp(float(h&1023),-24) * (h<1024 ? 1.f : 0.f)
            + (h>=1024 ? std::ldexp(1.f+float(h&1023)/1024.f,int(h>>10)-15) : 0.f);
        const float got = PostLut::unhalf(uint16_t(h));
        CHECK(!std::memcmp(&ref, &got, sizeof got));
    }
    auto s = edge();
    PostLut old, fast;
    PostLut::Levels levels;
    float gamma = 2;
    old.room = fast.room = kGlareRoom;
    old.build_me(s, gamma);
    fast.build_me(s, gamma);
    for (int step = 0; step < 60; ++step) {
        s.slope[0][1] = .75f + .002f * step;
        if (step == 6) gamma = 2.2f;
        if (step == 12) for (auto& v : s.highlights) v = .9f;
        if (step == 16) for (auto& v : s.shadows) v = .02f;
        if (step == 20) for (auto& v : s.midtones) v = 1.15f;
        if (step == 26) s.midtones[2] = .95f;
        if (step == 30) s.midtones[2] = s.midtones[0];
        if (step == 46) old.room = fast.room = 1.4f;
        old.fade.amount = fast.fade.amount = step >= 32 && step < 38 ? .5f : 0.f;
        old.fade.scene[0] = fast.fade.scene[0] = step >= 40 && step < 43 ? .3f : 1.f;
        CHECK(old.rebuild_me(s, gamma));
        CHECK(fast.rebuild_me(s, gamma, &levels));
        CHECK(old.data == fast.data);
        CHECK_EQ(old.peak, fast.peak);
        CHECK(!fast.rebuild_me(s, gamma, &levels));
    }
}

TEST(me_transfer_post_slots_guard_both_previous_bindings) {
    for (unsigned schedule = 0; schedule < 4096; ++schedule) {
        PostSlots slots;
        unsigned data[PostSlots::count]{}, value = 0, last = 0, older = 0;
        for (unsigned frame = 0; frame < 12; ++frame) {
            const bool write = (schedule >> frame) & 1;
            const auto slot = slots.bind(frame, write);
            CHECK(slot < PostSlots::count);
            if (!frame) CHECK_EQ(slot, 0u);
            if (write) {
                if (frame) CHECK(slot != last && slot != older);
                data[slot] = ++value;
            } else CHECK_EQ(slot, last);
            CHECK_EQ(data[slot], value);
            older = last;
            last = slot;
        }
    }
}

TEST(me_transfer_cheap_meter_and_table_match_original) {
    uint32_t seed = 41;
    auto random = [&] { return seed = seed * 1664525u + 1013904223u; };
    std::vector<uint32_t> scene(960 * 544), light(240 * 136);
    for (auto* image : {&scene, &light}) std::generate(image->begin(), image->end(), random);
    const float tint[] = {.25f, .86f, .95f};
    for (int w : {960, 721, 32}) for (int h : {544, 409, 18}) {
        for (int scale : {1, 2}) for (int mode = 0; mode < 8; ++mode) {
            PostLut::SceneSample frame{scene.data(), w, h, mode ? light.data() : nullptr, 240/scale, 136/scale,
                                       bool(mode & 1), bool(mode & 2), mode & 4 ? tint : nullptr};
            float sums[3]{};
            frame.sample_sum(sums);
            if (frame.tint) for (int k = 0; k < 3; ++k) sums[k] *= tint[k];
            for (float& channel : sums) channel /= 144*.875f;
            const float ref = (sums[1]*.59f + sums[2]*.11f) + sums[0]*.3f;
            const float got = frame.luminance(.875f);
            CHECK(!std::memcmp(&ref, &got, sizeof got));
        }
    }
    PostLut lut;
    for (auto& row : lut.data) for (auto& v : row) v = PostLut::half(float(random() & 65535) / 65535);
    std::array<PostLut::Row, PostLut::direct_size> rows;
    lut.direct(rows.data());
    for (unsigned j = 0; j < rows.size(); ++j) {
        const float x = float((j + 1) / 2) / 255 * (lut.size - 1);
        const unsigned a = unsigned(x), b = std::min(a+1, lut.size - 1);
        auto expected = lut.data[a];
        if (x > a) for (int k = 0; k < 4; ++k)
            expected[k] = PostLut::half(PostLut::unhalf(lut.data[a][k]) * (1-(x-a)) + PostLut::unhalf(lut.data[b][k]) * (x-a));
        CHECK(rows[j] == expected);
    }
}

TEST(me_transfer_light_table_morton_parity) {
    PostLut lut;
    CHECK(lut.rebuild_me(edge(), 2.f));
    LightTable table;
    std::vector<uint32_t> linear(LightTable::bytes / 4), tiled(linear.size());
    table.build(lut, linear.data());
    table.build_swizzled(lut, tiled.data());
    for (uint32_t i = 0; i < tiled.size(); ++i) {
        uint32_t x = 0, y = 0;
        CHECK(gxm_swizzle_element(i, LightTable::columns, LightTable::rows, &x, &y));
        CHECK_EQ(tiled[i], linear[y * LightTable::columns + x]);
    }
}

TEST(me_transfer_added_light_table_and_exposure) {
    PostLut lut;
    CHECK(lut.rebuild_me(edge(), 2.f));
    std::vector<uint32_t> table(size_t(LightTable::columns) * LightTable::rows);
    LightTable().build(lut, table.data());
    for (int i = 0; i < 256; ++i) {
        const float stored = i / 255.f, in[3] = {stored, stored, stored};
        float plain[3], sum[3];
        lut.apply(in, plain);
        CHECK_NEAR(LightTable::read(table.data(), stored, 0, 1), plain[1], 1.f / 255);  // no light: the same colour
        const float more = xbox_linear_to_gamma_fast(xbox_gamma_to_linear_fast(stored) + .25f * .25f);
        const float lit[3] = {more, more, more};
        lut.apply(lit, sum);
        CHECK_NEAR(LightTable::read(table.data(), stored, .25f, 1), sum[1], 2.f / 255);
    }
    std::vector<uint32_t> scene(32 * 18, 0xff000000u), light(8 * 4, 0xff808080u);
    const float added = (128 / 255.f) * (128 / 255.f);
    CHECK_NEAR((PostLut::SceneSample{scene.data(), 32, 18, light.data(), 8, 4}.luminance(1)), added, .0001f);
}

TEST(me_transfer_mesh_of_the_speed_blur_covers_the_screen_once) {
    const SpeedMesh mesh;
    double area = 0;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto &a = mesh.points[mesh.indices[i]], &b = mesh.points[mesh.indices[i + 1]], &c = mesh.points[mesh.indices[i + 2]];
        const double one = ((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y)) / 2;
        CHECK(one > 0);
        area += one;
    }
    CHECK_NEAR(float(area), 4.f, 1.e-5f);
    for (const auto& p : mesh.points) {
        CHECK_EQ(PostLut::unhalf(PostLut::half(p.u)), p.u);
        CHECK_EQ(PostLut::unhalf(PostLut::half(p.v)), p.v);
        CHECK(std::abs(p.line) <= .07f);
    }
    CHECK_EQ(SpeedMesh::line(.3f, .4f), 0.f);  // still in the middle
    CHECK_NEAR(SpeedMesh::line(0, 1), .05f, 1.e-6f);
    CHECK_NEAR(SpeedMesh::line(1, -1), -.07f * .70711f, 1.e-5f);
}

TEST(me_transfer_room_above_white_for_the_glare) {
    PostLut plain, roomy;
    float gain = 0, more = 0, vertex = 0;
    auto post = edge();
    post.manual = 1;
    roomy.room = kGlareRoom;
    plain.build_me(post, 2.f, gain, vertex);
    roomy.build_me(post, 2.f, more, vertex);
    const float exposure = roomy.camera.exposure();
    CHECK_NEAR(gain, exposure, 1.e-6f);
    CHECK(more * kGlareRoom <= 1.0001f);  // the stored scene goes past white before the exposure
    CHECK(GlareTerms(more, 1, 100000).edge[2] < 1);
    // The picture is the same colour, only stored lower.
    for (float linear : {.02f, .2f, .5f, .9f}) {
        float in[3], a[3], b[3];
        std::fill_n(in, 3, xbox_linear_to_gamma_fast(linear * gain));
        plain.apply(in, a);
        std::fill_n(in, 3, xbox_linear_to_gamma_fast(linear * more));
        roomy.apply(in, b);
        CHECK_NEAR(a[1], b[1], .006f);
    }
}
} // namespace

TEST(me_transfer_taser_matches_the_material_of_the_pc) {
    TaserPicture taser;
    CHECK(!taser.ready() && !taser.read(std::vector<uint8_t>(20)));
    taser.noise.resize(size_t(TaserPicture::side) * TaserPicture::side, 100);
    for (int i = 0; i < TaserPicture::steps; ++i) taser.ramp[size_t(i)] = i < 64 ? 40 : 200;
    for (size_t i = 0; i < taser.round.size(); ++i) taser.round[i] = uint8_t(i % 200);
    TaserPicture again;
    CHECK(again.read(taser.write()) && again.noise == taser.noise && again.round == taser.round && again.ramp == taser.ramp);
    CHECK_NEAR(taser.beat(7.25f), 40 / 255.f, 1e-4f);
    CHECK_NEAR(taser.beat(.75f), 200 / 255.f, 1e-4f);
    CHECK_NEAR(taser.beat(3.f), 120 / 255.f, 1e-3f);  // from the last value to the first

    MeHitPicture hit;
    hit.taser = .6f, hit.taser_time = 12.75f;
    CHECK(hit.shown() && !hit.lens());
    const TaserTerms terms(hit, taser);
    CHECK_NEAR(terms.pan[0], .5f, 1e-4f);
    CHECK_NEAR(terms.pan[2], 1 - .5625f, 1e-4f);
    // The numbers of hit_taser_v and grade_hit_taser_f, and the material: the shift and the light of one spot.
    const float cloud = 100 / 255.f, beat = 200 / 255.f, round = 150 / 255.f / TaserPicture::round_scale, moved = beat * cloud;
    CHECK_NEAR(terms.mix[0] * cloud, .2f * moved, 1e-5f);
    const float wave = 150 / 255.f * terms.mix[1] * cloud;
    CHECK_NEAR(wave + terms.mix[3], .5f * 5 * round * moved + .02f, 1e-5f);
    CHECK_NEAR(2 * wave + 150 / 255.f * terms.mix[2] + 10 * terms.mix[3], 5 * round * (moved + .25f) + .2f, 1e-5f);
    // It goes out over the last fifth of its strength.
    hit.taser = .1f;
    CHECK_NEAR(TaserTerms(hit, taser).mix[0], terms.mix[0] / 2, 1e-6f);
    // Without a taser the grid holds no light.
    std::vector<HitGrid::Vertex> grid(HitGrid::points);
    HitGrid::fill(hit, grid.data(), &taser);
    CHECK_EQ(int(grid[150].part[3]), 150);
    HitGrid::fill(hit, grid.data());
    CHECK_EQ(int(grid[150].part[3]), 0);
    // The border of a wound moves with the picture, by the shift of its corner.
    hit.taser = 1, hit.health = .5f;
    HitGrid::fill(hit, grid.data(), &taser);
    const float stays = 1 - .2f * moved;
    CHECK_NEAR(grid[HitGrid::columns].part[0] / 255.f, HitMaterials::clear(.5f, stays, 0), 1.f / 255);
    CHECK(HitMaterials::clear(.5f, stays, 0) > HitMaterials::clear(.5f, 1, 0) + 5.f / 255);
}

TEST(me_hit_pictures_boot_switches) {
    const char* off = std::getenv("ME_NO_HIT_PICTURES");
    const bool was_set = off != nullptr;
    const std::string saved = off ? off : "";
    CHECK(hit_pictures == (saved != "1"));
    CHECK(!near_focus);

    amrtest::TempDir root("me-hit-flags-XXXXXX");
    vfs::BootFlags flags;
    const auto enabled = [&] {
        flags.scan(root.path);
        return me_hit_pictures_enabled(&flags);
    };
    unsetenv("ME_NO_HIT_PICTURES");
    CHECK(enabled());
    std::ofstream(root.path + "/hit_pictures.flag");
    CHECK(enabled());
    setenv("ME_NO_HIT_PICTURES", "1", 1);
    CHECK(!enabled() && !me_hit_pictures_enabled());
    setenv("ME_NO_HIT_PICTURES", "0", 1);
    CHECK(enabled());
    std::ofstream(root.path + "/no_hit_pictures.flag");
    CHECK(!enabled());
    std::remove((root.path + "/no_hit_pictures.flag").c_str());
    std::ofstream(root.path + "/effects_off.flag");
    CHECK(!enabled());
    if (was_set) setenv("ME_NO_HIT_PICTURES", saved.c_str(), 1);
    else unsetenv("ME_NO_HIT_PICTURES");
}

TEST(me_transfer_hit_pictures_match_the_materials_of_the_pc) {
    // One corner of the grid through the numbers of grade_hit_f, on a colour of the screen.
    const auto shown = [&](const MeHitPicture& hit, int column, int row, const float c[3], float out[3]) {
        const HitMix mix(hit);
        std::vector<HitGrid::Vertex> grid(HitGrid::points);
        HitGrid::fill(hit, grid.data());
        const float pale = c[0] * mix.grey[0] + c[1] * mix.grey[1] + c[2] * mix.grey[2] + mix.mix[1];
        for (int k = 0; k < 3; ++k)
            out[k] = std::clamp((c[k] * mix.mix[0] + pale) *
                                grid[size_t(row) * (HitGrid::columns + 1) + column].part[k] / 255.f, 0.f, 1.f);
    };
    MeHitPicture none, wound, deep, blow, fall, flash;
    CHECK(!none.shown() && !none.lens());
    wound.health = .7f, deep.health = .2f, deep.beat = .8f, blow.melee = .6f, blow.melee_side = .25f, fall.fall = .5f, flash.flash = 1;
    float worst = 0;
    for (const auto* hit : {&none, &wound, &deep, &blow, &fall, &flash}) {
        for (int row = 0; row <= HitGrid::rows; ++row) for (int column = 0; column <= HitGrid::columns; ++column)
            for (float grey : {.002f, .02f, .1f, .3f, .7f}) {
                const float colour[3] = {grey * 1.1f, grey, grey * .9f};
                float ours[3], pc[3];
                shown(*hit, column, row, colour, ours);
                std::copy_n(colour, 3, pc);
                HitMaterials::apply(*hit, float(column) / HitGrid::columns, float(row) / HitGrid::rows, pc);
                for (int k = 0; k < 3; ++k) worst = std::max(worst, std::abs(ours[k] - std::clamp(pc[k], 0.f, 1.f)));
            }
    }
    CHECK(worst < 6.f / 255);
    // The PC game at the first roof, whole and wounded to 30 of 100: even spots of its two pictures, by their pixel.
    MeHitPicture low;
    low.health = .3f;
    const float spots[][8] = {{280, 80, 27.7f, 21.9f, 64.1f, 16.3f, 15.3f, 23.2f}, {900, 680, 30.3f, 33.7f, 107.8f, 22.1f, 22.7f, 36.4f},
                              {120, 80, 21.2f, 18.6f, 60.7f, 9.f, 8.9f, 14.f}, {200, 680, 30.f, 31.2f, 100.2f, 14.8f, 15.f, 23.9f},
                              {520, 620, 48.7f, 53.7f, 156.9f, 48.5f, 49.7f, 76.1f}, {480, 660, 30.f, 33.4f, 105.9f, 25.8f, 26.4f, 42.3f}};
    for (const auto& s : spots) {
        float c[3] = {s[2] / 255, s[3] / 255, s[4] / 255};
        HitMaterials::apply(low, (s[0] + .5f) / 1280, (s[1] + .5f) / 720, c);
        for (int k = 0; k < 3; ++k) CHECK_NEAR(c[k] * 255, s[5 + k], 1.5f);
    }
    // The side of the blow: from the right, the right of the picture loses its green.
    float left[3], right[3];
    HitMaterials::left(blow, .1f, .5f, left);
    HitMaterials::left(blow, .9f, .5f, right);
    CHECK(right[1] < left[1] - .1f);
    CHECK_EQ(right[0], 1.f);
    // The lens: sharp at its focus, the most of the blur from 400 units behind it, nothing before it without near blur.
    MeHitPicture lens;
    lens.blur = .75f;
    CHECK(lens.lens() && lens.shown());
    CHECK_EQ(LensTerms::share(lens, 1600), 0.f);
    CHECK_NEAR(LensTerms::share(lens, 1800), .25f, 1.e-6f);
    CHECK_EQ(LensTerms::share(lens, 5000), .75f);
    CHECK_EQ(LensTerms::share(lens, 100), 0.f);
    // The grid covers the screen once.
    std::vector<uint16_t> corners(HitGrid::corners);
    HitGrid::indices(corners.data());
    std::vector<HitGrid::Vertex> grid(HitGrid::points);
    HitGrid::fill(none, grid.data());
    double area = 0;
    for (size_t i = 0; i < corners.size(); i += 3) {
        const auto &a = grid[corners[i]], &b = grid[corners[i + 1]], &c = grid[corners[i + 2]];
        area += std::abs((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y)) / 2;
    }
    CHECK_NEAR(float(area), 4.f, 1.e-5f);
}

TEST(me_transfer_decal_is_pulled_as_on_the_pc) {
    Camera cam;
    cam.x = 100; cam.y = -50; cam.z = 30;
    cam.yaw = .7f; cam.pitch = -.2f; cam.fov_y = 1.f; cam.zfar = 1000000.f;
    float m[16], pulled[16];
    camera_view_projection(cam, 960.f / 544.f, m);
    pull_decal(m, cam.znear, pulled);
    const auto clip = [](const float* a, const float p[3], int k) {
        return double(p[0])*a[k] + double(p[1])*a[4+k] + double(p[2])*a[8+k] + a[12+k];
    };
    for (float far : {60.f, 700.f, 9000.f}) {
        const float ahead[3] = {std::cos(cam.yaw)*std::cos(cam.pitch), std::sin(cam.yaw)*std::cos(cam.pitch), std::sin(cam.pitch)};
        const float p[3] = {cam.x + far*ahead[0], cam.y + far*ahead[1], cam.z + far*ahead[2]};
        const double w = clip(m, p, 3);
        CHECK_NEAR(w, far, far * 1e-3);
        for (int k : {0, 1, 3}) CHECK_NEAR(clip(pulled, p, k), clip(m, p, k), 1e-3);
        // Depth from 0 to 1: the PC number, for the near plane of the camera.
        CHECK_NEAR((clip(m, p, 2) - clip(pulled, p, 2)) / w / 2, 6e-5 * cam.znear / 10, 1e-7);
        CHECK(decal_distance(far) < far);
        CHECK_NEAR(10 / decal_distance(far) - 10 / far, 6e-5, 1e-6);
    }
}

TEST(me_transfer_decal_multiplies_the_light_of_the_frame) {
    // The short form against the light itself, for every code of the frame and factors from 0 to 4.
    float dark = 0, bright = 0, root_alone = 0;
    for (int code = 0; code < 256; ++code) {
        const float frame = code / 255.f;
        CHECK_EQ(int(std::lround(darken_frame(frame, 1) * 255)), code);
        CHECK_EQ(int(std::lround(brighten_frame(frame, 1) * 255)), code);
        for (float root = 0; root <= 2; root += .05f) {
            const float pc = std::min(1.f, xbox_linear_to_gamma_fast(xbox_gamma_to_linear_fast(frame) * root * root));
            if (root <= 1) {
                dark = std::max(dark, std::abs(darken_frame(frame, root) - pc) * 255);
                if (frame < .25f) root_alone = std::max(root_alone, std::abs(frame * root - pc) * 255);
            } else {
                bright = std::max(bright, std::abs(brighten_frame(frame, root) - pc) * 255);
            }
        }
    }
    std::printf("  decal: darker %.1f, brighter %.1f, the root alone in the dark %.1f\n", dark, bright, root_alone);
    CHECK(dark < 13 && root_alone > 15);
}

TEST(me_transfer_decal_on_glass_takes_the_place_of_the_glass) {
    std::vector<SceneDraw> draws(5);
    draws[2].flags = draws[3].flags = kSceneDecal | kSceneDecalOnGlass;
    CHECK_EQ(glass_under(draws, 2), size_t(1));
    CHECK_EQ(glass_under(draws, 3), size_t(1));
    SceneMaterial m;
    m.flags = kMaterialModulate;
    m.texture_index = 0;
    CHECK(multiplies_frame(m, draws[2]));
    CHECK(!multiplies_frame(m, draws[1]));  // the other surfaces that multiply stay as they were
}
