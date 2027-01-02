// Collision unit tests: synthetic triangles and boxes over the BVH and the
// UE3-style line/box/point queries. The real level probe is amr_collision.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include "core/collision_instanced.h"
#include "hull_reference.h"
#include "../../tools/hull_watch.h"
#include <random>
#include "pkg_builder.h"

#include "core/collision.h"
#include "core/hull_check.h"
#include "core/level_collision.h"
#include "core/linker.h"
#include "core/me_placement.h"
#include "core/pc_placement.h"
#include "core/me_runtime.h"
#include "core/mesh.h"
#include "core/test_switch.h"
#include "core/world.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;

namespace {

Vec3 v(float x, float y, float z) { return Vec3{x, y, z}; }

}  // namespace

// Optional GOG 41238 fixture: expanded boot packages and the Plaza checkpoint
// set from me_sp01_graph.py. Keep retail bytes out of the public unit suite.
TEST(collision_flight_plaza_mesh_lightmaps_and_alc3) {
    const char* plain = std::getenv("ME_PLAZA_PLAIN");
    if (!plain) return;
    MeRuntime runtime;
    auto& lk = runtime.linker;
    std::string why;
    const std::vector<std::string> levels{
        "Escape_p", "Escape_bac", "Escape_Ext_Lgts", "Escape_St1-Plaza_Slc",
        "Escape_St1-Plaza_Spt", "Escape_St1-Plaza_Aud", "Escape_St1-Plaza_Slc_Lgts",
        "Escape_Plaza", "Escape_Plaza_Spt", "Escape_Plaza_Art", "Escape_Plaza_Aud",
        "Escape_Plaza_LW", "Escape_Plaza_Bac", "Escape_Plaza_Lgts", "Edge_SB02_Mus", "Escape_LookAt"};
    std::vector<std::string> packages{"Core", "Engine", "GameFramework", "Ts", "Tp",
                                      "TdGame", "TdSharedContent", "TdSpContent"};
    packages.insert(packages.end(), levels.begin(), levels.end());
    for (const auto& name : packages) {
        auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", &why);
        CHECK(pkg);
        if (!pkg) return;
        lk.add_package(std::move(pkg));
    }
    CHECK(lk.link());
    CHECK(instantiate_all(lk, &runtime.instances));
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    instance_me_meshes(world);
    CHECK(world.adopt_levels(levels, &why));
    CollisionGeometry collision;
    size_t found = 0;
    for (auto* component : lk.objects()) {
        if (!component || !component->package || component->package->name() != "Escape_Plaza" ||
            !component->cls || component->cls->name != names().make("StaticMeshComponent") ||
            !me_placed_actor(component->outer)) continue;
        auto* asset = world.get_object(component, "StaticMesh");
        if (!asset || asset->package != component->package) continue;
        const auto id = asset->export_index + 1;
        if (id != 9831 && id != 9846 && id != 9853) continue;
        found |= id == 9831 ? 1 : id == 9846 ? 2 : 4;
        RenderMesh mesh;
        CHECK(load_static_mesh(lk, asset, &mesh, &why));
        if (!mesh.ok) continue;
        CHECK_EQ(mesh.vertices.size(), id == 9831 ? 2923u : id == 9846 ? 1155u : 1298u);
        CHECK_EQ(mesh.indices.size(), 3u * (id == 9831 ? 2550u : id == 9846 ? 980u : 1032u));
        CHECK_EQ(mesh.lightmap_channel, 0);
        CHECK_EQ(mesh.num_tex_coords, 2u);
        for (const auto& v : mesh.vertices) {
            CHECK(v.u >= 0 && v.u <= 1 && v.v >= 0 && v.v <= 1);
            CHECK(std::isfinite(v.u2) && std::isfinite(v.v2));
        }
        std::vector<MeLightMap> maps;
        CHECK(read_me_lightmaps(lk, component, &maps, &why));
        CHECK_EQ(maps.size(), id == 9831 ? 1u : 4u);
        if (!maps.empty()) {
            CHECK(maps[0].type == (id == 9846 ? MeLightMap::Type::Vertex : MeLightMap::Type::Atlas));
            if (id == 9846) CHECK_EQ(maps[0].directional.size(), mesh.vertices.size());
        }
        CHECK(collision.replace_static_mesh(lk, component));
    }
    CHECK_EQ(found, 7u);
    amrtest::TempDir dir("me-plaza-XXXXXX");
    const auto path = dir.path + "/Escape_Plaza.alc";
    LevelCollisionIdentity id;
    CHECK(level_collision_identity(lk, "Escape_Plaza", "", &id, &why, nullptr, 3));
    CollisionGeometry cooked, loaded;
    CHECK(cooked.cook_level_instanced(path, lk, "Escape_Plaza", id.key, id.sources, &why));
    CHECK_EQ(cooked.stats().missing_meshes, 0u);
    CHECK_EQ(cooked.stats().bad_exports, 0u);
    CHECK_EQ(cooked.stats().mesh_triangles, 167071u);
    CHECK(loaded.load_level_cooked(path, lk, id.key, id.sources, &why, 3));
    CHECK(cooked.same_triangles(loaded, &why));
}

TEST(collision_ray_hits_triangle) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(h.hit);
    CHECK_NEAR(h.time, 0.5, 1e-4);
    CHECK_NEAR(h.location.x, 0.0, 1e-4);
    CHECK_NEAR(h.location.y, 0.0, 1e-4);
    CHECK_NEAR(h.location.z, 0.0, 1e-4);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
    CHECK(h.source == CollisionSource::Synthetic);
}

TEST(collision_ray_returns_nearest_triangle) {
    CollisionGeometry g;
    g.add_triangle(v(-10, -10, 0), v(10, -10, 0), v(0, 10, 0));
    g.add_triangle(v(-10, -10, 5), v(10, -10, 5), v(0, 10, 5));
    g.finalize();
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 5.0, 1e-4);
    CHECK_NEAR(h.time, 0.25, 1e-4);
}

TEST(collision_ray_misses_outside_triangle) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK(!g.line_trace(v(10, 10, 10), v(10, 10, -10)).hit);
}

TEST(collision_ray_stops_at_segment_end) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, 1)).hit);
}

TEST(collision_box_sweep_hits_triangle_surface) {
    CollisionGeometry g;
    g.add_triangle(v(-4, -4, 0), v(4, -4, 0), v(0, 4, 0));
    g.finalize();
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0.5f, 0.5f, 0.5f));
    CHECK(h.hit);
    // The box centre stops half an extent above the plane: z = 0.5.
    CHECK_NEAR(h.location.z, 0.5, 1e-3);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
}

TEST(collision_box_sweep_side_hit) {
    CollisionGeometry g;
    // A vertical wall at x = 0 facing -X.
    g.add_triangle(v(0, -4, 0), v(0, 4, 0), v(0, 0, 4));
    g.finalize();
    const CollisionHit h = g.line_trace(v(-10, 0, 1), v(10, 0, 1), v(0.5f, 0.5f, 0.5f));
    CHECK(h.hit);
    CHECK_NEAR(h.location.x, -0.5, 1e-3);
    CHECK_NEAR(std::fabs(h.normal.x), 1.0, 1e-4);
}

TEST(collision_point_check_inside_and_outside) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK(g.point_check(v(0, 0, 0), v(0, 0, 0)));
    CHECK(!g.point_check(v(0, 0, 2), v(0.1f, 0.1f, 0.1f)));
    CHECK(g.point_check(v(0, 0, 0.05f), v(0.1f, 0.1f, 0.1f)));
    CollisionHit h;
    CHECK(g.point_check(v(0, 0, 0), v(0, 0, 0), &h));
    CHECK(h.hit);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
}

TEST(collision_box_primitive) {
    CollisionGeometry g;
    g.add_box(v(0, 0, 0), v(1, 1, 1));
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(12));
    const CollisionHit h = g.line_trace(v(0, 0, 5), v(0, 0, -5));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 1.0, 1e-4);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
    CHECK(g.point_check(v(0.9f, 0.9f, 0.9f), v(0.2f, 0.2f, 0.2f)));
    CHECK(!g.point_check(v(1.3f, 0.0f, 0.0f), v(0.1f, 0.1f, 0.1f)));
}

TEST(collision_flags_filter_zero_and_nonzero_extent) {
    CollisionGeometry g;
    g.add_triangle(v(-2, -2, 0), v(2, -2, 0), v(0, 2, 0), nullptr, nullptr,
                   CollisionSource::Synthetic, true, false);
    g.finalize();
    CHECK(g.line_trace(v(0, 0, 10), v(0, 0, -10)).hit);
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0.2f, 0.2f, 0.2f)).hit);
    CHECK(g.point_check(v(0, 0, 0), v(0, 0, 0)));
    CHECK(!g.point_check(v(0, 0, 0), v(0.2f, 0.2f, 0.2f)));
}

TEST(collision_bvh_many_triangles) {
    CollisionGeometry g;
    for (int i = 0; i < 40; ++i) {
        const float z = float(i) * 2.0f;
        g.add_triangle(v(-5, -5, z), v(5, -5, z), v(0, 5, z));
    }
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(40));
    const CollisionHit h = g.line_trace(v(0, 0, 100), v(0, 0, -1));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 78.0, 1e-3);
}

// Two faces in one place, front to back, as in Mall_HW_Art. The first of the package wins with each compiler: a shot of
// chapter 5 met the other one in a level that was cooked on the PC, and the play ended elsewhere.
TEST(collision_first_of_two_faces_in_one_place_wins_in_any_tree) {
    int wrong = 0;
    for (const int count : {2, 3, 5, 40, 333}) {
        CollisionGeometry g;
        for (const bool back : {false, true})
            for (int i = 0; i < count; ++i) {
                const float x = float(i * 7 % count) * 10.f;
                if (back) g.add_triangle(v(x, 0, 0), v(x, 5, 0), v(x + 5, 0, 0));
                else g.add_triangle(v(x, 0, 0), v(x + 5, 0, 0), v(x, 5, 0));
            }
        g.finalize();
        const float first = g.line_trace(v(1, 1, 10), v(1, 1, -10)).normal.z;
        CHECK(std::fabs(first) == 1.f);
        CollisionGeometry one;
        one.add_triangle(v(0, 0, 0), v(5, 0, 0), v(0, 5, 0));
        one.finalize();
        CHECK_EQ(first, one.line_trace(v(1, 1, 10), v(1, 1, -10)).normal.z);
        for (int i = 0; i < count; ++i) {
            const float x = float(i) * 10.f + 1;
            wrong += g.line_trace(v(x, 1, 10), v(x, 1, -10)).normal.z != first;
        }
    }
    CHECK_EQ(wrong, 0);
}

TEST(collision_empty_world_misses) {
    CollisionGeometry g;
    g.finalize();
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, -10)).hit);
    CHECK(!g.point_check(v(0, 0, 0), v(1, 1, 1)));
}

TEST(collision_degenerate_triangle_is_ignored) {
    CollisionGeometry g;
    g.add_triangle(v(0, 0, 0), v(1, 0, 0), v(2, 0, 0));
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(0));
}

TEST(collision_component_filter) {
    CollisionGeometry g;
    Object a, b, c;
    g.add_triangle(v(-5, -5, 5), v(5, -5, 5), v(0, 5, 5), &a, &a);
    g.add_triangle(v(-5, -5, 2), v(5, -5, 2), v(0, 5, 2), &a, &b);
    g.finalize();
    const CollisionHit all = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(all.hit);
    CHECK_NEAR(all.location.z, 5.0, 1e-4);
    const CollisionHit only_b = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &b);
    CHECK(only_b.hit);
    CHECK_NEAR(only_b.location.z, 2.0, 1e-4);
    CHECK(only_b.component == &b);
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &c).hit);
}

TEST(collision_vertex_pool_merges_exact_duplicates) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.add_triangle(v(1, -1, 0), v(3, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(2));
    // Two shared corners: six references resolve to four positions.
    CHECK_EQ(g.stats().vertices, size_t(4));
    CHECK_EQ(g.stats().triangles, size_t(2));
    CHECK(g.stats().bytes > 0);
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 0.0, 1e-4);
}

TEST(collision_groups_share_owner_fields) {
    CollisionGeometry g;
    Object actor, comp_a, comp_b;
    g.add_triangle(v(-5, -5, 0), v(5, -5, 0), v(0, 5, 0), &actor, &comp_a);
    g.add_triangle(v(-5, -5, 2), v(5, -5, 2), v(0, 5, 2), &actor, &comp_a);
    g.add_triangle(v(-5, -5, 4), v(5, -5, 4), v(0, 5, 4), &actor, &comp_b);
    g.finalize();
    CHECK_EQ(g.stats().groups, size_t(2));
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &comp_b);
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 4.0, 1e-4);
    CHECK(h.actor == &actor);
    CHECK(h.component == &comp_b);
    CHECK_EQ(h.triangle, int32_t(2));
}

TEST(collision_normal_filter_and_backface_cull) {
    CollisionGeometry g;
    // A ceiling wound downward (normal -Z) above a +Z floor.
    g.add_triangle(v(-5, 5, 5), v(5, 5, 5), v(0, -5, 5));
    g.add_triangle(v(-5, -5, 0), v(5, -5, 0), v(0, 5, 0));
    g.finalize();
    const CollisionHit all = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(all.hit);
    CHECK_NEAR(all.location.z, 5.0, 1e-4);
    CHECK(all.normal.z < -0.9f);
    // A floor query only accepts normals above WalkableFloorZ (0.7).
    const CollisionHit floor = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), nullptr, 0.7f);
    CHECK(floor.hit);
    CHECK_NEAR(floor.location.z, 0.0, 1e-4);
    CHECK(floor.normal.z > 0.9f);
    // The pawn sweeps cull a surface the move points away from: from below,
    // the +Z floor is a backface, so a culled upward trace misses it.
    CHECK(g.line_trace(v(0, 0, -1), v(0, 0, 1)).hit);
    CHECK(!g.line_trace(v(0, 0, -1), v(0, 0, 1), v(0, 0, 0), nullptr, -2.0f, true).hit);
}

TEST(collision_live_actor_and_component_enable_flags) {
    // A disabled component can retain both extent flags. It must neither block
    // motion nor steal the nearest trace/point result from the real floor.
    Class actor_class, component_class;
    Property actor_enable, component_enable;
    actor_enable.name = names().make("bCollideActors");
    component_enable.name = names().make("CollideActors");
    for (auto* p : {&actor_enable, &component_enable}) {
        p->pk = PropKind::Bool; p->bool_mask = 4; p->elem_size = 4;
    }
    actor_class.own_props = {&actor_enable};
    component_class.own_props = {&component_enable};
    uint32_t actor_flags = 4, component_flags = 0;
    Object actor, component;
    actor.cls = &actor_class; actor.props = reinterpret_cast<uint8_t*>(&actor_flags);
    component.cls = &component_class; component.props = reinterpret_cast<uint8_t*>(&component_flags);
    CollisionGeometry g;
    g.add_box(v(0, 0, 5), v(2, 2, 1), &actor, &component);
    g.add_triangle(v(-10, -10, 0), v(10, -10, 0), v(0, 10, 0));
    g.finalize();
    auto ray = [&] { return g.line_trace(v(0, 0, 10), v(0, 0, -10)); };
    auto box = [&] { return g.line_trace(v(0, 0, 10), v(0, 0, -10), v(.2f, .2f, .2f)); };
    CHECK(ray().component == nullptr);
    // An explicit component line check bypasses broadphase eligibility.
    CHECK(g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &component).component == &component);
    CHECK_NEAR(ray().location.z, 0, .001);
    CHECK(box().component == nullptr);
    CHECK(!g.point_check(v(0, 0, 6), v(.2f, .2f, .2f)));
    // No geometry rebuild: live collision changes must immediately apply.
    component_flags = 4;
    CHECK(ray().component == &component);
    CHECK(box().component == &component);
    CHECK(g.point_check(v(0, 0, 6), v(.2f, .2f, .2f)));
    actor_flags = 0;
    CHECK(g.line_trace(v(0, 0, 10), v(0, 0, -10), v(.2f, .2f, .2f), &component).actor == &actor);
    CHECK(ray().component == nullptr);
    CHECK(box().component == nullptr);
    CHECK(!g.point_check(v(0, 0, 6), v(.2f, .2f, .2f)));
    actor_flags = 4;
    CHECK(ray().actor == &actor);
    // A disabled owner must not leak its component into a multi-hit
    // query. Neighbouring packed bits cannot enable either gate.
    for (uint32_t flags : {8u, 12u, 8u, 4u}) {
        actor_flags = flags;
        std::vector<CollisionHit> hits;
        LineTraceQuery query;
        query.hits = &hits;
        const auto best = g.line_trace(v(0,0,10), v(0,0,-10), {}, nullptr,
                                       -2.f, false, SweepContact::Any, nullptr, &query);
        CHECK_EQ(hits.size(), (flags & 4) ? 2u : 1u);
        const auto single = ray();
        CHECK(best.actor == single.actor);
        CHECK(best.component == single.component);
        CHECK_EQ(best.triangle, single.triangle);
        CHECK_EQ(best.time, single.time);
        CHECK_EQ(best.normal.z, single.normal.z);
    }
}

TEST(collision_initial_edge_overlap_uses_minkowski_exit_normal) {
    CollisionGeometry g;
    // Face normal -Y, but the box overlaps through the triangle's left edge.
    g.add_triangle(Vec3{0,0,-10}, Vec3{10,0,-10}, Vec3{0,0,10});
    g.finalize();
    const Vec3 start{-.9f,0,0}, extent{1,1,1};
    auto escape = g.line_trace(start, Vec3{-2,.1f,0}, extent, nullptr,-2,true);
    CHECK(!escape.hit); // leaving the expanded edge despite facing into -Y
    auto inward = g.line_trace(start, Vec3{.2f,.1f,0}, extent, nullptr,-2,true);
    CHECK(inward.hit);
    CHECK_EQ(inward.time, 0.f);
    CHECK_NEAR(inward.normal.x, -1.f, 1e-6f);
    CHECK_NEAR(inward.normal.y, 0.f, 1e-6f);
    // Staying tangent to the edge must not authorize entering the face.
    auto tangent = g.line_trace(start, Vec3{-.9f,.1f,0}, extent, nullptr,-2,true);
    CHECK(tangent.hit);
    CHECK_NEAR(tangent.normal.y, -1.f, 1e-6f);
}

TEST(collision_flush_against_a_jamb_edge_slides_along_it) {
    // A wall face in the plane y=0 for x <= 0 (BlockingVolume_11's door jamb).
    // The box stands in the doorway with its -x face exactly on the jamb edge
    // (centre x=1, extent 1) and its y range across the face plane, which is the
    // state every slide along the wall ends in. Moving along the edge must not
    // touch the wall; only a move that heads past the edge may block.
    CollisionGeometry g;
    g.add_triangle(Vec3{-10,0,-10}, Vec3{0,0,-10}, Vec3{0,0,10});
    g.finalize();
    const Vec3 start{1,0,0}, extent{1,1,1};
    for (const float dy : {5.f, -5.f}) {
        const CollisionHit along = g.line_trace(start, Vec3{1, dy, 0}, extent, nullptr, -2, true);
        CHECK(!along.hit);  // along the jamb edge, the box never enters the wall
    }
    const CollisionHit jamb = g.line_trace(start, Vec3{-4, 5, 0}, extent, nullptr, -2, true);
    CHECK(jamb.hit);  // past the edge and into the wall
    CHECK_EQ(jamb.time, 0.f);
    CHECK_NEAR(jamb.normal.x, 1.f, 1e-6f);
    CHECK_NEAR(jamb.normal.y, 0.f, 1e-6f);
}

TEST(collision_empty_streamed_level_preserves_resident_bvh) {
    CollisionGeometry g;
    for (int i = 0; i < 20; ++i)
        g.add_triangle(v(-10, -10, float(i)), v(10, -10, float(i)), v(0, 10, float(i)));
    g.finalize();
    const auto before = g.line_trace(v(0, 0, 30), v(0, 0, -10));
    const auto bytes = g.stats().bytes;
    Linker lk; std::string why;
    CHECK(g.append_level(lk, "Empty", &why));
    const auto after = g.line_trace(v(0, 0, 30), v(0, 0, -10));
    CHECK_EQ(before.time, after.time); CHECK_EQ(before.triangle, after.triangle);
    CHECK_EQ(bytes, g.stats().bytes);
}

TEST(collision_repeat_floor_sweep_rechecks_filters_delta_and_reloaded_level) {
    amrtest::TempDir dir("amr-collision-repeat-XXXXXX");
    const auto path = dir.path + "/floor.alc";
    const std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
    LevelCollisionWorld world;
    Linker linker;
    auto load = [&](float z) {
        CollisionGeometry flat;
        flat.add_triangle({-20,-20,z}, {20,-20,z}, {0,20,z});
        flat.finalize();
        std::string error;
        CHECK(flat.save_level_instanced(path, linker, key, {}, &error));
        auto level = std::make_unique<CollisionGeometry>();
        CHECK(level->load_level_cooked(path, linker, key, {}, &error, 3));
        CHECK(world.adopt("floor", std::move(level)));
    };
    bool enabled = true;
    int calls = 0;
    CollisionActorFilter gate = [&](const Object*) { ++calls; return enabled; };
    LineTraceQuery query;
    query.filter = &gate;
    auto drop = [&](float dz, float height, float min_z) {
        const Vec3 delta{0,0,dz};
        return world.trace({0,0,10}, {0,0,10}, {1,1,height}, nullptr, min_z, true,
                           SweepContact::Blocking, &delta, &query);
    };
    load(0.f);
    const auto first = drop(-20, 1, .6f);
    CHECK(first.hit);
    CHECK_EQ(first.time, drop(-20, 1, .6f).time);
    CHECK_EQ(calls, 2);
    enabled = false;
    CHECK(!drop(-20, 1, .6f).hit);
    enabled = true;
    CHECK(!drop(-20, 1, 1.1f).hit);
    CHECK_EQ(drop(-10, 1, .6f).time, first.time * 2);
    CHECK(drop(-20, 2, .6f).time < first.time);
    CHECK_EQ(drop(-20, 1, .6f).time, first.time);
    world.drop("floor");
    CHECK(!drop(-20, 1, .6f).hit);
    load(4.f);
    const auto second = drop(-20, 1, .6f);
    CHECK(second.hit && second.time < first.time);
    CHECK_EQ(drop(-20, 1, .6f).time, second.time);
}

TEST(collision_nearby_leaves_match_full_walk_with_live_base_and_streaming) {
    amrtest::TempDir dir("amr-moving-floor-XXXXXX");
    const auto source = dir.path + "/Lift.upk";
    const auto path = dir.path + "/floor.alc";
    const std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
    amrtest::PkgBuilder pkg;
    const int core = pkg.import("Core", "Package", 0, "Core");
    const int object = pkg.import("Core", "Class", core, "Object");
    pkg.add_export(object, 0, 0, "Lift");
    pkg.add_export(object, 0, 1, "Component");
    const auto data = pkg.build();
    std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), data.size());

    Linker linker;
    std::string error;
    linker.add_package(Package::load_file(source, &error));
    CHECK(linker.link());
    auto* package = linker.packages().front().get();
    auto* actor = linker.resolve(package, 1);
    auto* component = linker.resolve(package, 2);
    Class mover;
    Class moving;  // the parent of InterpActor and KActor
    moving.name = names().make("DynamicSMActor");
    mover.name = names().make("InterpActor");
    mover.super = &moving;
    Property location;
    location.name = names().make("Location");
    location.pk = PropKind::Struct;
    location.elem_size = sizeof(Vec3);
    mover.own_props = {&location};
    Vec3 pose{512,0,4};
    actor->cls = &mover;
    actor->props = reinterpret_cast<uint8_t*>(&pose);
    LevelCollisionWorld world;
    auto load = [&](float z, int copies) {
        CollisionGeometry flat;
        // The mover is authored outside the short-sweep window.
        alc3::Cook cook;
        const alc3::LocalTriangle lift{{{-8,-8,0}, {8,-8,0}, {0,8,0}}, CollisionSource::StaticMesh};
        cook.meshes.push_back({lift});
        cook.placements.push_back({0, 1, 0, {1,0,0, 0,1,0, 0,0,1, 512,0,4}, {1,1,1}});
        flat.add_triangle({504,-8,4}, {520,-8,4}, {512,8,4}, actor, component, lift.source);
        // Coincident faces test rank ties. The dense variant overflows the
        // bounded leaf list and must take the full traversal.
        for (int i = -32; i <= 32; ++i) {
            const float x = float(i * 16);
            for (int j = 0; j < copies; ++j)
                flat.add_triangle({x-9,-9,z}, {x+9,-9,z}, {x,9,z});
        }
        flat.finalize();
        const std::vector<std::string> sources{package->name()};
        CHECK(flat.save_level_instanced(path, linker, key, sources, &error, &cook));
        auto level = std::make_unique<CollisionGeometry>();
        CHECK(level->load_level_cooked(path, linker, key, sources, &error, 3));
        CHECK(world.adopt("floor", std::move(level)));
    };
    auto compare = [&](float x, float dx) {
        const Vec3 from{x,0,12}, to{x+dx,0,-8}, extent{2,2,1};
        const auto expected = world.level("floor")->line_trace(from, to, extent, nullptr, .6f, true,
                                                               SweepContact::Blocking);
        const auto hit = world.trace(from, to, extent, nullptr, .6f, true, SweepContact::Blocking);
        CHECK_EQ(hit.hit, expected.hit);
        CHECK_EQ(hit.triangle, expected.triangle);
        CHECK_EQ(hit.mesh_triangle, expected.mesh_triangle);
        CHECK(hit.actor == expected.actor && hit.component == expected.component);
        CHECK(!std::memcmp(&hit.time, &expected.time, sizeof(float)));
        CHECK(!std::memcmp(&hit.depth, &expected.depth, sizeof(float)));
        CHECK(!std::memcmp(&hit.location, &expected.location, sizeof(Vec3)));
        CHECK(!std::memcmp(&hit.normal, &expected.normal, sizeof(Vec3)));
        return hit;
    };
    load(0, 2);
    const auto floor = compare(0, 0);
    CHECK(floor.hit && floor.actor == nullptr);
    for (int i = -160; i <= 160; ++i) compare(i * .75f, (i % 7) * .5f);
    pose = {0,0,4};
    CHECK(compare(0, 0).actor == actor);
    pose.z = -4;
    CHECK_EQ(compare(0, 0).time, floor.time);
    world.drop("floor");
    load(2, 32);
    CHECK(compare(0, 0).time < floor.time);
    compare(16, 1);
    actor->props = nullptr;
    actor->cls = nullptr;
}

TEST(collision_point_filter_keeps_searching_for_a_blocking_surface) {
    Object volume, floor;
    CollisionGeometry g;
    g.add_box({0, 0, 0}, {1, 4, 4}, &volume);
    g.add_box({0, 0, -1}, {4, 4, 1}, &floor);
    g.finalize();
    const CollisionActorFilter filter = [&](const Object* actor) { return actor != &volume; };
    const Vec3 extent{.2f, .2f, .2f};
    CHECK(g.point_check({1, 0, 2}, extent));
    CHECK(!g.point_check({1, 0, 2}, extent, nullptr, false, &filter));
    CollisionHit hit;
    CHECK(g.point_check({1, 0, 0}, extent, &hit, false, &filter));
    CHECK(hit.actor == &floor);
}

// Boxes with a leaning top, swept from outside. The reference (tests/unit/hull_reference.h) clips the sweep against the
// whole hull like the PC. Ours goes triangle by triangle and must give the same time and the same side.
// Box-like hulls of eight corners, cooked and loaded like the brushes of a level. Hull i stands at x = 1024 i.
struct HullLevel {
    using Meshes = std::vector<std::vector<std::array<Vec3, 3>>>;
    amrtest::TempDir dir{"amr-hull-sweep-XXXXXX"};
    Linker linker;
    CollisionGeometry level;
    std::unique_ptr<CollisionGeometry> spare;  // a second copy, for a world of levels
    std::vector<hull_reference::Hull> hulls;
    std::vector<alc3::LocalHull> lists;
    Meshes shapes;
    std::vector<Object*> actors;
    // How hull i stands, taken in turn, and as which kind of shape of a mesh the package holds it.
    std::vector<std::array<Vec3, 3>> stands{{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}};
    CollisionSource kind = CollisionSource::Brush;
    bool marked = false;  // cooked with the choice of the mesh written in, as the title is

    static hull_reference::V v(const Vec3& p) { return {p.x, p.y, p.z}; }

    explicit HullLevel(const std::vector<std::array<Vec3, 8>>& corners) {
        take(corners);
        cook(1024.f);
    }
    // The hulls of placed meshes.
    HullLevel(const std::vector<std::array<Vec3, 8>>& corners, std::vector<std::array<Vec3, 3>> how, bool policy)
        : stands(std::move(how)), kind(CollisionSource::Convex), marked(policy) {
        take(corners);
        cook(1024.f);
    }
    void take(const std::vector<std::array<Vec3, 8>>& corners) {
        namespace hr = hull_reference;
        for (const auto& p : corners) {
            constexpr int quads[6][4] = {{0,2,3,1}, {4,5,7,6}, {0,1,5,4}, {2,6,7,3}, {0,4,6,2}, {1,3,7,5}};
            auto& shape = shapes.emplace_back();
            std::vector<std::array<hr::V, 3>> sides;
            for (const auto& q : quads)
                for (const auto& t : {std::array<int, 3>{q[0], q[1], q[2]}, std::array<int, 3>{q[0], q[2], q[3]}}) {
                    shape.push_back({p[t[0]], p[t[1]], p[t[2]]});
                    sides.push_back({v(p[t[0]]), v(p[t[1]]), v(p[t[2]])});
                }
            hulls.push_back(hr::hull_of(sides));
            // The lists that the cook takes from the package.
            auto& hull = lists.emplace_back();
            const auto copy = [](const std::vector<hr::V>& from, std::vector<Vec3>* to) { for (const auto& d : from) to->push_back({d.x, d.y, d.z}); };
            copy(hulls.back().points, &hull.points), copy(hulls.back().faces, &hull.faces), copy(hulls.back().edges, &hull.edges);
            hull.box = {p[0], p[0]};
            for (const auto& c : p) {
                hull.box.lo = {std::min(hull.box.lo.x, c.x), std::min(hull.box.lo.y, c.y), std::min(hull.box.lo.z, c.z)};
                hull.box.hi = {std::max(hull.box.hi.x, c.x), std::max(hull.box.hi.y, c.y), std::max(hull.box.hi.z, c.z)};
            }
            for (uint32_t t = 0; t < 12; ++t) hull.triangles.push_back(t);
            hull.source = kind;
        }
    }
    static Vec3 turned(const std::array<Vec3, 3>& m, const Vec3& p) {
        return {p.x * m[0].x + p.y * m[1].x + p.z * m[2].x, p.x * m[0].y + p.y * m[1].y + p.z * m[2].y,
                p.x * m[0].z + p.y * m[1].z + p.z * m[2].z};
    }
    // Shapes that keep their place in the world, each with its own actor.
    explicit HullLevel(const Meshes& meshes) : shapes(meshes) { cook(0.f); }

    void cook(float apart) {
        const auto source = dir.path + "/Hull.upk", path = dir.path + "/hull.alc";
        // The key says which version of the file it is: with the lists of the hulls, as the cook of a level writes it.
        std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
        if (!lists.empty()) {
            key.assign(4, 0);
            key[0] = uint8_t(std::strlen(alc3::kSolidsAlgorithm));
            key.insert(key.end(), alc3::kSolidsAlgorithm, alc3::kSolidsAlgorithm + key[0]);
            while (key.size() % 8) key.push_back(0);
        }
        amrtest::PkgBuilder pkg;
        const int core = pkg.import("Core", "Package", 0, "Core");
        const int object = pkg.import("Core", "Class", core, "Object");
        for (size_t i = 0; i < shapes.size(); ++i) {
            pkg.add_export(object, 0, 0, "Volume" + std::to_string(i));
            pkg.add_export(object, 0, int(2 * i + 1), "Component");
        }
        const auto data = pkg.build();
        std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), data.size());
        std::string error;
        linker.add_package(Package::load_file(source, &error));
        CHECK(linker.link());
        auto* package = linker.packages().front().get();
        // The PC shape rules follow the version of the package.
        auto& summary = const_cast<PackageSummary&>(package->summary());
        summary.version = 536;
        summary.licensee = 43;
        CollisionGeometry flat;
        alc3::Cook cook;
        uint32_t first = 0;
        for (size_t i = 0; i < shapes.size(); ++i) {
            const float at = i * apart;
            auto* actor = actors.emplace_back(linker.resolve(package, int(2 * i + 1)));
            auto* component = linker.resolve(package, int(2 * i + 2));
            std::vector<alc3::LocalTriangle> mesh;
            const auto& m = stands[i % stands.size()];
            const Vec3 up{m[0].y * m[1].z - m[0].z * m[1].y, m[0].z * m[1].x - m[0].x * m[1].z, m[0].x * m[1].y - m[0].y * m[1].x};
            const bool mirrored = up.x * m[2].x + up.y * m[2].y + up.z * m[2].z < 0.f;
            for (auto t : shapes[i]) {
                // The package winds the sides of a mesh hull inward. A marked cook turns them, but not where a mirror does it.
                if (kind == CollisionSource::Convex && !(marked && !mirrored)) std::swap(t[1], t[2]);
                const size_t before = flat.triangle_count();
                Vec3 w[3];
                for (int k = 0; k < 3; ++k) w[k] = turned(m, t[k]), w[k].x += at;
                flat.add_triangle(w[0], w[1], w[2], actor, component, kind, true, true, marked ? 16 : 0);  // Group::MeshPolicy
                if (flat.triangle_count() != before) mesh.push_back({{t[0], t[1], t[2]}, kind});
            }
            if (mesh.empty()) continue;
            cook.placements.push_back({first, uint32_t(mesh.size()), uint32_t(cook.meshes.size()),
                                       {m[0].x, m[0].y, m[0].z, m[1].x, m[1].y, m[1].z, m[2].x, m[2].y, m[2].z, at, 0, 0}, {1,1,1}});
            first += uint32_t(mesh.size());
            cook.meshes.push_back(std::move(mesh));
            if (!lists.empty()) cook.hulls.push_back({lists[i]});
        }
        flat.finalize();
        const std::vector<std::string> sources{package->name()};
        CHECK(flat.save_level_instanced(path, linker, key, sources, &error, &cook));
        CHECK(level.load_level_cooked(path, linker, key, sources, &error, 3));
        spare = std::make_unique<CollisionGeometry>();
        CHECK(spare->load_level_cooked(path, linker, key, sources, &error, 3));
    }
    SweepHit sweep(size_t hull, Vec3 from, Vec3 move, Vec3 extent) const {
        from.x += hull * 1024.f;
        return level.line_trace(from, {from.x + move.x, from.y + move.y, from.z + move.z}, extent, nullptr, -2.f, true,
                                SweepContact::Blocking, &move);
    }
    SweepHit sweep_world(size_t shape, Vec3 from, Vec3 dir, Vec3 extent, float min_z, bool cull, Vec3 motion) const {
        const CollisionActorFilter filter = [&](const Object* actor) { return actor == actors[shape]; };
        LineTraceQuery query;
        query.filter = &filter;
        return level.line_trace(from, {from.x + dir.x, from.y + dir.y, from.z + dir.z}, extent, nullptr, min_z, cull,
                                SweepContact::Blocking, &motion, &query);
    }
};

// A level of Mirror's Edge that brings triangles only is refused by its name, and never built from the package instead.
TEST(collision_of_a_level_needs_its_solids) {
    std::array<Vec3, 8> box;
    for (int k = 0; k < 8; ++k) box[k] = {k & 1 ? 50.f : -50.f, k & 2 ? 50.f : -50.f, k & 4 ? 50.f : -50.f};
    const HullLevel with(std::vector<std::array<Vec3, 8>>{box}), without(with.shapes);
    std::string error;
    CHECK(with.level.require_solids("Hull", &error));
    CHECK(error.empty());
    CHECK(!without.level.require_solids("Hull", &error));
    CHECK(error.find("level Hull") != std::string::npos && error.find("solids") != std::string::npos);
    HullLevel bare(with.shapes);
    for (const unsigned format : {1u, 3u}) {
        LevelCollisionWorld world;
        world.format = format;
        error.clear();
        CHECK(!world.add(bare.linker, "Hull", &error));
        CHECK(error.find("level Hull") != std::string::npos);
        CHECK_EQ(world.size(), 0u);
    }
}

TEST(collision_hull_sweep_matches_the_pc_line_check) {
    namespace hr = hull_reference;
    std::mt19937 rng(7);
    const auto pick = [&](float lo, float hi) { return lo + (hi - lo) * float(rng() >> 8) / float(1 << 24); };
    std::vector<std::array<Vec3, 8>> corners;
    for (int i = 0; i < 48; ++i) {
        // The top leans by a hair up to 60 degrees, the sides stand or lean inwards by up to 20.
        const float turn = pick(0, 6.28f), lean = i % 3 == 0 ? .015f : i % 3 == 1 ? pick(.05f, .4f) : pick(.4f, 1.7f);
        const float x = pick(20, 90), y = pick(20, 90), z = pick(170, 220), in = i % 2 ? pick(.8f, .97f) : 1.f;
        auto& p = corners.emplace_back();
        for (int k = 0; k < 8; ++k) {
            const float shrink = k & 4 ? in : 1.f, px = (k & 1 ? x : -x) * shrink, py = (k & 2 ? y : -y) * shrink;
            p[k] = {px * std::cos(turn) - py * std::sin(turn), px * std::sin(turn) + py * std::cos(turn),
                    k & 4 ? z + py * lean : -z};
        }
    }
    const HullLevel scene(corners);
    const auto& [hulls, shapes] = std::tie(scene.hulls, scene.shapes);
    const auto v = HullLevel::v;

    const Vec3 extent{30, 30, 90};
    int hits = 0, hit_or_not = 0, time = 0, side = 0, flush_time = 0;
    for (int i = 0; i < 80000; ++i) {
        const int at = int(rng() % hulls.size());
        const auto& t = shapes[at][rng() % 12];
        const auto n = hr::unit(hr::cross(v(t[1]) - v(t[0]), v(t[2]) - v(t[0])));
        float a = pick(0, 1), b = pick(0, 1);
        if (a + b > 1) a = 1 - a, b = 1 - b;
        const hr::V on = v(t[0]) + (v(t[1]) - v(t[0])) * a + (v(t[2]) - v(t[0])) * b;
        hr::V from = on + hr::V{pick(-32, 32), pick(-32, 32), pick(-92, 92)};
        const float reach = extent.x * (std::fabs(n.x) + std::fabs(n.y)) + extent.z * std::fabs(n.z);
        from = from + n * (reach + pick(.1f, 12) - hr::dot(n, from - on));
        const bool flush = i % 4 == 0;
        if (flush) {
            // Flush with a second face, like feet at the height of a ledge beside a wall.
            const auto& o = shapes[at][rng() % 12];
            const auto m = hr::unit(hr::cross(v(o[1]) - v(o[0]), v(o[2]) - v(o[0])));
            const auto along = m - n * hr::dot(m, n);
            const float size = hr::dot(along, along), out = extent.x * (std::fabs(m.x) + std::fabs(m.y)) + extent.z * std::fabs(m.z);
            if (size < .2f) continue;
            from = from + along * ((pick(-.004f, .004f) - (hr::dot(m, from - v(o[0])) - out)) / size);
        }
        const float speed = pick(1, 25), angle = pick(0, 6.28f);
        const hr::V move = i % 3 == 0 ? hr::V{0, 0, i % 2 ? 37.f : -37.f}
                                      : hr::V{speed * std::cos(angle), speed * std::sin(angle), i % 3 == 1 ? 0.f : pick(-25, 15)};
        const auto pc = hr::line_check(hulls[at], from, from + move, v(extent));
        if (pc.kind != hr::Hit::Entry && !(pc.kind == hr::Hit::Miss && pc.enter < -1e30f)) continue;
        const auto hit = scene.sweep(at, {from.x, from.y, from.z}, {move.x, move.y, move.z}, extent);
        const bool expected = pc.kind == hr::Hit::Entry && pc.time < 1.f;
        hits += expected;
        // Flush with a face the ride slack decides between hit and no hit.
        if (hit.hit != expected) hit_or_not += !flush;
        else if (expected && std::fabs(hit.time - pc.time) * std::sqrt(hr::dot(move, move)) > .1f) ++(flush ? flush_time : time);
        else if (expected && hr::dot(v(hit.normal), pc.normal) < .99985f) ++side;
    }
    std::printf("  %d hits of the PC, differences: hit %d, time %d, time beside a flush face %d, normal %d\n",
                hits, hit_or_not, time, flush_time, side);
    CHECK(hits > 10000);
    // What is left grazes an edge by less than the contact skin, or meets a face and an edge plane within .1 unit: the
    // PC then answers with either. The two earlier forms of the rule gave 1.8 and 2.1 percent.
    CHECK(hit_or_not * 1000 < hits);
    CHECK(time * 1000 < hits);
    CHECK(flush_time * 1000 < hits);
    CHECK(side * 100 < hits);
}

// A press like the one on the training wall that dropped the player. The hull beside her begins at the height of her feet
// and its underside leans by a hair. She meets the side, the underside is no floor.
TEST(collision_underside_at_foot_height_is_no_floor) {
    namespace hr = hull_reference;
    // Turned by 5 degrees. The underside falls by .0052 along the wall and by .0286 across it.
    const float c = std::cos(.0868f), si = std::sin(.0868f);
    std::array<Vec3, 8> p;
    for (int k = 0; k < 8; ++k) {
        const float x = k & 1 ? 300.f : -300.f, y = k & 2 ? 14.f : 0.f;
        p[k] = {x * c - y * si, x * si + y * c, k & 4 ? 143.f : -.0052f * x - .0286f * y};
    }
    const HullLevel scene({p});
    const Vec3 extent{30, 30, 90}, press{-37.f * si, 37.f * c, 0.f};
    int sides = 0, floors = 0;
    for (float x = -200; x <= 200; x += 5)
        for (float sunk = -.3f; sunk < .3f; sunk += .01f) {
            // The corner of the box is .06 in front of the side.
            const float away = 30.f * (c + si) + .06f;
            const Vec3 at{x * c + away * si, x * si - away * c, 90.f - .0052f * (x - 30.f) - sunk};
            const auto pc = hr::line_check(scene.hulls[0], HullLevel::v(at), HullLevel::v({at.x + press.x, at.y + press.y, at.z}),
                                           HullLevel::v(extent));
            CHECK(pc.kind == hr::Hit::Entry && std::fabs(pc.normal.z) < .1f);
            const auto hit = scene.sweep(0, at, press, extent);
            CHECK(hit.hit);
            ++sides;
            floors += hit.normal.z > .1f;
        }
    std::printf("  %d sides on the PC, %d floors here\n", sides, floors);
    CHECK(sides > 3000);
    CHECK_EQ(floors, 0);
}

// A shutter that comes down through a crouched player. Past its middle and on the way out she may go on.
TEST(collision_box_leaves_a_closing_door_by_the_nearer_side) {
    namespace hr = hull_reference;
    std::array<Vec3, 8> p;
    for (int k = 0; k < 8; ++k) {
        const float x = k & 1 ? 8.27f : -8.27f;
        p[k] = {x, k & 2 ? 250.f : -250.f, (k & 4 ? 280.f : 0.f) - .00078f * x};
    }
    const HullLevel scene({p});
    const Vec3 extent{30, 30, 61};
    int out = 0, held = 0, wrong = 0;
    for (float x = -36; x <= 36; x += 3)
        for (float overlap : {.4f, 1.6f, 7.f, 40.f, 90.f})
            for (float dx : {-4.7f, -1.35f, 1.35f, 4.7f}) {
                const Vec3 at{x, 12.f, overlap - 61.f}, move{dx, .13f * dx, 0.f};
                const auto pc = hr::line_check(scene.hulls[0], HullLevel::v(at),
                                               HullLevel::v({at.x + move.x, at.y + move.y, at.z}), HullLevel::v(extent));
                const auto hit = scene.sweep(0, at, move, extent);
                if (pc.kind == hr::Hit::Miss) {
                    ++out;
                    wrong += hit.hit;
                } else if (pc.kind == hr::Hit::Inside) {
                    ++held;
                }
            }
    std::printf("  %d ways out on the PC, %d closed here\n", out, wrong);
    CHECK(out > 200 && held > 100);
    CHECK_EQ(wrong, 0);
}

// The air conditioner beside the first pipes of Jacknife, 79 by 126 by 286. A pull-up runs without collision and leaves the
// player 21 units deep in its side. She walks on along that side and must come out where the PC lets her.
TEST(collision_box_walks_out_of_a_hull_it_starts_in) {
    namespace hr = hull_reference;
    std::array<Vec3, 8> p;
    for (int k = 0; k < 8; ++k) p[k] = {k & 1 ? 39.4f : -39.4f, k & 2 ? 63.f : -63.f, k & 4 ? 143.25f : -143.25f};
    const HullLevel scene({p});
    const Vec3 extent{30, 30, 90};
    int out = 0, held = 0;
    for (float deep = .5f; deep < 45; deep += 1.7f)
        for (int turn = -20; turn <= 20; turn += 2) {
            const float yaw = turn * .017453f;
            Vec3 at{-69.4f + deep, -.6f, -107.f};
            for (int tick = 0; tick < 30; ++tick) {
                const Vec3 move{10.76f * std::sin(yaw), -10.76f * std::cos(yaw), 0.f};
                const auto pc = hr::line_check(scene.hulls[0], HullLevel::v(at),
                                               HullLevel::v({at.x + move.x, at.y + move.y, at.z}), HullLevel::v(extent));
                if (pc.kind != hr::Hit::Miss) break;  // she turned to a side that the PC closes
                const auto hit = scene.sweep(0, at, move, extent);
                ++out;
                held += hit.hit;
                at = {at.x + move.x, at.y + move.y, at.z};
            }
        }
    std::printf("  %d ways out on the PC, %d closed here\n", out, held);
    CHECK(out > 5000);
    CHECK_EQ(held, 0);
}

// Every run of the host asks this of each sweep of a pawn (tools/hull_watch.h). The same walks, through the watch: it has
// nothing to say, until each triangle decides alone who may leave. It must also find a box that goes into a hull.
TEST(collision_hull_watch_finds_a_player_who_is_held) {
    namespace hr = hull_reference;
    std::array<Vec3, 8> p;
    for (int k = 0; k < 8; ++k) p[k] = {k & 1 ? 39.4f : -39.4f, k & 2 ? 63.f : -63.f, k & 4 ? 143.25f : -143.25f};
    HullLevel scene({p});
    LevelCollisionWorld world;
    CHECK(world.adopt("Hull", std::move(scene.spare)));
    const auto walk = [&](HullWatch& watch) {
        for (float deep = .5f; deep < 45; deep += 1.7f)
            for (int turn = -20; turn <= 20; turn += 2) {
                const float yaw = turn * .017453f;
                Vec3 at{-69.4f + deep, -.6f, -107.f};
                for (watch.frame = 0; watch.frame < 30; ++watch.frame) {
                    const Vec3 move{10.76f * std::sin(yaw), -10.76f * std::cos(yaw), 0.f};
                    const Vec3 to{at.x + move.x, at.y + move.y, at.z};
                    CHECK(collision_world() == &watch);
                    SweepHit hit;
                    if (collision_world()->sweep_cylinder(at, to, 30, 90, &hit, &move)) break;
                    at = to;
                }
            }
    };
    auto* before = collision_world();
    {
        HullWatch watch(world);
        walk(watch);
        std::printf("  %ld sweeps, %ld began inside with a way out, %ld held, %ld sank\n", watch.count().sweeps,
                    watch.count().inside, watch.count().held, watch.count().sinks);
        CHECK(watch.count().inside > 2000);
        CHECK_EQ(watch.count().held + watch.count().sinks, 0);
        CHECK(watch.faults().empty());
    }
    CHECK(collision_world() == &world);
    {
        CHECK(!test_switch::set("no such switch"));
        CHECK(test_switch::set("exit_per_triangle"));
        HullWatch watch(world);
        walk(watch);
        test_switch::exit_per_triangle = false;
        std::printf("  each triangle alone: %ld held of %ld\n", watch.count().held, watch.count().inside);
        CHECK(watch.count().held > 0);
        CHECK(!watch.faults().empty() && watch.faults()[0].rfind("held ", 0) == 0);
    }
    set_collision_world(before);
    // The box stands beside the hull and ends 20 units in it. The PC stops it at the side.
    const auto sunk = hr::judge(scene.hulls, {-80, 0, 0}, {30, 0, 0}, {30, 30, 90}, 1.f, false);
    CHECK(sunk.sinks && !sunk.held);
    const auto stopped = hr::judge(scene.hulls, {-80, 0, 0}, {30, 0, 0}, {30, 30, 90}, (80 - 39.4f - 30) / 30, true);
    CHECK(!stopped.sinks && !stopped.held);
}

// Sweeps recorded while the automatic player crosses a level, kept outside the repository: NAME.geo holds the hulls in
// world space, NAME.rec one row per sweep and hull. ME_SWEEP_RECORDINGS is a list of NAMEs separated by colons.
// Against the reference of the PC function, no move may end deeper in a hull than it began, and a box that starts deep in
// a hull may not be held where the PC lets it go.
TEST(collision_recorded_sweeps_neither_sink_nor_hold) {
    namespace hr = hull_reference;
    const char* list = std::getenv("ME_SWEEP_RECORDINGS");
    if (!list) { std::puts("  SKIP needs ME_SWEEP_RECORDINGS"); return; }
    struct Row {
        uint32_t query; int32_t frame, line; uint32_t shape;
        uint8_t source, contact, cull, spare;
        Vec3 start, dir, motion, extent; float min_z;
    };
    static_assert(sizeof(Row) == 72);
    const auto v = HullLevel::v;
    std::stringstream names(list);
    for (std::string base; std::getline(names, base, ':');) {
        // An element is a closed surface. Its triangles follow each other.
        struct Shape { std::string name; std::vector<hr::Hull> hulls; };
        std::vector<Shape> shapes;
        HullLevel::Meshes meshes;
        std::ifstream geo(base + ".geo", std::ios::binary), rec(base + ".rec", std::ios::binary);
        CHECK(geo.good() && rec.good());
        uint32_t head[3];
        char name[96];
        while (geo.read(reinterpret_cast<char*>(head), sizeof head) && geo.read(name, sizeof name)) {
            auto& shape = shapes.emplace_back();
            shape.name = name;
            auto& mesh = meshes.emplace_back(head[2]);
            geo.read(reinterpret_cast<char*>(mesh.data()), std::streamsize(head[2] * sizeof mesh[0]));
            std::map<std::pair<std::array<float, 3>, std::array<float, 3>>, int> edges;
            int open = 0;
            std::vector<std::array<hr::V, 3>> sides;
            for (const auto& t : mesh) {
                sides.push_back({v(t[0]), v(t[1]), v(t[2])});
                for (int k = 0; k < 3; ++k) {
                    std::array<float, 3> a{t[k].x, t[k].y, t[k].z};
                    std::array<float, 3> b{t[(k + 1) % 3].x, t[(k + 1) % 3].y, t[(k + 1) % 3].z};
                    if (b < a) std::swap(a, b);
                    open += ++edges[{a, b}] & 1 ? 1 : -1;
                }
                if (open) continue;
                const auto hull = hr::hull_of(sides);
                const bool bent = hr::bent(hull);
                if (!bent) shape.hulls.push_back(hull);
                else shape.hulls.clear();
                sides.clear();
                edges.clear();
                if (bent) break;
            }
            if (open) shape.hulls.clear();
        }
        const HullLevel scene(meshes);
        int rows = 0, sunk = 0, deep = 0, held = 0, shown = 0;
        Row row;
        while (rec.read(reinterpret_cast<char*>(&row), sizeof row)) {
            if (row.contact != uint8_t(SweepContact::Blocking) || row.shape >= shapes.size() || shapes[row.shape].hulls.empty()) continue;
            if (hr::dot(v(row.motion), v(row.motion)) < 1e-6f) continue;
            const auto& shape = shapes[row.shape];
            const auto from = v(row.start), along = v(row.dir), half = v(row.extent);
            ++rows;
            const auto hit = scene.sweep_world(row.shape, row.start, row.dir, row.extent, row.min_z, row.cull, row.motion);
            const auto verdict = hr::judge(shape.hulls, from, along, half, hit.hit ? hit.time : 1.f, hit.hit);
            deep += verdict.way_out;
            sunk += verdict.sinks;
            held += verdict.held;
            if ((verdict.sinks || verdict.held) && shown++ < 8)
                std::printf("  %s frame %d line %d %s at %.2f %.2f %.2f move %.3f %.3f %.3f time %.4f\n", verdict.sinks ? "sinks" : "held",
                            row.frame, row.line, shape.name.c_str(), row.start.x, row.start.y, row.start.z,
                            row.motion.x, row.motion.y, row.motion.z, hit.hit ? hit.time : 1.f);
        }
        std::printf("  %s: %d sweeps, %d end deeper than on the PC, %d of %d ways out closed\n",
                    base.substr(base.rfind('/') + 1).c_str(), rows, sunk, held, deep);
        CHECK(rows > 900);
        CHECK_EQ(sunk, 0);
        CHECK_EQ(held, 0);
    }
}

// The hulls of placed meshes: as they are, turned, and mirrored, in a chapter and in a file cooked like the title. A pawn's
// move meets each of them where the model of the PC does (tests/unit/hull_reference.h), with the hull stood in the world.
TEST(collision_placed_mesh_hulls_meet_a_box_like_the_pc) {
    namespace hr = hull_reference;
    std::mt19937 dice(7);
    const auto roll = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(dice); };
    std::vector<std::array<Vec3, 8>> shapes(60);
    for (auto& shape : shapes) {
        const Vec3 size{roll(40, 150), roll(40, 150), roll(40, 150)};
        const float lean = roll(-.4f, .4f);
        for (int k = 0; k < 8; ++k) {
            const float x = k & 1 ? size.x : -size.x;
            shape[k] = {x, k & 2 ? size.y : -size.y, k & 4 ? size.z + lean * x : -size.z};
        }
    }
    // Yaw 37 and pitch 12 degrees, then the same with its first axis turned round.
    const float c = std::cos(.6458f), s = std::sin(.6458f), d = std::cos(.2094f), e = std::sin(.2094f);
    const std::array<Vec3, 3> plain{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}, rotated{{{c * d, s * d, e}, {-s, c, 0}, {-c * e, -s * e, d}}},
        mirrored{{{-c * d, -s * d, -e}, {-s, c, 0}, {-c * e, -s * e, d}}};
    const Vec3 half{30, 30, 90};
    for (const bool marked : {false, true}) {
        const HullLevel scene(shapes, {plain, rotated, mirrored}, marked);
        std::vector<hr::Hull> stood;
        for (size_t i = 0; i < shapes.size(); ++i) {
            std::vector<std::array<hr::V, 3>> sides;
            for (const auto& t : scene.shapes[i])
                sides.push_back({scene.v(HullLevel::turned(scene.stands[i % 3], t[0])), scene.v(HullLevel::turned(scene.stands[i % 3], t[1])),
                                 scene.v(HullLevel::turned(scene.stands[i % 3], t[2]))});
            stood.push_back(hr::hull_of(sides));
        }
        int met[3]{}, passed[3]{}, wrong[3]{}, sides = 0;
        float farthest = 0;
        for (int n = 0; n < 30000; ++n) {
            const size_t i = n % shapes.size();
            const Vec3 from{roll(-350, 350), roll(-350, 350), roll(-350, 350)};
            const Vec3 to{roll(-120, 120), roll(-120, 120), roll(-120, 120)};
            const Vec3 move{to.x - from.x, to.y - from.y, to.z - from.z};
            const auto pc = hr::line_check(stood[i], scene.v(from), scene.v(to), scene.v(half));
            // Starts that touch or lie inside have a case of their own, below.
            if (pc.kind == hr::Hit::Close || pc.kind == hr::Hit::Inside || pc.enter < .001f || pc.time > .999f) {
                if (pc.kind != hr::Hit::Miss) continue;
            }
            const auto hit = scene.sweep(i, from, move, half);
            const bool hits = pc.kind == hr::Hit::Entry;
            ++(hits ? met : passed)[i % 3];
            // A graze: the way through is shorter than the rounding of a place 60,000 units out.
            if (hits != hit.hit && std::fabs(pc.leave - pc.enter) < 1e-3f) continue;
            // How far apart the two places are, along the side that the PC meets.
            const float apart = hits && hit.hit ? std::fabs((hit.time - pc.time) * (move.x * pc.normal.x + move.y * pc.normal.y + move.z * pc.normal.z)) : 0.f;
            farthest = std::max(farthest, apart);
            const float along = hit.normal.x * pc.normal.x + hit.normal.y * pc.normal.y + hit.normal.z * pc.normal.z;
            // A marked file asks its hulls triangle by triangle: it meets the same hulls, at an edge up to 3 units late and
            // with another side. No file of the game has such a hull (the title is made of mesh triangles).
            wrong[i % 3] += hits != hit.hit || apart > (marked ? 3.f : .01f) || (hits && !marked && along < .9999f);
            sides += hits && hit.hit && along < .9999f;
        }
        std::printf("  %s: %d %d %d contacts, %d %d %d free ways; other answer plain %d, rotated %d, mirrored %d; at most %g apart, %d of another side\n",
                    marked ? "like the title" : "like a chapter", met[0], met[1], met[2], passed[0], passed[1], passed[2], wrong[0], wrong[1], wrong[2],
                    farthest, sides);
        for (int k = 0; k < 3; ++k) {
            CHECK(met[k] > 3000 && passed[k] > 100);
            CHECK_EQ(wrong[k], 0);
        }
    }
}

// A pawn's move (TdMove, MoveActor) meets a hull as a whole. Every answer is compared with the model of the PC: the box
// comes from outside, starts within a few hundredths of a side, or starts inside.
TEST(collision_pawn_move_meets_a_hull_like_the_pc) {
    std::mt19937 dice(11);
    const auto roll = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(dice); };
    std::vector<std::array<Vec3, 8>> shapes(40);
    for (size_t i = 0; i < shapes.size(); ++i) {
        const Vec3 size{roll(20, 150), roll(20, 150), roll(20, 150)};
        const float lean = i % 2 ? roll(-.5f, .5f) * std::min(1.f, size.z / size.x) : 0.f;
        for (int k = 0; k < 8; ++k) {
            const float x = k & 1 ? size.x : -size.x;
            shapes[i][k] = {x, k & 2 ? size.y : -size.y, k & 4 ? size.z + lean * x : -size.z};
        }
    }
    const HullLevel scene(shapes);
    const Vec3 half{30, 30, 90};
    LineTraceQuery query;
    query.td_move_extent = true;
    int kinds[4]{}, wrong[4]{}, flag = 0;
    float farthest = 0;
    for (int n = 0; n < 40000; ++n) {
        const size_t i = n % shapes.size();
        const Vec3 corner = shapes[i][7];
        Vec3 from{roll(-200, 200), roll(-200, 200), roll(-200, 200)}, move{roll(-22, 22), roll(-22, 22), roll(-6, 6)};
        if (n % 3 == 0) {
            from = {corner.x * roll(-1, 1), corner.y + half.y + roll(-.05f, .05f), roll(-40, 40)};
            move = {roll(-22, 22), n % 2 ? roll(-.02f, .02f) : roll(-1, 1), 0};
        }
        // The place in the level, and the hull seen from there: through the inverse of its matrix, with the rounding of the PC.
        const float at = i * 1024.f;
        const Vec3 start{from.x + at, from.y, from.z}, end{start.x + move.x, start.y + move.y, start.z + move.z};
        const PcHullSpace space({{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {at, 0, 0, 1}}}, {1, 1, 1});
        const Vec3 near = space.local(start), far = space.local(end);
        farthest = std::max(farthest, std::fabs(near.x - (start.x - at)));
        // hull_check_agrees_with_the_model_on_turned_hulls holds the function, and the bench holds it against the PC. A close
        // start hangs on the last bit of two parallel axes, so the model of the tests cannot stand here.
        const auto& list = scene.lists[i];
        const auto pc = box_hull_check({list.points.data(), uint32_t(list.points.size()), list.faces.data(), uint32_t(list.faces.size()),
                                        list.edges.data(), uint32_t(list.edges.size())}, space.axes, near, far, half);
        const Vec3 side = pc.kind == HullAnswer::Miss ? Vec3{} : space.world_normal(pc.normal);
        const auto hit = scene.level.line_trace(start, end, half, nullptr, -2.f, true, SweepContact::Blocking, &move, &query);
        ++kinds[pc.kind];
        const bool agree = pc.kind == HullAnswer::Miss
            ? !hit.hit : hit.hit && hit.time == pc.time && hit.normal.x == side.x && hit.normal.y == side.y && hit.normal.z == side.z;
        // An entry at the very end of the move is no contact for a level.
        wrong[pc.kind] += !agree && !(pc.kind == HullAnswer::Entry && pc.time > .9999f);
        flag += hit.hit && hit.start_penetrating != (pc.kind == HullAnswer::Inside);
    }
    std::printf("  %d pass, %d enter, %d close, %d inside; other answer: %d %d %d %d, flag %d; the matrix moves a place by up to %g\n", kinds[0],
                kinds[1], kinds[2], kinds[3], wrong[0], wrong[1], wrong[2], wrong[3], flag, farthest);
    CHECK(kinds[1] > 1000 && kinds[2] > 50 && kinds[3] > 1000);
    CHECK_EQ(wrong[0] + wrong[1] + wrong[2] + wrong[3], 0);
    CHECK_EQ(flag, 0);
}
