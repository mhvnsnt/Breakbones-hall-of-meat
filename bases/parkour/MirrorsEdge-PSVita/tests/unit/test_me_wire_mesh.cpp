#include "test.h"
#include "../../tools/me_diffuse_material.h"
#include "../../tools/me_wire_mesh.h"

namespace {
using namespace amr;
using namespace amr::me;

strip::Box box(Vec3 lo, Vec3 hi) {
    strip::Box b;
    b.add(lo);
    b.add(hi);
    return b;
}

// The share of the texels that the test at `least` keeps, for each mip.
std::vector<double> shares(const TextureData& t, float least) {
    std::vector<double> out;
    for (const auto& mip : t.mips) {
        std::vector<uint8_t> rgba;
        std::string error;
        CHECK(decode_texture_mip(mip, t.format, &rgba, &error));
        size_t kept = 0;
        for (size_t i = 3; i < rgba.size(); i += 4) kept += rgba[i] >= least * 255;
        out.push_back(double(kept) / (rgba.size() / 4));
    }
    return out;
}
}  // namespace

// A made-up net: wires two texels thick, eight texels apart, cut at one third as on the PC. The PC tests the mean
// of each texel of a mip against one third. The console tests the same mips of our mask against one half.
TEST(me_cutout_keeps_the_share_of_a_wire_in_every_mip) {
    constexpr int size = 64;
    constexpr float clip = .3333f;
    std::vector<float> net(size * size), ours(net.size());
    for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
        const bool wire = (x + y) % 8 < 2 || (x - y + size) % 8 < 2;
        net[y * size + x] = wire ? .9f : 0;
        ours[y * size + x] = graph::cutout_alpha(net[y * size + x], clip);
    }
    auto pc = encode_linear_bc1("net", std::vector<float>(size * size * 3, .5f), size, size), cooked = pc;
    graph::pack_alpha(pc, net);
    graph::pack_alpha(cooked, ours);
    const auto want = shares(pc, clip), got = shares(cooked, .5f);
    CHECK_EQ(want.size(), got.size());
    CHECK_NEAR(want[0], .4375, .001);
    CHECK(want.back() == 1);  // the whole net, far away
    for (size_t i = 0; i < want.size(); ++i) CHECK_NEAR(got[i], want[i], .02);
    // The test stays where it is, and nothing leaves the range of a texel.
    for (float c : {.1f, clip, .5f, .8f}) {
        CHECK_NEAR(graph::cutout_alpha(c, c), .5, 1e-6);
        CHECK(graph::cutout_alpha(0, c) >= 0 && graph::cutout_alpha(1, c) <= 1);
        CHECK_NEAR(graph::cutout_alpha(.5f, c), (graph::cutout_alpha(0, c) + graph::cutout_alpha(1, c)) / 2, 1e-6);
    }
}

TEST(me_wire_mesh_joins_the_panels_of_one_straight_fence) {
    const std::vector<strip::Box> panels{
        box({0, 100, 0}, {250, 111, 260}), box({600, 100, 0}, {850, 111, 260}), box({254, 100, 0}, {596, 111, 260}),
        box({850, 111, 0}, {861, 400, 260}),   // around the corner
        box({0, 140, 0}, {250, 151, 260}),     // a second fence behind the first
        box({1000, 100, 0}, {1250, 111, 260})};  // further on
    const auto alike = [](size_t, size_t) { return true; };
    using Fences = std::vector<std::vector<size_t>>;
    CHECK(wire::fences(panels, alike) == (Fences{{0, 1, 2}, {3}, {4}, {5}}));
    CHECK(wire::fences(panels, [](size_t i, size_t k) { return i != 1 && k != 1; }) ==
          (Fences{{0, 2}, {1}, {3}, {4}, {5}}));
    CHECK(wire::fences({}, alike).empty());
}

TEST(me_wire_mesh_joined_draw_keeps_its_triangles) {
    vita::SceneData scene;
    for (int d = 0; d < 2; ++d) {
        vita::SceneDraw draw;
        draw.material_index = 0;
        draw.first_vertex = uint32_t(scene.vertices.size());
        draw.first_index = uint32_t(scene.indices.size());
        draw.vertex_count = 4;
        draw.index_count = 6;
        for (int v = 0; v < 4; ++v) scene.vertices.emplace_back().x = float(10 * d + v);
        for (uint16_t i : {0, 1, 2, 2, 1, 3}) scene.indices.push_back(i);
        scene.draws.push_back(draw);
    }
    auto other = scene;
    wire::join_last_draw(scene);
    CHECK_EQ(scene.draws.size(), 1u);
    CHECK_EQ(scene.draws[0].vertex_count, 8u);
    CHECK_EQ(scene.draws[0].index_count, 12u);
    const float want[] = {0, 1, 2, 2, 1, 3, 10, 11, 12, 12, 11, 13};
    for (size_t j = 0; j < 12; ++j) CHECK_EQ(scene.vertices[scene.indices[j]].x, want[j]);
    other.draws[1].material_index = 1;
    bool refused = false;
    try { wire::join_last_draw(other); } catch (const std::runtime_error&) { refused = true; }
    CHECK(refused && other.draws.size() == 2);
}
