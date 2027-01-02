#include "core/hull_check.h"
#include "hull_reference.h"
#include "test.h"

#include <cmath>
#include <limits>
#include <cstdio>
#include <random>
#include <vector>

using namespace amr;

namespace {
struct Box {
    std::vector<Vec3> points, faces{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, edges{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Box(Vec3 lo, Vec3 hi) {
        for (int k = 0; k < 8; ++k) points.push_back({k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z});
    }
    HullAnswer check(Vec3 from, Vec3 move, Vec3 half, float limit = 1.f) const {
        const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        return box_hull_check({points.data(), uint32_t(points.size()), faces.data(), 3, edges.data(), 3}, axes, from,
                              {from.x + move.x, from.y + move.y, from.z + move.z}, half, limit);
    }
};
constexpr Vec3 kHalf{30, 30, 90};
}  // namespace

// 00DD1C8D..00DD1D85. The wall is the side y = 0 of a box, she stands on its + side and runs along it.
TEST(hull_check_contact_side_compares_each_triangle_at_most_once) {
    const uint16_t sides[]{4, 2, 1, 0, 3};
    const float score[]{.75005f, .75f, .6f, .75f, .2f};
    unsigned calls = 0;
    CHECK_EQ(hull_contact_side(sides, 5, [&](unsigned i) { ++calls; return score[i]; }), 1u);
    CHECK_EQ(calls, 5u);
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    calls = 0;
    CHECK_EQ(hull_contact_side(sides, 5, [&](unsigned i) { ++calls; return i == 4 ? nan : score[i]; }), 4u);
    CHECK_EQ(calls, 1u);
    CHECK_EQ(hull_contact_side(nullptr, 0, [&](unsigned) { ++calls; return 0.f; }), 0u);
    CHECK_EQ(calls, 1u);
}

TEST(hull_check_unordered_particle_move_keeps_the_inside_contact) {
    Box b({-1,-1,-1}, {1,1,1});
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const Vec3 at{nan,nan,nan};
    const auto ray = ray_hull_check({b.points.data(), 8, b.faces.data(), 3, b.edges.data(), 3}, at, at);
    const auto box = b.check(at, at, kHalf);
    for (const auto& result : {ray, box}) {
        CHECK(result.kind == HullAnswer::Inside && result.time == 0.f);
        CHECK(std::isnan(result.normal.x) && std::isnan(result.normal.y) && std::isnan(result.normal.z));
    }
}

TEST(hull_check_a_close_start_counts_only_for_a_creeping_move) {
    const Box wall({-500, -200, -200}, {500, 0, 200});
    const auto at = [&](float gap, float dy, float dx = -22) { return wall.check({0, 30 + gap, 0}, {dx, dy, 0}, kHalf); };
    const auto hit = at(.004f, -.008f);
    CHECK(hit.kind == HullAnswer::Close);
    CHECK(hit.time == 0.f);
    CHECK(hit.normal.y > .99f && std::fabs(hit.normal.x - .05f) < .001f);  // against the move
    CHECK(at(.004f, -.02f).kind == HullAnswer::Entry);                    // towards the wall, no creeping
    CHECK(at(.004f, 0.f).kind == HullAnswer::Miss);                       // along the wall
    CHECK(at(.004f, .005f).kind == HullAnswer::Miss);                     // away from it
    CHECK(at(.02f, -.008f).kind == HullAnswer::Miss);                     // too far to count, too slow to arrive
}

TEST(hull_check_a_start_inside_stops_or_leaves_by_the_nearer_side) {
    const Box wall({-500, -200, -200}, {500, 0, 200});
    const auto along = wall.check({0, 29.9f, 0}, {-22, 0, 0}, kHalf);
    CHECK(along.kind == HullAnswer::Inside);
    CHECK(along.time == 0.f);
    CHECK(along.normal.x == 1.f);
    CHECK(wall.check({0, 29.9f, 0}, {0, 5, 0}, kHalf).kind == HullAnswer::Miss);     // straight out
    CHECK(wall.check({0, 29.9f, 0}, {4, 5, 0}, kHalf).kind == HullAnswer::Inside);   // more than 26 degrees off
    CHECK(wall.check({0, -150, 0}, {0, 5, 0}, kHalf).kind == HullAnswer::Inside);    // the far side is nearer
}

// Each answer is that of 0x0102ece0 for the same numbers, with the inverse root of the processor of the recordings. A wall that is one triangle, and her box.
TEST(hull_check_a_box_meets_one_triangle_like_the_pc) {
    const Vec3 wall[3] = {{-100, 0, -100}, {100, 0, -100}, {0, 0, 150}}, axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const struct {
        const char* name;
        Vec3 from, move;
        HullAnswer::Kind kind;
        float time;
        Vec3 normal;
    } rows[] = {
        {"reaches the wall", {0, 40, 0}, {0, -20, 0}, HullAnswer::Entry, .5f, {0, 1, 0}},
        {"reaches it at its edge", {90, 50, 120}, {-40, -60, 0}, HullAnswer::Entry, .333333343f, {0, 1, 0}},
        {"close and creeping", {0, 30.00005f, 0}, {-22, -5e-5f, 0}, HullAnswer::Close, 0, {.0499376133f, .998752356f, 0}},
        {"not close enough", {0, 30.001f, 0}, {-22, -5e-5f, 0}, HullAnswer::Miss, 1, {0, 0, 0}},
        {"inside, along the wall", {0, 29.9f, 0}, {-22, 0, 0}, HullAnswer::Inside, 0, {1, 0, 0}},
        {"inside, the nearer side in front", {0, 29.9f, 0}, {4, 5, 0}, HullAnswer::Miss, 1, {0, 0, 0}},
        {"inside, the far side in front", {0, 29.9f, 0}, {4, -5, 0}, HullAnswer::Inside, 0, {-.624695003f, .780868769f, 0}},
        {"inside at a corner", {110, 10, -150}, {3, -7, 9}, HullAnswer::Inside, 0, {-.254456669f, .593732238f, -.763370037f}},
        {"beside the wall", {0, 31, 0}, {-22, 0, 0}, HullAnswer::Miss, 1, {0, 0, 0}},
    };
    for (const auto& row : rows) {
        const Vec3& f = row.from;
        const auto got = box_triangle_check(wall, axes, f, {f.x + row.move.x, f.y + row.move.y, f.z + row.move.z}, kHalf);
        const bool right = got.kind == row.kind && got.time == row.time && got.normal.x == row.normal.x && got.normal.y == row.normal.y && got.normal.z == row.normal.z;
        if (!right) std::printf("    %s: kind %d time %.9g normal %.9g %.9g %.9g\n", row.name, got.kind, got.time, got.normal.x, got.normal.y, got.normal.z);
        CHECK(right);
    }
}

// Turned and leaning hulls against the test model, which was written apart from this function.
TEST(hull_check_agrees_with_the_model_on_turned_hulls) {
    namespace hr = hull_reference;
    std::mt19937 dice(7);
    const auto roll = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(dice); };
    int count[4]{}, wrong = 0;
    for (int n = 0; n < 60000; ++n) {
        // A box with a leaning top, turned about z by the axes of the mover.
        const float yaw = n % 3 ? roll(0, 6.28f) : 0.f, c = std::cos(yaw), s = std::sin(yaw);
        const Vec3 axes[3] = {{c, s, 0}, {-s, c, 0}, {0, 0, 1}};
        const Vec3 size{roll(5, 150), roll(5, 150), roll(5, 150)};
        const float lean = n % 2 ? roll(-.5f, .5f) : 0.f;
        std::vector<Vec3> points, faces, edges;
        hr::Hull model;
        const auto world = [&](Vec3 p) {
            return hr::V{p.x * axes[0].x + p.y * axes[0].y, p.x * axes[1].x + p.y * axes[1].y, p.z};
        };
        for (int k = 0; k < 8; ++k) {
            const float x = k & 1 ? size.x : -size.x;
            points.push_back({x, k & 2 ? size.y : -size.y, k & 4 ? size.z + lean * x : -size.z});
        }
        const float up = 1.f / std::sqrt(1 + lean * lean);
        faces = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-lean * up, 0, up}};
        edges = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {up, 0, lean * up}};
        for (const auto& p : points) model.points.push_back(world(p));
        for (const auto& p : faces) model.faces.push_back(world(p));
        for (const auto& p : edges) model.edges.push_back(world(p));
        // Near a side half of the time, with a slow part towards it.
        Vec3 from{roll(-250, 250), roll(-250, 250), roll(-250, 250)}, move{roll(-25, 25), roll(-25, 25), roll(-25, 25)};
        if (n % 2 == 0 && n % 3 == 0) {
            from.x = size.x + kHalf.x + roll(-.02f, .02f);
            from.y *= .3f;
            from.z *= .3f;
            move.x = roll(-.02f, .02f);
        }
        const auto ours = box_hull_check({points.data(), 8, faces.data(), 4, edges.data(), 4}, axes, from,
                                         {from.x + move.x, from.y + move.y, from.z + move.z}, kHalf);
        const auto a = world(from), b = world({from.x + move.x, from.y + move.y, from.z + move.z});
        const auto pc = hr::line_check(model, a, b, {kHalf.x, kHalf.y, kHalf.z});
        const float size_of = std::sqrt(ours.normal.x * ours.normal.x + ours.normal.y * ours.normal.y + ours.normal.z * ours.normal.z);
        const auto normal = world(ours.normal);
        ++count[ours.kind];
        const bool agree = int(ours.kind) == int(pc.kind) &&
                           (pc.kind == hr::Hit::Miss || (std::fabs(ours.time - pc.time) < 1e-4f &&
                                                         hr::dot(normal, pc.normal) > .999f * size_of));
        wrong += !agree;
    }
    std::printf("  %d pass, %d enter, %d close, %d inside, %d differ\n", count[0], count[1], count[2], count[3], wrong);
    CHECK(count[0] > 5000 && count[1] > 1000 && count[2] > 100 && count[3] > 1000);
    CHECK_EQ(wrong, 0);
}

// The PC's own 0x00dd3a30 on two shapes made for this test, without a size: rows of the function bench. Shape 0 is a hull with
// a leaning top, shape 1 a box element turned by 37 degrees.
TEST(hull_check_a_line_answers_as_on_the_pc) {
    static const struct { int shape; Vec3 start, end; bool hit; float time; Vec3 normal; } rows[] = {
    {0, {49.25f, 58.f, 88.5f}, {49.25f, 58.f, 126.75f}, false, 1.f, {0.f, 0.f, 0.f}},
    {0, {-13.75f, 106.5f, 44.75f}, {160.25f, -92.75f, -9.25f}, true, 0.333751559f, {0.f, 1.f, 0.f}},
    {0, {17.5f, 17.75f, -146.f}, {-113.25f, -53.f, 125.f}, true, 0.317343146f, {0.f, 0.f, -1.f}},
    {0, {-136.25f, 71.25f, -108.25f}, {47.f, -89.5f, -149.5f}, false, 1.f, {0.f, 0.f, 0.f}},
    {0, {-116.25f, -68.25f, 144.75f}, {149.f, -50.5f, 138.5f}, false, 1.f, {0.f, 0.f, 0.f}},
    {0, {71.25f, -70.75f, 132.25f}, {76.25f, 112.f, 118.f}, false, 1.f, {0.f, 0.f, 0.f}},
    {0, {-55.5f, -80.25f, -106.25f}, {-55.5f, -80.25f, 31.f}, false, 1.f, {0.f, 0.f, 0.f}},
    {0, {71.25f, -39.f, -57.f}, {127.5f, -4.5f, -55.25f}, true, 0.f, {-0.852138221f, -0.522644699f, -0.0265109669f}},
    {0, {81.75f, -106.25f, 142.5f}, {81.75f, -106.25f, 103.5f}, false, 1.f, {0.f, 0.f, 0.f}},
    {0, {115.f, -32.f, 23.5f}, {-196.25f, -108.75f, -95.75f}, true, 0.0481927507f, {1.f, 0.f, 0.f}},
    {0, {-121.5f, 61.5f, 129.f}, {176.75f, -37.25f, -43.5f}, true, 0.40222612f, {-0.242535621f, 0.f, 0.970142484f}},
    {0, {-135.5f, -108.25f, 146.f}, {13.5f, -22.5f, -78.75f}, true, 0.795918345f, {0.f, -1.f, 0.f}},
    {0, {130.5f, -10.75f, -23.5f}, {-177.75f, 99.75f, -140.25f}, true, 0.0989456177f, {1.f, 0.f, 0.f}},
    {0, {190.5f, -11.25f, -3.5f}, {91.75f, -5.f, -62.75f}, true, 0.916455626f, {1.f, 0.f, 0.f}},
    {0, {-141.5f, -29.5f, 146.5f}, {184.f, 30.5f, -0.25f}, true, 0.534246504f, {-0.242535621f, 0.f, 0.970142484f}},
    {0, {77.75f, 39.25f, 78.f}, {-54.75f, 49.f, -65.75f}, true, 0.f, {0.67690748f, -0.0498101786f, 0.734380782f}},
    {0, {18.75f, -59.75f, 51.5f}, {-14.75f, 76.f, 44.25f}, true, 0.145488024f, {0.f, -1.f, 0.f}},
    {0, {75.25f, 114.25f, 137.f}, {7.25f, 7.f, -100.25f}, true, 0.692307651f, {0.f, 1.f, 0.f}},
    {0, {32.25f, 39.75f, -23.75f}, {49.5f, 66.f, 41.f}, true, 0.f, {-0.23969464f, -0.36475265f, -0.899723232f}},
    {0, {-122.75f, -111.5f, -10.5f}, {-48.f, 26.75f, 27.f}, true, 0.517179012f, {0.f, -1.f, 0.f}},
    {0, {38.5f, 15.25f, 137.25f}, {187.25f, 26.f, -44.75f}, true, 0.308525741f, {-0.242535621f, 0.f, 0.970142484f}},
    {0, {-10.25f, 34.75f, 31.25f}, {97.5f, -91.75f, 78.f}, true, 0.f, {-0.624201238f, 0.732820928f, -0.270825118f}},
    {0, {-74.25f, 24.f, -3.25f}, {175.5f, -30.25f, -133.25f}, true, 0.f, {-0.871007144f, 0.189197749f, 0.453377068f}},
    {0, {37.75f, 35.25f, 57.f}, {91.5f, -105.25f, -4.5f}, true, 0.f, {-0.330735952f, 0.864528358f, 0.378423452f}},
    {1, {183.f, -43.5f, 105.f}, {58.f, 102.5f, -81.25f}, false, 1.f, {0.f, 0.f, 0.f}},
    {1, {136.25f, -5.5f, -119.75f}, {-122.5f, -82.5f, -122.25f}, false, 1.f, {0.f, 0.f, 0.f}},
    {1, {46.25f, -94.75f, 77.5f}, {94.5f, 76.f, 91.f}, true, 0.404551774f, {0.600000024f, -0.800000012f, 0.f}},
    {1, {169.75f, 109.75f, 37.5f}, {169.75f, 109.75f, -119.25f}, false, 1.f, {0.f, 0.f, 0.f}},
    {1, {-117.5f, -30.25f, -12.5f}, {72.25f, 58.25f, -124.75f}, false, 1.f, {0.f, 0.f, 0.f}},
    {1, {17.5f, -30.f, -114.75f}, {38.75f, -30.25f, 55.f}, true, 0.499263614f, {0.f, 0.f, -1.f}},
    {1, {185.f, 106.75f, -128.25f}, {185.f, 106.75f, -61.25f}, false, 1.f, {0.f, 0.f, 0.f}},
    {1, {-8.5f, -35.f, 71.25f}, {167.25f, -28.25f, -62.75f}, true, 0.f, {0.f, 0.f, 1.f}},
    {1, {78.75f, 69.25f, 22.75f}, {-81.5f, -39.25f, 104.5f}, true, 0.0752716064f, {0.800000012f, 0.600000024f, 0.f}},
    {1, {-179.75f, -19.f, -78.75f}, {-179.75f, -19.f, -68.75f}, false, 1.f, {0.f, 0.f, 0.f}},
    {1, {-165.75f, -53.f, 136.5f}, {74.75f, 2.f, -134.f}, true, 0.418811023f, {-0.800000012f, -0.600000024f, 0.f}},
    {1, {199.5f, 61.5f, 117.5f}, {-140.75f, 67.5f, -23.25f}, true, 0.396500349f, {0.800000012f, 0.600000024f, 0.f}},
    {1, {-121.5f, -115.5f, 98.5f}, {184.25f, 23.75f, -109.f}, true, 0.294072807f, {-0.800000012f, -0.600000024f, 0.f}},
    {1, {82.25f, -118.f, 81.25f}, {-32.5f, 1.f, 33.25f}, true, 0.510515094f, {0.600000024f, -0.800000012f, 0.f}},
    {1, {94.5f, 7.f, -33.5f}, {169.75f, -48.25f, 15.5f}, true, 0.0714285746f, {0.f, 0.f, -1.f}},
    {1, {96.5f, -57.f, 98.75f}, {50.25f, -26.75f, 38.75f}, true, 0.837343633f, {0.600000024f, -0.800000012f, 0.f}},
    {1, {-184.f, 21.25f, -114.75f}, {88.5f, 26.75f, 33.5f}, true, 0.675047159f, {-0.600000024f, 0.800000012f, 0.f}},
    {1, {-2.5f, 8.75f, 120.f}, {22.f, 39.f, -24.f}, true, 0.208333328f, {0.f, 0.f, 1.f}},
    {1, {134.25f, -49.5f, -117.75f}, {-96.25f, -34.25f, 117.f}, true, 0.39966777f, {0.600000024f, -0.800000012f, 0.f}},
    {1, {62.f, 61.75f, 68.5f}, {-199.5f, 106.5f, -56.25f}, true, 0.f, {0.f, 0.f, 1.f}},
    {1, {84.5f, 27.5f, 88.75f}, {-136.25f, -1.25f, -149.75f}, true, 0.f, {0.f, 0.f, 1.f}},
    {1, {-26.f, -46.5f, 70.5f}, {-51.f, 23.25f, 77.25f}, true, 0.f, {0.f, 0.f, 1.f}},
    {1, {63.f, -7.f, 18.5f}, {63.f, -7.f, -127.25f}, true, 0.f, {0.f, 0.f, 1.f}},
    {1, {50.5f, -2.f, -13.25f}, {52.25f, 27.5f, -3.5f}, true, 0.f, {0.f, 0.f, 1.f}},
    };
    const float up = 1.f / std::sqrt(1.0625f);
    std::vector<Vec3> points;
    for (int k = 0; k < 8; ++k) points.push_back({k & 1 ? 100.f : -100.f, k & 2 ? 40.f : -40.f, k & 4 ? (k & 1 ? 85.f : 35.f) : -60.f});
    const Vec3 faces[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-.25f * up, 0, up}}, edges[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {up, 0, .25f * up}};
    const BoxElement box{{{.8f, .6f, 0}, {-.6f, .8f, 0}, {0, 0, 1}, {20, -10, 30}}, {80, 40, 60}};
    int inside = 0;
    for (const auto& r : rows) {
        const auto got = r.shape ? ray_element_check(box, r.start, r.end) : ray_hull_check({points.data(), 8, faces, 4, edges, 4}, r.start, r.end);
        CHECK_EQ(got.kind != HullAnswer::Miss, r.hit);
        if (!r.hit) continue;
        inside += r.time == 0.f;
        CHECK_EQ(got.kind == HullAnswer::Inside, r.time == 0.f);
        CHECK_NEAR(got.time, r.time, 1e-6f);
        CHECK_NEAR(got.normal.x, r.normal.x, 1e-6f);
        CHECK_NEAR(got.normal.y, r.normal.y, 1e-6f);
        CHECK_NEAR(got.normal.z, r.normal.z, 1e-6f);
    }
    CHECK_EQ(inside, 12);
}

TEST(hull_any_nan_checks_the_inputs_when_the_sum_is_unordered) {
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    for (float x : {0.f, 1.f, -inf, inf, nan})
        for (float y : {0.f, -1.f, -inf, inf, nan}) {
            const bool want = std::isnan(x) || std::isnan(y);
            CHECK_EQ(any_nan({x, y, 0}), want);
            CHECK_EQ(any_nan({0, x, y}), want);
            CHECK_EQ(any_nan({0, 0, x}, {y, 0, 0}), want);
            CHECK_EQ(any_nan({}, {0, x, y}), want);
        }
}
