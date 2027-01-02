#include <filesystem>
#include <fstream>
#include <vector>

#include "host/vsk_write.h"
#include "test.h"
#include "vita/alice_file.h"

using namespace amr;
using namespace amr::vita;

// The red of a weapon is a row that no section draws. An older file has none, and nothing turns red.
TEST(me_loi_glow_row_belongs_to_the_material_of_its_name) {
    const uint32_t red = kMeLoiGlow | 80u << 8;
    const std::vector<AliceMaterial> rows = {{0, 0, "sight"}, {1, kAliceTwoSided, "gun"}, {2, red, "gun"}};
    CHECK_EQ(loi_glow_row(rows, 0), -1);
    CHECK_EQ(loi_glow_row(rows, 1), 2);
    CHECK_EQ(loi_glow_row(rows, 2), -1);
    CHECK_EQ(loi_glow_row(rows, 3), -1);
    CHECK_EQ(loi_glow_row({{0, 0, "gun"}}, 0), -1);
    CHECK_EQ(loi_glow_channel(red, 0), 10.f);
    CHECK_EQ(loi_glow_channel(red, 1), 0.f);
    CHECK_EQ(loi_glow_channel(red, 2), 0.f);
}

// Runner Vision takes a body from its paint to its paint times the colour. Without the flag nothing moves.
TEST(me_loi_tint_goes_from_the_paint_to_the_colour) {
    const uint32_t red = kMeLoiTint | 255u << 8;
    CHECK_EQ(loi_tint_channel(red, 0, 1.f), 1.f);
    CHECK_EQ(loi_tint_channel(red, 1, 0.f), 1.f);
    CHECK_NEAR(loi_tint_channel(red, 1, .25f), .75f, 1e-6f);
    CHECK_EQ(loi_tint_channel(red, 2, 1.f), 0.f);
    CHECK_EQ(loi_tint_channel(kAliceMasked, 2, 1.f), 1.f);
}

TEST(me_level_file_header_round_trip) {
    SkelMesh source;
    source.bones.resize(1);
    source.bones[0].name = "Hips";
    source.vertices.resize(3);
    for (int i = 0; i < 3; ++i) {
        source.vertices[size_t(i)].pos = {float(i), float(i == 1), 0};
        source.vertices[size_t(i)].weight[0] = 255;
    }
    source.indices = {0, 1, 2};
    source.sections = {{nullptr, 0, 0, 3}};
    source.bounds_radius = 7;
    const auto file = (std::filesystem::temp_directory_path() / "me_level_file.vsk").string();
    CHECK(alice_level_file("characters/cop-patrol.vsk", 2) == "characters/cop-patrol.l2.vsk");
    std::string error;
    AliceMesh plain, light;
    CHECK(write_vita_mesh(source, {{"m"}}, file, &error));
    CHECK(load_alice_mesh(file, &plain, &error));
    CHECK_EQ(plain.levels, 0);
    CHECK_EQ(plain.bounds_radius, 0.f);
    // Nothing moves in the file of a mesh without levels: the spare words stay zero.
    std::ifstream in(file, std::ios::binary);
    std::vector<char> bytes(112);
    in.read(bytes.data(), 112);
    in.close();
    for (size_t i = 92; i < 112; ++i) CHECK_EQ(int(bytes[i]), 0);
    CHECK(write_vita_mesh(source, {{"m"}}, file, &error, {1, 3, .3f, .02f}));
    CHECK(load_alice_mesh(file, &light, &error));
    CHECK_EQ(light.level, 1);
    CHECK_EQ(light.levels, 3);
    CHECK_EQ(light.rule.factor, .3f);
    CHECK_EQ(light.rule.hysteresis, .02f);
    CHECK_EQ(light.bounds_radius, 7.f);
    CHECK_EQ(light.vertices.size(), plain.vertices.size());
    std::filesystem::remove(file);
}
