#include <cmath>
#include <limits>

#include "test.h"
#include "core/me_flare_proxy.h"
#include "vita/flare_picture.h"
#include "../../tools/me_flare_cook.h"

TEST(me_flare_cook_mip_byte_saturates_and_rounds) {
    using amr::me::flare_round_byte;
    volatile float above = 1.002f;
    CHECK_EQ(std::lround(above * 255), 256L);
    CHECK_EQ(flare_round_byte(above), 255);
    CHECK_EQ(flare_round_byte(-1.f), 0);
    CHECK_EQ(flare_round_byte(std::numeric_limits<float>::quiet_NaN()), 0);
    CHECK_EQ(flare_round_byte(std::numeric_limits<float>::infinity()), 255);
    CHECK_EQ(flare_round_byte(-std::numeric_limits<float>::infinity()), 0);
    CHECK_EQ(flare_round_byte(0.f), 0);
    CHECK_EQ(flare_round_byte(1.f), 255);
    // Compare the old conversion at each rounding boundary and its neighbours.
    for (int i = 0; i < 255; ++i) {
        const float half = (i + .5f) / 255.f;
        for (float v : {std::nextafter(half, 0.f), half, std::nextafter(half, 1.f)})
            CHECK_EQ(flare_round_byte(v), uint8_t(std::lround(v * 255)));
    }
}

TEST(me_flare_cook_ring_byte_saturates_after_downsampling) {
    // The smaller image can exceed the maximum sampled at the original size.
    volatile float above = std::nextafter(1.f, 2.f);
    CHECK_EQ(std::ceil(above * 255), 256.f);
    CHECK_EQ(amr::me::flare_ring_byte(above), 255);
    CHECK_EQ(amr::me::flare_ring_byte(1.f), 255);
    CHECK_EQ(amr::me::flare_ring_byte(.5f), 128);
    CHECK_EQ(amr::me::flare_ring_byte(0.f), 0);
    CHECK_EQ(amr::me::flare_ring_byte(-1.f), 0);
    CHECK_EQ(amr::me::flare_ring_byte(std::numeric_limits<float>::quiet_NaN()), 0);
    CHECK_EQ(amr::me::flare_ring_byte(std::numeric_limits<float>::infinity()), 255);
}

namespace {
using namespace amr;
using namespace amr::vita;

FlareCurve always(std::vector<float> v) { FlareCurve c; c.width = int(v.size()); c.values = std::move(v); return c; }

// One white square of a picture that ends at half its width, and one small round one across the middle.
FlareFile sun() {
    FlareFile f;
    FlareImage image;
    image.side = 4, image.levels = 1;
    image.blocks.assign(FlareImage::bytes(4, 1), 0);
    for (int i = 0; i < FlareImage::rings / 2; ++i) image.most[size_t(i)] = 255;
    f.images.push_back(image);
    FlareMaterial m;
    m.image[0] = 0;
    m.power = 2;
    m.spin[0] = .05f;
    m.inside = {{FlareStep::Occlusion, 0}, {FlareStep::Intensity, 0}, {FlareStep::Multiply, 0}};
    m.outside = {{FlareStep::Constant, .5f}};
    f.materials.push_back(m);
    FlareLook look;
    look.name = "Sun";
    look.box = 100;
    look.seen.scale = 100;
    look.seen.values = {0, 1};
    FlareElement e;
    e.size[0] = e.size[1] = 1;
    e.source_color = 1;
    e.curves = {always({1}), always({1, 1, 1}), always({0}), always({1, .5f, 0}), always({1}), always({1, 1, 1}), always({1, 1, 1}), always({1})};
    look.elements.push_back(e);
    e.ray = 1;
    look.elements.push_back(e);
    f.looks.push_back(look);
    return f;
}

Camera eye() { Camera c; c.x = c.y = c.z = 0; c.yaw = c.pitch = 0; return c; }

MeFlare ahead(const Camera& c, float right) {
    const auto a = camera_axes(c);
    MeFlare f;
    f.look = "Sun";
    f.at = {a.forward.x * 1000 + a.right.x * right, a.forward.y * 1000 + a.right.y * right, a.forward.z * 1000 + a.right.z * right};
    return f;
}

TEST(me_flare_file_comes_back_the_same) {
    const auto data = sun().write();
    FlareFile f;
    CHECK(f.read(data));
    CHECK(f.write() == data);
    CHECK(f.find("Sun") != nullptr);
    CHECK(f.find("Moon") == nullptr);
    for (size_t cut : {size_t(0), size_t(3), data.size() / 2, data.size() - 1})
        CHECK(!f.read({data.begin(), data.begin() + long(cut)}));
    auto longer = data;
    longer.push_back(0);
    CHECK(!f.read(longer));
}

TEST(me_flare_follows_the_share_of_the_screen_its_box_fills) {
    const auto file = sun();
    const auto c = eye();
    const FlareView view(c, 16.f / 9);
    const auto light = [&](float seen) {
        FlarePicture p;
        p.add(file, file.looks[0], ahead(c, 0), view, seen, 0, 1);
        return p.vertices.empty() ? 0.f : p.vertices[0].light[0];
    };
    CHECK_EQ(light(0), 0.f);
    CHECK_NEAR(light(.005f), .25, 1e-6);
    CHECK_NEAR(light(.01f), .5, 1e-6);
    CHECK_NEAR(light(.5f), .5, 1e-6);
}

TEST(me_flare_elements_lie_on_the_line_through_the_middle) {
    const auto file = sun();
    const auto c = eye();
    const FlareView view(c, 16.f / 9);
    FlarePicture p;
    const auto flare = ahead(c, 200);
    p.add(file, file.looks[0], flare, view, 1, 0, 1);
    CHECK_EQ(p.batches.size(), size_t(1));
    CHECK_EQ(p.vertices.size(), size_t(24));  // the picture is dark near its corners: twelve corners each
    CHECK_EQ(p.indices.size(), size_t(60));
    float x[2]{};
    for (size_t i = 0; i < 24; ++i) x[i / 12] += p.vertices[i].x / 12;
    CHECK_NEAR(x[0], view.place(flare.at)[0], 1e-5);
    CHECK_NEAR(x[1], -x[0], 1e-5);
    CHECK(x[0] > 0);
    CHECK_NEAR(p.vertices[0].light[1], .5 * .25, 1e-6);  // the colour twice
    // Behind the eye, and too many of them.
    p.clear();
    p.add(file, file.looks[0], ahead(c, 0), FlareView([&] { auto b = c; b.yaw += 3.14159265f; return b; }(), 1), 1, 0, 1);
    CHECK(p.vertices.empty());
    for (int i = 0; i < 200; ++i) p.add(file, file.looks[0], flare, view, 1, 0, 1);
    CHECK(p.vertices.size() <= size_t(FlarePicture::most_vertices) && p.indices.size() <= size_t(FlarePicture::most_indices));
    CHECK(p.screens <= FlarePicture::most_screens && p.screens > FlarePicture::most_screens / 2);
    CHECK(p.indices.size() == p.batches[0].count && p.vertices.size() == p.indices.size() / 30 * 12);
}

TEST(me_flare_uber_separates_same_texture_veils) {
    auto file = sun();
    auto& look = file.looks[0];
    look.elements[0].size[0] = look.elements[0].size[1] = 8.f;
    look.elements[1].size[0] = look.elements[1].size[1] = .1f;
    const auto c = eye();
    const FlareView view(c, 16.f / 9);
    FlarePicture plain, split;
    split.split_veils = true;
    for (auto* p : {&plain, &split}) p->add(file, look, ahead(c, 0), view, 1, 0, 1);
    CHECK(plain.indices == split.indices);
    CHECK_EQ(plain.batches.size(), size_t(1));
    CHECK_EQ(split.batches.size(), size_t(2));
    CHECK(split.batches[0].veil && !split.batches[1].veil);
    CHECK_EQ(split.batches[0].count, split.batches[1].first);
}

TEST(me_flare_cone_and_reach) {
    MeFlare f;
    f.at = {0, 0, 0};
    f.facing = {1, 0, 0}, f.up = {0, 0, 1};
    CHECK_EQ(flare_cone(f, {-500, 0, 0}), 1.f);  // no cone, no reach: from everywhere
    f.radius = 100;
    CHECK_EQ(flare_cone(f, {101, 0, 0}), 0.f);
    CHECK_EQ(flare_cone(f, {99, 0, 0}), 1.f);
    f.radius = 0, f.outer_cone = 60, f.inner_cone = 20, f.cone_fudge = 1;
    const auto from = [&](float degrees) { const float a = degrees / 57.29578f; return flare_cone(f, {100 * std::cos(a), 100 * std::sin(a), 0}); };
    CHECK_EQ(from(0), 1.f);
    CHECK_NEAR(from(40), .5, 1e-3);
    CHECK_EQ(from(70), 0.f);
    CHECK_EQ(from(180), 0.f);
}

TEST(me_flare_steps_blink_like_the_material) {
    // If(sin(time) >= 0) 3 else 1, and a broken list gives no light.
    const std::vector<FlareStep> blink = {{FlareStep::Time, 0}, {FlareStep::Sine, 1}, {FlareStep::Constant, 0}, {FlareStep::Constant, 3},
                                          {FlareStep::Constant, 2}, {FlareStep::Constant, 1}, {FlareStep::If, .0001f}};
    FlareInputs in;
    in.time = .25f;
    CHECK_EQ(flare_strength(blink, in), 3.f);
    in.time = .75f;
    CHECK_EQ(flare_strength(blink, in), 1.f);
    CHECK_EQ(flare_strength({{FlareStep::Add, 0}}, in), 0.f);
}
}  // namespace

TEST(me_flare_attach_precedes_display_and_preserves_manual_state) {
    using namespace amr::flare;
    const Template t{7, {{3.f, 4.f, .25f, 900.f}}};
    Component c{2, 3, 0x81, {}};
    attach(c, nullptr);
    CHECK_EQ(c.depth_group, 2);
    CHECK_EQ(c.flags, 0x81u);
    attach(c, &t);
    CHECK_EQ(c.flags, 0x83u);
    CHECK_EQ(c.depth_group, 7);
    CHECK(c.cone == t.cone);
    CHECK(!shown(c.detail, 0, 3));
    CHECK(!shown(c.detail, 1, 2));
    c.flags &= ~2u;
    for (int i = 0; i < 64; ++i) CHECK(shown(c.detail, 1, 3));
    CHECK_EQ(c.flags, 0x81u);
    c.flags = 0x82;
    attach(c, &t);
    CHECK_EQ(c.flags, 0x82u);
}
