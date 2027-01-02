#include <cmath>
#include <cstdio>
#include <vector>

#include "test.h"
#include "vita/me_mesh_level.h"

using namespace amr;
using namespace amr::vita;

namespace {
// LODInfo of SK_TKY_Cop_Patrol and CH_TKY_Cop_SWAT, then of the SCAR-L.
constexpr AliceLevelRule kBody[] = {{.3f, .02f}, {.15f, .02f}};
constexpr AliceLevelRule kRifle[] = {{.07f, .02f}};

LevelView view_of(float horizontal_degrees) {
    Camera camera;
    camera_set_view(camera, {100, -200, 50}, {0, 16384, 0}, horizontal_degrees, 960.f / 544.f);
    return LevelView::from(camera, 544.f);
}

// PC 0x01091bf0 written out again in double: clip W, the larger screen axis, 1/320.
double pc_size(double radius, double depth, double horizontal_degrees) {
    const double t = std::tan(horizontal_degrees * M_PI / 360);
    const double across = 960 / 2. * (1 / t), down = 544 / 2. * (960. / 544 / t);
    return std::max(across, down) * radius / std::max(depth, 1.) * .003125;
}
int pc_level(double size, int drawn, const AliceLevelRule* rules, int count) {
    for (int level = count; level > 0; --level)
        if (double(rules[level - 1].factor) + (level < drawn ? double(rules[level - 1].hysteresis) : 0) > size) return level;
    return 0;
}
}  // namespace

TEST(me_mesh_level_follows_the_pc_table) {
    size_t cases = 0;
    std::printf("    fov  radius  level 0 to 1  level 1 to 2  level 2 to 0 when nearer\n");
    for (float fov : {50.f, 75.f, 85.f, 90.f, 100.f}) {
        const auto view = view_of(fov);
        for (float radius : {60.f, 95.f, 110.f, 194.44f}) {
            // The distance where the size is exactly a threshold, and both sides of it.
            auto at = [&](double threshold) { return pc_size(radius, 1, fov) / threshold; };
            std::printf("    %3.0f  %6.2f  %12.1f  %12.1f  %12.1f\n", fov, radius, at(.3), at(.15), at(.32));
            for (double threshold : {.3, .15, .32, .17}) {
                for (double nudge : {-1e-3, -1e-5, 1e-5, 1e-3}) {
                    const double depth = at(threshold) * (1 + nudge);
                    // Yaw 16384 looks along +Y. A step to the side changes the distance, not the depth.
                    const NpcSphere sphere{{100 + 300, float(-200 + depth), 50 - 40}, radius};
                    const float size = me_level_size(sphere, view);
                    CHECK(std::abs(size / pc_size(radius, depth, fov) - 1) < 2e-6);
                    for (int drawn : {0, 1, 2}) {
                        CHECK_EQ(me_choose_level(size, drawn, kBody, 2), pc_level(pc_size(radius, depth, fov), drawn, kBody, 2));
                        ++cases;
                    }
                }
            }
        }
    }
    CHECK_EQ(cases, 5u * 4 * 4 * 4 * 3);
}

TEST(me_mesh_level_hysteresis_only_delays_the_detailed_mesh) {
    // Going away: 0, 1, 2 at the thresholds themselves.
    CHECK_EQ(me_choose_level(.3f, 0, kBody, 2), 0);
    CHECK_EQ(me_choose_level(.2999f, 0, kBody, 2), 1);
    CHECK_EQ(me_choose_level(.15f, 1, kBody, 2), 1);
    CHECK_EQ(me_choose_level(.1499f, 1, kBody, 2), 2);
    // Coming back: level 2 leaves at once for 1, and 1 leaves at once for 0.
    CHECK_EQ(me_choose_level(.15f, 2, kBody, 2), 1);
    CHECK_EQ(me_choose_level(.31f, 1, kBody, 2), 0);
    // Only a mesh drawn at level 2 has to pass .32 to get its detail back.
    CHECK_EQ(me_choose_level(.31f, 2, kBody, 2), 1);
    CHECK_EQ(me_choose_level(.3201f, 2, kBody, 2), 0);
    CHECK_EQ(me_choose_level(.0699f, 0, kRifle, 1), 1);
    CHECK_EQ(me_choose_level(.07f, 1, kRifle, 1), 0);
    CHECK_EQ(me_choose_level(0.f, 0, nullptr, 0), 0);
    // Behind the eye the depth is one unit: the mesh keeps its detail.
    CHECK_EQ(me_choose_level(me_level_size({{100, -900, 50}, 95}, view_of(85)), 0, kBody, 2), 0);
}

TEST(me_mesh_level_bounds_without_a_physics_asset) {
    AliceMesh mesh;
    mesh.bones.resize(1);
    mesh.bones[0].ref.pos = {1, 2, 3};
    mesh.bounds_min = {-10, 0, 0};
    mesh.bounds_max = {10, 20, 40};
    mesh.bounds_radius = 25;
    Mat4 placement;
    placement.m[0] = 0, placement.m[1] = 2;   // X to 2Y
    placement.m[4] = -2, placement.m[5] = 0;  // Y to -2X
    placement.m[10] = 2;
    placement.m[12] = 1000;
    const auto sphere = me_mesh_bounds(mesh, {{Quat{}, {1, 2, 13}}}, placement);
    CHECK_NEAR(sphere.center.x, 980, 1e-3);
    CHECK_NEAR(sphere.center.y, 0, 1e-3);
    CHECK_NEAR(sphere.center.z, 60, 1e-3);
    CHECK_NEAR(sphere.radius, 50, 1e-3);
    NpcSphere none;
    MePhysicsBounds physics;
    physics.read(nullptr, mesh);
    CHECK(!physics.bounds({{Quat{}, {}}}, placement, &none));
}

TEST(me_mesh_level_distant_uses_depth_and_keeps_near_edge) {
    const LevelView view{{0,0,0},{1,0,0},480};
    CHECK(!distant_mesh({{1500,5000,0},10}, view));
    CHECK(!distant_mesh({{1600,0,0},100}, view));
    CHECK(!distant_mesh({{-2000,0,0},10}, view));
    CHECK(!distant_mesh({{2000,0,0},0}, view));
    CHECK(distant_mesh({{1601,0,0},100}, view));
    CHECK(!distant_mesh({{1601,0,0},100}, {}));
}

TEST(me_mesh_level_prop_uses_authored_levels_and_returns_to_full_detail) {
    const LevelView view{{0,0,0},{1,0,0},480};
    const std::vector<AliceLevelRule> rules{{.3f,.02f},{.15f,.02f}};
    CHECK_EQ(prop_level({{2500,0,0},100}, view, 0, rules), 2);
    CHECK_EQ(prop_level({{2500,0,0},350}, view, 0, rules), 1);
    CHECK_EQ(prop_level({{2500,0,0},600}, view, 2, rules), 0);
    CHECK_EQ(prop_level({{1500,0,0},100}, view, 2, rules), 0);
    CHECK_EQ(prop_level({{2500,0,0},100}, view, 0, {}), 0);
}
