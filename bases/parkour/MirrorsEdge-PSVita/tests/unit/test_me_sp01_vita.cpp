#include "lift_tracks.h"
#include "core/component_time.h"
#include "core/test_switch.h"
#include "core/ai_arrival.h"
#include "core/template_copy.h"
#include "tree_text.h"
#include "core/mesh.h"
#include "core/perf.h"
#include "vita/scene_batch.h"
#include "automation/me_route.h"
#include "../../tools/me_host_display.h"
#include "../../tools/me_worn_materials.h"
#include "core/me_mesh_bodies.h"
#include "core/particle_life.h"
#include "core/particle_program.h"
#include "../../src/core/work_counts.h"

#include <random>
#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <vector>

#include "core/actor_collision.h"
#include "core/anim.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/audio_ring.h"
#include "core/body_blob.h"
#include "core/departures.h"
#include "core/engine_events.h"
#include "core/kismet.h"
#include "core/level_collision.h"
#include "core/octree_order.h"
#include "core/me_weapon_tick.h"
#include "core/me_ai.h"
#include "core/me_cover.h"
#include "core/me_sp01.h"
#include "core/me_trace.h"
#include "core/me_matinee.h"
#include "core/me_navigation.h"
#include "core/particle_source.h"
#include "core/me_parkour.h"
#include "core/me_rigid_body.h"
#include "core/me_save.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/scene_binding.h"
#include "core/skelmesh.h"
#include "core/ue_math.h"
#include "core/vm.h"
#include "temp_dir.h"
#include "test.h"
#include "arrival_trace.h"
#include "loose_new_way.h"
#include "host/me_aircraft.h"
#include "vita/me_sp01_vita.h"
#include "vita/camera.h"
#include "vita/me_pad.h"
#include "vita/scene_file.h"
#include "vita/scene_prefetch.h"
#include "vita/frame_pipeline.h"
#include "vita/scene_app.h"
#include "read_progress.h"

using namespace amr;
using namespace amr::vita;

namespace {

void check_navigation_list(World& w, bool pt2) {
    auto* nav = w.linker().find_class("Engine.NavigationPoint");
    std::unordered_set<Object*> missing;
    for (auto* a : w.actors())
        if (w.is_live(a) && a->is_a(nav)) missing.insert(a);
    CHECK_EQ(missing.size(), pt2 ? 345u : 369u);
    auto* node = w.get_object(w.world_info(), "NavigationPointList");
    Object* tail = nullptr;
    int eligible = 0;
    while (node) {
        if (!missing.erase(node)) {
            CHECK(false);  // cycle or a reference to an unloaded level
            return;
        }
        if (!tail || tail->outer != node->outer) {
            const auto& map = node->package->name();
            if (map == "Edge_p") CHECK_EQ(node->export_index + 1, 1802);
            if (map == "Edge_Pt2_Spt") CHECK_EQ(node->export_index + 1, 7800);
            if (map == "Edge_Pt2_Lw") CHECK_EQ(node->export_index + 1, 1974);
        }
        eligible += w.get_bool(node, "bCanBePlayerNavigationPoint");
        tail = node;
        node = w.get_object(node, "nextNavigationPoint");
    }
    CHECK(missing.empty());
    CHECK_EQ(eligible, 295);
    CHECK(tail && tail->package->name() == "Edge_p" && tail->export_index + 1 == 1799);
}

// A factory that recycles the officer of another one needs him ready.
void activate_sp01_factories(sp01::Session& session, bool recycle) {
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (base && node && node->cls && node->is_a(base) &&
                k.variables_matching(node, nullptr, "RecycleBot 1").empty() != recycle)
                k.activate_input(node, 0);
}

bool tick_until_sp01_levels(Sp01VitaSession& session, const sp01::Levels& want) {
    PadSample pad;
    pad.dt = 1.f / 30;
    for (int frame = 0; frame < 1200; ++frame) {
        if (!session.tick_pad(pad)) return false;
        const auto loaded = session.telemetry().active_maps;
        if (loaded.size() == want.size() &&
            std::is_permutation(loaded.begin(), loaded.end(), want.begin(), want.end()))
            return true;
    }
    return false;
}

void lethal_damage(World& w, Object* victim, const char* kind = "Engine.DamageType") {
    CHECK(w.event_parms(victim, "TakeDamage", [&](Function* fn, uint8_t* args) {
        const int damage = 10000;
        const Vec3 loc = w.get_vec(victim, "Location");
        Object* type = w.linker().find_class(kind);
        for (auto* p : fn->own_props) {
            const auto key = names().str(p->name);
            if (key == "Damage" || key == "DamageAmount") std::memcpy(args + p->offset, &damage, sizeof damage);
            if (key == "HitLocation") std::memcpy(args + p->offset, &loc, sizeof loc);
            if (key == "DamageType") std::memcpy(args + p->offset, &type, sizeof type);
        }
    }));
}

bool finite_vertex(const AliceDrawVertex& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Live frame logs record the camera. Find the supporting roof at each XY
// instead of treating the eye height as the centre of a collision cylinder.
void probe_roof(MeWorld& scene, Object* pawn, Vec3 centre, int nx, int ny, int step) {
    auto& w = scene.world;
    auto& collision = scene.collision;
    const float radius = actor_shape(w, pawn).half_extent.x;
    CHECK(radius > 0);
    if (!(radius > 0)) return;
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery query;
    query.filter = filter ? &filter : nullptr;
    query.complex = cooked_collision_flags() && w.get_bool(pawn, "bCollideComplex");
    // A move of the game: the size of UTdMove, and a contact stands a little before the surface, as on the PC. From the
    // exact contact a box would begin inside the hull it met.
    query.retail_move_extent = query.td_move_extent = query.past_end = true;
    const auto blocked = [&](Vec3 from, Vec3 delta, float height, SweepHit* hit) {
        const Vec3 to{from.x + delta.x, from.y + delta.y, from.z + delta.z};
        if (!collision.sweep_cylinder(from, to, radius, height, hit, &delta, &query)) return false;
        me_trace::component_contact(*hit, from, to, {radius, radius, height});
        return hit->time < 1.f;
    };
    const float floor_radius = radius;
    constexpr Vec3 directions[] = {{12,0,0}, {8,8,0}, {0,12,0}, {-8,8,0},
                                   {-12,0,0}, {-8,-8,0}, {0,-12,0}, {8,-8,0}};
    for (float height : {90.f, 61.f}) {
        int starts = 0, contacts = 0, trapped = 0;
        auto check_escape = [&](Vec3 p) {
            SweepHit hit;
            for (const auto& d : directions) {
                if (!blocked(p, d, height, &hit) || hit.time > 0.f) return;
            }
            if (++trapped <= 3)
                std::printf("    trapped (%.3f %.3f %.3f) h=%.0f triangle=%d depth=%.3f\n",
                            p.x, p.y, p.z, height, hit.triangle, hit.depth);
        };
        for (int i = -nx; i <= nx; ++i) for (int j = -ny; j <= ny; ++j) {
            const float x = centre.x + i*step, y = centre.y + j*step;
            SweepHit floor;
            const bool landed = collision.line_trace({x,y,centre.z+height+250}, {x,y,centre.z+height-180},
                {floor_radius,floor_radius,height}, &floor, nullptr, kDefaultWalkableFloorZ, true,
                SweepContact::Blocking, &query);
            if (!i && !j) {
                CHECK(landed);
                auto* mesh = floor.component ? w.get_object(floor.component, "StaticMesh") : nullptr;
                std::printf("    support %s %s triangle=%d floor=%.2f radius=%.2f\n",
                            collision_source_name(floor.source), mesh ? mesh->path().c_str() : "-",
                            floor.triangle, floor.location.z - height, radius);
            }
            if (!landed) continue;
            Vec3 p = floor.location;
            p.z += 2.15f;
            // A walkable-only cast can see a roof through a parapet. Reject
            // such initial placements, never the swept contacts below.
            const bool occupied = collision.point_check(p, {floor_radius, floor_radius, height});
            if (!i && !j) CHECK(!occupied);
            if (occupied) continue;
            ++starts;
            check_escape(p);
            // End right against the lip, then try to leave it. These are
            // reachable contacts, unlike a grid of starts inside solid props.
            for (const auto& d : directions) {
                SweepHit hit;
                if (!blocked(p, d, height, &hit)) continue;
                ++contacts;
                check_escape(hit.location);
            }
        }
        std::printf("    roof %.0f %.0f h=%.0f starts=%d contacts=%d trapped=%d\n",
                    centre.x, centre.y, height, starts, contacts, trapped);
        CHECK(starts > nx * ny);
        CHECK_EQ(trapped, 0);
    }
}

}  // namespace

TEST(me_sp01_vita_rooftop_escape_sp00) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    CHECK(data && alc);
    if (!data || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 roof boot failed");
    MeWorld scene(runtime);
    std::string why;
    if (!scene.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = scene.start();
    CHECK(game.error.empty() && game.pawn);
    if (!game.pawn) return;
    for (Vec3 centre : {Vec3{-3097,-7950,5750}, Vec3{-3028,-7938,5750},
                        Vec3{-3049,-7994,5750}, Vec3{-3323,-7915,5750}})
        probe_roof(scene, game.pawn, centre, 12, 12, 4);
    probe_roof(scene, game.pawn, {-2625,-8125,5750}, 113, 16, 20);

    // The slide duct spans X=1057..1121, underside Z=5888. A 61-unit
    // cylinder can pass below it but must not be able to stand up inside.
    auto& collision = scene.collision;
    const float radius = actor_shape(scene.world, game.pawn).half_extent.x;
    SweepHit hit;
    int passages = 0;
    for (float y = -8220; y <= -7800; y += 6) {
        const Vec3 entry{1000,y,5823.15f}, under{1089,y,5823.15f}, exit{1180,y,5823.15f};
        const Vec3 extent{radius * .70710678f, radius * .70710678f, 61};
        if (collision.point_check(entry, extent) || collision.point_check(under, extent) ||
            collision.sweep_cylinder(entry, under, radius, 61, &hit)) continue;
        CHECK(collision.sweep_cylinder(under, {under.x,y,under.z+58}, radius, 61, &hit));
        const bool forward = !collision.sweep_cylinder(under, exit, radius, 61, &hit);
        const bool backward = !collision.sweep_cylinder(under, entry, radius, 61, &hit);
        CHECK(forward || backward);
        if (forward && backward) ++passages;
    }
    CHECK(passages > 0);
}

TEST(me_sp01_vita_rooftop_escape_after_intro) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const auto levels = sp01::read_levels(std::string(stage) + "/zone0.levels");
    MeRuntime runtime;
    const auto before = body_blob_counters();
    sp01::boot(runtime, data, std::string(stage) + "/plain", levels, "FRA");
    const auto blobs = body_blob_delta(before);
    CHECK_EQ(blobs.packages, 27u);
    CHECK_EQ(blobs.used, 27u);
    CHECK(blobs.bodies > 0 && blobs.misses.empty());
    sp01::Session story(runtime);
    story.prepare(levels, stage);
    const auto game = story.start();
    CHECK(game.error.empty() && game.pawn);
    if (!game.pawn) return;
    std::string why;
    if (!story.advance_to_playable_start(why)) throw std::runtime_error(why);
    CHECK(story.active_checkpoint() == "After_Intro");
    auto* pawn = story.scene.world.get_object(game.player_controller, "Pawn");
    CHECK(story.scene.world.is_live(pawn));
    if (!pawn) return;
    probe_roof(story.scene, pawn, {19301,-3010,8400}, 48, 44, 12);
    probe_roof(story.scene, pawn, {19479,-2379,8424}, 12, 12, 6);
}

TEST(me_aircraft_rotor_mask_and_uv_motion) {
    TextureData diffuse;
    diffuse.format = TextureFormat::DXT1;
    auto& mip = diffuse.mips.emplace_back();
    mip.width = mip.height = 4;
    mip.data = {255,255,0,0,0,0,0,0};
    TextureData mask = diffuse;
    mask.srgb = true;
    mask.mips.front().data = {0,128,0,0,0,0,0,0};  // red = 16/31
    for (bool tail : {false, true}) {
        TextureData tex = diffuse;
        me_rotor_coverage(tex, mask, tail);
        CHECK(tex.format == TextureFormat::DXT5);
        std::vector<uint8_t> bytes;
        std::string why;
        if (!decode_texture_mip(tex.mips.front(), tex.format, &bytes, &why)) throw std::runtime_error(why);
        CHECK_EQ(bytes.size(), 64u);
        for (size_t j = 0; j < bytes.size(); j += 4) {
            for (int c = 0; c < 3; ++c) CHECK_EQ(bytes[j+c], tail ? 0 : 255);
            CHECK_NEAR(float(bytes[j+3]), 60.f, 2.f);
        }
    }
    mask.mips.front().height = 3;
    bool caught = false;
    try { me_rotor_coverage(diffuse, mask, false); } catch (const std::runtime_error&) { caught = true; }
    CHECK(caught);

    MeAircraftSurface m;
    m.update(.5, 3.);
    CHECK_NEAR(m.tail[2], .75f, 1.e-6f);
    m.update(2.5, 3.);
    CHECK_NEAR(m.tail[2], .75f, 1.e-6f);
    m.update(std::acos(-1.) / 6., 3.);
    CHECK_NEAR(m.main[0], 0.f, 1.e-6f);
    CHECK_NEAR(m.main[1], 1.f, 1.e-6f);
    m.update(0., 3.);
    CHECK_NEAR(m.main[0], 1.f, 1.e-6f);
    CHECK_NEAR(m.main[1], 0.f, 1.e-6f);
    CHECK_NEAR(m.tail[2], 0.f, 1.e-6f);
}

// The renderer moves the vertices of an old pose with the aircraft.
TEST(me_aircraft_vertices_follow_the_flight_between_two_poses) {
    const Vec3 from{14240.f, 61213.f, 2800.f}, to{14330.f, 61010.f, 2790.f};
    const Rot3 before{-900, 15632, 700}, after{-1500, 17100, -2100};
    const auto place = [](Vec3 at, const Rot3& rot, Vec3 local) {
        const Vec3 p = quat_rotate(quat_from_rot(rot), local);
        return Vec3{at.x + p.x, at.y + p.y, at.z + p.z};
    };
    const Mat4 carry = rigid_carry(from, before, to, after);
    for (const Vec3 local : {Vec3{}, Vec3{700, 0, 0}, Vec3{75, -100, 190}, Vec3{-600, 40, 300}}) {
        const Vec3 drawn = mat4_point(carry, place(from, before, local)), real = place(to, after, local);
        CHECK(std::hypot(drawn.x - real.x, drawn.y - real.y, drawn.z - real.z) < .1f);
    }
    const Vec3 same = mat4_point(rigid_carry(from, before, from, before), {14000.f, 61000.f, 2900.f});
    CHECK(std::hypot(same.x - 14000.f, same.y - 61000.f, same.z - 2900.f) < .1f);
}

TEST(me_aircraft_window_tangents_and_cube_sampling) {
    MeCubeImage cube;
    const Vec3 axes[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for (int i = 0; i < 6; ++i) {
        auto& f = cube.faces[i];
        f.side = 2;
        for (int j = 0; j < 4; ++j) f.pixels.push_back({float(i),float(j%2),float(j/2)});
        const auto color = cube.sample(axes[i]);
        CHECK_NEAR(color[0], float(i), 1.e-6f);
        CHECK_NEAR(color[1], .5f, 1.e-6f);
        CHECK_NEAR(color[2], .5f, 1.e-6f);
    }
    for (int z = -2; z <= 2; ++z) for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) {
        if (!x && !y && !z) continue;
        const auto uv = me_oct_encode({float(x),float(y),float(z)});
        const auto v = me_oct_direction(uv[0], uv[1]);
        const float norm = std::sqrt(float(x*x + y*y + z*z));
        CHECK_NEAR(v.x, x / norm, 1.e-6f);
        CHECK_NEAR(v.y, y / norm, 1.e-6f);
        CHECK_NEAR(v.z, z / norm, 1.e-6f);
    }
    CHECK_NEAR(cube.sample({1.f,.5f,-.5f})[1], 1.f, 1.e-6f);
    CHECK_NEAR(cube.sample({1.f,.5f,-.5f})[2], 0.f, 1.e-6f);
}

TEST(me_sp01_vita_first_submission_waits_once_and_drains_short_replays) {
    for (bool threaded : {false, true}) {
        for (int frames : {1, 3}) {
            std::vector<int> draws;
            SceneFramePipeline pipeline(threaded, true);
            int snapshot = 0;
            for (int i = 1; i <= frames; ++i) {
                CHECK_EQ(pipeline.holds_first(), i <= 2);
                pipeline.wait();
                CHECK_EQ(pipeline.holds_first(), i == 1);  // the sound is let go with the first draw
                snapshot = i;
                pipeline.submit([&] { draws.push_back(snapshot); });
                if (i == 1) CHECK(draws.empty());
                if (!threaded && i > 1) CHECK_EQ(draws.size(), size_t(i));
            }
            pipeline.wait();
            pipeline.wait();
            CHECK_EQ(draws.size(), size_t(frames));
            for (size_t i = 0; i < draws.size(); ++i) CHECK_EQ(draws[i], int(i + 1));
        }
    }
    SceneFramePipeline direct(false, false);
    bool drawn = false;
    direct.submit([&] { drawn = true; });
    CHECK(drawn);
}

TEST(me_sp01_vita_snapshot_lane_failure_and_recovery) {
    const auto game = std::this_thread::get_id();
    for (bool serial : {false, true}) {
        SceneFramePipeline pipeline(true, false, serial);
        auto& lane = pipeline.snapshot_lane();
        std::thread::id worker, draw;
        bool caught = false;
        try {
            lane.submit([&] {
                worker = std::this_thread::get_id();
                throw std::runtime_error("snapshot failed");
            });
            pipeline.wait();
        } catch (const std::runtime_error& error) {
            caught = std::string(error.what()) == "snapshot failed";
        }
        CHECK(caught);
        CHECK((worker == game) == serial);
        CHECK(lane.call([] { return 42; }) == 42);
        pipeline.submit([&] { draw = std::this_thread::get_id(); });
        pipeline.wait();
        CHECK(draw != game);
        if (!serial) CHECK(draw == worker);
    }
}

// While the draw waits for the display, the snapshot does without the render thread.
TEST(me_sp01_vita_early_snapshot_is_not_held_by_the_display) {
    const auto game = std::this_thread::get_id();
    SceneFramePipeline pipeline(true, false);
    std::atomic<bool> shown{false};
    pipeline.submit([&] { pipeline.release(); while (!shown) std::this_thread::yield(); });
    pipeline.wait_released();
    CHECK(pipeline.busy());
    CHECK(pipeline.snapshot_lane().call([] { return std::this_thread::get_id(); }) == game);
    shown = true;
    pipeline.wait();
    CHECK(pipeline.snapshot_lane().call([] { return std::this_thread::get_id(); }) != game);
    // The first draw is still held back: the wait gives it over and joins it.
    SceneFramePipeline held(true, true);
    bool drawn = false;
    held.submit([&] { drawn = true; });
    held.wait_released();
    CHECK(drawn);
}

TEST(me_sp01_vita_live_flag_is_opt_in) {
    amrtest::TempDir root("me-sp01-flag-XXXXXX");
    CHECK(!sp01_live_flag_present(root.path));
    std::filesystem::create_directories(root.path + "/sp01_z0");
    CHECK(!sp01_live_flag_present(root.path));
    std::ofstream(root.path + "/sp01_z0/live.flag") << "live\n";
    CHECK(sp01_live_flag_present(root.path));
}

TEST(me_sp01_vita_checkpoint_volume_persistent_only_requires_empty_stream) {
    campaign::ChapterSpec chapter;
    chapter.zones = {{"World", "Roof", "Lights"}, {"World"}};
    chapter.checkpoints = {{"Start", 0, 0}, {"Next", 1, 1}};
    StreamingState state;
    const auto roof = state.add_level("Roof", "", true);
    state.add_level("Lights", "", false);
    // Losing part of the current scene does not make the persistent map
    // alone a match, even if a trigger has already advanced the checkpoint.
    CHECK_EQ(committed_render_zone(chapter, state, 0, &chapter.checkpoints[0]), 0);
    CHECK_EQ(committed_render_zone(chapter, state, 0, &chapter.checkpoints[1]), 0);
    state.loaded(roof, false);
    CHECK_EQ(committed_render_zone(chapter, state, 0, &chapter.checkpoints[1]), 0);
    state.unloaded(roof);
    CHECK_EQ(committed_render_zone(chapter, state, 0, &chapter.checkpoints[1]), 1);
}

TEST(me_sp01_vita_checkpoint_volume_arrives_independently) {
    campaign::ChapterSpec chapter;
    chapter.zones = {{"World", "Shared", "Old"}, {"World", "Shared", "New", "Far"}};
    chapter.checkpoints = {{"Start", 0, 0}, {"Next", 1, 1}};
    StreamingState state;
    state.add_level("Shared", "", true);
    state.add_level("Old", "", false);
    const auto next = state.add_level("New", "");
    const auto far = state.add_level("Far", "");
    const auto select = [&](const StreamingState& s, int current = 0) {
        return committed_render_zone(chapter, s, current, &chapter.checkpoints[1], {"Far"});
    };
    CHECK_EQ(select(state), 0);
    state.request("New", true);
    state.update();
    CHECK_EQ(select(state), 0);
    state.loaded(next, true);
    CHECK_EQ(committed_render_zone(chapter, state, 0, nullptr, {"Far"}), 0);
    CHECK_EQ(committed_render_zone(chapter, state, 0, &chapter.checkpoints[1]), 0);
    CHECK_EQ(select(state), 1);
    CHECK_EQ(select(state, 1), 1);
    auto still_old = state;
    still_old.loaded(1, true);
    CHECK_EQ(select(still_old), 0);
    auto covered = state;
    covered.volume_request("Far", true, true);
    CHECK_EQ(select(covered), 0);
    state.request("Far", true);
    CHECK_EQ(select(state), 0);
    state.update();
    CHECK_EQ(select(state), 0);
    auto failed = state;
    failed.failed(far);
    failed.release_request("Far");
    CHECK_EQ(select(failed), 0);
    state.loaded(far, true);
    CHECK_EQ(select(state), 1);
}

TEST(me_sp01_vita_chapter_paths) {
    amrtest::TempDir root("me-flight-path-XXXXXX");
    const auto stage = root.path + "/sp01b";
    const auto scene = stage + "/E0/scene";
    std::filesystem::create_directories(scene);
    CHECK(!chapter_live_flag_present(root.path, "SP01b"));
    std::ofstream(stage + "/live.flag") << "1";
    CHECK(chapter_live_flag_present(root.path, "SP01b"));
    CHECK(!sp01_live_flag_present(root.path));
    CHECK(!chapter_live_flag_present(root.path, "../sp01b"));
    Sp01VitaOptions opt;
    opt.root = root.path;
    opt.chapter = "SP01b";
    Sp01VitaSession session;
    std::string why;
    CHECK(!session.boot(opt, why)); // no zone manifest
    // Include backward publication independently of the core's ability
    // to detach packages containing script fields during a live restore.
    const auto& flight = *campaign::chapter_for_id("SP01b");
    auto committed = [&](size_t zone) {
        StreamingState state;
        for (const auto& level : flight.zones[zone])
            if (level != flight.persistent) state.add_level(level, level, true);
        return state;
    };
    CHECK_EQ(committed_render_zone(flight, committed(0), 2), 0);
    CHECK_EQ(committed_render_zone(flight, committed(4), 2), 4);
    auto office = committed(2);
    office.add_level("Escape_Intro-Off_Aud", "", true);
    CHECK_EQ(committed_render_zone(flight, office, 0), 2);
    office.add_level("Escape_Intro", "", true);
    CHECK_EQ(committed_render_zone(flight, office, 0), 2);
    for (const auto& level : flight.zones[0])
        if (level != flight.persistent && !office.is_loaded(level)) office.add_level(level, level, true);
    CHECK_EQ(committed_render_zone(flight, office, 0), 0);  // all of the first zone is still there

    // The sounds of a zone are read from the first level that the story asks for.
    auto lift = committed(3);
    CHECK_EQ(arriving_zone(flight, lift, 3), -1);
    lift.add_level("Escape_Intro", "Escape_Intro", true);  // left over, not asked for
    CHECK_EQ(arriving_zone(flight, lift, 3), -1);
    lift.add_level("Escape_R1", "Escape_R1");
    CHECK_EQ(arriving_zone(flight, lift, 3), -1);
    lift.request("Escape_R1", true);
    CHECK_EQ(arriving_zone(flight, lift, 3), 4);
    CHECK_EQ(arriving_zone(flight, lift, 4), -1);
    auto roof = committed(6);
    roof.add_level("Escape_St1", "Escape_St1");
    roof.request("Escape_St1", true);
    CHECK_EQ(arriving_zone(flight, roof, 6), 7);

    // The story loads the music of the avenue on the last roof and keeps it in the plaza. A player who
    // does not touch trigger 2284 also takes a level of the first roof along.
    for (const auto& [zone, extra] : {std::pair<int, const char*>{6, "Edge_SL01_Mus"}, {8, "Edge_SL01_Mus"},
                                      {7, "Escape_Off-R1_Spt"}, {8, "Escape_Off-R1_Spt"}}) {
        auto late = committed(zone);
        late.add_level(extra, "", true);
        CHECK_EQ(committed_render_zone(flight, late, zone - 1), zone);
        CHECK_EQ(committed_render_zone(flight, late, 4), zone);
    }

    // Any other chapter: every zone is found from every other one, also when a level stays behind.
    const auto& storm = *campaign::chapter_for_id("SP02");
    for (size_t zone = 0; zone < storm.zones.size(); ++zone) {
        for (int current = 0; current < int(storm.zones.size()); ++current) {
            StreamingState state;
            for (const auto& level : storm.zones[zone])
                if (level != storm.persistent) state.add_level(level, level, true);
            CHECK_EQ(committed_render_zone(storm, state, current), int(zone));
            state.add_level("Stormdrain_SL01_Mus", "", true);
            CHECK_EQ(committed_render_zone(storm, state, current), int(zone));
        }
    }
    // The next zone loads while the last one is still there: wait for the first unload or the checkpoint.
    StreamingState change;
    for (const size_t zone : {3u, 5u})
        for (const auto& level : storm.zones[zone])
            if (level != storm.persistent && !change.is_loaded(level)) change.add_level(level, level, true);
    CHECK_EQ(committed_render_zone(storm, change, 3), 3);
    CHECK_EQ(committed_render_zone(storm, change, 3, storm.checkpoint("Gate1")), 3);
    CHECK_EQ(committed_render_zone(storm, change, 3, storm.checkpoint("Waterfall")), 5);
    CHECK_EQ(committed_render_zone(storm, change, 5, storm.checkpoint("Gate1")), 5);
    // A story that begins at JKfight: the trigger that asks for the lights of the lift is behind it. At the top
    // of the lift the roof of the boss is drawn all the same.
    {
    const auto* top = storm.checkpoint("after_loading_boss");
    const auto& roof = storm.zones[8];
    const auto& boss = storm.zones[9];
    const auto in = [](const campaign::Levels& zone, const std::string& name) {
        return std::find(zone.begin(), zone.end(), name) != zone.end();
    };
    CHECK(in(boss, "Stormdrain_boss_Slc_Lgts") && !in(roof, "Stormdrain_boss_Slc_Lgts"));
    StreamingState lift;
    std::map<std::string, size_t> at;
    const auto drawn = [&](const campaign::Checkpoint* last, int current = 8, bool quiet = true) {
        return committed_render_zone(storm, lift, current, last, {}, quiet);
    };
    for (const auto* zone : {&roof, &boss})
        for (const auto& level : *zone)
            if (level != storm.persistent && !at.count(level)) at[level] = lift.add_level(level, "", zone == &roof);
    for (const auto& [level, index] : at) {
        if (in(boss, level)) continue;
        lift.release_request(level);
        lift.update();
        lift.unloaded(index);
    }
    CHECK_EQ(drawn(top), 8);
    for (const auto& [level, index] : at) {
        if (in(roof, level) || level == "Stormdrain_boss_Slc_Lgts") continue;
        lift.request(level, true);
        lift.update();
        CHECK_EQ(drawn(top), 8);
        lift.loaded(index, true);
    }
    CHECK_EQ(drawn(storm.checkpoint("JKfight")), 8);
    CHECK_EQ(drawn(top, 8, false), 8);  // the story can still ask for the next one
    CHECK_EQ(drawn(top), 9);
    CHECK_EQ(drawn(top, 9), 9);
    lift.request("Stormdrain_boss_Slc_Lgts", true);
    CHECK_EQ(drawn(top), 8);  // it is on its way now
    }
    StreamingState partial;
    partial.add_level("Stormdrain_Std", "", true);
    CHECK_EQ(committed_render_zone(storm, partial, 4), 4);
    CHECK(session.zone_scene_path(2) == stage + "/E2/scene/Escape_p.vsc");
    CHECK(session.zone_scene_path(-1).empty() && session.zone_scene_path(9).empty());
    // Voices are taken from a folder that holds them, so the folder has to be there.
    std::filesystem::create_directories(stage + "/audio/FRA");
    std::ofstream(stage + "/audio/FRA/audio.vap") << "1";
    CHECK(session.zone_audio_dir(0) == stage + "/audio/FRA");
    CHECK(session.zone_audio_dir(0) == session.zone_audio_dir(2));
    CHECK(session.zone_texture_dir(0) == scene);
    for (const char* path : {"../../../escape", "/textures", "ux0:data", "..\\..\\outside"}) {
        std::ofstream(scene + "/scene.meta") << "texture_dir=" << path << "\n";
        CHECK(session.zone_texture_dir(0).empty());
    }
    std::ofstream(scene + "/scene.meta") << "texture_dir=./../../textures\r\n";
    CHECK(session.zone_texture_dir(0) == stage + "/textures");
    opt.chapter = "SP02";
    Sp01VitaSession jack;
    CHECK(!jack.boot(opt, why));
    CHECK(jack.zone_scene_path(0) == root.path + "/sp02/E0/scene/Stormdrain_p.vsc");
}

TEST(me_sp01_vita_collision_zone_sources_fail_closed) {
    namespace fs = std::filesystem;
    amrtest::TempDir root("me-flight-sources-XXXXXX");
    const auto a = root.path + "/E0", b = root.path + "/E2";
    fs::create_directory(a);
    fs::create_directories(b + "/plain");
    const std::string source = a + "/input", pack(64, 'a'), other(64, 'b');
    std::ofstream(source) << "sample";
    std::ofstream(b + "/plain/me-boot.id") << other << "\n";
    std::ofstream(b + "/alc3.receipt") << "AMR-ALC-SOURCE-SEED-1\n";
    uint64_t size;
    Sha256Digest full;
    CHECK(sha256_file(source, &size, &full));
    auto hash = [&] {
        LevelCollisionSourceHashes hashes;
        hashes.open_me_zones({a, b}, pack);
        LevelCollisionIdentity::Cost cost;
        Sha256Digest actual;
        CHECK(hashes.hash(source, &size, &actual, cost, false));
        CHECK(actual == full);
        hashes.save_receipt();
        return cost;
    };
    CHECK_EQ(hash().package_bytes, 6u);
    CHECK_EQ(hash().receipt_hits, 1u);
    CHECK(LevelCollisionSourceHashes::append_sample(a + "/alc3.sources", source, full));
    CHECK(LevelCollisionSourceHashes::append_sample(b + "/alc3.sources", source, full));
    CHECK_EQ(hash().sample_hits, 1u);
    std::ofstream(b + "/alc3.strict").close();
    CHECK_EQ(hash().package_bytes, 6u);
    fs::remove(b + "/alc3.strict");
    fs::remove(b + "/alc3.sources");
    auto conflict = full;
    conflict[0] ^= 1;
    CHECK(LevelCollisionSourceHashes::append_sample(b + "/alc3.sources", source, conflict));
    CHECK_EQ(hash().package_bytes, 6u);
    std::ofstream(b + "/alc3.sources") << "truncated";
    CHECK_EQ(hash().package_bytes, 6u);
    LevelCollisionSourceHashes check;
    const auto index = b + "/alc3.sources";
    std::ofstream(index) << "@" << other << "\n";
    CHECK(LevelCollisionSourceHashes::append_sample(index, source, full));
    const auto warning = check.open_me_zones({a, b}, pack);
    CHECK(warning.find("expected=") != std::string::npos);
    CHECK(warning.find("found=" + other) != std::string::npos);
    CHECK(warning.find("slow reads") != std::string::npos);
    CHECK_EQ(hash().package_bytes, 6u);
    std::ofstream(index) << "@" << body_blob_revision() << "\n";
    CHECK(LevelCollisionSourceHashes::append_sample(index, source, full));
    CHECK(check.open_me_zones({a, b}, pack).empty());
    CHECK_EQ(hash().sample_hits, 1u);
}

TEST(me_sp01_vita_collision_variant_key) {
    amrtest::TempDir root("me-flight-variants-XXXXXX");
    const std::string a = root.path + "/E2.alc", b = root.path + "/E3.alc";
    std::vector<uint8_t> key(4104, 17);
    auto write = [&](const std::string& path) {
        uint8_t header[160] = {'A', 'L', 'C', '3', 3};
        const auto n = uint32_t(key.size());
        std::memcpy(header + 12, &n, sizeof n);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(header), sizeof header);
        out.write(reinterpret_cast<const char*>(key.data()), key.size());
    };
    write(a);
    ++key.back(); // same length, differing beyond the first read
    write(b);
    CHECK(!alc3_matches_key(a, key));
    CHECK(alc3_matches_key(b, key));
    key.resize(key.size() + 64);
    CHECK(!alc3_matches_key(b, key));
    write(b);
    CHECK(alc3_matches_key(b, key));
    std::filesystem::resize_file(b, 160 + key.size() - 1);
    CHECK(!alc3_matches_key(b, key));
}

TEST(me_sp01_vita_flight_office) {
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    const char* data = std::getenv("ME_SP01_DATA");
    const char* audio = std::getenv("ME_FLIGHT_AUDIO_BANKS");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    namespace fs = std::filesystem;
    amrtest::TempDir root("me-flight-adapter-XXXXXX");
    const auto dir = root.path + "/sp01b";
    fs::create_directory(dir);
    fs::create_directory_symlink(fs::absolute(stage) / "textures", dir + "/textures");
    for (const auto* leaf : {"E0", "E2"}) {
        const auto cook = fs::absolute(stage) / leaf;
        const auto zone = fs::path(dir) / leaf;
        fs::create_directory(zone);
        for (const auto* folder : {"plain", "collision", "scene"})
            fs::create_directory_symlink(cook / folder, zone / folder);
        fs::copy_file(cook / "zone.levels", zone / "zone.levels");
        const auto index = zone / "alc3.sources";
        LevelCollisionSourceHashes samples;
        if (samples.open_samples((cook / "alc3.sources").string())) {
            fs::copy_file(cook / "alc3.sources", index);
        } else {
            // W3 indices predate this core revision. Re-cook only the
            // listed sources, checking the original full digests first.
            std::ifstream original(cook / "alc3.sources");
            std::unordered_set<std::string> expected;
            for (std::string row; std::getline(original, row); ) {
                if (row.size() == 65 && row.front() == '@') continue;
                if (row.size() != 192) throw std::runtime_error("Malformed Flight source record");
                expected.insert(row.substr(64, 64));
            }
            if (expected.empty()) throw std::runtime_error("Missing Flight source index");
            for (const auto& file : fs::directory_iterator(zone / "plain")) {
                if (file.path().extension() != ".upk") continue;
                Sha256Digest digest;
                uint64_t size;
                if (!sha256_file(file.path().string(), &size, &digest))
                    throw std::runtime_error("Flight fixture source: " + file.path().string());
                if (expected.erase(sha256_hex(digest)) &&
                    !LevelCollisionSourceHashes::append_sample(index.string(), file.path().string(), digest))
                    throw std::runtime_error("Cannot index " + file.path().string());
            }
            if (!expected.empty()) throw std::runtime_error("Flight source digest mismatch");
        }
    }
    std::ofstream(dir + "/E2/alc3.receipt") << "AMR-ALC-SOURCE-SEED-1\n";
    fs::create_directory_symlink(audio ? fs::absolute(audio) : fs::absolute(stage) / "audio", dir + "/audio");
    const char* edge = std::getenv("ME_SP01_STAGE");
    if (edge) {
        fs::create_directory(dir + "/characters");
        for (const auto* mesh : {"faith-upper.vsk", "faith-lower.vsk"})
            fs::copy_file(fs::path(edge) / "scene/characters" / mesh, fs::path(dir) / "characters" / mesh);
    }
    // Script draws are process-wide, and the warm plan holds only part of the
    // random variants: start from the same draw after any other test.
    core_natives_seed(0x12345678u);
    for (const char* lang : {"INT", "FRA"}) {
        Sp01VitaOptions opt;
        opt.chapter = "SP01b";
        opt.language = lang;
        opt.root = data;
        opt.stage = dir;
        AudioRing<kAudioOutputRingFrames> ring;
        Sp01VitaSession session;
        std::string why;
        if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
            throw std::runtime_error("Flight boot: " + why);
        CHECK(session.story().active_checkpoint() == "Start");
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error("Flight first view: " + why);
        CHECK_EQ(session.story().scene.world.frame(), 0u);
        CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);

        CHECK(!fs::exists(dir + "/.runtime"));
        CHECK(session.character_directory() == dir + "/characters");
        // Audit E0 and an E2-only input against the same in-memory union.
        std::string pack;
        std::ifstream(dir + "/E0/plain/me-boot.id") >> pack;
        LevelCollisionSourceHashes hashes;
        hashes.open_me_zones({dir + "/E0", dir + "/E2"}, pack);
        uint64_t sample_hits = 0, full_bytes_hashed = 0;
        for (const auto& level : campaign::chapter_for_id("SP01b")->zones.front()) {
            LevelCollisionIdentity id;
            if (!level_collision_identity(session.runtime().linker, level, "", &id, &why, &hashes, 3))
                throw std::runtime_error(why);
            sample_hits += id.cost.sample_hits;
            full_bytes_hashed += id.cost.package_bytes;
        }
        CHECK(sample_hits > 0);
        CHECK_EQ(full_bytes_hashed, 0u);
        LevelCollisionIdentity::Cost office;
        Sha256Digest digest;
        uint64_t size;
        CHECK(hashes.hash(dir + "/E2/plain/Escape_Off.upk", &size, &digest, office, false));
        CHECK_EQ(office.sample_hits, 1u);
        CHECK_EQ(office.package_bytes, 0u);
        if (edge) {
            if (!session.load_characters(why)) throw std::runtime_error(why);
            CHECK(!session.characters().npc_available());
        }
        CHECK(session.active_zone_index() == 0 && !session.pending_zone_swap());
        auto read_plan = [&](int zone) {
            CHECK(session.zone_texture_dir(zone) == dir + "/textures");
            std::vector<SceneBinding> bindings;
            if (!load_scene_bindings(session.zone_scene_path(zone), &bindings, &why)) throw std::runtime_error(why);
            return SceneBindingPlan(bindings);
        };
        auto e0 = read_plan(0);
        CHECK_EQ(session.sync_bindings(e0).size(), 70u);
        CHECK(session.bindings_complete());
        auto* mix = audio_instance(*session.runtime().vm);
        if (!mix || !mix->ready()) throw std::runtime_error("Flight mixer");
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!mix->mixer().prefetch_finished() && std::chrono::steady_clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(mix->mixer().prefetch_finished());
        const auto warm = mix->mixer().encoded_bytes();
        CHECK(warm > 10 * 1024 * 1024 && warm <= AudioPrefetch::kMaxBankWarm);
        mix->flush_output();
        CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);
        PadSample idle{};
        idle.dt = 1.f / 60;
        CHECK(session.tick_pad(idle));
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        mix->flush_output();
        CHECK_EQ(session.story().scene.world.frame(), 1u);
        CHECK_EQ(session.audio().stats().output.frames_submitted, 800u);
        // The ambience of the first frame draws its waves at random. The
        // warm set is full before the pigeons: one of them may be read late,
        // in this frame. Nothing else may, and nothing may after it.
        const auto late = mix->cold_waves();
        CHECK(late.size() <= 1);
        for (const auto& key : late) {
            if (key.rfind("Escape_Intro_Spt|A_Ambience_Animals.Pigeons_RAW.", 0) != 0)
                throw std::runtime_error("read late: " + key);
        }
        CHECK_EQ(mix->stats().bank_fallback_reads, int(late.size()));
        mix->set_output_sink([&](const int16_t* pcm, size_t frames) { ring.push(pcm, frames); });
        auto play = [&](const char* label) {
            auto* cue = mix->find_cue(label);
            if (!cue) throw std::runtime_error(std::string("missing cue ") + label);
            const auto id = mix->play_director_cue(cue, 1.f, 1.f);
            CHECK(id != 0);
            return id;
        };
        auto listen = [&] {
            size_t audible = 0;
            for (int i = 0; i < 60; ++i) {
                mix->tick(1.f / 60);
                mix->flush_output();
                int16_t pcm[1600]{};
                CHECK_EQ(ring.pop(pcm, 800), 800u);
                for (auto sample : pcm) audible += sample != 0;
            }
            CHECK(audible > 0);
        };
        const auto bed = play("Edge_SB01_Mus.A_M_SP01B.Music.ambience_01");
        listen();
        if (!session.resume_checkpoint("Office", why)) throw std::runtime_error("Office: " + why);
        CHECK(session.pending_zone_swap() && session.target_zone_index() == 2);
        CHECK(!session.commit_zone_swap(2, e0, why));
        CHECK(session.active_zone_index() == 0);
        why.clear();
        auto e2 = read_plan(2);
        // The boot found these files. The change must not open them again:
        // on the console that open waits behind the level reads.
        fs::rename(dir + "/E2/scene", dir + "/E2/scene.away");
        const bool committed = session.commit_zone_swap(2, e2, why);
        fs::rename(dir + "/E2/scene.away", dir + "/E2/scene");
        CHECK(committed);
        if (!committed && !session.commit_zone_swap(2, e2, why)) throw std::runtime_error(why);
        // The first view after it finds the movers bound.
        CHECK(e2.sync_bound(session.story().scene.world, &session.story().streaming->state()) != nullptr);
        CHECK_EQ(session.sync_bindings(e2).size(), 221u);
        CHECK(session.bindings_complete() && session.active_zone_index() == 2 && !session.pending_zone_swap());
        CHECK(session.swap_timing().shutdown_ms == 0 && session.swap_timing().init_ms == 0);
        if (mix != audio_instance(*session.runtime().vm)) throw std::runtime_error("Flight mixer replaced");
        mix->stop_director_cue(bed);
        play("Escape_Off_Spt.A_SP01B.Arriving_Elevators.Ding");
        play("Edge_SB01_Mus.A_M_SP01B.Music.CS03");
        listen();
        CHECK(session.tick_pad(idle));
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        mix->flush_output();
        CHECK_EQ(mix->stats().bank_opens, 1);
        CHECK(mix->cold_waves() == late);
        CHECK_EQ(mix->mixer().stats().voice_steals, 0);
        CHECK_EQ(mix->stats().errors, 0);
        CHECK_EQ(ring.stats().underrun_grains, 0u);
        CHECK_EQ(session.audio().stats().output.underruns, 0u);
        CHECK_EQ(ring.stats().dropped_frames, 0u);
        if (edge && !session.capture_characters(why)) throw std::runtime_error(why);
        std::printf("    Flight %s E0 70 -> Office %zu warm=%zu opens=%d fallback=%d steals=%d underruns=%llu\n",
                    lang, session.telemetry().resolved_movers, warm, int(mix->stats().bank_opens),
                    int(mix->stats().bank_fallback_reads), int(mix->mixer().stats().voice_steals),
                    (unsigned long long)ring.stats().underrun_grains);

        CHECK(!fs::exists(dir + "/.runtime"));
        CHECK(!fs::exists(dir + "/scene/characters"));
        // Integration probe for cores with field-bearing sublevel detach.
        // On the original core Escape_Off_Spt is permanently pinned.
        if (std::getenv("ME_FLIGHT_REVERSE")) {
            if (!session.resume_checkpoint("Start", why)) throw std::runtime_error("Return to E0: " + why);
            CHECK(session.pending_zone_swap() && session.target_zone_index() == 0);
            if (!session.commit_zone_swap(0, e0, why)) throw std::runtime_error(why);
            CHECK(session.active_zone_index() == 0 && session.bindings_complete());
            CHECK(audio_instance(*session.runtime().vm) == mix);
        }
    }
}

static void press_intro_lift_button(Sp01VitaSession& session) {
    auto& w = session.story().scene.world;
    PadSample pad{};
    pad.dt = 1.f / 30;
    auto bridge = [&](int id) {
        for (const auto& pkg : w.linker().packages())
            if (pkg->name() == "Escape_Intro-Off_Spt") return w.linker().resolve(pkg.get(), id);
        throw std::runtime_error("missing lift package");
    };
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    auto loc = w.get_vec(bridge(2922), "Location");
    loc.y += 50;
    loc.z = w.get_vec(bridge(1094), "Location").z + 93.2f;
    w.set_vec(pawn, "Location", loc);
    w.set_rot(pawn, "Rotation", {0, -16384, 0});
    w.set_rot(pc, "Rotation", w.get_rot(pawn, "Rotation"));
    if (std::getenv("AMR_TRACE_ARRIVALS")) std::printf("button f%d\n", w.frame());
    pad.buttons = MeCross;
    CHECK(session.tick_pad(pad));
}

// A decoded template stays for the whole chapter part, so its lists hold no room for more.
TEST(me_flight_particle_templates_hold_no_spare_room) {
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) {
        amrtest::skip("requires the Flight stage");
        return;
    }
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    Sp01VitaSession session;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    size_t templates = 0, modules = 0, spare = 0;
    for (const Object* o : session.story().scene.world.linker().objects()) {
        if (!o || !o->cls || !o->props || o->cls->path() != "Engine.ParticleSystem") continue;
        const auto program = particles::decode(o);
        ++templates;
        for (const auto& slot : program.slots)
            for (const auto& lod : slot.lods) {
                modules += lod.modules.size();
                spare += lod.modules.capacity() - lod.modules.size() + lod.bursts.capacity() - lod.bursts.size();
            }
    }
    CHECK(templates > 50);
    CHECK(modules > 500);
    CHECK_EQ(spare, size_t(0));
}

// What decides how an emitter is drawn, read from the objects of the game.
TEST(me_flight_particle_drawing_rules_are_read) {
    const auto *stage = std::getenv("ME_FLIGHT_STAGE"), *data = std::getenv("ME_SP01_DATA");
    if (!stage || !data) {
        amrtest::skip("requires the Flight stage");
        return;
    }
    Sp01VitaOptions opt;
    opt.chapter = "SP01b", opt.language = "FRA", opt.root = data, opt.stage = stage;
    Sp01VitaSession session;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    size_t helpers = 0, helper_pieces = 0, on_axis = 0, along = 0;
    for (const Object* o : session.story().scene.world.linker().objects()) {
        if (!o || !o->cls || !o->props || o->cls->path() != "Engine.ParticleSystem") continue;
        const auto program = particles::decode(o, true);
        for (const auto& slot : program.slots)
            for (const auto& lod : slot.lods) {
                if (!lod.visual) continue;
                helpers += lod.visual->render_mode != 0;
                helper_pieces += lod.visual->render_mode && lod.mesh;
                on_axis += lod.visual->lock_axis != 0 && !lod.mesh;
                along += lod.mesh && lod.visual->alignment == 2;
                CHECK(lod.visual->render_mode == 0 || lod.visual->render_mode == 3);
                CHECK(lod.visual->lock_axis <= 6);
            }
    }
    std::printf("    helpers %zu (pieces %zu), sprites on an axis %zu, pieces along their speed %zu\n", helpers, helper_pieces, on_axis, along);
    CHECK(helpers > 0);
    CHECK_EQ(helper_pieces, size_t(0));
    CHECK(on_axis > 0);
    CHECK(along > 0);
}

// Replay the same interior button as me_campaign_traverse_30 on the staged
// adapter so the body blobs and source receipts match the other arrivals.
TEST(me_flight_lift_arrival_accounting) {
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) {
        amrtest::skip("requires the Flight stage");
        return;
    }
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    Sp01VitaSession session;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto& story = session.story();
    auto& w = story.scene.world;
    if (std::getenv("AMR_TRACE_ARRIVALS"))
        story.set_action_observer([&](Object* node, int pin) { amrtest::trace_action(w, node, pin); });
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < 1200 && story.active_checkpoint() == "Start"; ++i) CHECK(session.tick_pad(pad));
    CHECK(story.active_checkpoint() == "after_intro_flight");
    press_intro_lift_button(session);
    pad.buttons = 0;
    const int limit = story.streaming->sliced() ? 1500 : 360;
    for (int i = 0; i < limit && !session.pending_zone_swap(); ++i) CHECK(session.tick_pad(pad));
    CHECK_EQ(session.target_zone_index(), 2);
    amrtest::trace_arrivals(story);

    // One departure followed by one arrival, with no phase counted twice.
    std::vector<std::string> frames;
    for (const auto& line : story.streaming->activation_report()) {
        if (line.compare(0, 14, "arrival owner ")) continue;
        std::istringstream row(line.substr(14));
        std::string frame, field;
        row >> frame;
        frames.push_back(frame);
        uint64_t sum = 0;
        for (const auto* key : {"read", "decompress", "link", "instantiate", "collision",
                                "beginplay", "kismet", "unload", "detach", "gc", "other", "total"}) {
            const auto prefix = std::string(key) + "_us=";
            if (!(row >> field) || field.compare(0, prefix.size(), prefix))
                throw std::runtime_error("bad arrival field: " + line);
            const auto value = std::stoull(field.substr(prefix.size()));
            if (prefix == "total_us=") CHECK_EQ(value, sum);
            else sum += value;
        }
    }
    if (story.streaming->sliced()) {
        // Seven departures in descriptor order. The first is hidden on
        // activation, each clear is one visit later, the successor six later.
        CHECK(story.changes.size() >= 15);
        const auto first = std::find_if(story.changes.begin(), story.changes.end(),
            [](const auto& event) { return event.frame && !event.visible; });
        if (story.changes.end() - first < 15) throw std::runtime_error("missing lift changes");
        for (int i = 0; i < 7; ++i) {
            const auto& hide = first[2*i];
            const auto& clear = first[2*i + 1];
            CHECK(hide.loaded && !hide.visible);
            CHECK(!clear.loaded && !clear.visible);
            CHECK(clear.package == hide.package);
            CHECK_EQ(hide.frame, first->frame + 11*i);
            CHECK_EQ(clear.frame, hide.frame + 1);
        }
        CHECK(first[14].frame >= first[13].frame + 6);
        CHECK(frames.size() >= 15u);
        return;
    }
    CHECK_EQ(frames.size(), 2u);
    if (frames.size() == 2) {
        CHECK(frames.front() != frames.back());
        CHECK(frames.back() == "f" + std::to_string(w.frame()));
    }
}

TEST(me_sp01_vita_flight_pope_exit_and_direct_restore) {
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage || !std::filesystem::exists(std::string(stage) + "/E3/zone.levels")) return;
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    for (bool direct : {true, false}) {
        Sp01VitaOptions opt;
        opt.chapter = "SP01b";
        opt.language = "FRA";
        opt.root = data;
        opt.stage = stage;
        if (direct) opt.audio_checkpoint = "Office_AfterCS";
        Sp01VitaSession session;
        std::string why;
        const auto boot_before = body_blob_counters();
        if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
            throw std::runtime_error("Flight boot: " + why);
        const auto boot_blobs = body_blob_delta(boot_before);
        auto& story = session.story();
        auto& w = story.scene.world;
        auto& lk = w.linker();
        HostDisplay display;
        display.open("SP01b", stage);
        auto swap = [&](int zone, size_t count) {
            display.frame(session, false);
            CHECK(session.pending_zone_swap() && session.target_zone_index() == zone);
            std::vector<SceneBinding> rows;
            if (!load_scene_bindings(session.zone_scene_path(zone), &rows, &why))
                throw std::runtime_error(why);
            SceneBindingPlan plan(rows);
            if (!session.commit_zone_swap(zone, plan, why)) throw std::runtime_error(why);
            const size_t bodies = size_t(std::count_if(rows.begin(), rows.end(), [](const auto& b) { return b.body() || b.late(); }));
            CHECK_EQ(rows.size() - bodies, count);
            CHECK(session.sync_bindings(plan).size() >= rows.size());
            CHECK(session.bindings_complete() && session.active_zone_index() == zone);
        };
        auto* pc = w.local_player()->controller();
        auto pawn = [&] { return w.get_object(pc, "Pawn"); };
        PadSample idle;
        idle.dt = 1.f / 30;
        auto tick = [&] {
            PlayerCameraPOV view;
            if (!session.tick_pad(idle) || !session.player_view(view, why))
                throw std::runtime_error(story.active_checkpoint() + ": " + why);
            display.frame(session, false);
        };
        const auto before = body_blob_counters();
        if (!session.resume_checkpoint(direct ? "Office_AfterCS" : "Office", why))
            throw std::runtime_error(why);
        const auto blobs = body_blob_delta(before);
        CHECK(!std::filesystem::exists(opt.stage + "/.runtime"));
        if (boot_blobs.used > 0 &&
            std::filesystem::exists(opt.stage + (direct ? "/E3/plain/me-boot.id" : "/E2/plain/me-boot.id"))) {
            bool has_amb = false;
            for (const auto& entry : std::filesystem::directory_iterator(
                     opt.stage + (direct ? "/E3/plain" : "/E2/plain"))) {
                if (entry.path().extension() == ".amb") { has_amb = true; break; }
            }
            if (has_amb) CHECK(blobs.used > 0);
        }
        swap(direct ? 3 : 2, 221);
        if (direct) {
            auto* mix = audio_instance(*session.runtime().vm);
            CHECK(mix && mix->mixer().bank());
            std::vector<std::string> keys;
            const bool cooked = mix->mixer().bank()->cue("@warm.3", keys);
            if (std::getenv("ME_CHECK_ZONE_AUDIO")) CHECK(cooked);
            if (cooked) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (!mix->mixer().prefetch_finished() && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                CHECK(mix->mixer().prefetch_finished());
                CHECK(mix->mixer().encoded_bytes() <= AudioPrefetch::kMaxBankWarm);
                const auto reads = mix->stats().bank_fallback_reads;
                // Exercise every variant without waiting for a random idle impact.
                for (auto* cue : {
                         "Escape_Off_Spt.A_Effects_Bullet_Impacts.Glass_Window.9mm_Glass_Window_Shatter_NoDebris",
                         "Escape_Off_Spt.A_Props_Interactive.Doors.Door_Barge",
                         "Escape_Off-R1_Slc.A_Props_Interactive.Doors.Door_Hit",
                         "TdGame.A_Material_Footstep.Concrete._08_Female_FootStepLandSoft",
                         "Edge_SB01_Mus.A_M_SP01B.Music.chase_01",
                         "Edge_SB01_Mus.A_M_SP01B.Music.ambience_01"}) {
                    CHECK(mix->preload_cue(mix->find_cue(cue)));
                    CHECK_EQ(mix->stats().bank_fallback_reads, reads);
                }
            }
        }
        CHECK(story.scene.collision.level("Escape_Off"));
        LevelCollisionProviders providers;
        for (size_t i = 0; i < lk.packages().size(); ++i)
            if (lk.package_has_fields(i) && !lk.package_detached(lk.packages()[i]->name()))
                providers.push_back(lk.packages()[i]->name());
        LevelCollisionIdentity id;
        if (!level_collision_identity(lk, "Escape_Off", "", &id, &why, nullptr, 3, false, &providers))
            throw std::runtime_error(why);
        // The other levels around do not matter: either zone's file will do.
        CHECK(alc3_matches_key(opt.stage + "/E2/collision/Escape_Off.alc", id.key));
        CHECK(alc3_matches_key(opt.stage + "/E3/collision/Escape_Off.alc", id.key));
        auto clip = [&](int id) -> Object* {
            for (const auto& pkg : lk.packages())
                if (pkg->name() == "Escape_Off_Spt") return lk.resolve(pkg.get(), id);
            throw std::runtime_error("missing SWAT package");
        };
        for (int id : {208, 209, 210}) {
            auto* o = clip(id);
            CHECK(o && o->package->released() && o->package->retained_native_export_bytes(id - 1));
        }
        if (direct) {
            CHECK(story.active_checkpoint() == "Office_AfterCS");
            CHECK(story.streaming->level_visible("Escape_Off-R1_Spt"));
            for (int i = 0; i < 60; ++i) tick();
            std::printf("    Direct E3 221 bindings, arrival AMB1=%llu\n", (unsigned long long)blobs.used);
            continue;
        }
        if (std::getenv("AMR_TRACE_ARRIVALS")) {
            std::printf("office f%d\n", w.frame());
            story.set_action_observer([&](Object* node, int pin) { amrtest::trace_action(w, node, pin); });
        }
        // Enter the authored trigger, then let the film and its completion
        // graph run. No synthetic remote event or manual spawn.
        for (int i = 0; i < 255; ++i) tick();
        w.set_vec(pawn(), "Location", {5888, 5696, 12416});
        for (int i = 0; i < 4500 && !session.pending_zone_swap(); ++i) tick();
        swap(3, 221);
        CHECK(story.active_checkpoint() == "Office_AfterCS");
        for (int i = 0; i < 60; ++i) tick();
        const auto* assault = lk.find_class("TdSpContent.TdBotPawn_Assault");
        CHECK(std::count_if(w.actors().begin(), w.actors().end(), [&](auto* a) {
            return a && a->is_a(assault) && w.is_live(a);
        }) >= 3);
        auto check_clips = [&] {
            for (int id : {208, 209, 210}) {
                auto* o = clip(id);
                CHECK_EQ(o->package->retained_native_export_bytes(id - 1), 0u);
                if (!animtree_cached_sequence(lk, o, why)) throw std::runtime_error(why);
            }
            CHECK(take_native_export_errors().empty());
        };
        check_clips();
        auto* victim = pawn();
        lethal_damage(w, victim);
        for (int i = 0; i < 450 && (!pawn() || pawn() == victim); ++i) tick();
        CHECK(pawn() && pawn() != victim && w.is_live(pawn()));
        CHECK(story.active_checkpoint() == "Office_AfterCS");
        for (int i = 0; i < 60; ++i) tick();
        check_clips();
        if (std::getenv("AMR_TRACE_ARRIVALS")) std::printf("office exit f%d\n", w.frame());
        w.set_vec(pawn(), "Location", {3488, 896, 13120});
        // Seven hides and seven arrivals alone require 144 frames on
        // the PC visit grid, before package work or IO can add any wait.
        const int timeout = story.streaming->sliced() ? 900 : 120;
        for (int i = 0; i < timeout && !session.pending_zone_swap(); ++i) tick();
        swap(4, 95);
        if (story.streaming->sliced()) tick(); // observe the load's Finished visit
        amrtest::trace_arrivals(story);
        CHECK(story.active_checkpoint() == "After_Office");
        CHECK(lk.package_detached("Escape_Off_Spt"));
        // E4 spawns AITemplate_Gunner whose SK_TKY_Cop_Support_LowPoly lives as
        // a forced export in Escape_R1_Spt (11492); verify it survived release.
        {
            Object* gunner_mesh = nullptr;
            for (const auto& pkg : lk.packages()) {
                if (pkg->name() == "Escape_R1_Spt") {
                    gunner_mesh = lk.resolve(pkg.get(), 11492);
                    break;
                }
            }
            CHECK(gunner_mesh && gunner_mesh->package->released());
            CHECK(gunner_mesh->package->retained_native_export_bytes(11492 - 1) > 0);
        }
        for (int i = 0; i < 30; ++i) tick();
        if (!session.resume_checkpoint("Office", why)) throw std::runtime_error(why);
        swap(2, 221);
        CHECK(!lk.package_detached("Escape_Off_Spt"));
        for (int id : {208, 209, 210})
            if (!animtree_cached_sequence(lk, clip(id), why)) throw std::runtime_error(why);
        CHECK(take_native_export_errors().empty());
        CHECK(!story.streaming->stats().failed && !story.streaming->stats().tags_failed);
        std::printf("    Office AMB1=%llu -> E3 clips 208-210, death/retry -> E4 95 -> Office reload\n",
                    (unsigned long long)blobs.used);
    }
}

TEST(me_sp01_vita_weapon_meshes_decode_lod0) {
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!stage) return;
    std::string why;
    auto pkg = Package::load_file(std::string(stage) + "/plain/TdGame.upk", Package::Mode::kStream, &why);
    CHECK(pkg);
    if (!pkg) return;
    for (const char* weapon : {"SK_FNSCARL", "SK_Glock18", "SK_Colt1911", "SK_FNMinimi", "SK_Neostead"}) {
        const auto name = names().make(weapon);
        const auto& exports = pkg->exports();
        const auto it = std::find_if(exports.begin(), exports.end(), [&](const ExportEntry& e) {
            return e.name == name && pkg->index_name(e.class_index) == names().make("SkeletalMesh");
        });
        CHECK(it != exports.end());
        if (it == exports.end()) continue;
        CookedBody body;
        CHECK(read_cooked_body(*pkg, size_t(it - exports.begin()), &body));
        if (!body.ok) continue;
        SkelMesh mesh;
        CHECK(read_skeletal_mesh(body.data, body.size, body.tail, pkg.get(), nullptr, &mesh, &why));
        std::printf("    %s bones=%zu vertices=%zu indices=%zu %s\n", weapon, mesh.bones.size(),
                    mesh.vertices.size(), mesh.indices.size(), why.c_str());
        CHECK(mesh.ok && !mesh.bones.empty() && !mesh.vertices.empty() && !mesh.indices.empty());
        CHECK_EQ(mesh.num_uv_sets, 3u);
        CHECK_EQ(mesh.indices.size() % 3, 0u);
        for (auto index : mesh.indices) CHECK(index < mesh.vertices.size());
        for (const auto& v : mesh.vertices)
            for (int j = 0; j < 4; ++j)
                if (v.weight[j]) CHECK(v.bone[j] < mesh.bones.size());
        // Reject unknown counts up front and mismatches at the GPU header.
        if (body.size >= body.tail + 4) {
            for (uint8_t channels : {0, 4, 1}) {
                body.owned[body.tail] = channels;
                CHECK(!read_skeletal_mesh(body.data, body.size, body.tail, pkg.get(), nullptr, &mesh, &why));
                CHECK(why.find(channels == 1 ? "bad GPU vertex buffer" : "bad native prefix") != std::string::npos);
            }
        }
    }
}

TEST(me_sp01_vita_rejects_invalid_boot_options_before_loading) {
    Sp01VitaSession session;
    std::string why;
    Sp01VitaOptions options;
    CHECK(!session.boot(options, why) && !why.empty());
    options.root = "unused";
    options.language = "DEU";
    why.clear();
    CHECK(!session.boot(options, why) && !why.empty());
    CHECK(!session.started());
}

TEST(me_sp01_vita_zone_swap_contract_is_closed_without_story) {
    Sp01VitaSession session;
    CHECK(session.active_zone() == Sp01RenderZone::Zone0);
    CHECK(!session.pending_zone_swap());

    Sp01VitaOptions options;
    options.root = "unused";
    options.language = "FRA";
    amrtest::TempDir root("me-sp01-zone-XXXXXX");
    options.stage = root.path + "/sp01_z0";
    std::string why;
    CHECK(!session.boot(options, why));
    CHECK(session.zone_scene_path(Sp01RenderZone::Zone0) == options.stage + "/scene/Edge_p.vsc");
    const size_t slash = options.stage.find_last_of('/');
    const std::string zone2 = options.stage.substr(0, slash + 1) + "sp01_z2";
    CHECK(session.zone_scene_path(Sp01RenderZone::Zone2) == zone2 + "/scene/Edge_Pt2.vsc");
    std::filesystem::create_directories(zone2 + "/audio/FRA");
    std::ofstream(zone2 + "/audio/FRA/audio.vap") << "1";
    CHECK(session.zone_audio_dir(Sp01RenderZone::Zone2) == zone2 + "/audio/FRA");

    SceneBindingPlan empty_plan({});
    why.clear();
    CHECK(!session.commit_zone_swap(Sp01RenderZone::Zone2, empty_plan, why));
    CHECK(!why.empty());
    CHECK(session.active_zone() == Sp01RenderZone::Zone0);
    CHECK(!session.telemetry().pending_zone_swap);
}

TEST(me_sp01_vita_warms_factory_meshes) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("Rooftop_Action", why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& lk = w.linker();
    const auto slots = lk.objects().size();
    const auto actors = w.actors();
    if (!session.load_characters(why)) throw std::runtime_error(why);
    CHECK_EQ(lk.objects().size(), slots);
    CHECK(w.actors() == actors);
    const auto loaded = animtree_asset_memory(lk).mesh.decoded;
    CHECK(animtree_cached_mesh(lk, lk.find("CH_TKY_Cop_Patrol.SK_TKY_Cop_Patrol")));
    CHECK_EQ(animtree_asset_memory(lk).mesh.decoded, loaded);
}

TEST(npc_scan_keeps_paths_and_classes_only_while_they_hold) {
    NpcScan scan;
    scan.begin(1);
    Object package, group, mesh;
    package.name = names().make("CH_Scan");
    group.name = names().make("Group");
    mesh.name = names().make("SK_Body");
    mesh.outer = &package;
    CHECK(scan.path(nullptr).empty());
    CHECK(scan.path(&mesh) == std::string("ch_scan.sk_body"));
    CHECK(scan.path(&mesh) == std::string("ch_scan.sk_body"));
    // Another mesh in the same memory: its name, its number, its owner, a longer and a shorter chain.
    mesh.name = names().make("SK_Head");
    CHECK(scan.path(&mesh) == std::string("ch_scan.sk_head"));
    mesh.name.number = 3;
    CHECK(scan.path(&mesh) == NameTable::lower(mesh.path()));
    mesh.name = names().make("SK_Head");
    group.outer = &package;
    mesh.outer = &group;
    CHECK(scan.path(&mesh) == std::string("ch_scan.group.sk_head"));
    package.name = names().make("CH_Other");
    CHECK(scan.path(&mesh) == std::string("ch_other.group.sk_head"));
    group.outer = nullptr;
    CHECK(scan.path(&mesh) == std::string("group.sk_head"));
    mesh.outer = nullptr;
    CHECK(scan.path(&mesh) == std::string("sk_head"));
    mesh.outer = &package;
    CHECK(scan.path(&mesh) == std::string("ch_other.sk_head"));

    std::vector<Class> classes(3000);
    size_t asked = 0;
    const auto look = [&] {
        size_t wrong = 0;
        for (size_t i = 0; i < classes.size(); ++i)
            wrong += scan.possible(&classes[i], [&] { ++asked; return i % 3 == 0; }) != (i % 3 == 0);
        return wrong;
    };
    CHECK_EQ(look(), 0u);
    CHECK_EQ(asked, classes.size());
    scan.begin(1);
    CHECK_EQ(look(), 0u);
    CHECK_EQ(asked, classes.size());
    // A package came or went: another class can stand at the same place.
    scan.begin(2);
    CHECK_EQ(look(), 0u);
    CHECK_EQ(asked, 2 * classes.size());
}

// Each step compares the plan, on the render thread and on the game thread, with
// a search of every binding by its path.
TEST(mover_bindings_follow_actors_and_packages) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE");
        return;
    }
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    SceneData scene;
    if (!session.boot(options, why) || !session.start(why) ||
        !load_scene_file(std::string(stage) + "/scene/Edge_p.vsc", &scene, &why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& lk = w.linker();
    const auto* stream = &session.story().streaming->state();
    auto rows = scene.bindings;
    // The bodies have a case of their own, and no actor to search.
    rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& b) { return b.body(); }), rows.end());
    if (rows.size() < 10) throw std::runtime_error("few movers");
    SceneBindingPlan plan(rows);
    size_t asked = 0;
    // `questions`: how many bindings the step may search. `bound`: the render thread knows them all.
    const auto same = [&](const char* step, size_t questions, bool bound) {
        const auto expected = sync_scene_bindings(rows, w, stream);
        const auto equal = [&](const std::vector<SceneBindingState>& states) {
            size_t wrong = 0;
            for (size_t i = 0; i < expected.size(); ++i)
                wrong += states[i].visible != expected[i].visible || states[i].resolved != expected[i].resolved ||
                         std::memcmp(states[i].delta, expected[i].delta, sizeof expected[i].delta) != 0;
            return wrong == 0;
        };
        const auto* early = plan.sync_bound(w, stream);
        bool good = bool(early) == bound && (!early || equal(*early));
        const auto& states = plan.sync(w, stream);
        good = good && states.size() == expected.size() && equal(states) && plan.questions() == asked + questions;
        if (!good) std::printf("    %s: bound=%d questions=%zu\n", step, int(early != nullptr), plan.questions() - asked);
        CHECK(good);
        asked = plan.questions();
        return size_t(std::count_if(expected.begin(), expected.end(), [](const auto& b) { return b.resolved; }));
    };
    CHECK_EQ(same("first", rows.size(), false), rows.size());
    same("again", 0, true);

    auto* emitter = lk.find_class("Engine.EmitterSpawnable");
    const auto spawn = [&] {
        auto* a = w.spawn(emitter, nullptr, Name{}, {}, {}, nullptr, &why);
        if (!a) throw std::runtime_error("spawn: " + why);
        return a;
    };
    // An actor below the movers leaves the list, and all of them move down.
    size_t lowest = SIZE_MAX;
    for (const auto& b : rows)
        lowest = std::min(lowest, size_t(std::find(w.actors().begin(), w.actors().end(), lk.find(b.actor)) - w.actors().begin()));
    Object* early = nullptr;
    for (size_t i = 0; i < lowest && !early; ++i)
        if (w.actors()[i] && w.actors()[i] != w.world_info() && w.destroy(w.actors()[i])) early = w.actors()[i];
    CHECK(early);
    same("an actor below them left", 0, true);
    auto* extra = spawn();
    CHECK(extra);
    same("an actor joined", 0, true);

    // Packages came: the classes are read again, the paths are not.
    CHECK(lk.link());
    same("packages came", 0, false);
    same("after the packages", 0, true);

    // A new draw list: other order, one new row, one with another baked place.
    std::reverse(rows.begin(), rows.end());
    const auto held = rows.back();
    rows.pop_back();
    plan.replace(rows);
    same("a shorter list", 0, true);
    rows.push_back(held);
    rows[3].baked_actor[12] += 64.f;
    plan.replace(rows);
    same("a longer list", 1, false);
    CHECK(lk.link());
    rows[3].baked_actor[12] -= 64.f;
    plan.replace(rows);
    same("a new list and new packages", 0, false);

    // A script gives a living mover the component of another one.
    auto* mover = lk.find(rows[0].actor);
    auto* own = w.get_object(mover, "StaticMeshComponent");
    auto* other = w.get_object(lk.find(rows[1].actor), "StaticMeshComponent");
    CHECK(mover && own && other && own != other);
    w.set_object(mover, "StaticMeshComponent", other);
    CHECK_EQ(same("another component", 1, false), rows.size() - 1);
    w.set_object(mover, "StaticMeshComponent", own);
    w.destroy(spawn());  // a missing binding is searched when the actor list has changed
    CHECK_EQ(same("its own component", 1, false), rows.size());

    // The name of a living mover changes, as when another actor takes its memory.
    const Name name = mover->name;
    mover->name = names().make("AnotherMover");
    CHECK_EQ(same("another name", 1, false), rows.size() - 1);
    mover->name = name;
    CHECK(lk.link());
    w.destroy(spawn());
    CHECK_EQ(same("its own name", 1, false), rows.size());

    // A mover that is marked as deleted and still stands in the list, then packages come.
    w.set_bool(mover, "bDeleteMe", true);
    CHECK_EQ(same("a deleted mover", 0, true), rows.size() - 1);
    CHECK(lk.link());
    CHECK_EQ(same("a deleted mover and new packages", 1, false), rows.size() - 1);
    w.set_bool(mover, "bDeleteMe", false);
    same("back in the world", 0, true);

    // A level leaves in the tick in which another actor joins.
    auto* level = mover->outer;
    ObjectSet leaving;
    size_t gone = 0;
    for (auto* a : w.actors()) if (a && a->outer == level && a != w.world_info()) leaving.insert(a);
    for (const auto& b : rows) gone += leaving.count(lk.find(b.actor));
    CHECK(gone > 0);
    CHECK(spawn());
    w.detach_level_objects(leaving);
    CHECK(spawn());
    CHECK(lk.link());
    CHECK_EQ(same("a level left", gone, false), rows.size() - gone);
    CHECK_EQ(same("and stays away", 0, true), rows.size() - gone);
}

// The cars of the streets have no mesh, or one of five: Kismet gives each a new body on every trip
// (SeqAct_RandomSwitch, SeqAct_SetStaticMesh). The renderer must get that body where the actor stands.
TEST(mesh_changes_of_kismet_reach_the_picture) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE");
        return;
    }
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    const auto* stream = &session.story().streaming->state();
    const auto mesh_of = [&](Object* actor) {
        return w.get_object(w.get_object(actor, "StaticMeshComponent"), "StaticMesh");
    };
    // Every body that an action can give, cooked where the first actor stands, and the placed meshes.
    std::map<std::pair<std::string, std::string>, Object*> bodies;
    std::map<Object*, Object*> cars;  // actor, first mesh
    std::vector<SceneBinding> rows;
    for (auto* op : w.linker().objects()) {
        if (!op || !op->props || !apt::is_a(op, "SeqAct_SetStaticMesh") || (op->flags & RF_ArchetypeObject)) continue;
        auto* mesh = w.get_object(op, "NewStaticMesh");
        for (auto* actor : amr::me::mesh_targets(op)) {
            if (!w.is_live(actor)) continue;
            if (cars.emplace(actor, mesh_of(actor)).second && mesh_of(actor)) {
                SceneBinding placed;
                CHECK(capture_scene_binding(w.get_object(actor, "StaticMeshComponent"), &placed));
                rows.push_back(placed);
            }
            if (mesh) bodies.emplace(std::pair(actor->outer->path(), mesh->path()), actor);
        }
    }
    const size_t placed = rows.size();
    for (const auto& [key, actor] : bodies) {
        SceneBinding b;
        CHECK(capture_scene_binding(w.get_object(actor, "StaticMeshComponent"), &b));
        b.actor = SceneBinding::any_actor;
        b.component = key.second;
        rows.push_back(b);
    }
    CHECK(cars.size() > 10 && bodies.size() > 3);
    SceneBindingPlan plan(rows);
    size_t changed = 0, shown = 0, bad = 0, unlike = 0, other = 0;
    std::map<Object*, Object*> last = cars;
    std::set<Object*> moved;
    for (int frame = 0; frame < 900; ++frame) {
        CHECK(session.tick_pad({}));
        other = 0;
        for (auto& [actor, was] : last) if (mesh_of(actor) != was) { ++changed; moved.insert(actor); was = mesh_of(actor); }
        const auto* early = plan.sync_bound(w, stream);
        const auto& states = early ? *early : plan.sync(w, stream);
        const auto slow = sync_scene_bindings(rows, w, stream);
        unlike += slow.size() != states.size();
        for (size_t i = 0; i < std::min(slow.size(), states.size()); ++i)
            unlike += slow[i].visible != states[i].visible || slow[i].first != states[i].first ||
                      slow[i].count != states[i].count || std::memcmp(slow[i].delta, states[i].delta, sizeof slow[i].delta);
        // What is drawn: mesh and place, from the states alone.
        struct Place { std::string mesh; Vec3 at; };
        std::vector<Place> drawn, wanted;
        const auto put = [&](const SceneBinding& b, const SceneBindingState& s, const std::string& mesh) {
            if (!s.visible) return;
            float at[16];
            scene_matrix_multiply(s.delta, b.baked_actor, at);
            drawn.push_back({mesh, {at[12], at[13], at[14]}});
        };
        for (size_t i = 0; i < rows.size(); ++i) {
            if (i < placed) put(rows[i], states[i], cars.at(w.linker().find(rows[i].actor))->path());
            else for (uint32_t k = 0; k < states[i].count; ++k) put(rows[i], states[states[i].first + k], rows[i].component);
        }
        for (const auto& [actor, first] : cars) {
            auto* c = w.get_object(actor, "StaticMeshComponent");
            const auto& level = actor->outer->package->name();
            if (!mesh_of(actor) || w.get_bool(actor, "bHidden") || w.get_bool(c, "HiddenGame") ||
                !stream->is_loaded(level) || !stream->is_visible(level)) continue;
            wanted.push_back({mesh_of(actor)->path(), w.get_vec(actor, "Location")});
            other += mesh_of(actor) != first;
        }
        shown = std::max(shown, wanted.size());
        bool same = drawn.size() == wanted.size();
        for (const auto& p : wanted) {
            const auto it = std::find_if(drawn.begin(), drawn.end(), [&](const Place& d) {
                return d.mesh == p.mesh && std::hypot(d.at.x - p.at.x, d.at.y - p.at.y, d.at.z - p.at.z) < .1f;
            });
            if (it != drawn.end()) drawn.erase(it);
            else if (same = false; bad < 2)
                std::printf("    frame %d: %s not drawn at %.2f %.2f %.2f\n", frame, p.mesh.c_str(), p.at.x, p.at.y, p.at.z);
        }
        bad += !same;
    }
    std::map<std::string, std::pair<int, int>> models;  // cars placed with it, cars that wear it at the end
    for (const auto& [actor, first] : cars) {
        if (first) ++models[first->path()].first;
        if (mesh_of(actor)) ++models[mesh_of(actor)->path()].second;
    }
    for (const auto& [mesh, n] : models) std::printf("    %s: %d placed, %d now\n", mesh.c_str(), n.first, n.second);
    std::printf("    cars=%zu (%zu placed with a mesh) bodies=%zu changes=%zu of %zu cars, shown at once=%zu, other than "
                "placed=%zu, wrong frames=%zu\n", cars.size(), placed, bodies.size(), changed, moved.size(), shown, other, bad);
    CHECK(changed > 5);
    CHECK(shown > 5);
    CHECK_EQ(bad, 0u);
    CHECK_EQ(unlike, 0u);
}

// The scenes of the Edge hold each of those bodies once for its level, where the actor of its row stands.
TEST(scenes_hold_the_bodies_that_kismet_gives) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE");
        return;
    }
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    std::set<std::pair<std::string, std::string>> wanted;
    for (auto* op : w.linker().objects()) {
        if (!op || !op->props || !apt::is_a(op, "SeqAct_SetStaticMesh") || (op->flags & RF_ArchetypeObject)) continue;
        if (auto* mesh = w.get_object(op, "NewStaticMesh"))
            for (auto* actor : amr::me::mesh_targets(op)) wanted.emplace(actor->outer->path(), mesh->path());
    }
    CHECK(wanted.size() > 3);
    size_t bodies = 0;
    for (const auto zone : {Sp01RenderZone::Zone0, Sp01RenderZone::Zone2}) {
        const std::string path = session.zone_scene_path(zone);
        SceneData scene;
        if (!load_scene_file(path, &scene, &why)) throw std::runtime_error(why);
        for (size_t i = 0; i < scene.bindings.size(); ++i) {
            const auto& b = scene.bindings[i];
            if (!b.body()) continue;
            ++bodies;
            wanted.erase({b.level, b.component});
            auto* asset = w.linker().find(b.component);
            RenderMesh mesh;
            size_t triangles = 0, authored = 0, lit = 0;
            Vec3 light{};
            Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f}, from = lo, to = hi;
            const auto grow = [](Vec3& a, Vec3& z, Vec3 p) {
                a = {std::min(a.x, p.x), std::min(a.y, p.y), std::min(a.z, p.z)};
                z = {std::max(z.x, p.x), std::max(z.y, p.y), std::max(z.z, p.z)};
            };
            for (const auto& d : scene.draws) {
                if (size_t(d.binding_index) != i) continue;
                CHECK(d.flags & kSceneInitiallyHidden);
                triangles += d.index_count / 3;
                for (uint32_t k = d.first_index; k < d.first_index + d.index_count; ++k) {
                    const auto& v = scene.vertices[scene.indices[k]];
                    grow(lo, hi, {v.x, v.y, v.z});
                    if (!(scene.materials[size_t(d.material_index)].flags & kMaterialVertexLight)) continue;
                    uint16_t rgba[4];
                    std::memcpy(rgba, &v.nx, sizeof rgba);
                    light = {light.x + half_to_float(rgba[0]), light.y + half_to_float(rgba[1]), light.z + half_to_float(rgba[2])};
                    ++lit;
                }
            }
            const float n = float(std::max<size_t>(lit, 1));
            std::printf("    %s in %s: %zu triangles, light %.2f %.2f %.2f at %.0f %.0f %.0f\n", b.component.c_str(),
                        b.level.c_str(), triangles, light.x / n, light.y / n, light.z / n, b.baked_actor[12],
                        b.baked_actor[13], b.baked_actor[14]);
            CHECK(triangles > 0);
            CHECK(!lit || light.x + light.y + light.z > .01f * n);
            if (!asset || !load_static_mesh(w.linker(), asset, &mesh, &why)) continue;  // its level is not in yet
            for (const auto& s : mesh.sections) authored += s.index_count / 3;
            const float* m = b.baked_actor;
            for (const auto& v : mesh.vertices) {
                const Vec3 p = v.pos;
                grow(from, to, {p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12], p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13],
                                p.x * m[2] + p.y * m[6] + p.z * m[10] + m[14]});
            }
            CHECK_EQ(triangles, authored);
            CHECK(std::abs(lo.x - from.x) + std::abs(lo.y - from.y) + std::abs(lo.z - from.z) < .5f);
            CHECK(std::abs(hi.x - to.x) + std::abs(hi.y - to.y) + std::abs(hi.z - to.z) < .5f);
        }
    }
    if (!bodies) {
        amrtest::skip("the scenes were cooked before the bodies");
        return;
    }
    for (const auto& [level, mesh] : wanted) std::printf("    MISSING %s in %s\n", mesh.c_str(), level.c_str());
    CHECK(wanted.empty());
}

TEST(me_sp01_vita_adapter_boots_edge_start_on_host) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    CHECK(session.boot(options, why));
    if (!why.empty()) return;
    CHECK(session.hud() != nullptr);
    CHECK(session.post().high >= session.post().low);

    std::vector<std::string> checkpoints;
    session.set_checkpoint_observer([&](const std::string& name) { checkpoints.push_back(name); });
    CHECK(session.start(why));
    if (!why.empty()) return;
    CHECK(checkpoints == std::vector<std::string>{"Edge_Start"});

    SceneData scene;
    CHECK(load_scene_file(std::string(stage) + "/scene/Edge_p.vsc", &scene, &why));
    SceneBindingPlan plan(scene.bindings);
    const auto& states = session.sync_bindings(plan);
    // The scene also holds the bodies that Kismet gives to cars, if it was cooked with them.
    const size_t bodies = size_t(std::count_if(scene.bindings.begin(), scene.bindings.end(), [](const auto& b) { return b.body(); }));
    CHECK_EQ(scene.bindings.size() - bodies, 101u);
    CHECK(states.size() >= scene.bindings.size());
    CHECK(session.bindings_complete());
    CHECK_EQ(session.telemetry().resolved_movers, states.size());

    // A runtime name need not exist in the linker's original path index.
    // Both UE encodings must bind and a missing or mis-cased path must not.
    auto& w = session.story().scene.world;
    if (scene.bindings.empty()) return;
    auto* mover = w.linker().find(scene.bindings.front().actor);
    auto* component = w.linker().find(scene.bindings.front().component);
    CHECK(mover && component && component->outer == mover);
    if (!mover || !component || component->outer != mover) return;
    const Name original = mover->name;
    const std::string label = "LiveMoverTest_327";
    for (Name name : {names().make_split(label), names().make(label)}) {
        mover->name = name;
        auto current = scene.bindings.front();
        current.actor = mover->path();
        current.component = component->path();
        auto wrong = current, missing = current;
        wrong.actor[wrong.actor.rfind('.') + 1] = 'l';
        missing.actor += "9";
        const auto count = names().size();
        SceneBindingPlan transient({current, wrong, missing});
        const auto& result = transient.sync(w, nullptr);
        CHECK(result[0].resolved && !result[1].resolved && !result[2].resolved);
        CHECK_EQ(names().size(), count);
        mover->name = original;
        CHECK(!transient.sync(w, nullptr)[0].resolved);
    }
    CHECK(session.sync_bindings(plan)[0].resolved);

    PadSample pad;
    pad.dt = 1.f / 60;
    perf::RootTick phases{};
    {
        perf::RootTickScope scope(&phases);
        CHECK(session.tick_pad(pad));
    }
    CHECK_EQ(phases.calls[perf::RootAudio], 1u);
    // The persistent Edge_p package plus the 18 streamed sublevels are
    // already resident at Edge_Start; one input frame is enough to exercise
    // the live player path before reading telemetry.
    PlayerCameraPOV view;
    CHECK(session.player_view(view, why));
    CHECK(session.near_clip() > 0);
    const auto memory = session.telemetry();
    CHECK_EQ(memory.active_maps.size(), 19u);
    CHECK(memory.visible_maps.size() == 19u);
    CHECK(memory.linker_graph_bytes > 0);
    CHECK(memory.collision_bytes > 0);
    CHECK(memory.checkpoint == "Edge_Start");
    CHECK_EQ(memory.pt1_resident, 9u);
    CHECK_EQ(memory.pt2_arrivals_resident, 0u);
    CHECK(memory.pending_loads.empty());
    CHECK(memory.pending_unloads.empty());

    CHECK(session.load_characters(why));
    if (!why.empty()) return;
    CHECK(session.capture_characters(why));
    if (!why.empty()) return;
    auto& cast = session.characters();
    CHECK_EQ(cast.upper.vertices.size(), 4037u);
    CHECK_EQ(cast.parts.size(), 1u);
    CHECK_EQ(cast.parts[0].vertices.size(), 3120u);
    const std::string chars = std::string(stage) + "/scene/characters/";
    const bool any_npc_cooked = std::filesystem::exists(chars + "celeste.vsk") ||
                                std::filesystem::exists(chars + "cop-patrol.vsk") ||
                                std::filesystem::exists(chars + "helicopter.vsk");
    CHECK(cast.npc_available() == any_npc_cooked);
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size()), npc;
    if (cast.npc_available() && !cast.npcs.empty()) npc.resize(cast.npcs[0].vertices.size());
    CHECK(cast.skin(arms.data(), legs.data(), npc.empty() ? nullptr : npc.data()));
}

TEST(me_sp00_tutorial_camera_survives_death) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    CHECK(game.error.empty() && game.pawn);
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 720 && hud.state().prompt.empty(); ++i) CHECK(session.tick_pad(pad));
    auto& w = session.world;
    // Exercise the gap explicitly even when the tutorial script resets
    // the challenge in place and retains the original pawn.
    w.set_object(game.player_controller, "Pawn", nullptr);
    PlayerCameraPOV gap;
    CHECK(session.player_view(gap, why));
    w.set_object(game.player_controller, "Pawn", game.pawn);
    lethal_damage(w, game.pawn);
    for (int i = 0; i < 360; ++i) {
        CHECK(session.tick_pad(pad));
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
    }
    auto* pawn = w.get_object(game.player_controller, "Pawn");
    std::printf("    SP00 pawn=%d new=%d reload=%d\n", pawn != nullptr, pawn != game.pawn,
                w.get_bool(w.world_info(), "bReloadScriptLevels"));
    CHECK(w.is_live(pawn));
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

// The table of names shows the spelling it met first. A cooked skeleton whose
// bones have other capitals is the same skeleton.
TEST(me_sp01_vita_takes_a_skeleton_with_other_capitals) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) { amrtest::skip("set ME_SP01_DATA and ME_SP01_STAGE"); return; }
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    amrtest::TempDir copy("amr-capitals-XXXXXX");
    size_t changed = 0;
    for (const auto& entry : std::filesystem::directory_iterator(session.character_directory())) {
        std::ifstream in(entry.path(), std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), {});
        if (entry.path().extension() == ".vsk")
            for (const std::string from : {"root", "Neck", "Hips"}) {
                std::string to = from;
                for (char& c : to) c = char(c ^ 0x20);
                const std::string old = '\0' + from + '\0';
                for (size_t at = 0; (at = bytes.find(old, at)) != std::string::npos; ++at, ++changed)
                    bytes.replace(at + 1, to.size(), to);
            }
        std::ofstream(copy.path + "/" + entry.path().filename().string(), std::ios::binary) << bytes;
    }
    CHECK(changed > 30);
    auto& cast = session.characters();
    auto& world = session.story().scene.world;
    const bool loaded = cast.load(world, copy.path, why);
    if (!loaded) std::printf("    %s\n", why.c_str());
    CHECK(loaded);
    CHECK_EQ(cast.upper.bones.empty(), false);
}

TEST(me_sp01_vita_death_and_checkpoint_respawn) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    audio->flush_output();
    CHECK(audio->mixer().stats().frames > 0);
    CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto pawn = [&] { return w.get_object(pc, "Pawn"); };
    auto* victim = pawn();
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 60; ++i) CHECK(session.tick_pad(pad));
    audio->flush_output();
    CHECK_EQ(session.audio().stats().output.frames_submitted, 48000u);
    CHECK(victim && pawn() == victim);
    if (!session.load_characters(why) || !session.capture_characters(why)) throw std::runtime_error(why);
    auto& cast = session.characters();
    CHECK(cast.first_person_visible());
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    lethal_damage(w, victim);
    int unpossessed = 0;
    bool dying = false, dead = false;
    for (int frame = 0; frame < 600; ++frame) {
        const auto* sf = w.script_state(pc);
        if (sf && sf->state) {
            dying |= sf->state->name == names().make("PlayerDying");
            dead |= sf->state->name == names().make("Dead");
        }
        CHECK(session.tick_pad(pad));
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        if (!session.capture_characters(why)) throw std::runtime_error(why);
        if (!pawn()) {
            ++unpossessed;
            CHECK(!cast.first_person_visible());
            CHECK(cast.skin_multi(arms.data(), legs.data(), nullptr, 0));
        } else if (pawn() != victim && cast.first_person_visible()) break;
    }
    std::printf("    death dying=%d dead=%d hidden=%d new=%d visible=%d\n", dying, dead, unpossessed,
                pawn() && pawn() != victim, cast.first_person_visible());
    CHECK(dying && dead && unpossessed > 0);
    CHECK(pawn() && pawn() != victim && w.is_live(pawn()));
    CHECK(cast.first_person_visible());
    CHECK(!w.get_bool(w.world_info(), "bReloadScriptLevels"));
    CHECK(std::abs(w.get_vec(pawn(), "Location").x - 19309.4f) < 1.f);
    pad.ly = 0;
    for (int i = 0; i < 60; ++i) CHECK(session.tick_pad(pad));
    const auto velocity = w.get_vec(pawn(), "Velocity");
    CHECK(velocity.x * velocity.x + velocity.y * velocity.y > 10000.f);
    pad.buttons = MeL1;
    for (int i = 0; i < 5; ++i) CHECK(session.tick_pad(pad));
    CHECK(w.get_vec(pawn(), "Velocity").z > 0);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(me_sp01_vita_prologue_intro_and_skip) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    for (int hz : {30, 60}) {
        const bool skip = hz == 60;
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.root = data;
        options.stage = stage;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why)) throw std::runtime_error(why);
        auto& story = session.story();
        auto& w = story.scene.world;
        auto* pc = w.local_player()->controller();
        auto* pawn = w.get_object(pc, "Pawn");
        CHECK(story.active_checkpoint() == "Edge_Start");
        PlayerCameraPOV view;
        CHECK(session.player_view(view, why));
        PadSample idle;
        idle.dt = 1.f / hz;
        int attached = 0, teleported = 0, fallback = 0;
        story.set_action_observer([&](Object* node, int) {
            if (!node || !node->package || node->package->name() != "Edge_Pt1_CS") return;
            switch (node->export_index + 1) {
            case 176: ++attached; break;
            case 186: ++teleported; break;
            case 187: ++fallback; break;
            }
        });
        bool travelled = false, bound = false;
        int frame = 0, control = -1;
        for (; frame < (skip ? 18 : 66) * hz; ++frame) {
            if (skip && frame == 15 * hz) {
                CHECK(w.get_bool(pawn, "bCutsceneIsSkippable"));
                session.press_hud(MeHudKey::Select);
                CHECK(session.hud()->state().menu == MeHudMenu::None);
            }
            if (!session.tick_pad(idle) || !session.player_view(view, why))
                throw std::runtime_error("SP01 intro " + why);
            if (w.get_bool(pc, "bCinematicMode")) {
                auto* base = w.get_object(pawn, "Base");
                if (base && base->export_index + 1 == 205 &&
                    w.get_name(pawn, "BaseBoneName") == names().make("root")) {
                    bound = true;
                    const auto pos = w.get_vec(pawn, "Location");
                    if (view.location.x < 27000 && view.location.z < 13500 &&
                        std::fabs(view.location.x - pos.x) < 100.f) travelled = true;
                }
            } else if (bound && !w.get_byte(pc, "bIgnoreMoveInput")) {
                if (control < 0) control = frame;
                if (story.active_checkpoint() == "After_Intro" && !story.scene.collision.level("Edge_Pt1_CS")) break;
            }
        }
        CHECK(attached == 1 && teleported == 1 && bound);
        CHECK(skip ? fallback == 1 : (fallback == 0 && travelled));
        const auto report = story.streaming->activation_report();
        CHECK(std::count_if(report.begin(), report.end(), [](const auto& line) {
            return line.find("unload GC ") == 0 && line.find(" packages=2 ") != std::string::npos;
        }) == 1);
        CHECK(!story.streaming->level_loaded("Edge_Pt1_CS"));
        CHECK(!story.streaming->level_loaded("Edge_Pt1_Bac3"));
        std::printf("    SP01 intro %d Hz skip=%d control=%d unloaded=%d\n", hz, int(skip), control, frame);
        CHECK(skip ? control > 0 && control < 16 * hz : (control > 62 * hz && control < 65 * hz));
        CHECK(!story.scene.collision.level("Edge_Pt1_CS"));
        CHECK(story.active_checkpoint() == "After_Intro");
        CHECK(w.get_object(pc, "Pawn") == pawn && !w.get_bool(pc, "bCinematicMode"));
        CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_object(pawn, "BaseSkelComponent"));
        CHECK(w.get_byte(pawn, "Physics") == 1);
        const auto start = w.get_vec(pawn, "Location");
        CHECK_NEAR(start.x, skip ? 19309.41f : 19387.97f, 3.f);
        CHECK_NEAR(start.y, skip ? -3009.49f : -2891.64f, 3.f);
        CHECK_NEAR(start.z, 8514.f, 8.f);
        idle.ly = 0;
        for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(idle));
        CHECK(w.get_vec(pawn, "Location").x < start.x - 100.f);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
}

TEST(me_sp01_vita_rooftop_zipline) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    PlayerCameraPOV view;
    CHECK(session.player_view(view, why));
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    auto* type = w.linker().find_class("TdGame.TdZiplineVolume");
    size_t index = 0;
    auto* zip = type ? w.next_actor_of_class(type, &index) : nullptr;
    CHECK(zip);
    if (!zip) return;
    // At this XY the cable brush spans Z 7814.83 to 8180.18. Neither
    // surface fits in a pair of 180-unit rays from a hand at its centre.
    CHECK(volume_contains_point(w, zip, {11323.031f, -2770.719f, 7970.566f}));
    CHECK(!volume_contains_point(w, zip, {11323.031f, -2770.719f, 7800.f}));
    CHECK(!volume_contains_point(w, zip, {11323.031f, -2770.719f, 8200.f}));
    // The full After_Intro approach. Only the stick and L change. The inputs
    // from the last roof on come two ticks earlier than first recorded: the
    // PC keeps its speed up the two ramps before it (sp00_rest_starts.tape).
    // From the second jump on they come one more tick earlier: the hard landing
    // at 273 ends in the tick in which its clip has no weight left (PC 0x00cf32f0
    // and 0x00d1dcac), one tick before the end of the clip.
    // The last leg of the vault at 802 is 1.9 times as long since hulls answer: its box begins 16 inside the roof
    // StaticMeshActor_1279 and goes on to the parapet, time .6647229 like the PC function 0x00dd3a30. Triangles stopped it at once.
    // She is 16 ticks further on from there, and so are the keys after it.
    constexpr int start[] = {10, 31, 47, 60, 70, 77};
    constexpr int turn[] = {1, 1, 1, 24, 41, 55, 64, 72, 76, 128, 77, 128, 77};
    constexpr int end[] = {255, 255, 255, 200, 189, 180};
    int grabbed = -1, riding = 0, entered = -1;
    auto* climb = apt::property(pawn, "Moves").element(6).object();
    const float reach = w.get_float(climb, "WallClimbingMaxDistance2D");
    for (int i = 0; i < 1100; ++i) {
        PadSample pad;
        pad.dt = 1.f / 60;
        pad.ly = 0;
        if (i < 6) pad.rx = start[i];
        if (i >= 798 && i < 811) pad.rx = turn[i - 798];
        if (i >= 1024 && i < 1030) pad.rx = end[i - 1024];
        for (int jump : {188, 542, 634, 798, 1006})
            if (i >= jump && i < jump + 18) pad.buttons = MeL1;
        const auto before = w.get_vec(pawn, "Location");
        CHECK(session.tick_pad(pad));
        const int move = w.get_byte(pawn, "MovementState");
        if (i == 550 || i == 634 || i == 802) CHECK_EQ(move, 9);
        if (i == 800 || i == 801) {
            // 012070DC -> 011F5048..6C compares against the pre-step
            // position. The extra three turning samples before wall
            // attachment change the handplant vector used by #14776.
            const auto ledge = w.get_vec(pawn, "MoveLedgeLocation");
            const float dx = before.x - ledge.x, dy = before.y - ledge.y;
            CHECK_EQ(move, i == 800 ? 11 : 6);
            CHECK((dx*dx + dy*dy <= reach*reach) == (i == 801));
        }
        if (i == 802) {
            auto* vault = apt::property(pawn, "Moves").element(9).object();
            const auto dir = w.get_vec(vault, "MoveDirection");
            CHECK_NEAR(dir.x, -.991710f, .0001f);
            CHECK_NEAR(dir.y, .128497f, .0001f);
        }
        if (entered < 0 && volume_contains_point(w, zip, w.get_vec(pawn, "Location"))) {
            entered = i;
            CHECK(w.get_object(pawn, "ActiveMovementVolume") == zip);
        }
        if (move == 27 && grabbed < 0) {
            grabbed = i;
            CHECK(w.get_object(pawn, "PhysicsVolume") == zip);
            CHECK(volume_contains_point(w, zip, w.get_vec(pawn, "Location")));
            CHECK(!w.get_object(pawn, "ActiveMovementVolume"));
        }
        if (move == 28) ++riding;
    }
    // The yaw at wall attachment puts the pawn inside the brush at
    // 1014. TdMovementVolume #5773 arms it, TdPawn.Tick #6241@130
    // invokes #24877 on the next tick, and #13966 permits the jump.
    CHECK_EQ(entered, 1014);
    CHECK_EQ(grabbed, entered + 1);
    CHECK_EQ(riding, 69);  // Move 28 samples through frame 1099, still riding below.
    // PawnUpdate consumes ActiveMovementVolume as soon as the approach
    // starts. Riding continues on the move's cable outside the brush.
    auto* ride = apt::property(pawn, "Moves").element(28).object();
    CHECK(w.get_object(pc, "Pawn") == pawn && !w.get_object(pawn, "ActiveMovementVolume"));
    CHECK(ride && w.get_object(ride, "ZipLine") == zip);
    // The thin visible cable itself has no simple collision. The forward
    // box must reach the post without stopping on the cable's triangles.
    CHECK(w.get_byte(pawn, "MovementState") == 28);
    CHECK(w.get_vec(pawn, "Location").x < 10800.f);
    PadSample forward;
    forward.dt = 1.f / 60;
    forward.ly = 0;
    bool landed = false;
    for (int i = 0; i < 7 * 60 && !landed; ++i) {
        CHECK(session.tick_pad(forward));
        const auto pos = w.get_vec(pawn, "Location");
        // The cable ends at a wall that leans by .0101. Her box, 30 wide, stops at its face at x 7045.86. A narrower one
        // went 8.8 in. physFlying (0x00f00c30) then spends the rest of that tick along the wall.
        if (i == 170) CHECK_NEAR(pos.x, 7046.95f, .2f);
        landed = w.get_byte(pawn, "MovementState") == 1 && pos.x < 7500.f && pos.z > 5800.f;
    }
    CHECK(landed && w.get_object(pc, "Pawn") == pawn);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_sp01_vita_continue_story) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    for (const char* name : {"Before_Balance_Walk", "After_Balance_Walk", "News_Chopper", "Cops",
                             "Rooftop_Action", "SWAT_Response", "SWAT_Response2"}) {
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.root = data;
        options.stage = stage;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
            throw std::runtime_error(why);
        auto& story = session.story();
        check_navigation_list(story.scene.world, false);
        CHECK(!session.resume_checkpoint("../invalid", why));
        CHECK(story.active_checkpoint() == "After_Intro");
        amrtest::TempDir save("pt3-story-save-XXXXXX");
        auto profile = default_me_profile();
        profile.current_chapter = MeChapter::SP01;
        profile.last_checkpoint_name = name;
        CHECK(save_me_profile(save.path, profile, why));
        MeProfile loaded;
        CHECK(load_me_profile(save.path, loaded, why));
        if (!session.resume_checkpoint(loaded.last_checkpoint_name, why))
            throw std::runtime_error(std::string(name) + ": " + why);
        CHECK(story.active_checkpoint() == name);
        const bool pt2 = std::string(name).find("Balance") == std::string::npos;
        CHECK(session.pending_zone_swap() == pt2);
        if (pt2) {
            const auto report = story.streaming->activation_report();
            CHECK(std::count_if(report.begin(), report.end(), [](const auto& line) {
                return line.find("unload GC f0 packages=7 ") == 0;
            }) == 1);
            const auto before_swap = story.scene.world.frame();
            SceneData scene;
            if (!load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &scene, &why) ||
                !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(scene.bindings), why))
                throw std::runtime_error(why);
            CHECK_EQ(story.scene.world.frame(), before_swap);
            CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);
        }
        check_navigation_list(story.scene.world, pt2);
        // Continue may validate the camera before receiving any input.
        // Its first audible tick uses the pad and the restored audio bank.
        PlayerCameraPOV first_view;
        if (!session.player_view(first_view, why)) throw std::runtime_error(why);
        const auto initial_frame = story.scene.world.frame();
        auto* audio = audio_instance(*session.runtime().vm);
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        if (pt2) CHECK_EQ(audio->stats().requests, 0);
        PadSample neutral{};
        neutral.dt = 1.f / 60;
        auto first = neutral;
        if (std::string(name) == "Rooftop_Action") {
            first.ly = 0;
            first.rx = 255;
        }
        CHECK(session.tick_pad(first));
        CHECK_EQ(story.scene.world.frame(), initial_frame + 1);
        if (!session.player_view(first_view, why)) throw std::runtime_error(why);
        audio->flush_output();
        CHECK_EQ(session.audio().stats().output.frames_submitted, 800u);
        CHECK(audio->stats().requests > 0);
        CHECK_EQ(audio->stats().errors, 0);
        // The plan of the cook holds every sound of the zone.
        CHECK(amrtest::wait_for_reads([&] { return audio->mixer().prefetch_finished(); }));
        const auto planned = [&] { return audio->mixer().encoded_bytes() - audio->mixer().stats().rest_bytes; };
        const auto resident = planned();
        const auto known = audio->cold_waves().size();
        auto& w = story.scene.world;
        auto* pc = w.local_player()->controller();
        auto pawn = [&] { return w.get_object(pc, "Pawn"); };
        auto location = [&] { return w.get_vec(pawn(), "Location"); };
        if (std::string(name) == "Rooftop_Action")
            CHECK_EQ(int16_t(w.get_rot(pawn(), "Rotation").yaw), -32272);
        // Loading SWAT_Response2 runs Edge_p #1300 followed one second
        // later by #1303. Damage and movement are both gated in between.
        int locked = 0;
        while (locked < 90 && w.get_byte(pc, "bIgnoreMoveInput")) {
            CHECK(session.tick_pad(neutral));
            ++locked;
        }
        if (std::string(name) == "SWAT_Response2") CHECK(locked >= 58 && locked <= 62);
        else CHECK_EQ(locked, 0);
        CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_bool(pc, "bCinematicMode"));
        const auto start = location();
        const auto marker = w.get_vec(sp01::checkpoint(w, name), "Location");
        CHECK_NEAR(start.x, marker.x, 100.f);
        CHECK_NEAR(start.y, marker.y, 100.f);
        PadSample pad;
        pad.dt = 1.f / 30;
        for (int i = 0; i < 12; ++i) {
            pad.ly = i < 6 ? 255 : 128;
            pad.lx = i < 6 ? 128 : 0;
            CHECK(session.tick_pad(pad));
        }
        const auto moved = location();
        CHECK(std::hypot(moved.x - start.x, moved.y - start.y) > 1.f);
        // The level makes SWAT_Response active when SWAT_Response2 loads: same weight, so the script accepts it.
        const std::string held = std::string(name) == "SWAT_Response2" ? "SWAT_Response" : name;
        CHECK(story.active_checkpoint() == held);
        const auto again = w.get_vec(sp01::checkpoint(w, held), "Location");
        auto* victim = pawn();
        CHECK(victim);
        if (!victim) return;
        lethal_damage(w, victim);
        pad.lx = 128;
        for (int i = 0; i < 300 && (!pawn() || pawn() == victim); ++i) CHECK(session.tick_pad(pad));
        CHECK(pawn() && pawn() != victim);
        if (!pawn()) return;
        CHECK_NEAR(location().x, start.x + again.x - marker.x, 1.f);
        CHECK_NEAR(location().y, start.y + again.y - marker.y, 1.f);
        CHECK(story.active_checkpoint() == held);
        CHECK(!session.pending_zone_swap());
        const auto& late = audio->cold_waves();
        if (late.size() != known) throw std::runtime_error(std::string(name) + ": read late: " + late.back());
        // The rest of a long wave that plays takes the room of the last sounds of the plan.
        CHECK(planned() <= resident);
        CHECK_EQ(audio->stats().errors, 0);
    }
}

// Inspect the actual output of the skin workers. An advancing Matinee
// channel alone does not mean the actor has entered a draw slot, or that
// the component transform was applied exactly once.
static void check_staged_pose(Sp01VitaSession& session, Sp01NpcMeshKind kind) {
    auto& w = session.story().scene.world;
    auto& cast = session.characters();
    std::string why;
    if (!session.capture_characters(why)) throw std::runtime_error(why);
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    std::vector<std::vector<AliceDrawVertex>> storage(cast.live_npc_count());
    std::vector<AliceDrawVertex*> outputs;
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        storage[i].resize(cast.npcs.at(cast.live_npc(i).mesh).vertices.size());
        outputs.push_back(storage[i].data());
    }
    CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size()));
    const auto* bindings = w.vm().me_state->matinee_cast;
    bool found = false;
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        const auto& row = cast.live_npc(i);
        if (!row.matinee || row.kind != kind || !row.visible) continue;
        found = true;
        CHECK(row.live_pose && !row.fallback_pose && cast.npc_skin_serial(i) != 0);
        CHECK(!w.get_bool(row.actor, "bHidden") && !w.get_bool(row.component, "HiddenGame"));
        const auto* rig = bindings->find(row.component);
        if (!rig || storage[i].empty()) throw std::runtime_error("missing staged character");
        const auto& vertices = storage[i];
        CHECK(std::all_of(vertices.begin(), vertices.end(), finite_vertex));
        Vec3 centre{};
        for (const auto& v : vertices) {
            centre.x += v.x;
            centre.y += v.y;
            centre.z += v.z;
        }
        centre.x /= vertices.size();
        centre.y /= vertices.size();
        centre.z /= vertices.size();
        if (kind == Sp01NpcMeshKind::Helicopter) {
            const auto& mesh = cast.npcs.at(row.mesh);
            uint32_t surfaces = 0;
            for (const auto& section : mesh.sections) {
                if (section.material < 0) continue;
                const auto flags = mesh.materials.at(section.material).flags;
                surfaces |= flags;
                if (!(flags & kMeAircraftGlass)) continue;
                CHECK(section.index_count > 0);
                for (uint32_t j = 0; j < section.index_count; j += 3) {
                    const auto id = mesh.indices.at(section.first_index + j);
                    const auto p = mat4_point(cast.aircraft().glass_bone, mesh.vertices.at(id).pos);
                    CHECK_NEAR(vertices.at(id).x, p.x, .02f);
                    CHECK_NEAR(vertices.at(id).y, p.y, .02f);
                    CHECK_NEAR(vertices.at(id).z, p.z, .02f);
                }
            }
            // Older VSKs still play, but every new surface needs its companions.
            const uint32_t expected = kMeRotorPan | kMeRotorSpin | kMeAircraftGlass;
            if (surfaces & expected) CHECK_EQ(surfaces & expected, expected);
            auto* base = apt::property(row.actor, "BaseSkelComponent").object();
            const auto* master = bindings->find(base);
            if (!master) throw std::runtime_error("aircraft has no master rig");
            CHECK(base->outer == w.get_object(row.actor, "Base"));
            CHECK(w.get_bool(base->outer, "bHidden") || w.get_bool(base, "HiddenGame"));
            BoneXform a, b;
            CHECK(master->bone_transform(w, names().make("VH_Main"), 0, a));
            CHECK(rig->bone_transform(w, names().make("VH_Main"), 0, b));
            CHECK_NEAR(a.pos.x, b.pos.x, .25f);
            CHECK_NEAR(a.pos.y, b.pos.y, .25f);
            CHECK_NEAR(a.pos.z, b.pos.z, .25f);
            CHECK_NEAR(centre.x, b.pos.x, 700.f);
            CHECK_NEAR(centre.y, b.pos.y, 700.f);
            CHECK_NEAR(centre.z, b.pos.z, 700.f);
        } else if (kind == Sp01NpcMeshKind::Celeste) {
            CHECK(rig->sequence() && rig->sequence()->name == "sp01_baghandoff_celeste");
            const auto& body = cast.npcs.at(row.mesh);
            int shadows = 0, eyes = 0;
            for (const auto& section : body.sections) {
                const auto& mat = body.materials.at(section.material);
                if (mat.name == "CH_Celeste.alphablend") {
                    CHECK_EQ(mat.flags, uint32_t(kAliceTranslucent));
                    CHECK_EQ(section.index_count, 62u * 3);
                    CHECK(!body.textures.at(mat.texture).empty());
                    ++shadows;
                }
                if (mat.name == "CH_Celeste.MI_Celeste_Eyes") {
                    CHECK_EQ(mat.flags, uint32_t(kAliceTwoSided));
                    CHECK_EQ(section.index_count, 544u * 3);
                    CHECK(!body.textures.at(mat.texture).empty());
                    ++eyes;
                }
            }
            CHECK_EQ(shadows, 1);
            CHECK_EQ(eyes, 1);
            CHECK_NEAR(w.get_vec(row.actor, "Location").x, 0.f, .01f);
            CHECK_NEAR(centre.x, -22169.f, 100.f);
            CHECK_NEAR(centre.y, 5325.f, 100.f);
            CHECK_NEAR(centre.z, 8300.f, 150.f);
            CHECK(row.distance_sq < 1250.f * 1250.f);
        } else if (kind == Sp01NpcMeshKind::Bag) {
            CHECK(rig->sequence() && rig->sequence()->name == "sp01_baghandoff_faith");
            CHECK_NEAR(centre.x, -21814.f, 140.f);
            CHECK_NEAR(centre.y, 4566.f, 140.f);
            CHECK_NEAR(centre.z, 7750.f, 140.f);
            CHECK(row.distance_sq < 200.f * 200.f);
            const auto& bag = cast.npcs.at(row.mesh);
            CHECK_EQ(bag.sections.size(), 2u);
            CHECK_EQ(bag.sections.at(1).index_count, 84u);
            CHECK(bag.materials.at(bag.sections[1].material).texture >= 0);
        }
    }
    CHECK(found);
}

TEST(me_sp01_vita_stair_handoff_to_prologue_completion) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("missing SP01 test data");
    for (const int hz : {30, 40, 60}) {
        // Watch both clips at the target rates. The third run skips both
        // via SELECT to exercise the final Kismet events after a seek.
        const bool skip = hz == 40;
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.continue_to_next = hz != 30;
        options.root = data;
        options.stage = stage;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
            !session.resume_checkpoint("SWAT_Response2", why)) throw std::runtime_error(why);
        auto& story = session.story();
        auto& w = story.scene.world;
        PadSample idle;
        idle.dt = 1.f / hz;
        for (int i = 0; i < 200 && !session.pending_zone_swap(); ++i) CHECK(session.tick_pad(idle));
        SceneData scene;
        if (!session.pending_zone_swap() ||
            !load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &scene, &why) ||
            !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(scene.bindings), why))
            throw std::runtime_error("SP01 zone swap failed " + why);
        w.configure_touch_broadphase(TouchBroadphaseMode::On);
        auto* pc = w.local_player()->controller();
        auto* pawn = w.get_object(pc, "Pawn");
        const std::string chars = std::string(stage) + "/scene/characters/";
        const bool drawn = std::filesystem::exists(chars + "celeste.vsk") &&
                           std::filesystem::exists(chars + "helicopter.vsk");
        if (drawn && !session.load_characters(why)) throw std::runtime_error(why);
        int frame = 0, handoff = -1, released = -1, helicopter = -1, complete = 0;
        story.set_action_observer([&](Object* op, int) {
            if (!op || !op->package) return;
            const auto& level = op->package->name();
            const int id = op->export_index + 1;
            if (level == "Edge_p" && id == 1315) ++complete;
            if (level != "Edge_Pt2_Spt") return;
            if (id == 8048) handoff = frame;
            if (id == 8186) released = frame;
            if (id == 8046) helicopter = frame;
        });

        float skids = 0;
        bool bag_pose = false, heli_pose = false, camera_moved = false, grounded = false;
        int phase = 0, held = 0, seeks = 0;
        for (; frame < 70 * hz && session.hud()->state().menu != MeHudMenu::Complete; ++frame) {
            if (w.get_object(pc, "Pawn") != pawn) throw std::runtime_error("unexpected restart");
            PadSample pad = idle;
            if (frame < 2 * hz) pad.ly = 0;
            else if (frame < 2 * hz + int(hz * .28f)) pad.lx = 255;
            else if (released >= 0 && frame > released + 8) {
                // Line up with the first vault using the stick. The
                // adjacent AI brush must not deflect the player into it.
                // Jump the three obstacles, then jump for the helicopter.
                const auto p = w.get_vec(pawn, "Location");
                while ((phase == 0 && p.y <= 4020) || (phase == 1 && p.x <= -23070) ||
                       (phase == 2 && held >= 16) || (phase == 3 && p.x <= -23750) ||
                       (phase == 4 && held >= 20) || (phase == 5 && p.x <= -24300) ||
                       (phase == 6 && held >= 14) || (phase == 7 && p.y <= 3300) ||
                       (phase == 8 && p.x <= -27690) || (phase == 9 && held >= 12)) {
                    ++phase;
                    held = 0;
                }
                const int target = phase == 0 ? 47105 : (phase >= 5 && phase <= 7 ? 36000 : 32768);
                const int turn = ((target - w.get_rot(pc, "Rotation").yaw + 32768) & 65535) - 32768;
                if (std::abs(turn) > 105)
                    pad.rx = 128 + (turn > 0 ? 1 : -1) * std::clamp(int(38 + std::abs(turn)*hz*.00195), 39, 127);
                if (phase == 2 || phase == 4 || phase == 6 || phase == 9) pad.buttons = MeL1;
                pad.ly = 0;
                ++held;
            }
            if (skip && (frame == 6 * hz || (released >= 0 && frame == released + 18 * hz))) {
                CHECK(w.get_bool(pawn, "bCutsceneIsSkippable"));
                CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::None);
                CHECK(session.hud()->state().menu == MeHudMenu::None);
                ++seeks;
            }
            if (!session.tick_pad(pad)) throw std::runtime_error("SP01 stopped");
            const auto p = w.get_vec(pawn, "Location");
            if (!std::isfinite(p.x+p.y+p.z) || p.z < 4800) throw std::runtime_error("fell below prologue");
            if (released >= 0 && frame == released + 5) {
                CHECK_EQ(w.get_byte(pawn, "Physics"), 1);
                CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_bool(pc, "bCinematicMode"));
                CHECK(!w.get_bool(pawn, "bCutsceneIsSkippable"));
                CHECK(w.get_object(pawn, "Base") && w.get_name(pawn, "BaseBoneName").none());
                CHECK(!apt::property(pawn, "BaseSkelComponent").object());
                // StaticMeshActor_1197 at (-21813.73,4565.67,7583.9995).
                // TdGame #6555 H=90, 00DBB07D pullback, 012BFD2E clearance.
                CHECK_NEAR(p.z, 7584.f + 90.f + 1.f + 2.15f, .01f);
                grounded = true;
            }
            if (drawn && !skip && handoff >= 0 && frame == handoff + 7 * hz &&
                std::filesystem::exists(chars + "bag.vsk"))
                check_staged_pose(session, Sp01NpcMeshKind::Bag);
            const bool final = helicopter >= 0 && frame == helicopter + hz;
            if (!final && (handoff < 0 || frame != handoff + hz)) continue;
            CHECK(w.get_bool(pc, "bCinematicMode") && w.get_byte(pc, "bIgnoreMoveInput"));
            CHECK_EQ(w.get_byte(pawn, "Physics"), 0);
            CHECK(w.get_bool(pawn, "bHardAttach") != final);
            CHECK(w.get_name(pawn, "BaseBoneName") == names().make("root"));
            CHECK_NEAR(w.get_vec(pawn, "RelativeLocation").y, -94.f, .1f);
            auto* mesh = apt::property(pawn, "Mesh1p").object();
            const auto* rig = w.vm().me_state->matinee_cast->player_track(mesh);
            if (!rig || !rig->sequence()) throw std::runtime_error("inactive player rig");
            CHECK(rig->sequence()->name == (final ? "sp01_helicopter_hang" : "sp01_baghandoff_faith"));
            if (drawn)
                check_staged_pose(session, final ? Sp01NpcMeshKind::Helicopter : Sp01NpcMeshKind::Celeste);
            if (drawn && final) {
                // Its skids are red as she hangs there: the actor of the level is an object of Runner Vision.
                const auto& cast = session.characters();
                for (size_t i = 0; i < cast.live_npcs().size(); ++i) {
                    const auto& row = cast.live_npcs()[i];
                    if (row.kind != Sp01NpcMeshKind::Helicopter || !row.visible) continue;
                    CHECK_EQ(cast.draw_red(i), w.vm().me_state->runner_vision.strength_of(row.actor));
                    skids = std::max(skids, cast.draw_red(i));
                }
            }
            PlayerCameraPOV view;
            if (!session.player_view(view, why)) throw std::runtime_error(why);
            if (std::abs(int16_t(view.rotation.pitch)) > 500) camera_moved = true;
            if (final) heli_pose = true;
            else bag_pose = true;
        }
        story.set_action_observer({});
        CHECK(bag_pose && heli_pose && grounded && camera_moved);
        CHECK(handoff > 0 && released > handoff && helicopter > released);
        if (drawn && !skip) CHECK_NEAR(skids, 1.f, 0.f);
        CHECK_EQ(seeks, skip ? 2 : 0);
        CHECK_EQ(complete, 1);
        CHECK(story.level_completed() && story.level_completed()->map == "Escape_p" &&
              story.level_completed()->checkpoint == "Start");
        CHECK(session.chapter_transition_pending() == options.continue_to_next);
        CHECK(session.pending_zone_swap() == options.continue_to_next);
        CHECK(session.hud()->state().menu == MeHudMenu::Complete);
        CHECK(frame < (skip ? 28 : 69) * hz);
        // The helicopter carries her at 5119.5698. The PC lets go of her as the film ends and leaves her here (recorded).
        CHECK_NEAR(w.get_vec(pawn, "Location").z, 5114.4458f, .01f);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
        std::printf("    SP01 %d Hz handoff=%d release=%d helicopter=%d complete=%d skips=%d\n",
                    hz, handoff, released, helicopter, frame, seeks);
    }
}

// The scene of the bag handoff, from the stairs on. `look` sees every tick after it, with the action that started in it.
static void bag_handoff(int hz, bool skip, const std::function<void(Sp01VitaSession&, Object* pawn, int since, bool over)>& look) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data, options.stage = stage, options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("SWAT_Response2", why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    PadSample pad;
    pad.dt = 1.f / hz;
    for (int i = 0; i < 200 && !session.pending_zone_swap(); ++i) CHECK(session.tick_pad(pad));
    SceneData scene;
    if (!session.pending_zone_swap() || !load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &scene, &why) ||
        !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(scene.bindings), why)) throw std::runtime_error(why);
    auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
    int handoff = -1, released = -1;
    session.story().set_action_observer([&](Object* op, int) {
        if (!op || !op->package || op->package->name() != "Edge_Pt2_Spt") return;
        if (op->export_index + 1 == 8048) handoff = 0;
        if (op->export_index + 1 == 8138) released = 0;  // SeqAct_Switch_16, on Completed
    });
    for (int frame = 0; frame < 60 * hz && released < hz; ++frame) {
        PadSample now = pad;
        if (handoff < 0 && frame < 2 * hz) now.ly = 0;
        else if (handoff < 0 && frame < 2 * hz + int(hz * .28f)) now.lx = 255;
        if (!session.tick_pad(now)) throw std::runtime_error("SP01 stopped");
        // As soon as her body has a part of the scene.
        if (skip && animtree_runtime(w, w.get_object(pawn, "Mesh1p"))->find_sequence(names().make("sp01_baghandoff_faith")) &&
            w.get_bool(pawn, "bCutsceneIsSkippable")) {
            session.press_hud(MeHudKey::Select);
            skip = false;
        }
        look(session, pawn, handoff, released >= 0);
        if (handoff >= 0) ++handoff;
        if (released >= 0) ++released;
    }
    CHECK(handoff > 0 && released > 0);
}

// A scene as the memory of the PC game had it, thirty times a second: the slot of her arms, her eyes, the bones of her arms.
struct RecordedScene {
    struct Tick { float weight = 0.f; Vec3 eye{}; Rot3 turn{}; std::map<std::string, Vec3> bones; };
    std::map<int, Tick> ticks;
    int fade = 0;  // the first tick with a part of the scene in it
};
RecordedScene read_scene(const char* path) {
    RecordedScene scene;
    if (!path) return scene;
    std::ifstream in(path);
    if (!in) throw std::runtime_error(std::string("no recording ") + path);
    std::vector<std::string> names;
    for (std::string line; std::getline(in, line);) {
        std::vector<std::string> f;
        for (size_t at = 0; at <= line.size();) {
            const auto end = std::min(line.find('\t', at), line.size());
            f.push_back(line.substr(at, end - at));
            at = end + 1;
        }
        const auto n = [&](size_t i) { return std::stof(f.at(i)); };
        if (f[0] == "N" && f.at(1) == "0")
            for (size_t i = 2; i < f.size(); ++i) names.push_back(f[i].substr(f[i].find('=') + 1));
        else if (f[0] == "C") {
            auto& tick = scene.ticks[std::stoi(f.at(1))];
            tick.eye = {n(11), n(12), n(13)};
            tick.turn = {std::stoi(f.at(14)), std::stoi(f.at(15)), std::stoi(f.at(16))};
        } else if (f[0] == "L" && f.at(2) == "0" && f.at(3) == "Custom_Canned") scene.ticks[std::stoi(f[1])].weight = n(11);
        else if (f[0] == "B" && f.at(2) == "0") scene.ticks[std::stoi(f[1])].bones[names.at(size_t(std::stoi(f.at(3))))] = {n(13), n(14), n(15)};
    }
    for (const auto& [at, tick] : scene.ticks)
        if (tick.weight > 0.f) { scene.fade = at; break; }
    return scene;
}

// 0x012b9fd0, 0x012be9a0, 0x012beab0. The bag handoff brings her body into the scene over 0.3 seconds, by the curve of the
// scene, and every scene lets it go in 0.1. A skip in the middle of the first fade leaves nothing of it.
TEST(me_scene_fades_into_her_body_and_out_of_it) {
    if (!std::getenv("ME_SP01_DATA") || !std::getenv("ME_SP01_STAGE")) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_SP01_STAGE\n");
        return;
    }
    const Name slot_name = names().make("Custom_Canned");
    const auto recorded = read_scene(std::getenv("ME_SCENE_BAG"));
    if (recorded.ticks.empty()) std::printf("    without ME_SCENE_BAG: not compared with the recording of the PC\n");
    Vec3 stands{};  // where the whole scene leaves her, and her yaw
    int looks = 0;
    for (const auto& way : {std::pair{30, false}, {60, false}, {30, true}}) {
        const int hz = way.first;
        const bool skip = way.second;
        float before = 0.f, turn = 0.f, move = 0.f, left = 0.f;
        int rising = 0, full = 0, falling = 0, after = 0, compared = 0, held = 0;
        float off_hand = 0.f;
        int tick = 0, pc_first = -1, pc_ticks = 0, pc_turn = 0, pc_bones = 0;
        float pc_eye = 0.f, pc_during = 0.f, pc_after = 0.f;
#ifdef AMR_WORK_COUNTS
        work::Counts counts;
        struct { int ticks = 0; uint64_t poses = 0, chains = 0, bones = 0; } cost[3];  // before, in and after the scene
        struct Counting { ~Counting() { work::counts = nullptr; } } counting;
#endif
        std::string worst, worst_during, worst_after;
        Vec3 place{}, eye{};
        int yaw = 0;
        // Her idle hands sway by a random number. The one of the recording is not known: of the seeds 1 to 8 six stay 0.0232
        // units from it after the scene, and two 0.1469. In the scene the seed changes nothing.
        core_natives_seed(2);
        bag_handoff(hz, skip, [&](Sp01VitaSession& session, Object* pawn, int, bool over) {
            auto& w = session.story().scene.world;
            const auto weight_in = [&](const char* mesh) {
                auto* slot = animtree_runtime(w, w.get_object(pawn, mesh))->find_node(slot_name);
                return apt::property(slot, "Children").element(1).field("Weight").as<float>(PropKind::Float);
            };
            PlayerCameraPOV view;
            std::string why;
            CHECK(session.player_view(view, why));
            const float weight = weight_in("Mesh1p");
#ifdef AMR_WORK_COUNTS
            if (work::counts) {
                auto& part = cost[over && weight <= 0.f ? 2 : weight > 0.f];
                ++part.ticks;
                for (auto n : counts.poses) part.poses += n;
                part.chains += counts.chains, part.bones += counts.bones;
            }
            counts = {};
            work::counts = nullptr;  // not the poses that this test asks for
#endif
            CHECK_EQ(weight, weight_in("Mesh3p"));
            auto* arms = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
            auto* clip = apt::property(arms->find_node(slot_name), "Children").element(1).field("Anim").object();
            const auto at = w.get_vec(pawn, "Location");
            if (hz == 30 && !skip && weight > 0.f && pc_first < 0) pc_first = tick - recorded.fade;
            if (const auto row = recorded.ticks.find(tick++ - pc_first); pc_first >= 0 && row != recorded.ticks.end()) {
                const auto& pc = row->second;
                ++pc_ticks;
                CHECK_NEAR(weight, pc.weight, 1e-5f);
                // Before the scene takes her, she stands where each of the two players had walked to.
                if (over || apt::property(pawn, "BaseSkelComponent").object()) {
                    const Vec3 far{view.location.x - pc.eye.x, view.location.y - pc.eye.y, view.location.z - pc.eye.z};
                    pc_eye = std::max(pc_eye, std::hypot(far.x, far.y, far.z));
                    pc_turn = std::max({pc_turn, std::abs(int(int16_t(view.rotation.pitch - pc.turn.pitch))), std::abs(int(int16_t(view.rotation.yaw - pc.turn.yaw)))});
                }
                std::vector<BoneXform> all;
                if (!arms->component_bones(&all)) throw std::runtime_error("no pose");
                // The spring that leans her view (bb965b03) turns the hands too: only where the lean is the same.
                if ((weight == 1.f || (over && weight == 0.f)) && std::abs(int(int16_t(view.rotation.roll - pc.turn.roll))) < 2)
                    for (size_t b = 0; b < all.size(); ++b)
                        if (const auto bone = pc.bones.find(arms->mesh()->bones[b].name); bone != pc.bones.end()) {
                            const auto& a = bone->second;
                            const auto& hand = pc.bones.at("RightHand");
                            // The bag hangs here. When she is done with it the clip leaves this bone 1100 units away, where a
                            // hair of a turn is a step.
                            if (bone->first == "RightWeapon" && std::hypot(a.x - hand.x, a.y - hand.y, a.z - hand.z) > 1000.f) continue;
                            ++pc_bones;
                            float& most = over ? pc_after : pc_during;
                            const float off = std::hypot(all[b].pos.x - a.x, all[b].pos.y - a.y, all[b].pos.z - a.z);
                            if (off > most) most = off, (over ? worst_after : worst_during) = bone->first + " at " + std::to_string(row->first);
                        }
            }
            // 0x00d1d770: the bag hangs on the bone of WeaponSocket, in the hands that she sees.
            const auto attached = apt::property(pawn, "Attached");
            for (int i = 0; i < attached.array().num; ++i) {
                auto* bag = attached.element(i).object();
                if (!w.is_live(bag) || w.get_name(bag, "Tag") != names().make("Bag")) continue;
                const auto* part = apt::property(bag, "BaseSkelComponent").object();
                CHECK(part && part == w.get_object(pawn, "Mesh1p"));
                BoneXform hand, root;
                const auto* rig = w.vm().me_state->matinee_cast->find(apt::property(bag, "SkeletalMeshComponent").object());
                if (!rig || !arms->bone_transform(names().make("RightWeapon"), 0, &hand.pos, &hand.rot) ||
                    !rig->bone_transform(w, names().make(rig->mesh().bones.at(0).name), 0, root)) throw std::runtime_error("no bag");
                const auto hold = xform_point(hand, w.get_vec(bag, "RelativeLocation"));
                const auto there = w.get_vec(bag, "Location");
                off_hand = std::max(off_hand, std::hypot(hold.x - there.x, hold.y - there.y, hold.z - there.z));
                // Its own clip has the path of the whole hand in its root. The settings of its node take that off.
                off_hand = std::max(off_hand, std::hypot(root.pos.x - there.x, root.pos.y - there.y, root.pos.z - there.z));
                const auto turn = quat_from_rot(w.get_rot(bag, "Rotation")), want = quat_mul(hand.rot, quat_from_rot(w.get_rot(bag, "RelativeRotation")));
                CHECK(std::abs(turn.x * want.x + turn.y * want.y + turn.z * want.z + turn.w * want.w) > .99999f);
                if (!held++) {
                    const auto r = w.get_rot(bag, "RelativeRotation");  // of the socket: the action adds nothing
                    CHECK(r.pitch == 16384 && r.yaw == 16384 && !r.roll);
                    const auto l = w.get_vec(bag, "RelativeLocation");
                    std::printf("    the bag: weight %.3f, %d %d %d, %.3f %.3f %.3f\n", weight, r.pitch, r.yaw, r.roll, l.x, l.y, l.z);
                }
            }
            // 0x00d1db08: the scene turns both.
            if (weight == 1.f || over) CHECK_EQ(w.get_rot(pawn, "Rotation").yaw, w.get_rot(w.get_object(pawn, "Controller"), "Rotation").yaw);
            if (over) {
                const float gone = 1.f - float(after + 1) * 10.f / float(hz);
                CHECK_NEAR(weight, std::max(gone, 0.f), 1e-4f);
                if (!after) left = std::hypot(at.x - place.x, at.y - place.y);
                if (!after) {
                    // The gate that a skip opens leads to a SeqAct_Teleport of the level, two units away: the tick before counts.
                    if (!skip) stands = at, looks = w.get_rot(pawn, "Rotation").yaw & 65535;
                    std::printf("    the scene left her %.4f units and %d of 65536 from where the whole scene does\n",
                                std::hypot(place.x - stands.x, place.y - stands.y), std::abs(int16_t(yaw - looks)));
                    CHECK(std::hypot(place.x - stands.x, place.y - stands.y) < .01f && std::abs(int16_t(yaw - looks)) <= 1);
                }
                // Her eyes come down from the scene to where she stands: never more than a share of the way in a tick.
                if (!skip) CHECK(std::abs(view.location.z - eye.z) < 4.f);
                falling += weight > 1e-4f;  // six sixtieths of a second leave a rounding
                ++after;
            } else if (weight > 0.f) {
                CHECK(weight >= before);
                if (weight < 1.f) ++rising;
                else {
                    ++full;
                    CHECK(!w.get_bool(clip, "bPlaying"));
                    for (const char* option : {"RootBoneOption", "RootRotationOption"})
                        for (int k = 0; k < 3; ++k) CHECK_EQ(int(clip->props[w.prop_of(clip, option)->offset + k]), 2);
                    // With its whole weight the clip is her pose.
                    const auto* rig = w.vm().me_state->matinee_cast->player_track(w.get_object(pawn, "Mesh1p"));
                    std::vector<BoneXform> bones;
                    if (!rig || !rig->sequence() || !arms->component_bones(&bones)) throw std::runtime_error("no pose in the scene");
                    const auto& mesh = *arms->mesh();
                    const auto& keys = *rig->sequence();
                    const auto tracks = apt::property(keys.object->outer, "TrackBoneNames");
                    for (size_t b = 0; b < mesh.bones.size(); ++b) {
                        const int parent = mesh.bones[b].parent;
                        if (int(b) == mesh.root_motion_bone || parent < 0 || parent == int(b)) continue;
                        for (size_t t = 0; t < keys.tracks.size(); ++t) {
                            if (names().str(tracks.element(int(t)).as<Name>(PropKind::Name)) != mesh.bones[b].name) continue;
                            BoneXform key = mesh.bones[b].ref;
                            sample_track(keys.tracks[t], rig->time(), keys.length, rig->looping(), &key.pos, &key.rot, keys.basis(b));
                            ++compared;
                            const auto& q = bones[size_t(parent)].rot;
                            const Quat up{-q.x, -q.y, -q.z, q.w};
                            const auto rot = quat_mul(up, bones[b].rot);
                            const float dot = std::abs(rot.x * key.rot.x + rot.y * key.rot.y + rot.z * key.rot.z + rot.w * key.rot.w);
                            const float angle = 2.f * std::acos(std::min(dot, 1.f)) * 57.29578f;
                            const auto d = quat_rotate(up, {bones[b].pos.x - bones[size_t(parent)].pos.x, bones[b].pos.y - bones[size_t(parent)].pos.y,
                                                            bones[b].pos.z - bones[size_t(parent)].pos.z});
                            const float far = std::hypot(d.x - key.pos.x, d.y - key.pos.y, d.z - key.pos.z);
                            move = std::max(move, far);
                            // The controls of her tree work on these three during a scene too, as on the PC.
                            const auto& name = mesh.bones[b].name;
                            if (name == "SpineX" || name == "RightHand" || name == "EyeJoint") continue;
                            if (angle > turn) turn = angle, worst = name + " at " + std::to_string(rig->time());
                        }
                    }
                }
            }
            before = weight, place = at, eye = view.location, yaw = w.get_rot(pawn, "Rotation").yaw & 65535;
#ifdef AMR_WORK_COUNTS
            work::counts = &counts;
#endif
        });
#ifdef AMR_WORK_COUNTS
        for (const auto& part : cost)
            if (part.ticks) std::printf("    a tick %s the scene: %.2f whole poses, %.2f parts of one, %.1f bones\n", &part == cost ? "before" : &part == cost + 1 ? "in" : "after",
                                        double(part.poses) / part.ticks, double(part.chains) / part.ticks, double(part.bones) / part.ticks);
#endif
        std::printf("    the bag was in her hand for %d ticks, %.4f units off\n", held, off_hand);
        CHECK(held > (skip ? 0 : full - 3) && off_hand < .01f);
        std::printf("    %d Hz%s: rising %d, full %d, falling %d; from the clip %.4f degrees (%s), %.4f units, %d bones; moved %.4f at the end\n", hz,
                    skip ? ", skipped" : "", rising, full, falling, turn, worst.c_str(), move, compared, left);
        if (pc_first >= 0 && !recorded.ticks.empty()) {
            std::printf("    against the PC: %d ticks, eyes %.4f units and %d of 65536, %d bones, %.4f units in the scene (%s) and %.4f after it (%s)\n",
                        pc_ticks, pc_eye, pc_turn, pc_bones, pc_during, worst_during.c_str(), pc_after, worst_after.c_str());
            CHECK(pc_ticks > 60 && pc_bones > 1000);
            CHECK(pc_eye < .02f && pc_turn <= 2 && pc_during < .2f && pc_after < .05f);
        }
        CHECK_NEAR(before, 0.f, 1e-6f);
        CHECK_EQ(falling, hz / 10 - 1);
        CHECK(compared > 50 * full);
        CHECK(turn < .2f && move < .01f);
        if (skip) continue;
        CHECK(std::abs(float(full) - 17.5f * float(hz)) < 3.f);  // the scene lets her go when it ends, one second before the input comes back
        CHECK_EQ(rising, 3 * hz / 10 - 1);
        CHECK(left < .01f);
    }
}

TEST(me_sp01_live_me_streaming_order_and_shared_collision) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto& story = session.story();
    auto& stream = *story.streaming;
    const auto* bridge = story.scene.collision.level("Edge_Pt1-Pt2_Slc");
    const auto* volumes = story.scene.volumes.level("Edge_Pt1-Pt2_Slc");
    CHECK(bridge && volumes && story.scene.volumes.level("Edge_Pt1"));
    const auto first = story.changes.size();
    CHECK(session.begin_pt2_probe(why));
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 120 && !session.pending_zone_swap(); ++i) {
        CHECK(session.tick_pad(pad));
        CHECK(story.scene.collision.level("Edge_Pt1-Pt2_Slc") == bridge);
        CHECK(story.scene.volumes.level("Edge_Pt1-Pt2_Slc") == volumes);
    }
    CHECK(session.pending_zone_swap());
    size_t cursor = first;
    for (const char* name : {"Edge_Pt1", "Edge_Pt1_Art", "Edge_Pt1_Lw", "Edge_Pt1_Bac",
                             "Edge_Pt1_Bac2", "Edge_Pt1_Spt", "Edge_Pt1_Aud"}) {
        CHECK(cursor + 1 < story.changes.size());
        if (cursor + 1 >= story.changes.size()) return;
        const auto& hide = story.changes[cursor++];
        const auto& drop = story.changes[cursor++];
        CHECK(hide.package == name && hide.loaded && !hide.visible);
        CHECK(drop.package == name && !drop.loaded && !drop.visible && drop.frame == hide.frame);
        CHECK(!stream.level_loaded(name) && !story.scene.collision.level(name));
    }
    CHECK(!story.scene.volumes.level("Edge_Pt1"));
    CHECK(story.scene.volumes.level("Edge_Pt2"));
    CHECK(stream.level_loaded("Edge_Pt1-Pt2_Slc"));
    CHECK(stream.level_loaded("Edge_Pt2_Spt"));
    CHECK(story.scene.world.event_errors().empty());
    const auto report = stream.activation_report();
    CHECK(std::count_if(report.begin(), report.end(), [](const auto& line) {
        return line.find("unload GC ") == 0 && line.find(" packages=7 ") != std::string::npos;
    }) == 1);
    for (const char* name : {"Edge_Pt2", "Edge_Pt2_Art", "Edge_Pt2_Lw", "Edge_Pt2_Bac", "Edge_Pt2_Aud"}) {
        const auto& lk = story.scene.world.linker();
        auto it = std::find_if(lk.packages().begin(), lk.packages().end(),
                               [&](const auto& pkg) { return pkg->name() == name; });
        CHECK(it != lk.packages().end());
        if (it == lk.packages().end()) return;
        CHECK((*it)->released());
        CHECK(story.scene.collision.level(name));
    }
    // Exercise the same worker/owner split as the Vita transition. Keep
    // binding validation and audio registration on the simulation thread.
    const auto path = session.zone_scene_path(Sp01RenderZone::Zone2);
    ScenePrefetch pending;
    std::string read_error;
    bool ready = false;
    FramePipeline worker(true);
    worker.submit([&] { ready = pending.prepare(path, read_error); });
    std::vector<SceneBinding> bindings;
    worker.wait();
    if (!ready) throw std::runtime_error(read_error);
    const auto* cached = pending.bindings(path);
    CHECK(cached);
    if (!cached) return;
    if (!load_scene_bindings(path, &bindings, &why) ||
        !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(*cached), why))
        throw std::runtime_error(why);
    SceneData scene;
    SceneLods lods;
    CHECK(pending.take(path, false, scene, lods));
    CHECK_EQ(scene.bindings.size(), bindings.size());
    CHECK((!lods.indices.empty() || !lods.relative.empty()) && !lods.clusters.empty());
    CHECK(!session.pending_zone_swap());
    CHECK(story.scene.collision.level("Edge_Pt1-Pt2_Slc") == bridge);
    CHECK(story.scene.volumes.level("Edge_Pt1-Pt2_Slc") == volumes);
}

TEST(me_sp01_vita_pt2_probe_and_pause_reload) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.begin_pt2_probe(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    PadSample pad;
    pad.dt = 1.f / 60;
    bool partial = false;
    int read = 0;
    bool warned_before_unload = false;
    CHECK(!session.leaving_first_zone());
    // The five maps are read one by one and enter the game together. Look from
    // the package loader: none of them may be in before the last one is read.
    session.story().streaming->set_loader([&](const std::string& name, std::string* error) {
        const auto& stream = *session.story().streaming;
        if (!stream.level_loaded("Edge_Pt1")) {
            partial |= stream.level_loaded("Edge_Pt2") || stream.level_loaded("Edge_Pt2_Aud");
            CHECK(!session.pending_zone_swap());
            ++read;
        }
        return Package::load_file(std::string(stage) + "/plain/" + name + ".upk", Package::Mode::kStream, error);
    });
    for (int i = 0; i < 120 && !session.pending_zone_swap(); ++i) {
        CHECK(session.tick_pad(pad));
        if (session.leaving_first_zone() && session.story().streaming->level_loaded("Edge_Pt1"))
            warned_before_unload = true;
    }
    CHECK(warned_before_unload);
    CHECK(read > 0);
    CHECK(!partial);
    CHECK(session.pending_zone_swap());
    CHECK_EQ(session.telemetry().pt2_arrivals_resident, 5u);
    CHECK(session.story().active_checkpoint() == "News_Chopper");
    {
        SceneData scene;
        if (!load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &scene, &why) ||
            !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(scene.bindings), why))
            throw std::runtime_error(why);
    }
    CHECK(!session.leaving_first_zone());
    // The swap replaces the mixer. Warm the new bank without starting any
    // voices, then play through the music change and checkpoint reload.
    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    CHECK(audio->cold_waves().empty());
    CHECK_EQ(audio->stats().requests, 0);
    // A planned wave still on its way counts as read late on a busy machine.
    CHECK(amrtest::wait_for_reads([&] { return audio->mixer().prefetch_finished(); }));
    const auto resident = audio->mixer().encoded_bytes();
    CHECK(resident > 0);
    if (!session.finish_pt2_probe(why)) throw std::runtime_error(why);
    auto play_tick = [&] { CHECK(session.tick_pad(pad)); };
    for (int i = 0; i < 120; ++i) play_tick();
    if (!session.load_characters(why) || !session.capture_characters(why)) throw std::runtime_error(why);
    const auto characters = std::filesystem::path(stage) / "scene" / "characters";
    // The other cinematic actors and the flags have their own files, in cast.list.
    std::set<std::string> cast;
    std::ifstream list(characters / "cast.list");
    for (std::string line; std::getline(list, line);) {
        std::istringstream row(line);
        std::string level, id, file, mesh, type;
        for (auto* cell : {&level, &id, &file, &mesh, &type}) std::getline(row, *cell, '\t');
        const bool rig = mesh.rfind("CH_", 0) == 0 || mesh.rfind("VH_", 0) == 0 || mesh.rfind("Bag.", 0) == 0;
        if (type == "placed" || !rig) cast.insert(file);
    }
    CHECK_EQ(session.characters().npc_mesh_count(), 6u + cast.size() +
        std::filesystem::exists(characters / "bag.vsk") + std::filesystem::exists(characters / "pigeon.vsk") +
        // Two more policemen, in the casts cooked since the lighter levels.
        std::filesystem::exists(characters / "cop-patrol-riot.vsk") +
        std::filesystem::exists(characters / "cop-support.vsk") +
        std::filesystem::exists(characters / "body-ch_tky_cop_patrol-sk_tky_cop_patrol_pk.vsk") +
        std::filesystem::exists(characters / "body-ch_tky_cop_support-sk_tky_cop_support_lowpoly.vsk"));
    CHECK_EQ(session.characters().live_npc_count(), 10u);
    auto* pc = w.local_player()->controller();
    auto* before = w.get_object(pc, "Pawn");
    CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    session.press_hud(MeHudKey::Down);
    CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    // Half a second to white, the respawn time of 0.1 s, then the new pawn.
    auto* pawn = before;
    for (int i = 0; i < 48 && (!pawn || pawn == before); ++i) {
        play_tick();
        pawn = w.get_object(pc, "Pawn");
    }
    CHECK(w.is_live(pawn) && pawn != before);
    const auto at = w.get_vec(sp01::checkpoint(w, "News_Chopper"), "Location");
    const auto pos = w.get_vec(pawn, "Location");
    CHECK(std::abs(pos.x - at.x) < 1.f && std::abs(pos.y - at.y) < 1.f);
    CHECK(session.hud()->state().menu == MeHudMenu::None);
    for (int i = 0; i < 60; ++i) play_tick();
    CHECK(w.get_object(pc, "Pawn") == pawn);
    audio->flush_output();
    CHECK(audio->stats().requests > 0);
    CHECK_EQ(audio->stats().errors, 0);
    // The music, the places, the machines, the policemen and her steps were warm, and nothing else came in.
    for (const auto& key : audio->cold_waves()) throw std::runtime_error("read late: " + key);
    CHECK(audio->mixer().encoded_bytes() - audio->mixer().stats().rest_bytes <= resident);
    PlayerCameraPOV view;
    if (!session.player_view(view, why)) throw std::runtime_error(why);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

// A real SP01 brush across the metal staircase. Only the AI trace
// channels have the extra stop. The stairs behind it remain solid.
static void probe_sp01_ai_brushes(MeWorld& scene, Object* player, Object* bot) {
    auto& w = scene.world;
    Object *gate = nullptr, *ai = nullptr, *keep = nullptr, *limits = nullptr;
    for (auto* a : w.actors()) {
        if (!a || !a->package || a->package->name() != "Edge_Pt2_Spt") continue;
        switch (a->export_index + 1) {
        case 9922: ai = a; break;
        case 9930: keep = a; break;
        case 9938: gate = a; break;
        case 10023: limits = a; break;
        }
    }
    CHECK(gate && ai && keep && limits && bot && w.is_live(bot));
    if (!gate || !ai || !keep || !limits || !bot || !w.is_live(bot)) return;
    auto* scout = w.linker().find_class("TdGame.TdScout");
    CHECK(scout && scout->cdo && blocking_volume_trace_filter(scout->cdo)(gate));
    auto accepts = [&](Object* source, Object* brush, uint32_t flags = 0) {
        auto filter = blocking_volume_trace_filter(source, flags);
        ActorLineTrace policy{source, ActorTraceTargets::All, false, false, false, flags};
        CHECK_EQ(filter(brush), policy.accepts(brush, w.get_object(brush, "CollisionComponent"),
                                               CollisionSource::Brush));
        return filter(brush);
    };
    CHECK(!accepts(nullptr, gate));
    CHECK(!accepts(player, gate));
    CHECK(!accepts(player, keep) && accepts(bot, keep));
    CHECK(!accepts(player, limits) && !accepts(bot, limits));
    CHECK(!accepts(bot, ai));
    const auto location = w.get_vec(bot, "Location");
    w.set_vec(bot, "Location", {-19850, 2356, 6408});
    CHECK(accepts(bot, ai, 0x100000));
    w.set_vec(bot, "Location", w.get_vec(ai, "Location"));
    CHECK(!accepts(bot, ai, 0x100000));
    w.set_vec(bot, "Location", location);

    auto sweep = [&](Object* source) {
        auto filter = blocking_volume_trace_filter(source);
        LineTraceQuery query;
        query.filter = &filter;
        SweepHit hit;
        CHECK(scene.collision.sweep_cylinder({-19850,2356,6408}, {-20050,2356,6408},
                                             30, 80, &hit, nullptr, &query));
        return hit;
    };
    auto* health = w.prop_of(bot, "Health");
    CHECK(health && health->pk == PropKind::Int);
    if (!health || health->pk != PropKind::Int) return;
    const auto saved = apt::property(bot, "Health").as<int32_t>(PropKind::Int);
    const auto state = w.get_byte(bot, "MovementState");
    const auto ignore = w.get_bool(bot, "bIgnoreAIPawnBlockingVolumes");
    const int32_t alive = 1, dead = 0;
    std::memcpy(bot->props + health->offset, &alive, sizeof alive);
    w.set_byte(bot, "MovementState", 1);
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", false);
    CHECK(accepts(bot, gate));
    const auto player_hit = sweep(player), bot_hit = sweep(bot);
    CHECK(bot_hit.actor == gate && bot_hit.source == CollisionSource::Brush);
    CHECK(player_hit.actor && player_hit.actor != gate && player_hit.time > bot_hit.time);
    w.set_byte(bot, "MovementState", 77);
    CHECK(!accepts(bot, gate) && sweep(bot).actor == player_hit.actor);
    w.set_byte(bot, "MovementState", 1);
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", true);
    CHECK(!accepts(bot, gate));
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", false);
    std::memcpy(bot->props + health->offset, &dead, sizeof dead);
    CHECK(!accepts(bot, gate));
    std::memcpy(bot->props + health->offset, &saved, sizeof saved);
    w.set_byte(bot, "MovementState", state);
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", ignore);
}

static void factory_npcs(SkinLayout layout) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    const std::string chars = std::string(stage) + "/scene/characters/";
    CHECK(std::filesystem::exists(chars + "cop-patrol.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-patrol-head4.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-patrol-head5.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-swat.vsk"));
    CHECK(std::filesystem::exists(chars + "helicopter.vsk"));
    CHECK(std::filesystem::exists(chars + "helicopter-hover.van"));

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    CHECK(session.boot(options, why));
    if (!why.empty()) return;
    CHECK(session.start(why));
    if (!why.empty()) return;

    // The flyover in Pt1 has its own cinematic binding even before
    // Kismet shows it. A later factory spawn must not own that track.
    auto& startup = session.story().scene.world;
    Object* flyover = startup.linker().find("Edge_Pt1_Spt.TheWorld.PersistentLevel.SkeletalMeshActor_8");
    auto* component = apt::property(flyover, "SkeletalMeshComponent").object();
    const auto* flight = startup.vm().me_state->matinee_cast->find(component);
    CHECK(flight && flight->level() == "Edge_Pt1_Spt" && !flight->local_pose().empty());

    // Direct factory activation bypasses the story's Edge_Pt2 load. Without
    // that floor, three patrol officers fall, die and lose their weapons
    // during the 240 ticks before the first capture.
    auto& stream = *session.story().streaming;
    CHECK(!stream.level_loaded("Edge_Pt2"));
    CHECK(stream.request("Edge_Pt2", true));
    stream.tick(0);
    stream.flush_checkpoint();
    stream.tick(0);
    CHECK(stream.level_visible("Edge_Pt2"));
    PadSample pad;
    pad.dt = 1.f / 60;
    for (bool recycle : {false, true}) {
        activate_sp01_factories(session.story(), recycle);
        for (int i = 0; i < 240; ++i) CHECK(session.tick_pad(pad));
    }

    const bool lines = layout == SkinLayout::Lines;
    session.characters().skin_layout(layout);
    CHECK(session.load_characters(why));
    if (!why.empty()) return;
    CHECK(session.capture_characters(why));
    if (!why.empty()) return;
    auto& cast = session.characters();
    // A mesh with a short bind normal takes the exact path of the skin kernel.
    // The package has an empty normal there, on triangles without a surface.
    const std::map<std::string, float> empty_normals{
        {"cop-support.vsk", .000046f}, {"cop-patrol-riot.l1.vsk", .000046f}, {"cop-patrol-riot.l2.vsk", .000046f},
        {"body-ch_tky_cop_support-sk_tky_cop_support_lowpoly.vsk", .000046f},
        {"body-ch_tky_cop_patrol-sk_tky_cop_patrol_pk.l1.vsk", .000046f},
        {"body-ch_tky_cop_patrol-sk_tky_cop_patrol_pk.l2.vsk", .000046f}};
    std::map<std::pair<size_t, size_t>, std::string> files;
    for (const auto& file : std::filesystem::directory_iterator(std::filesystem::path(stage) / "scene" / "characters")) {
        if (!lines || file.path().extension() != ".vsk") continue;
        const auto name = file.path().filename().string();
        AliceMesh mesh;
        CHECK(load_alice_mesh(file.path().string(), &mesh, &why, BindNormals::Authored, layout));
        files[{mesh.file_bytes, mesh.vertices.size()}] = name;
        const auto known = empty_normals.find(name);
        CHECK_EQ(mesh.unit_normals, known == empty_normals.end());
        if (mesh.unit_normals) continue;
        float shortest = 9;
        size_t at = 0;
        for (size_t i = 0; i < mesh.lines.size(); ++i) {
            float sum = 0;
            for (uint8_t b : mesh.lines[i].normal) sum += (float(b) / 127.5f - 1) * (float(b) / 127.5f - 1);
            if (sum < shortest) shortest = sum, at = i;
        }
        const auto& n = mesh.vertices[at].normal;
        std::printf("    %s: squared bind normal %.6f at vertex %zu, in the package %.4f %.4f %.4f\n", name.c_str(),
                    double(shortest), at, double(n.x), double(n.y), double(n.z));
        if (known != empty_normals.end()) CHECK_NEAR(shortest, known->second, 1e-6f);
        CHECK(n.x*n.x + n.y*n.y + n.z*n.z < .001f);
    }
    for (const auto& mesh : cast.npcs) {
        CHECK_EQ(mesh.lines.size(), lines ? mesh.vertices.size() : 0u);
        CHECK_EQ(mesh.skin_stream.size(), lines ? 0u : mesh.vertices.size());
        CHECK_EQ(mesh.bind_normals.size(), lines ? 0u : 4 * mesh.vertices.size());
        CHECK(!lines || mesh.unit_normals == !empty_normals.count(files[{mesh.file_bytes, mesh.vertices.size()}]));
    }
    auto* bot_class = session.story().scene.world.linker().find_class("TdGame.TdBotPawn");
    auto* helicopter_class = session.story().scene.world.linker().find_class("TdGame.TdVehicle_Helicopter");
    size_t spawned_bots = 0, spawned_helicopters = 0;
    for (Object* actor : session.story().scene.world.actors()) {
        if (!actor || !session.story().scene.world.is_live(actor)) continue;
        spawned_bots += bot_class && actor->is_a(bot_class) ? 1 : 0;
        spawned_helicopters += helicopter_class && actor->is_a(helicopter_class) ? 1 : 0;
    }
    CHECK_EQ(spawned_bots, 14u);  // recycled officers retain their actor and display slot
    CHECK_EQ(spawned_helicopters, 1u);

    // The animation clock advances while an off-camera patrol has no
    // consumer. Reading its bones for gameplay must resolve the same
    // current pose as the renderer, without a second advance.
    unsigned queried = 0;
    for (auto* a : session.story().scene.world.actors()) {
        auto& world = session.story().scene.world;
        if (!bot_class || !a || !a->is_a(bot_class) || !world.is_live(a)) continue;
        auto* mesh = world.get_object(a, "Mesh");
        auto* tree = mesh ? animtree_runtime(world, mesh) : nullptr;
        if (!tree || !tree->valid()) continue;
        std::vector<BoneXform> gameplay, rendered;
        CHECK(tree->component_bones(&gameplay));
        CHECK(tree->live_render_bones(&rendered));
        CHECK(!gameplay.empty() && gameplay.size() == rendered.size());
        if (!gameplay.empty() && gameplay.size() == rendered.size())
            CHECK(std::memcmp(gameplay.data(), rendered.data(), gameplay.size() * sizeof(BoneXform)) == 0);
        ++queried;
    }
    CHECK(queried > 0);
    bool patrol_mesh = false, swat_mesh = false, heli_mesh = false;
    for (size_t mesh = 0; mesh < cast.npc_mesh_count(); ++mesh) {
        patrol_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::PatrolCop;
        swat_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::Swat;
        heli_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::Helicopter;
    }
    CHECK(patrol_mesh);
    CHECK(swat_mesh);
    CHECK(heli_mesh);

    auto& w = session.story().scene.world;
    auto* pawn = w.local_player() && w.local_player()->controller()
                     ? w.get_object(w.local_player()->controller(), "Pawn") : nullptr;
    CHECK(pawn && w.is_live(pawn));
    Object* near_actor = nullptr;
    size_t bots = 0, helicopters = 0;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto& npc = cast.live_npc(row);
        CHECK(npc.mesh >= 0 && size_t(npc.mesh) < cast.npc_mesh_count());
        CHECK(std::isfinite(npc.distance_sq));
        for (float v : npc.placement.m) CHECK(std::isfinite(v));
        if (npc.kind == Sp01NpcMeshKind::Helicopter) {
            ++helicopters;
            CHECK(!npc.matinee);
            auto* body = apt::property(npc.actor, "Mesh").object();
            auto* visual = apt::property(npc.actor, "HelicopterSkeletalMesh").object();
            CHECK(body && body != visual && visual == npc.component);
            auto* skin = apt::property(visual, "SkeletalMesh").object();
            CHECK(skin && skin->path() == "VH_Helicopter_01.SK_VH_Helicopter_01");
            const auto attachment = w.skeletal_attachment(visual);
            CHECK(attachment.parent == body && attachment.socket == names().make("Chassis"));
        } else if (npc.actor && npc.actor->is_a(bot_class)) {
            ++bots;
            if (!near_actor) near_actor = npc.actor;
        }
    }
    CHECK(cast.live_npc_count() >= 2);
    CHECK_EQ(bots, Sp01VitaCharacters::kMaxLiveBots);
    CHECK(helicopters == 1);

    // The factories cover the whole chapter, so the nearest spawned cops are
    // correctly beyond the adapter's draw distance at Edge_Start. Move
    // the pawn beside one bound cop for one capture, then restore the exact
    // story position before driving the Pt1 -> Pt2 transition.
    if (pawn && near_actor) {
        const Vec3 original = w.get_vec(pawn, "Location");
        Vec3 near = w.get_vec(near_actor, "Location");
        near.x += 180.f;
        near.z += 24.f;
        w.set_vec(pawn, "Location", near);
        CHECK(session.capture_characters(why));
        w.set_vec(pawn, "Location", original);
    }
    if (!why.empty()) return;

    size_t visible = 0, live_poses = 0, fallback_poses = 0;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto& npc = cast.live_npc(row);
        visible += npc.visible ? 1 : 0;
        live_poses += npc.live_pose ? 1 : 0;
        fallback_poses += npc.fallback_pose ? 1 : 0;
    }
    std::printf("    npc census rows=%u/%u bots=%u helicopter=%u visible=%u live=%u fallback=%u\n",
                unsigned(cast.live_npc_count()), unsigned(Sp01VitaCharacters::kMaxLiveNpcs),
                unsigned(bots), unsigned(helicopters), unsigned(visible), unsigned(live_poses),
                unsigned(fallback_poses));
    CHECK(visible >= 1);
    CHECK(live_poses >= 1);

    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    std::vector<std::vector<AliceDrawVertex>> npc_storage(cast.live_npc_count());
    std::vector<AliceDrawVertex*> npc_out(cast.live_npc_count(), nullptr);
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto mesh = cast.live_npc(row).mesh;
        npc_storage[row].resize(cast.npcs[mesh].vertices.size());
        npc_out[row] = npc_storage[row].data();
    }
    CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
    bool nonzero_npc_vertex = false;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        if (!cast.live_npc(row).visible) continue;
        for (const auto& vertex : npc_storage[row]) {
            CHECK(finite_vertex(vertex));
            nonzero_npc_vertex |= vertex.x != 0.f || vertex.y != 0.f || vertex.z != 0.f;
        }
    }
    CHECK(nonzero_npc_vertex);

    // A factory helicopter has no cinematic flyover. Its reference pose
    // stays centred on the chassis, including the imported mesh rotation.
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        const auto& npc = cast.live_npc(i);
        if (!pawn || npc.kind != Sp01NpcMeshKind::Helicopter || npc.matinee) continue;
        const Vec3 at = w.get_vec(npc.actor, "Location");
        const Vec3 saved_pawn = w.get_vec(pawn, "Location");
        w.set_vec(pawn, "Location", at);
        CHECK(session.capture_characters(why));
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
        w.set_vec(pawn, "Location", saved_pawn);
        CHECK(cast.live_npc(i).visible);
        CHECK(cast.live_npc(i).fallback_pose);
        // The factory pilot can already be banking after 240 ticks.
        // Measure the imported mesh along the chassis up axis.
        const auto up = quat_rotate(quat_from_rot(w.get_rot(npc.actor, "Rotation")), {0.f, 0.f, 1.f});
        float radius = 0, bottom = 1.e9f, top = -1.e9f;
        for (const auto& v : npc_storage[i]) {
            const Vec3 delta{v.x - at.x, v.y - at.y, v.z - at.z};
            const float height = up.x * delta.x + up.y * delta.y + up.z * delta.z;
            radius = std::max(radius, std::hypot(delta.x, delta.y, delta.z));
            bottom = std::min(bottom, height);
            top = std::max(top, height);
        }
        CHECK(radius > 980.f && radius < 1000.f);
        CHECK_NEAR(bottom, 0.f, 1.f);
        CHECK_NEAR(top, 380.74f, 1.f);
        break;
    }

    // Stress the worst case: every factory cop is in melee range, so all are
    // due on every capture. No simulation ticks while the actors are moved.
    const auto anchor = w.get_vec(pawn, "Location");
    std::vector<size_t> squad;
    std::vector<Object*> equipped;
    std::vector<Vec3> saved;
    size_t max_vertices = 0;
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        const auto& row = cast.live_npc(i);
        max_vertices = std::max(max_vertices, npc_storage[i].size());
        if (!row.actor || !row.actor->is_a(bot_class)) continue;
        squad.push_back(i);
        CHECK(apt::property(row.actor, "Health").as<int32_t>(PropKind::Int) > 0);
        equipped.push_back(w.get_object(row.actor, "Weapon"));
        CHECK(equipped.back() != nullptr);
        saved.push_back(w.get_vec(row.actor, "Location"));
        w.set_vec(row.actor, "Location", {anchor.x + 50.f + 20.f * float(i), anchor.y, anchor.z});
    }
    CHECK_EQ(squad.size(), Sp01VitaCharacters::kMaxLiveBots);
    std::vector<uint64_t> serial(cast.live_npc_count());
    std::vector<size_t> updates(cast.live_npc_count());
    size_t peak = 0, cached_frames = 0;
    const size_t frames = 2 * cast.live_npc_count();
    for (size_t frame = 0; frame < frames; ++frame) {
        for (size_t i = 0; i < serial.size(); ++i) serial[i] = cast.npc_skin_serial(i);
        for (auto i : squad) w.set_float(cast.live_npc(i).actor, "LastRenderTime", -1.f);
        CHECK(session.capture_characters(why));
        auto previous = npc_storage;
        for (auto& buffer : npc_storage) std::fill(buffer.begin(), buffer.end(), AliceDrawVertex{});
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
        size_t changed = 0, vertices = 0, repeated = 0;
        for (size_t i = 0; i < serial.size(); ++i) {
            if (serial[i] == cast.npc_skin_serial(i)) {
                if (cast.live_npc(i).visible) repeated += npc_storage[i].size();
                continue;
            }
            ++changed;
            ++updates[i];
            vertices += npc_storage[i].size();
        }
        peak = std::max(peak, vertices);
        CHECK(changed <= 3);
        // This loop keeps no stream, so every row is written every frame:
        // copied from the CPU cache, or skinned again when there is none.
        CHECK_EQ(vertices + (lines ? repeated : 0), cast.last_npc_skin_vertices());
        CHECK(vertices <= 3 * max_vertices);
        for (auto i : squad) {
            const auto& row = cast.live_npc(i);
            if (frame >= cast.live_npc_count()) CHECK(row.visible);
            if (!row.visible) continue;
            CHECK_NEAR(w.get_float(row.actor, "LastRenderTime"), w.time(), 1e-4);
            if (serial[i] == cast.npc_skin_serial(i)) {
                CHECK(std::memcmp(previous[i].data(), npc_out[i], previous[i].size() * sizeof(AliceDrawVertex)) == 0);
                ++cached_frames;
            }
        }
    }
    CHECK(cached_frames > 0);
    // Alternate retained GPU banks, without advancing simulation. Each
    // bank needs one upload per visible serial, even if the other has it.
    Sp01VitaCharacters::NpcSkinSlot banks[2];
    auto second = npc_storage;
    std::vector<AliceDrawVertex*> other(npc_out.size());
    size_t uploaded = 0;
    for (size_t i = 0; i < other.size(); ++i) {
        other[i] = second[i].data();
        if (cast.live_npc(i).visible) uploaded += second[i].size();
    }
    CHECK(uploaded > 0);
    for (int visit = 0; visit < 4; ++visit) {
        auto& bank = banks[visit & 1];
        auto& ptrs = visit & 1 ? other : npc_out;
        CHECK(cast.skin_multi(arms.data(), legs.data(), ptrs.data(), ptrs.size(), &bank));
        CHECK_EQ(cast.last_npc_upload_vertices(), visit < 2 ? uploaded : 0u);
        CHECK_EQ(cast.last_npc_skin_vertices(), lines ? cast.last_npc_upload_vertices() : 0u);
    }
    // Changing the destination or advancing the pose must invalidate
    // stale contents. Compare the copied bytes to a clean CPU output.
    CHECK(cast.skin_multi(arms.data(), legs.data(), other.data(), other.size(), &banks[0]));
    CHECK_EQ(cast.last_npc_upload_vertices(), uploaded);
    CHECK(session.capture_characters(why));
    CHECK(cast.skin_multi(arms.data(), legs.data(), other.data(), other.size(), &banks[1]));
    CHECK(cast.last_npc_upload_vertices() > 0);
    CHECK_EQ(cast.last_npc_upload_vertices(), cast.last_npc_skin_vertices());
    CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
    for (auto i : squad)
        CHECK(std::memcmp(other[i], npc_out[i], second[i].size() * sizeof(AliceDrawVertex)) == 0);
    for (auto i : squad) CHECK(updates[i] >= 2);

    // Keep the preceding draw in flight across every capture. A repeated
    // pose must issue no upload, and the next update must use the other bank.
    Sp01VitaCharacters::NpcSkinSlot retained;
    for (int frame = 0; frame < 12; ++frame) {
        const auto busy = retained;
        const auto before_a = npc_storage;
        const auto before_b = second;
        const bool advance = frame == 4 || frame == 5 || frame == 10;
        if (advance) CHECK(session.capture_characters(why));
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size(), &retained, other.data()));
        if (frame && !advance) CHECK_EQ(cast.last_npc_upload_vertices(), 0u);
        if (advance) CHECK(cast.last_npc_upload_vertices() > 0);
        for (auto i : squad) {
            const auto& prev = busy.rows[i];
            const auto& next = retained.rows[i];
            if (!prev.output) continue;
            const auto& saved = prev.output == npc_out[i] ? before_a[i] : before_b[i];
            CHECK(std::memcmp(prev.output, saved.data(), saved.size() * sizeof(AliceDrawVertex)) == 0);
            CHECK((prev.serial == next.serial) == (prev.output == next.output));
        }
    }
    if (!squad.empty()) CHECK_EQ(updates[squad.front()], frames);
    std::printf("    npc stagger frames=%zu peak_vertices=%zu cached_draws=%zu\n", frames, peak, cached_frames);
    // A held gun is an attachment, not a substitute for one of the eight
    // pawns. A retained body must stop drawing it on the very tick the
    // component is hidden, including when another officer uses the same VSK.
    using Cast = Sp01VitaCharacters;
    auto capacities = cast.draw_capacities();
    const bool have_colt = std::filesystem::exists(chars + "weapon-TdGame-42524.vsk");
    const bool have_rifle = std::filesystem::exists(chars + "weapon-TdGame-42526.vsk");
    CHECK_EQ(cast.weapon_mesh_count(), size_t(have_colt) + size_t(have_rifle));
    const bool have_props = std::filesystem::exists(chars + "cast.list");
    CHECK_EQ(capacities.size(), have_props ? Cast::kMaxDraws
                                           : have_colt || have_rifle ? Cast::kFirstProp : Cast::kMaxLiveNpcs);
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    CHECK(cast.undrawn().empty());
    CHECK_EQ(cast.draw_mesh(Cast::kPlayerWeapon), -1);
    CHECK_EQ(cast.draw_mesh(Cast::kMaxDraws), -1);
    if (have_colt && have_rifle && capacities.size() >= Cast::kFirstProp) {
        auto outputs = npc_out;
        outputs.resize(Cast::kMaxDraws);
        std::vector<std::vector<AliceDrawVertex>> attachments(Cast::kMaxDraws);
        for (size_t j = Cast::kPlayerWeapon; j < capacities.size(); ++j) {
            attachments[j].resize(capacities[j]);
            outputs[j] = attachments[j].data();
        }
        auto rendered = [&] {
            size_t count = 0;
            for (size_t j = Cast::kPlayerWeapon + 1; j < Cast::kFirstProp; ++j)
                if (cast.draw_mesh(j) >= 0) ++count;
            return count;
        };
        Cast::NpcSkinSlot bank;
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
        const auto count = rendered();
        // The capture-only loop must keep the original eight attachments.
        CHECK_EQ(count, squad.size());
        for (size_t i = 0; i < squad.size(); ++i) {
            const auto& row = cast.live_npc(squad[i]);
            CHECK(w.get_object(row.actor, "Weapon") == equipped[i]);
            auto* mesh = apt::property(equipped[i], "Mesh").object();
            CHECK(mesh && w.skeletal_attachment(mesh).parent == row.component);
        }
        for (size_t i = 0; i < count; ++i) {
            const size_t j = Cast::kPlayerWeapon + 1 + i;
            const int mesh = cast.draw_mesh(j);
            CHECK(mesh >= int(cast.npc_mesh_count()) && size_t(mesh) < cast.npcs.size());
            if (mesh < 0 || size_t(mesh) >= cast.npcs.size()) continue;
            CHECK(cast.npcs[mesh].vertices.size() <= capacities[j]);
            for (size_t k = 0; k < cast.npcs[mesh].vertices.size(); ++k) {
                const auto& v = attachments[j][k];
                CHECK(finite_vertex(v));
                CHECK(std::hypot(v.x - anchor.x, v.y - anchor.y, v.z - anchor.z) < 500.f);
            }
        }
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
        CHECK_EQ(cast.last_npc_upload_vertices(), 0u);
        // Change just the weapon destinations, keeping the previous GPU
        // bank untouched. The second slot must hold the same bytes, from the
        // CPU copy with the split layout.
        auto copies = attachments;
        for (size_t j = Cast::kPlayerWeapon + 1; j < Cast::kFirstProp; ++j) {
            std::fill(copies[j].begin(), copies[j].end(), AliceDrawVertex{});
            outputs[j] = copies[j].data();
        }
        auto next_bank = bank;
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &next_bank));
        CHECK_EQ(cast.last_npc_skin_vertices(), lines ? cast.last_npc_upload_vertices() : 0u);
        CHECK(cast.last_npc_upload_vertices() > 0);
        for (size_t j = Cast::kPlayerWeapon + 1; j < Cast::kFirstProp; ++j) {
            const int mesh = cast.draw_mesh(j);
            if (mesh >= 0)
                CHECK(!std::memcmp(outputs[j], attachments[j].data(),
                                   cast.npcs[mesh].vertices.size() * sizeof(AliceDrawVertex)));
            outputs[j] = attachments[j].data();
        }
        Object* gun_mesh = nullptr;
        for (auto index : squad) {
            auto* weapon = w.get_object(cast.live_npc(index).actor, "Weapon");
            auto* held = apt::property(weapon, "Mesh").object();
            if (held && !w.get_bool(held, "HiddenGame") &&
                w.skeletal_attachment(held).parent == cast.live_npc(index).component) {
                gun_mesh = held;
                break;
            }
        }
        CHECK(gun_mesh != nullptr);
        if (gun_mesh) {
            w.set_bool(gun_mesh, "HiddenGame", true);
            CHECK(session.capture_characters(why));
            CHECK_EQ(rendered() + 1, count);
            CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
            w.set_bool(gun_mesh, "HiddenGame", false);
            for (size_t j = 0; j < frames && rendered() < count; ++j) {
                CHECK(session.capture_characters(why));
                CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
            }
            CHECK_EQ(rendered(), count);
            // The gun of one officer turns red for half a second. The renderer gets the value of that gun,
            // on each frame, and 0 for all the others. It fades with the cube of the time gone (0120c770).
            auto* red_gun = gun_mesh->outer;
            auto* owner = w.get_object(red_gun, "Owner");
            const auto reds = [&] {
                CHECK(session.capture_characters(why));
                std::vector<float> values;
                for (size_t j = 0; j < Cast::kMaxDraws; ++j)
                    if (cast.draw_red(j) != 0.f) {
                        CHECK(j > Cast::kPlayerWeapon && j < Cast::kFirstProp && cast.draw_mesh(j) >= 0);
                        values.push_back(cast.draw_red(j));
                    }
                return values;
            };
            CHECK(reds().empty());
            CHECK(w.event_parms(owner, "WeaponLOINotifyON", [&](Function* fn, uint8_t* args) {
                const float time = .5f;
                std::memcpy(args + apt::find_property(fn, "EffectDisplayTime")->offset, &time, sizeof time);
            }));
            CHECK(reds() == std::vector<float>{1.f});
            me_tick_weapon(w, red_gun, .25f);
            CHECK(reds() == std::vector<float>{.875f});
            me_tick_weapon(w, red_gun, .25f);
            CHECK(reds().empty());
            CHECK(w.event_parms(owner, "WeaponLOINotifyON", [&](Function* fn, uint8_t* args) {
                const float time = 400.f;  // the state of the bot takes it away again
                std::memcpy(args + apt::find_property(fn, "EffectDisplayTime")->offset, &time, sizeof time);
            }));
            CHECK_EQ(reds().size(), 1u);
            CHECK(w.event(owner, "WeaponLOINotifyOFF"));
            CHECK(reds().empty());
        }
    }

    PlayerCameraPOV pov;
    const bool have_view = w.local_player() && w.local_player()->camera_pov(&pov);
    CHECK(have_view);
    if (!squad.empty() && have_view) {
        const auto forward = quat_rotate(quat_from_rot(pov.rotation), {1, 0, 0});
        const auto i = squad.front();
        auto* actor = cast.live_npc(i).actor;
        w.set_vec(actor, "Location", {pov.location.x - forward.x * 2000, pov.location.y - forward.y * 2000,
                                       pov.location.z - forward.z * 2000});
        w.set_float(actor, "LastRenderTime", -1.f);
        const auto before = cast.npc_skin_serial(i);
        CHECK(session.capture_characters(why));
        CHECK(!cast.live_npc(i).visible);
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
        CHECK_EQ(before, cast.npc_skin_serial(i));
        CHECK_EQ(w.get_float(actor, "LastRenderTime"), -1.f);

        // A cop can be in front of Faith but fully outside the picture.
        // On re-entry just the near shoulder fits. Never reuse vertices
        // from the old spot while the pose is waiting for its turn.
        const auto right = quat_rotate(quat_from_rot(pov.rotation), {0, 1, 0});
        const float side = 1000.f * std::tan(pov.fov * 3.14159265f / 360.f);
        auto at = [&](float offset) -> Vec3 {
            return {pov.location.x + forward.x * 1000.f + right.x * offset,
                    pov.location.y + forward.y * 1000.f + right.y * offset,
                    pov.location.z + forward.z * 1000.f + right.z * offset};
        };
        w.set_vec(actor, "Location", at(side + 1600.f));
        CHECK(session.capture_characters(why));
        CHECK(!cast.live_npc(i).visible);
        CHECK_EQ(w.get_float(actor, "LastRenderTime"), -1.f);
        w.set_vec(actor, "Location", at(side + 12.f));
        for (size_t n = 0; n < cast.live_npc_count(); ++n) {
            CHECK(session.capture_characters(why));
            CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
            if (cast.live_npc(i).visible) break;
        }
        CHECK(cast.live_npc(i).visible);
        CHECK(cast.npc_skin_serial(i) != before);
        CHECK_NEAR(w.get_float(actor, "LastRenderTime"), w.time(), 1.e-4);
    }
    for (size_t j = 0; j < squad.size(); ++j) w.set_vec(cast.live_npc(squad[j]).actor, "Location", saved[j]);

    // Restore the original streaming state before testing the real handoff.
    CHECK(stream.release_request("Edge_Pt2"));
    stream.tick(0);
    CHECK(!stream.level_loaded("Edge_Pt2"));
    auto* hud_before = session.hud();
    CHECK(pawn && w.is_live(pawn));
    CHECK(hud_before != nullptr);

    auto* intro = sp01::checkpoint(w, "After_Intro");
    CHECK(intro != nullptr);
    if (!intro) return;
    const auto z1 = sp01::restore_levels(w, intro);
    CHECK(w.kismet()->send_remote(names().make("IntroCS_Finished"), pawn));
    CHECK(tick_until_sp01_levels(session, z1));

    auto* wi = w.world_info();
    Object* trigger = nullptr;
    for (auto* obj : w.actors())
        if (obj && wi && obj->package == wi->package && obj->export_index + 1 == 2000) trigger = obj;
    CHECK(trigger != nullptr);
    if (!trigger) return;
    w.kismet()->notify_touch(trigger, pawn, true);
    auto* prologue = sp01::checkpoint(w, "News_Chopper");
    CHECK(prologue != nullptr);
    if (!prologue) return;
    const auto z2 = sp01::restore_levels(w, prologue);
    CHECK(tick_until_sp01_levels(session, z2));
    CHECK(session.pending_zone_swap());

    SceneData pt2_scene;
    CHECK(load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &pt2_scene, &why));
    SceneBindingPlan pt2_plan(pt2_scene.bindings);
    CHECK_EQ(pt2_plan.placed_actors(), 80u);
    CHECK(session.commit_zone_swap(Sp01RenderZone::Zone2, pt2_plan, why));
    if (!why.empty()) return;
    CHECK(session.active_zone() == Sp01RenderZone::Zone2);
    CHECK(!session.pending_zone_swap());
    CHECK(session.telemetry().zone_mover_bindings >= pt2_scene.bindings.size());
    CHECK_EQ(session.telemetry().zone_resolved_movers, session.telemetry().zone_mover_bindings);

    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio != nullptr);
    if (audio) {
        CHECK(audio->ready());
        audio->flush_output();
        CHECK(audio->error().empty());
        CHECK_EQ(audio->stats().errors, 0);
    }
    CHECK(pawn && w.is_live(pawn));
    CHECK(session.hud() == hud_before);
    CHECK(session.story().streaming != nullptr);
    probe_sp01_ai_brushes(session.story().scene, pawn, near_actor);

    CHECK(session.capture_characters(why));
    CHECK(cast.live_npc_count() >= 2);
    std::printf("    zone swap Pt1->Pt2 movers=%u/%u audio_errors=%u npc_rows=%u\n",
                unsigned(session.telemetry().zone_resolved_movers),
                unsigned(session.telemetry().zone_mover_bindings),
                audio ? unsigned(audio->stats().errors) : 0u,
                unsigned(cast.live_npc_count()));
}

namespace {

// PlayFootStepSound casts a box and then a ray, with script between them. What
// the script changes on another actor in that moment must be seen by the ray.
void check_change_between_traces(World& w, Object* player) {
    const bool scan_slow = actor_scan_slow;
    ActorLineTrace step{player, ActorTraceTargets::Projectile};
    step.flags = retail_script_trace_flags(true, true, 1, false);
    step.complex = true;
    unsigned volumes = 0, triggers = 0;
    const auto actors = w.actors();
    for (Object* actor : actors) {
        if (!actor || !actor->props || !w.is_live(actor) || w.get_bool(actor, "bWorldGeometry") ||
            !w.get_bool(actor, "bCollideActors")) continue;
        const std::string cls = names().str(actor->cls->name);
        const bool volume = cls == "TdTriggerVolume" || cls == "TriggerVolume";
        if (volume ? volumes >= 4 || w.get_bool(actor, "bProjTarget") || w.get_bool(actor, "bBlockActors")
                   : cls != "Trigger" || triggers >= 4) continue;
        const ActorShape shape = actor_shape(w, actor);
        if (!shape.valid()) continue;
        const Vec3 end = shape.location, start{end.x, end.y, end.z + shape.half_extent.z + 20.f};
        // Both answers after the box has filled every list.
        const auto change = [&](auto&& edit) {
            CollisionHit box, quick, whole;
            actor_trace(w, player, start, end, {5, 5, 5}, false, &box, &step);
            edit();
            actor_scan_slow = false;
            const bool some = actor_trace(w, player, start, end, {}, false, &quick, &step);
            actor_scan_slow = true;
            const bool all = actor_trace(w, player, start, end, {}, false, &whole, &step);
            actor_scan_slow = scan_slow;
            CHECK_EQ(some, all);
            CHECK(quick.actor == whole.actor && quick.time == whole.time && quick.component == whole.component);
            return some && quick.actor == actor;
        };
        // As a script stores: with the report that the list of the projectile targets needs (perf-particle-target-list.md).
        const auto store = [&](const char* flag, bool on) {
            CHECK(w.prop_of(actor, flag) != nullptr);
            w.set_bool(actor, flag, on);
        };
        const bool target = w.get_bool(actor, "bProjTarget"), blocks = w.get_bool(actor, "bBlockActors");
        // The brush of a trigger volume may refuse rays.
        auto* component = w.get_object(actor, "CollisionComponent");
        const bool rays = w.get_bool(component, "BlockZeroExtent"), solid = w.get_bool(component, "CollideActors");
        w.set_bool(component, "BlockZeroExtent", true);
        w.set_bool(component, "CollideActors", true);
        const auto restore = [&] {
            store("bProjTarget", target);
            store("bBlockActors", blocks);
            w.set_bool(component, "BlockZeroExtent", rays);
            w.set_bool(component, "CollideActors", solid);
        };
        if (!change([&] { store("bProjTarget", true); })) {  // something else is in the way
            restore();
            continue;
        }
        ++(volume ? volumes : triggers);
        CHECK(!change([&] { store("bProjTarget", false); store("bBlockActors", false); }));
        change([&] { store("bBlockActors", true); });
        CHECK(!change([&] { store("bBlockActors", false); }));
        CHECK(change([&] { store("bProjTarget", true); }));
        CHECK(!change([&] { w.set_bool(actor, "bCollideActors", false); }));
        CHECK(change([&] { w.set_bool(actor, "bCollideActors", true); }));
        // The component that the class gives him, taken away and given back.
        change([&] { w.set_object(actor, "CollisionComponent", nullptr); });
        CHECK(change([&] { w.set_object(actor, "CollisionComponent", component); }));
        const Vec3 at = w.get_vec(actor, "Location");
        CHECK(!change([&] { w.set_vec(actor, "Location", {at.x + 4.f * shape.half_extent.x + 4000.f, at.y, at.z}); }) ||
              volume);  // a volume does not move in play
        CHECK(change([&] { w.set_vec(actor, "Location", at); }));
        if (!volume) {
            const float radius = w.get_float(component, "CollisionRadius");
            change([&] { w.set_float(component, "CollisionRadius", 0.f); });
            CHECK(change([&] { w.set_float(component, "CollisionRadius", radius); }));
        }
        restore();
    }
    CHECK(volumes > 0);
    CHECK(triggers > 0);
    std::printf("    changed between two traces volumes=%u triggers=%u\n", volumes, triggers);
}

void check_patrol_trace(World& w, Object* player, Object* target, int item, const char* expected) {
    auto* mesh = w.get_object(target, "Mesh3p");
    const auto bodies = apt::property(w.get_object(mesh, "PhysicsAsset"), "BodySetup");
    auto* setup = bodies.element(item).object();
    const Name bone = names().make(expected);
    CHECK(setup && w.get_name(setup, "BoneName") == bone);
    auto* tree = animtree_runtime(w, mesh);
    int index;
    if (!tree || !tree->find_bone_index(bone, &index)) throw std::runtime_error(expected);
    // Check every matrix byte in reverse order, including shared parents.
    AnimTreeRuntime::BoneMatrices full, sparse;
    if (!tree->bone_matrices(full)) throw std::runtime_error("missing full pose");
    std::vector<Mat4> expected_pose(full.pose->size());
    for (size_t i = 0; i < expected_pose.size(); ++i)
        CHECK(full.get(int(i), expected_pose[i]));
    if (!tree->bone_matrices(sparse, true)) throw std::runtime_error("missing trace pose");
    CHECK(sparse.skeleton != nullptr);
    for (size_t i = expected_pose.size(); i-- > 0;) {
        Mat4 actual;
        CHECK(sparse.get(int(i), actual));
        CHECK(!std::memcmp(actual.m, expected_pose[i].m, sizeof actual.m));
    }
    const auto geom = apt::property(setup, "AggGeom");
    const auto elem = geom.field(item == 3 ? "SphylElems" : "BoxElems").element(0);
    const auto origin = elem.field("TM").field("WPlane").as<Vec3>(PropKind::Struct);
    const auto center = mat4_point(tree->bone_matrix(index), origin);
    const Vec3 start{center.x + 45, center.y, center.z};
    ActorLineTrace ray{player, ActorTraceTargets::Projectile};
    ray.flags = retail_script_trace_flags(true, true, 0, false);
    CollisionHit hit;
    auto cast = [&] { return actor_trace(w, player, start, center, {}, false, &hit, &ray); };
    // A body tied to another bone is hit where the loop over every body hits it.
    const Name moved_to = w.get_name(bodies.element(item == 3 ? 1 : 3).object(), "BoneName");
    CHECK(tree->find_bone_index(moved_to, &index));
    w.set_name(setup, "BoneName", moved_to);
    const auto there = mat4_point(tree->bone_matrix(index), origin);
    for (const Vec3 way : {Vec3{45, 0, 0}, {-45, 0, 0}, {0, 45, 0}, {0, -45, 0}, {0, 0, 45}, {0, 0, -45}}) {
        CollisionHit whole, some;
        const Vec3 from{there.x + way.x, there.y + way.y, there.z + way.z};
        const bool bodies_slow = skel_bodies_slow, ball_slow = skel_ball_slow;
        skel_bodies_slow = skel_ball_slow = true;
        const bool hit_whole = actor_trace(w, player, from, there, {}, false, &whole, &ray);
        skel_bodies_slow = bodies_slow;
        skel_ball_slow = ball_slow;
        CHECK_EQ(actor_trace(w, player, from, there, {}, false, &some, &ray), hit_whole);
        CHECK(some.actor == whole.actor && some.item == whole.item && some.time == whole.time);
    }
    w.set_name(setup, "BoneName", bone);
    CHECK(cast() && hit.actor == target && hit.component == mesh && hit.bone_name == bone);
    CHECK_EQ(hit.item, item);
    CHECK(hit.time > 0 && hit.time < 1 && hit.normal.x > 0);
    CHECK(hit.producer_phys_material && hit.producer_phys_material == w.get_object(setup, "PhysMaterial"));
    const auto hits = actor_trace_hits(w, player, start, center, {}, false, &ray);
    CHECK_EQ(std::count_if(hits.begin(), hits.end(), [target](const auto& h) { return h.actor == target; }), 1);

    // Check native Trace publication with and without a material override.
    auto publish = [&](Object* physical) {
        CHECK(w.event_parms(player, "Trace", [&](Function* fn, uint8_t* p) {
            auto field = [&](const char* key) { return p + fn->find_prop(names().make(key))->offset; };
            std::memcpy(field("TraceStart"), &start, sizeof start);
            std::memcpy(field("TraceEnd"), &center, sizeof center);
            bool_set(fn->find_prop(names().make("bTraceActors")), field("bTraceActors"), true);
        }, [&](Function* fn, const uint8_t* p) {
            auto parm = [&](const char* key) {
                auto* prop = fn->find_prop(names().make(key));
                return apt::Value{prop, prop ? p + prop->offset : nullptr};
            };
            const auto info = parm("HitInfo");
            CHECK(parm("ReturnValue").object() == target);
            CHECK(info.field("HitComponent").object() == mesh);
            CHECK(info.field("PhysMaterial").object() == physical);
            CHECK(info.field("BoneName").as<Name>(PropKind::Name) == bone);
            CHECK_EQ(info.field("Item").as<int>(PropKind::Int), item);
            CHECK_EQ(info.field("LevelIndex").as<int>(PropKind::Int), -1);
            const auto location = parm("HitLocation").as<Vec3>(PropKind::Struct);
            const auto normal = parm("HitNormal").as<Vec3>(PropKind::Struct);
            CHECK_NEAR(location.x, hit.location.x, .001f);
            CHECK_NEAR(normal.x, hit.normal.x, .0001f);
        }, true));
    };
    publish(hit.producer_phys_material);
    auto* alternate = w.get_object(bodies.element(item == 3 ? 1 : 3).object(), "PhysMaterial");
    auto* original = w.get_object(mesh, "PhysMaterialOverride");
    w.set_object(mesh, "PhysMaterialOverride", alternate);
    publish(alternate);
    w.set_object(mesh, "PhysMaterialOverride", original);

    ray.complex = true;
    ray.flags = retail_script_trace_flags(true, true, 1, false);
    CHECK(cast() && hit.item == item);
    auto* asset = w.get_object(mesh, "PhysicsAsset");
    w.set_object(mesh, "PhysicsAsset", nullptr);
    CHECK(!cast() || hit.component != mesh);
    w.set_object(mesh, "PhysicsAsset", asset);
    w.set_bool(mesh, "BlockZeroExtent", false);
    CHECK(!cast() || hit.component != mesh);
    w.set_bool(mesh, "BlockZeroExtent", true);
    w.set_bool(setup, "bBlockZeroExtent", false);
    CHECK(!cast() || hit.item != item);
    w.set_bool(setup, "bBlockZeroExtent", true);
    w.set_name(setup, "BoneName", {});
    CHECK(!cast() || hit.item != item);
    w.set_name(setup, "BoneName", bone);
    const auto scale = w.get_vec(mesh, "Scale3D");
    w.set_vec(mesh, "Scale3D", {1, 2, 1});
    CHECK(!cast() || hit.component != mesh);
    w.set_vec(mesh, "Scale3D", scale);
    CHECK(cast() && hit.item == item);

    const auto p = w.get_vec(target, "Location");
    const Vec3 approach{p.x + 100, p.y, p.z};
    // A box of Faith meets his second cylinder first, 45 wide instead of 30. Without its flag, the one he moves with.
    auto* wide = w.get_object(target, "ActorCylinderComponent");
    CHECK(wide && w.get_bool(wide, "BlockNonZeroExtent"));
    CHECK(actor_trace(w, player, approach, p, {3,3,3}, false, &hit, &ray));
    CHECK(hit.actor == target && hit.component == wide);
    const float outer = hit.location.x;
    w.set_bool(wide, "BlockNonZeroExtent", false);
    CHECK(actor_trace(w, player, approach, p, {3,3,3}, false, &hit, &ray));
    CHECK(hit.actor == target && hit.component == w.get_object(target, "CollisionComponent"));
    CHECK_NEAR(outer - hit.location.x, 15.f, .001f);
    w.set_bool(wide, "BlockNonZeroExtent", true);
    CHECK(hit.bone_name.none());
    ray.source = target;
    CHECK(!actor_trace(w, target, start, center, {}, false, &hit, &ray) || hit.actor != target);
    auto* owner = w.get_object(target, "Owner");
    w.set_object(target, "Owner", player);
    ray.source = player;
    CHECK(!cast() || hit.actor != target);
    w.set_object(target, "Owner", owner);
}

void patrol_weapon_run(const char* data, const char* stage, int hz, int item, const char* bone,
                       float z, float y, bool empty) {
    Sp01VitaSession game;
    Sp01VitaOptions opt;
    opt.root = data;
    opt.stage = stage;
    opt.language = "FRA";
    std::string why;
    SceneData zone;
    if (!game.boot(opt, why) || !game.start(why) || !game.advance_to_playable_start(why) ||
        !game.resume_checkpoint("Rooftop_Action", why) ||
        !load_scene_file(game.zone_scene_path(Sp01RenderZone::Zone2), &zone, &why) ||
        !game.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(zone.bindings), why))
        throw std::runtime_error(why);
    auto& w = game.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto* player = w.get_object(pc, "Pawn");
    PlayerCameraPOV view;
    if (!game.player_view(view, why) || !game.load_characters(why)) throw std::runtime_error(why);
    Object* factory = nullptr;
    for (auto* o : w.linker().objects())
        if (o && o->export_index + 1 == 8162 && o->package && o->package->name() == "Edge_Pt2_Spt")
            factory = o;
    CHECK(factory && w.kismet()->activate_input(factory, 0));
    PadSample pad{};
    pad.dt = 1.f / hz;
    auto step = [&] {
        if (!game.tick_pad(pad) || !game.player_view(view, why) || !game.capture_characters(why))
            throw std::runtime_error(why);
    };
    for (int i = 0; i < hz; ++i) step();
    auto hp = [](Object* o) { return apt::property(o, "Health").as<int>(PropKind::Int); };
    Object *first = nullptr, *second = nullptr;
    for (const auto& pair : w.kismet()->spawned()) {
        auto* o = pair.pawn;
        if (hp(o) <= 0 || !w.get_object(o, "Weapon")) continue;
        if (!first) first = o;
        else { second = o; break; }
    }
    if (!first || !second) throw std::runtime_error("missing armed patrol pair");
    // The local pawn's Mesh is first person. Its independently collidable
    // Mesh3p includes Head, unlike the patrol skeleton.
    auto* third = w.get_object(player, "Mesh3p");
    CHECK(third && third != w.get_object(player, "Mesh"));
    auto* tree = animtree_runtime(w, third);
    Vec3 head{};
    const Name head_name = names().make("Head");
    if (!tree || !tree->bone_transform(head_name, 0, &head, nullptr))
        throw std::runtime_error("missing player head pose");
    ActorLineTrace shot{first, ActorTraceTargets::Projectile, false, false, true, 0x228bf};
    CollisionHit contact;
    CHECK(actor_trace(w, first, {head.x-60, head.y, head.z}, {head.x+60, head.y, head.z},
                      {}, false, &contact, &shot));
    CHECK(contact.actor == player && contact.component == third && contact.bone_name == head_name);
    CHECK_EQ(contact.item, 16);

    auto place = [&](Object* o, float distance, float dy, float dz) {
        const auto yaw = w.get_rot(pc, "Rotation").yaw;
        const auto pos = w.get_vec(player, "Location");
        const auto& math = UeMath::get();
        w.set_vec(o, "Location", {pos.x + distance*math.cos_u(yaw), pos.y + distance*math.sin_u(yaw) + dy,
                                   pos.z + dz});
        w.set_rot(o, "Rotation", w.get_rot(player, "Rotation"));
        w.set_float(o, "LastRenderTime", w.time());
    };
    place(first, 115, 0, 0);
    CHECK(w.event(pc, "MaintainEnemyList"));
    int duration = (empty ? 4 : 2) * hz;
    const auto* pickup = w.linker().find_class("TdGame.TdPickup");
    Object *cop_drop = nullptr, *player_drop = nullptr;
    bool armed = false, cooldown = false, available = false;
    std::vector<int> health{hp(second)};
    for (int i = 0; i < 12*hz; ++i) {
        const int u = i - 3*hz;
        if (u >= -2 && u < duration) place(second, 400, y, z);
        if (u == 0) check_patrol_trace(w, player, second, item, bone);
        if (u == 1 && item == 1) check_change_between_traces(w, player);
        pad.buttons = i < hz/10 || u == duration ? MeTriangle :
                      u >= 0 && u < duration && u % (hz/2) < 3 ? MeSquare : 0;
        step();
        // One shot each half second. The bullets scatter: two more at most.
        if (!empty && u == duration - 1 && hp(second) > 0 && duration < 3*hz) duration += hz/2;
        armed |= w.get_object(player, "Weapon") != nullptr;
        if (hp(second) != health.back()) health.push_back(hp(second));
        if (!player_drop) {
            for (auto* o : w.actors()) {
                if (!w.is_live(o) || !o->is_a(pickup)) continue;
                const int rounds = apt::property(o, "AmmoCount").as<int>(PropKind::Int);
                if (rounds == 8) cop_drop = o;
                if (u >= duration && rounds == (empty ? 0 : 8 - 2*duration/hz)) player_drop = o;
            }
        }
        if (!player_drop || !w.is_live(player_drop)) continue;
        const auto* state = w.script_state(player_drop);
        if (!state || !state->state) continue;
        cooldown |= state->state->name == names().make("CoolDown");
        available |= state->state->name == names().make("Pickup");
    }
    const std::vector<int> expected = item == 3 ? std::vector<int>{100, 16, -68}
                                               : std::vector<int>{100, 58, 16, -26};
    CHECK(health == expected);
    CHECK(armed && hp(first) <= 0 && !w.get_object(player, "Weapon"));
    CHECK(cop_drop && player_drop && cop_drop != player_drop && w.is_live(cop_drop));
    if (empty) CHECK(cooldown && !w.is_live(player_drop));
    else if (player_drop) {
        CHECK(available && w.is_live(player_drop) && w.get_float(player_drop, "LifeSpan") > 980.f);
        // Exercise the real timeout without waiting out the 1000-second timer.
        w.set_float(player_drop, "LifeSpan", .25f);
        for (int i = 0; i < hz; ++i) step();
        CHECK(!w.is_live(player_drop) && w.is_live(cop_drop));
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    CHECK(take_native_export_errors().empty());
}

}  // namespace

TEST(me_sp01_vita_factory_npcs_skin_and_pt2_zone_swap) { factory_npcs(SkinLayout::Lines); }
TEST(me_sp01_vita_factory_npcs_skin_from_the_split_layout) { factory_npcs(SkinLayout::Split); }

TEST(me_sp01_patrol_disarm_fire_and_drop) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("SP01 data and stage must be paired");
    for (int hz : {30, 60}) {
        patrol_weapon_run(data, stage, hz, 1, "Spine1", 35, 0, true);
        patrol_weapon_run(data, stage, hz, 3, "Neck", 0, 0, false);
        patrol_weapon_run(data, stage, hz, 13, "RightUpLeg", 90, 10, false);
    }
}

namespace {

// Flight, restored at a checkpoint with its zone committed.
void take_zone_swap(Sp01VitaSession& session, const std::string& point) {
    if (!session.pending_zone_swap()) return;
    const int zone = session.target_zone_index();
    std::vector<SceneBinding> bindings;
    std::string why;
    if (!load_scene_bindings(session.zone_scene_path(zone), &bindings, &why) ||
        !session.commit_zone_swap(zone, SceneBindingPlan(bindings), why))
        throw std::runtime_error(point + ": " + why);
}

void flight_at(Sp01VitaSession& session, const char* data, const char* stage, const std::string& point) {
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint(point, why))
        throw std::runtime_error(point + ": " + why);
    take_zone_swap(session, point);
}

// Replay the same camera from the ordinary loose sidecars. Verify the final
// draw list after offset remapping and the exact GPU-visible index slices.
// The draw distances come from their own file, under the same conditions as in the game (docs/engine/rule-scenery-has-a-draw-distance.md).
void check_display_draws(const HostDisplay& display, const char* root) {
    const std::string pack = std::getenv("ME_LEVEL_PACK");  // open() asked for it
    vita::DrawReaches reaches;
    if (!vita::draw_distance || !reaches.read(pack.substr(0, pack.rfind('.')) + ".reach") ||
        reaches.sources.empty() || reaches.sources != display.resident.directory().sources) reaches = {};
    amr::CacheHash expected, observed;
    const auto& d = display.resident;
    size_t cursor = 0, budget = SceneLodStream::kFrameBytes;
    for (auto* chunk : d.visible()) {
        const auto& l = d.directory().levels[chunk->level];
        const std::string file = std::string(root) + "/" + l.name + ".vsc";
        SceneData scene;
        SceneLods lod;
        std::string why;
        if (!load_scene_file(file, &scene, &why) ||
            !load_scene_lods(file + ".vsl", file, scene, &lod, &why)) throw std::runtime_error(why);
        std::vector<float> centers;
        for (auto& draw : scene.draws) {
            double x = 0, y = 0, z = 0;
            for (size_t j = 0; j < draw.vertex_count; ++j) {
                const auto& v = scene.vertices[draw.first_vertex + j];
                x += v.x;
                y += v.y;
                z += v.z;
            }
            for (double value : {x,y,z}) centers.push_back(float(value/draw.vertex_count));
        }
        SceneLodStream reference;
        std::vector<uint16_t> indices(scene.indices.size());
        CHECK(reference.reset(lod, scene.draws, &centers, display.options, indices.data(), 2*indices.size()));
        if (const auto far = reaches.levels.find(l.name); far != reaches.levels.end()) CHECK(reference.set_reaches(far->second));
        reference.select(display.camera, 960, 960.f/544, 1.45f);
        budget -= std::min(budget, reference.upload(budget).bytes);
        CHECK(reference.selection() == chunk->stream.selection());
        CHECK(reference.centers() == chunk->stream.centers());
        SceneData mapped;
        if (!batch_irradiance_scene(std::move(scene), &mapped, &why, true)) throw std::runtime_error(why);
        const auto* vertex = d.pools().address(levels::Vertex, chunk->vertices);
        const auto* gpu = d.pools().address(levels::Index, chunk->indices);
        for (auto draw : reference.draws()) {
            auto actual = display.draws().at(cursor++);
            CHECK_EQ(actual.index_count, draw.index_count);
            const auto base = actual.first_vertex - chunk->vertices.start/sizeof(SceneVertex);
            for (unsigned j = 0; j < draw.index_count; ++j) {
                const auto at = draw.first_index+j;
                const auto& ref = mapped.vertices[draw.first_vertex+indices.at(at)];
                uint16_t index;
                std::memcpy(&index, gpu+2*at, sizeof index);
                if (base+index >= chunk->vertices.bytes/sizeof ref ||
                    std::memcmp(&ref, vertex+(base+index)*sizeof ref, sizeof ref))
                    throw std::runtime_error("submitted corner mismatch " + file);
                expected.update(&ref, sizeof ref);
                observed.update(vertex+(base+index)*sizeof ref, sizeof ref);
            }
            draw.first_index += chunk->indices.start/2;
            // Welding changes only the physical vertex addresses and counts.
            actual.first_vertex = draw.first_vertex;
            actual.vertex_count = draw.vertex_count;
            actual.flags &= ~kSceneDarkBehind;  // found when the level is read, not in the file (test_me_beam.cpp)
            if (draw.binding_index >= 0) draw.binding_index += chunk->binding;
            if (draw.material_index >= 0) draw.material_index += chunk->material;
            if (draw.lightmap_index >= 0) draw.lightmap_index += chunk->light;
            CHECK(!std::memcmp(&actual, &draw, sizeof draw));
            expected.update(&draw, sizeof draw);
            observed.update(&actual, sizeof actual);
        }
    }
    CHECK(cursor == display.draws().size());
    CHECK(expected.digest() == observed.digest());
    std::printf("    display_hash %zu %016llx\n", cursor, (unsigned long long)observed.digest());
}

void idle_tick(Sp01VitaSession& session, int tick) {
    PadSample idle{};
    idle.dt = 1.f / 30;
    if (session.tick_pad(idle)) return;
    PlayerCameraPOV view;
    std::string why;
    session.player_view(view, why);
    throw std::runtime_error("game stopped at tick " + std::to_string(tick) + ": " + why);
}

void check_no_script_gap(World& w) {
    for (const auto& e : w.event_errors()) std::printf("    event %s\n", e.first.c_str());
    for (const auto& n : w.vm().missing_natives()) std::printf("    missing %s\n", n.c_str());
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

}  // namespace

// A SWAT bot at After_Office throws a grenade on its own while the player
// stands still. ThrowGrenade is latent: the bot must turn, wait for its
// animation, release the grenade and go back to the fight. The game must
// then live through the explosion and its fading light.
TEST(me_flight_bot_throws_a_grenade_and_the_game_goes_on) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "After_Office");
    auto& w = session.story().scene.world;
    int entered = -1, left = -1, thrown = -1;
    bool lit = false;
    Object* thrower = nullptr;
    Object* light = nullptr;
    Vec3 hand{}, blast{};
    float life = -1;
    for (int tick = 0; tick < 60 * 30 && (left < 0 || tick < left + 15 * 30); ++tick) {
        idle_tick(session, tick);
        auto throwing = [&](Object* bot) {
            const auto* state = w.script_state(bot);
            return state && state->node && state->latent_id == 3056;
        };
        for (auto* actor : w.actors()) {
            if (!w.is_live(actor)) continue;
            if (!thrower && apt::is_a(actor, "TdAIController") && throwing(actor)) { thrower = actor; entered = tick; }
            if (!apt::is_a(actor, "TdProj_Grenade")) continue;
            if (thrown < 0) {
                thrown = tick;
                hand = w.get_vec(actor, "Location");
                // Its light is for somebody near who does not look at it, so she stands where it falls.
                auto* her = w.local_player()->controller();
                w.set_bool(her, "bGodMode", true);
                if (auto* player = w.get_object(her, "Pawn")) w.set_vec(player, "Location", {3560, 1130, 12812});
            }
            if (w.get_byte(actor, "Physics") == 10) blast = w.get_vec(actor, "Location");
            else if (life < 0) life = w.get_float(actor, "LifeSpan");
            if (auto* flash = w.get_object(actor, "DynamicLightFlashLight")) light = flash;
            lit |= light && w.get_bool(light, "bEnabled") && w.get_float(light, "Brightness") > 0.f;
        }
        if (thrower && left < 0 && !throwing(thrower)) left = tick;
    }
    std::printf("    grenade: wait from tick %d to %d, released at %d, flash=%d\n", entered, left, thrown, int(lit));
    const float far = std::hypot(blast.x - hand.x, blast.y - hand.y);
    std::printf("    from %.1f %.1f %.1f to %.1f %.1f %.1f, %.1f away\n", double(hand.x), double(hand.y), double(hand.z), double(blast.x),
                double(blast.y), double(blast.z), double(far));
    std::printf("    it goes off with %.3f s to live\n", double(life));
    CHECK(far > 150.f);  // it goes off away from the hand
    CHECK(std::fabs(life - 9.2333f) < .001f);  // both recordings of the PC have 9.23332 there
    CHECK(entered >= 0);
    CHECK(thrown > entered && left > thrown);
    CHECK(left - entered < 10 * 30);
    CHECK(lit);
    check_no_script_gap(w);
}

// A vehicle ticks after its pilot (TG_PostAsyncWork): on its first tick it already has a target and flies to it. It
// steered to the middle of the world for one tick, and its whole flight was another one.
TEST(me_flight_helicopter_ticks_after_its_pilot) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SoftLanding");
    auto& w = session.story().scene.world;
    Object* heli = nullptr;
    for (int tick = 0; tick < 300 && !heli; ++tick) {
        idle_tick(session, tick);
        for (auto* actor : w.actors())
            if (w.is_live(actor) && apt::is_a(actor, "TdVehicle_Helicopter")) heli = actor;
    }
    CHECK(heli);
    if (!heli) return;
    const auto at = w.get_vec(heli, "Location"), to = w.get_vec(heli, "WantedPosition"), push = w.get_vec(heli, "Acceleration");
    const Vec3 way{to.x - at.x, to.y - at.y, to.z - at.z};
    const auto size = [](Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); };
    std::printf("    first push %.3f %.3f %.3f, wanted place %.0f units away\n", double(push.x), double(push.y), double(push.z), double(size(way)));
    CHECK(size(push) > 1.f);
    CHECK((push.x * way.x + push.y * way.y + push.z * way.z) / (size(push) * size(way)) > .999f);
}

// The clip of the roll moves her by her walk, as on the PC: she goes up a kerb of eight units in the middle of the roll,
// and has the speed of the clip in every tick of it. A person rolled here on the PC, at 62 pictures a second.
TEST(me_flight_a_roll_goes_over_a_kerb) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    for (int i = 0; i < 240; ++i) idle_tick(session, i);  // the opening lock of the checkpoint
    auto* pawn = w.get_object(pc, "Pawn");
    const Rot3 rot{0, 16895, 0};
    for (auto* who : {pawn, pc}) w.set_rot(who, "Rotation", rot);
    w.set_rot(pawn, "DesiredRotation", rot);
    pawn_set_slide_base(w, pawn, nullptr, {0, 0, 1});
    w.set_bool(pawn, "bJustTeleported", true);
    w.set_vec(pawn, "Location", {14803.44f, -3729.688f, 11741.743f});
    w.set_vec(pawn, "Acceleration", {});
    w.set_byte(pawn, "Physics", 2);
    w.event_parms(pawn, "SetMove", [](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = 2;
    });
    w.set_vec(pawn, "Velocity", {-51.896f, 771.956f, -1124.843f});
    w.set_float(pawn, "EnterFallingHeight", 12013.15f);
    int first = -1, after = -1;
    float slowest = 1e9f, kerb = 0;
    for (int i = 0; i < 120 && after < 0; ++i) {
        PadSample pad{};
        pad.dt = .01612914f;
        pad.ly = 0;
        pad.buttons = i >= 5 && i < 21 ? MeL2 : 0;
        if (!session.tick_pad(pad)) throw std::runtime_error("game stopped");
        const auto at = w.get_vec(pawn, "Location"), v = w.get_vec(pawn, "Velocity");
        if (w.get_byte(pawn, "MovementState") == 91) {
            if (first < 0) first = i;
            // The first tick of the roll stands still on the PC too.
            else slowest = std::min(slowest, std::hypot(v.x, v.y));
            kerb = std::max(kerb, at.z);
        } else if (first >= 0) {
            after = i;
            std::printf("    roll of %d ticks: slowest %.1f, up to %.2f, then %.1f %.1f with speed %.1f\n", after - first,
                        double(slowest), double(kerb), double(at.x), double(at.y), double(std::hypot(v.x, v.y)));
            CHECK_NEAR(at.x, 14779.f, 1.f);  // PC
            CHECK_NEAR(at.y, -3280.5f, 5.f);
            CHECK_NEAR(std::hypot(v.x, v.y), 232.7f, 17.f);  // one tick of the run after it adds 16
        }
    }
    CHECK_EQ(after - first, 78);
    CHECK(kerb > 11522.f);
    CHECK(slowest > 15.f);  // 22 on the PC, where she turns over; a wall gives 0
}

// The big jump of Flight, run up from the last vault as a player does: `run`
// ticks of 1/30 s, then the jump. Fall steps are those of the console.
struct BigJump {
    float from = 0, z = 0;
    int state = 0;
    bool dropped = false;  // crouch let go of the ledge and she did not take it again
};

static BigJump big_jump(const char* data, const char* stage, int run, bool push_stops_grab) {
    struct Console {
        explicit Console(bool stops) {
            me_fall_step = 1.f / 60;
            me_edge_push_stops_grab = stops;
        }
        ~Console() {
            me_fall_step = 0.f;
            me_edge_push_stops_grab = true;
        }
    } console(push_stops_grab);
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    const auto tick = [&](int count, uint32_t buttons, uint8_t ly) {
        for (int i = 0; i < count; ++i) {
            PadSample pad{};
            pad.dt = 1.f / 30;
            pad.buttons = buttons;
            pad.ly = ly;
            if (!session.tick_pad(pad)) throw std::runtime_error("game stopped");
        }
    };
    tick(240, 0, 128);  // the opening lock of the checkpoint
    auto* pawn = w.get_object(pc, "Pawn");
    const Rot3 rot{0, 31766, 0};
    w.set_rot(pawn, "Rotation", rot);
    w.set_rot(pawn, "DesiredRotation", rot);
    w.set_rot(pc, "Rotation", rot);
    pawn_set_slide_base(w, pawn, nullptr, {0, 0, 1});
    w.set_bool(pawn, "bJustTeleported", true);
    w.set_vec(pawn, "Location", {10777, 2204, 11296});
    w.set_vec(pawn, "Velocity", {-160, 15, 0});
    w.set_vec(pawn, "Acceleration", {});
    tick(run, 0, 0);
    tick(1, MeL1, 0);
    BigJump result;
    result.from = w.get_vec(pawn, "Location").x;
    tick(7, MeL1, 0);
    const auto state = [&] { return int(w.get_byte(pawn, "MovementState")); };
    for (int i = 0; i < 40 && state() != 3 && state() != 72 && w.get_byte(pawn, "Physics") != 1; ++i)
        tick(1, 0, 0);
    result.state = state();
    result.z = w.get_vec(pawn, "Location").z;
    if (result.state == 3) {
        tick(30, 0, 128);
        tick(2, MeL2, 128);
        for (int i = 0; i < 15 && state() == 3; ++i) tick(1, 0, 128);  // the hands open
        result.dropped = state() != 3;
        for (int i = 0; i < 15; ++i) {
            tick(1, 0, 128);
            if (state() == 3 || state() == 14) result.dropped = false;
        }
        if (w.get_vec(pawn, "Location").z > result.z - 100) result.dropped = false;
    }
    std::printf("    run %d ticks, take-off x %.0f, push %s: move %d at z %.1f, dropped %d\n", run, double(result.from),
                push_stops_grab ? "stops the grab" : "ignored", result.state, double(result.z), result.dropped);
    return result;
}

// The PC game at 60 Hz (tools/pc_oracle, --hz 60) hangs from the parapet at z
// 10532 for the take-offs between x 10060 and 10005, and falls to its death
// from x 9977 to 9928. Stepped at 30 Hz, it only hangs once in that range.
TEST(me_flight_big_jump_grabs_like_a_60hz_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    for (int run : {45, 47}) {  // the PC misses both at 30 Hz
        const auto jump = big_jump(data, stage, run, true);
        CHECK(jump.from > 9990 && jump.from < 10060);
        CHECK_EQ(jump.state, 3);
        CHECK_NEAR(jump.z, 10532.2f, .5f);
    }
    for (int run : {48, 50}) CHECK_EQ(big_jump(data, stage, run, true).state, 72);
}

// Bug 2 of docs/ME_ORIGINAL_BUGS.md, corrected on the console: the first of the
// take-offs that die above holds the parapet, its neighbours are unchanged. The
// last ones still die, by two other rules of the PC game: reach and ledge scan.
TEST(me_flight_big_jump_grabs_after_the_feet_clip_the_edge) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    for (int run : {47, 48}) {
        const auto jump = big_jump(data, stage, run, false);
        CHECK(jump.from > 9960 && jump.from < 10000);
        CHECK_EQ(jump.state, 3);
        CHECK_NEAR(jump.z, 10532.2f, .5f);
        CHECK(jump.dropped);
    }
    CHECK_EQ(big_jump(data, stage, 50, false).state, 72);
    const auto lands = big_jump(data, stage, 51, false);
    CHECK(lands.state != 3 && lands.state != 72);
    CHECK(lands.z > 10600);
}

// The hangs of Flight, and what a jump to a side or up does from each, as recorded in the PC game
// at 60 Hz with the same inputs (2720 and 13043.7: one of the two press counts). A row with `moves`
// false has no target: she climbs up instead.
enum class LedgePush { Left, Right, Up };
struct LedgeCase {
    const char* checkpoint;
    Vec3 hang;
    int yaw;
    LedgePush push;
    bool moves;
    Vec3 to{};        // where the hands arrive
    float floor = 0;  // where she stands after the pull-up from there
};

struct LedgeRun {
    bool hung = false, moved = false, arrived = false;
    Vec3 to{};
    float floor = 0;  // the height of the first tick on her feet after the pull-up
};

constexpr LedgeCase ledges[] = {
    {"after_intro_flight", {15544.5f, -5409.0f, 11844.2f}, 16384, LedgePush::Left, false},
    {"after_intro_flight", {15544.5f, -5409.0f, 11844.2f}, 16384, LedgePush::Right, false},
    {"Office_AfterCS", {4097.3f, 2009.3f, 13059.7f}, 16384, LedgePush::Left, false},
    {"Office_AfterCS", {4097.3f, 2009.3f, 13059.7f}, 16384, LedgePush::Right, false},
    {"Office_AfterCS", {4097.3f, 2009.3f, 13059.7f}, 16384, LedgePush::Up, false},
    {"Office_AfterCS", {4218.7f, 1535.0f, 13059.7f}, 49152, LedgePush::Left, false},
    {"Office_AfterCS", {4218.7f, 1535.0f, 13059.7f}, 49152, LedgePush::Right, false},
    {"After_Office", {3505.8f, 2065.3f, 13091.7f}, 16384, LedgePush::Left, true,
     {3729.0f, 2065.0f, 12980.2f}},
    {"After_Office", {3505.8f, 2065.3f, 13091.7f}, 16384, LedgePush::Right, true,
     {3310.9f, 2065.0f, 13043.7f}, 13229.45f},
    {"After_Office", {3505.8f, 2065.3f, 13091.7f}, 16384, LedgePush::Up, true,
     {3505.8f, 2073.0f, 13204.2f}, 13267.24f},
    {"After_Office", {3310.9f, 2065.0f, 13043.7f}, 32768, LedgePush::Left, false},
    {"After_Office", {3310.9f, 2065.0f, 13043.7f}, 32768, LedgePush::Right, false},
    {"After_Office", {2720.0f, 1763.0f, 13300.2f}, 49152, LedgePush::Left, false},
    {"After_Office", {2720.0f, 1763.0f, 13300.2f}, 49152, LedgePush::Right, false},
    {"Chase_SoftLanding", {7441.0f, 38042.4f, 3747.2f}, 0, LedgePush::Left, false},
    {"Chase_SoftLanding", {7441.0f, 38042.4f, 3747.2f}, 0, LedgePush::Right, false},
};

// Puts her at a place and plays the pad from there.
struct LedgeStage {
    Sp01VitaSession& session;
    World& w = session.story().scene.world;
    Object* pc = w.local_player()->controller();
    Object* pawn = w.get_object(pc, "Pawn");

    Vec3 place() { return w.get_vec(pawn, "Location"); }
    int state() { return int(w.get_byte(pawn, "MovementState")); }
    void tick(int count, uint32_t buttons = 0, uint8_t lx = 128, uint8_t ly = 128) {
        w.set_bool(pc, "bGodMode", true);  // the policemen of the checkpoint shoot well
        for (int i = 0; i < count; ++i) {
            PadSample pad{};
            pad.dt = 1.f / 30;
            pad.buttons = buttons;
            pad.lx = lx;
            pad.ly = ly;
            if (!session.tick_pad(pad)) throw std::runtime_error("game stopped");
        }
    }
    void put(Vec3 to, int yaw) {
        const Rot3 rot{0, yaw, 0};
        for (auto* actor : {pawn, pc}) w.set_rot(actor, "Rotation", rot);
        w.set_rot(pawn, "DesiredRotation", rot);
        pawn_set_slide_base(w, pawn, nullptr, {0, 0, 1});
        w.set_bool(pawn, "bJustTeleported", true);
        w.set_vec(pawn, "Location", to);
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Acceleration", {});
        w.set_float(pawn, "EnterFallingHeight", to.z);
        // The police of the checkpoint keep shooting. A death would respawn her in the middle of a case.
        if (auto* health = w.prop_of(pawn, "Health")) {
            const int32_t full = 100;
            std::memcpy(pawn->props + health->offset, &full, sizeof full);
        }
    }
    // A longer press would tuck her legs in the air.
    void let_go() {
        if (state() == 3) tick(1, MeL2), tick(5);
    }
};

// Hangs her at the ledge, then jumps with the stick held, as a player does. With two presses the
// second one comes while the first transfer is still under way.
LedgeRun ledge_run(Sp01VitaSession& session, const LedgeCase& at, Vec3 stand, int presses) {
    LedgeStage stage{session};
    const auto place = [&] { return stage.place(); };
    const auto state = [&] { return stage.state(); };
    const auto tick = [&](int count, uint32_t buttons = 0, uint8_t lx = 128, uint8_t ly = 128) {
        stage.tick(count, buttons, lx, ly);
    };
    const auto put = [&](Vec3 to) { stage.put(to, at.yaw); };
    LedgeRun run;
    stage.let_go();  // of the ledge of the case before
    for (int i = 0; i < 5 && (!i || state() != 1); ++i) put(stand), tick(60);
    put({at.hang.x, at.hang.y, at.hang.z + 20});
    tick(45);
    run.hung = state() == 3 && std::fabs(place().z - at.hang.z) < 1.f;
    if (!run.hung) return run;
    const uint8_t lx = at.push == LedgePush::Left ? 0 : at.push == LedgePush::Right ? 255 : 128;
    const uint8_t ly = at.push == LedgePush::Up ? 0 : 128;
    int last = 3;
    const auto watch = [&] {
        if (last == 31 && state() != 31 && !run.arrived) run.arrived = true, run.to = place();
        if (run.arrived && !run.floor && state() == 1) run.floor = place().z;
        run.moved |= state() == 31;
        last = state();
    };
    for (int i = 0; i < 60; ++i) {
        const bool jump = i < 3 || (presses == 2 && i >= 14 && i < 17);
        i < 30 ? tick(1, jump ? MeL1 : 0, lx, ly) : tick(1);
        watch();
    }
    for (int i = 0; i < 90 && run.moved && !run.floor; ++i) {
        i < 3 ? tick(1, MeL1, 128, 0) : tick(1);
        watch();
    }
    return run;
}

// Two walls of the vent have a beam inside, under the ledge: a volume at x 3505.8, solid BSP at
// x 4097.3. The search for a ledge starts in it. PC 41238 goes past to the ledge on top. At x 4097.3, with the stick held,
// it climbs over it: a plant box without a simple body stands on the ledge and stops no search.
TEST(me_flight_wall_beams_are_not_ledges) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage_dir = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage_dir) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    struct Case {
        const char* checkpoint;
        Vec3 from;
        bool climb;     // a jump at the wall, or a fall along it
        float z;        // the PC game's height at the end, hanging or on the floor
        float over_y = 0, over_z = 0;  // where the PC game puts her on her feet, if she goes over
    };
    constexpr Case cases[] = {
        {"After_Office", {3505.8f, 1900.f, 12813.15f}, true, 13091.7f},
        {"After_Office", {3505.8f, 1850.f, 12813.15f}, true, 13091.7f},
        {"After_Office", {3505.8f, 2065.3f, 13000.2f}, false, 12813.15f},
        {"After_Office", {3505.8f, 2065.3f, 13040.2f}, false, 12813.15f},
        {"Office_AfterCS", {4097.3f, 1900.f, 12893.45f}, true, 13245.15f, 2087.05f, 13243.f},
    };
    std::unique_ptr<Sp01VitaSession> session;
    std::string checkpoint;
    for (const auto& at : cases) {
        if (checkpoint != at.checkpoint) {
            session = std::make_unique<Sp01VitaSession>();
            flight_at(*session, data, stage_dir, checkpoint = at.checkpoint);
            for (int i = 0; i < 60; ++i) idle_tick(*session, i);
        }
        LedgeStage stage{*session};
        stage.let_go();
        stage.put(at.from, 16384);
        if (at.climb) stage.tick(25);
        bool hung = false, over = false;
        Vec3 stood{};
        for (int i = 0; i < 60 && !hung; ++i) {
            const bool vault = stage.state() == 9;
            if (at.climb) stage.tick(1, i >= 4 && i < 16 ? MeL1 : 0, 128, 0);
            else stage.tick(1);
            hung = stage.state() == 3;
            if (vault && stage.state() == 1) over = true, stood = stage.place();
        }
        std::printf("    %s x %.1f from %.2f: %s at %.2f, PC %.2f\n", at.checkpoint, double(at.from.x),
                    double(at.from.z), hung ? "hangs" : "stands", double(stage.place().z), double(at.z));
        CHECK_EQ(hung, at.climb && !at.over_z);
        CHECK_NEAR(stage.place().z, at.z, .3f);
        CHECK_EQ(over, at.over_z != 0);
        if (!over) continue;
        std::printf("    over at %.2f %.2f, PC %.2f %.2f\n", double(stood.y), double(stood.z), double(at.over_y), double(at.over_z));
        // Open, not checked: she stands .99 short of the PC. The sweep puts the
        // wall one float step further (2034.29285), and the script rounds the
        // 47.9999 units to the end of the climb down to 47, where the PC has 48.
        CHECK_NEAR(stood.z, at.over_z, .1f);
    }
}

// Chase, seed 15, tick 2785: the PC does a dodge jump, ours jumped at the wall. The choice is in the script of the game
// (TdPlayerController.SetInputHint, TdMove_DodgeJump.CanDoMove), so both sides run it here: once with the values that the
// bindings of the PC give, once with the bytes of the stick through ours.
TEST(me_flight_stick_chooses_the_dodge_jump_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage_dir = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage_dir) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage_dir, "Office_AfterCS");
    for (int i = 0; i < 60; ++i) idle_tick(session, i);
    LedgeStage stage{session};
    stage.let_go();
    auto& w = stage.w;
    auto* player = w.local_player();
    const Vec3 roof{4097.3f, 1900.f, 12893.45f};
    stage.put(roof, 0);
    stage.tick(25);
    CHECK_EQ(stage.state(), 1);
    ScriptArray moves;
    std::memcpy(&moves, stage.pawn->props + w.prop_of(stage.pawn, "Moves")->offset, sizeof moves);
    CHECK(moves.num > 33);
    auto* dodge = static_cast<Object**>(moves.data)[33];
    struct Choice {
        int hint;
        bool most, dodges;
        bool operator==(const Choice& o) const { return hint == o.hint && most == o.most && dodges == o.dodges; }
    };
    const auto choice = [&] {
        w.event(stage.pc, "SetInputHint");
        bool can = false;
        w.event_parms(dodge, "CanDoMove", [](Function*, uint8_t*) {}, [&](Function* fn, const uint8_t* parms) {
            can = bool_get(fn->return_prop, parms + fn->return_prop->offset);
        });
        return Choice{w.get_byte(stage.pawn, "MoveActionHint"), w.get_bool(stage.pawn, "bMoveActionMax"), can};
    };
    const auto on_pc = [&](int lx, int ly) {
        const auto cut = [](int v) {
            const float raw = float(v - 128) / 128.f, size = std::fabs(raw);
            return size <= .3f ? 0.f : std::copysign((size - .3f) / .7f, raw);
        };
        player->set_axis("aStrafe", cut(lx));
        player->set_axis("aBaseY", -cut(ly));
        return choice();
    };
    const auto here = [&](int lx, int ly) {
        player->set_axis("aBaseY", pad_binding_axis(ly, true, .3f));
        player->set_axis("aStrafe", pad_binding_axis(lx, false, .3f));
        return choice();
    };
    // Every place of the stick, with the cut of the PC. Standing, walking, running, and with her look away from her body.
    struct Way { float speed; int look; };
    int places = 0, dodges = 0, other = 0, missed = 0, round_more = 0, round_less = 0;
    for (const Way way : {Way{0, 0}, Way{26, 0}, Way{200, 0}, Way{720, 0}, Way{26, 9000}, Way{720, -14000}}) {
        w.set_vec(stage.pawn, "Velocity", {way.speed, 0, 0});
        w.set_rot(stage.pc, "Rotation", {0, way.look, 0});
        for (int lx = 0; lx < 256; lx += way.speed ? 5 : 1) for (int ly = 0; ly < 256; ly += way.speed ? 5 : 1) {
            const auto want = on_pc(lx, ly);
            PadSample pad{};
            pad.lx = lx;
            pad.ly = ly;
            vita::stick_as_on_pc(pad);
            // One byte of the stick is .008: a place that near to a limit of the script may fall on either side.
            const auto near_limit = [&] {
                for (int v : {lx, ly}) {
                    const float size = (std::fabs(float(v - 128)) / 128.f - .3f) / .7f;
                    for (float limit : {.3f, .8f, .96f}) if (std::fabs(size - limit) < .007f) return true;
                }
                return false;
            };
            ++places;
            dodges += want.dodges;
            if (!(here(pad.lx, pad.ly) == want) && !near_limit()) ++other;
            // The same push of the thumb, through our own dead zone.
            const auto thumb = here(lx, ly);
            missed += want.dodges && !thumb.dodges;
            const float x = float(lx - 128) / (lx < 128 ? 128.f : 127.f), y = float(ly - 128) / (ly < 128 ? 128.f : 127.f);
            if (x*x + y*y <= 1.f) round_more += thumb.dodges && !want.dodges, round_less += want.dodges && !thumb.dodges;
        }
    }
    std::printf("    %d places of the stick, %d dodge on the PC, %d chosen otherwise with its values. Same thumb: %d missed, "
                "in the round part %d more and %d less\n", places, dodges, other, missed, round_more, round_less);
    CHECK(dodges > 0);
    CHECK_EQ(other, 0);
    CHECK_EQ(missed, 0);
    // The whole way of the press, with the stick of the recording.
    for (const Way way : {Way{0, 0}, Way{26, 0}, Way{400, 0}}) for (int side : {254, 2}) {
        stage.put(roof, 0);
        stage.tick(20);
        w.set_vec(stage.pawn, "Velocity", {way.speed, 0, 0});
        stage.tick(1, 0, uint8_t(side), 76);
        int state = 1;
        for (int i = 0; i < 3 && state == 1; ++i) stage.tick(1, MeL1, uint8_t(side), 76), state = stage.state();
        const auto v = w.get_vec(stage.pawn, "Velocity");
        std::printf("    speed %.0f, stick %d 76: move %d, velocity %.1f %.1f %.1f\n", double(way.speed), side, state,
                    double(v.x), double(v.y), double(v.z));
        CHECK_EQ(state, 33);
        stage.tick(40);
    }
}

struct ForwardHint {
    explicit ForwardHint(bool on) { me_forward_hint = on; }
    ~ForwardHint() { me_forward_hint = false; }
};

// Edge, the wall before Rooftop_Action: the thumb 21 degrees off forward, the PC goes over it, ours hung on it. The scripts of
// the moves ask for the hint "forward", and SetInputHint gives it by the axes. Every place of the stick, three times: with the
// axes that the bindings of the PC give, through ours, and through ours with forward_hint.flag.
TEST(me_flight_forward_hint_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage_dir = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage_dir) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    struct Answer {
        int hint;
        bool most, let_go;
        float axes[4];
        bool operator==(const Answer& o) const {
            return hint == o.hint && most == o.most && let_go == o.let_go && std::equal(axes, axes + 4, o.axes);
        }
    };
    enum { Pc, Today, Flag };
    std::vector<Answer> answers[3];
    for (const bool flag : {false, true}) {
        const ForwardHint switched{flag};
        Sp01VitaSession session;
        flight_at(session, data, stage_dir, "Office_AfterCS");
        for (int i = 0; i < 60; ++i) idle_tick(session, i);
        LedgeStage stage{session};
        auto& w = stage.w;
        auto* player = w.local_player();
        auto* input = player->player_input();
        const auto ask = [&](std::vector<Answer>& out) {
            // With the wait for the stick to be let go, and without.
            for (const bool passed : {false, true}) {
                w.set_bool(stage.pc, "bLeftThumbStickPassedDeadZone", passed);
                player->set_axis("aTurn", pad_binding_axis(200, false, .3f));
                player->set_axis("aLookUp", pad_binding_axis(90, false, .3f));
                w.event_parms(input, "PreProcessInput", [](Function* fn, uint8_t* args) {
                    const float dt = 1.f / 30;
                    std::memcpy(args + fn->find_prop(names().make("DeltaTime"))->offset, &dt, sizeof dt);
                });
                Answer got{w.get_byte(stage.pawn, "MoveActionHint"), w.get_bool(stage.pawn, "bMoveActionMax"),
                           w.get_bool(stage.pc, "bLeftThumbStickPassedDeadZone"), {}};
                for (int i = 0; i < 4; ++i) got.axes[i] = w.get_float(input, std::array{"aBaseY", "aStrafe", "aTurn", "aLookUp"}[i]);
                out.push_back(got);
            }
        };
        for (int lx = 0; lx < 256; ++lx) for (int ly = 0; ly < 256; ++ly) {
            if (!flag) {
                player->begin_frame();
                player->set_axis("aStrafe", float(PadBindingAxis{pad_binding_axis(lx, false, 0).raw, .3f, 1.f}));
                player->set_axis("aBaseY", float(PadBindingAxis{pad_binding_axis(ly, true, 0).raw, .3f, 1.f}));
                ask(answers[Pc]);
            }
            player->begin_frame();
            player->set_axis("aBaseY", pad_binding_axis(ly, true, .3f));
            player->set_axis("aStrafe", pad_binding_axis(lx, false, .3f));
            ask(answers[flag ? Flag : Today]);
        }
    }
    const auto along = [](int hint) { return hint == 3 || hint == 4; };
    int forward = 0, missed_today = 0, missed = 0, changed = 0, other = 0, axes = 0;
    for (size_t i = 0; i < answers[Pc].size(); ++i) {
        const auto &pc = answers[Pc][i], &today = answers[Today][i], &flag = answers[Flag][i];
        forward += along(pc.hint);
        missed_today += along(pc.hint) && today.hint != pc.hint;
        missed += along(pc.hint) && flag.hint != pc.hint;
        axes += !std::equal(flag.axes, flag.axes + 4, today.axes) || flag.let_go != today.let_go;
        if (flag == today) continue;
        ++changed;
        other += !along(pc.hint) || along(today.hint) || flag.hint != pc.hint || flag.most != pc.most;
    }
    std::printf("    %zu places of the stick, %d forward or back on the PC: ours misses %d of them, with the flag %d. "
                "The flag changes %d places, %d of them otherwise, and the axes of %d\n",
                answers[Pc].size(), forward, missed_today, missed, changed, other, axes);
    CHECK(missed_today > 0);
    CHECK_EQ(missed, 0);
    CHECK_EQ(changed, missed_today);
    CHECK_EQ(other, 0);
    CHECK_EQ(axes, 0);
}

// The same in the moves: a run up a wall and the reach from a ledge to the one above it, with the thumb off forward.
TEST(me_flight_forward_hint_climbs_and_reaches_up) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage_dir = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage_dir) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    const auto* up = std::find_if(std::begin(ledges), std::end(ledges), [](const LedgeCase& at) {
        return at.push == LedgePush::Up && at.moves && std::string_view(at.checkpoint) == "After_Office";
    });
    CHECK(up != std::end(ledges));
    enum { Today, Flag, Pc };
    struct Move { int climbs; Vec3 to; };
    std::vector<Move> seen[3];
    constexpr int thumb[] = {0, 14, 20, 28, 35, -14, -20, -28, -35};
    for (const int way : {Today, Flag, Pc}) {
        const ForwardHint switched{way == Flag};
        Sp01VitaSession session;
        flight_at(session, data, stage_dir, "After_Office");
        for (int i = 0; i < 60; ++i) idle_tick(session, i);
        LedgeStage stage{session};
        // A shot makes her stumble in the jump. The policemen of the checkpoint are no part of this.
        auto* police = stage.w.linker().find_class("TdGame.TdBotPawn");
        const auto alone = [&] {
            for (auto* actor : std::vector<Object*>(stage.w.actors().begin(), stage.w.actors().end()))
                if (actor && stage.w.is_live(actor) && actor->is_a(police)) stage.w.event(actor, "Suicide");
        };
        for (const int degrees : thumb) {
            alone();
            PadSample pad{};
            pad.lx = 128 + int(std::lround(127 * std::sin(degrees * 3.14159265 / 180)));
            pad.ly = 128 - int(std::lround(128 * std::cos(degrees * 3.14159265 / 180)));
            if (way == Pc) vita::stick_as_on_pc(pad);
            stage.let_go();
            int climbs = 0;
            for (const float start : {1910.f, 1920.f, 1930.f}) {
                for (int i = 0; i < 3; ++i) stage.let_go(), stage.tick(5);
                stage.put({3505.8f, start, 12813.15f}, 16384);
                stage.tick(25);
                bool climbed = false;
                for (int i = 0; i < 30 && !climbed; ++i) {
                    // The same run in each case, the thumb goes aside with the jump.
                    if (i < 4) stage.tick(1, 0, 128, 0);
                    else stage.tick(1, i < 16 ? MeL1 : 0, uint8_t(pad.lx), uint8_t(pad.ly));
                    climbed = stage.state() == 6;
                }
                climbs += climbed;
            }
            for (int i = 0; i < 3; ++i) stage.let_go(), stage.tick(20);
            stage.put({up->hang.x, up->hang.y, up->hang.z + 20}, up->yaw);
            stage.tick(45);
            const bool hung = stage.state() == 3;
            bool moved = false;
            Vec3 to{};
            for (int i = 0; i < 40 && !to.z; ++i) {
                stage.tick(1, i < 3 ? MeL1 : 0, uint8_t(pad.lx), uint8_t(pad.ly));
                if (moved && stage.state() != 31) to = stage.place();
                moved |= stage.state() == 31;
            }
            std::printf("    %s, %3d degrees off: climbs %d of 3, %s %.1f %.1f %.1f\n", way == Today ? "ours" : way == Flag ? "flag" : "PC", degrees,
                        climbs, !hung ? "no hang" : moved ? "goes to" : "stays", double(to.x), double(to.y), double(to.z));
            CHECK(hung);
            seen[way].push_back({climbs, to});
        }
    }
    const auto up_there = [&](Vec3 at) { return std::fabs(at.x - up->to.x) < .3f && std::fabs(at.z - up->to.z) < .3f; };
    for (size_t i = 0; i < std::size(thumb); ++i) {
        const int off = std::abs(thumb[i]);
        const auto &today = seen[Today][i], &flag = seen[Flag][i], &pc = seen[Pc][i];
        CHECK_EQ(pc.climbs, off < 30 ? 3 : 0);
        CHECK_EQ(up_there(pc.to), off < 30);
        CHECK_EQ(flag.climbs, pc.climbs);
        CHECK_EQ(up_there(flag.to), up_there(pc.to));
        CHECK_EQ(today.climbs, off < 17 ? 3 : 0);
        CHECK_EQ(up_there(today.to), off < 17);
    }
}

TEST(me_flight_ledge_transfers) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    std::unique_ptr<Sp01VitaSession> session;
    std::string checkpoint;
    Vec3 stand{};
    for (const auto& at : ledges) {
        if (checkpoint != at.checkpoint) {
            session = std::make_unique<Sp01VitaSession>();
            flight_at(*session, data, stage, checkpoint = at.checkpoint);
            for (int i = 0; i < 60; ++i) idle_tick(*session, i);
            auto& w = session->story().scene.world;
            stand = w.get_vec(w.get_object(w.local_player()->controller(), "Pawn"), "Location");
            // The police shoot at this checkpoint. Wait in the vent above the ledges.
            if (checkpoint == "After_Office") stand = {3234.8f, 2065.f, 13235.f};
        }
        for (int presses : {1, 2}) {
            const auto r = ledge_run(*session, at, stand, presses);
            std::printf("    %s %.1f %.1f %.1f %s %d: %s %.2f %.2f %.2f floor %.2f\n", at.checkpoint,
                        double(at.hang.x), double(at.hang.y), double(at.hang.z),
                        at.push == LedgePush::Left ? "left" : at.push == LedgePush::Right ? "right" : "up",
                        presses, !r.hung ? "no hang" : r.moved ? "moved" : "stayed", double(r.to.x),
                        double(r.to.y), double(r.to.z), double(r.floor));
            CHECK(r.hung);
            CHECK_EQ(r.moved, at.moves);
            if (!at.moves) continue;
            CHECK_NEAR(r.to.x, at.to.x, .3f);
            CHECK_NEAR(r.to.y, at.to.y, .3f);
            CHECK_NEAR(r.to.z, at.to.z, .3f);
            if (at.floor) CHECK_NEAR(r.floor, at.floor, .1f);
        }
    }
}

// Every checkpoint of Flight must live through a minute with its enemies
// while the player does nothing: no stop, no script asking for a native that
// does not exist. The grenade above stopped the game for want of this.
TEST(me_flight_every_checkpoint_lives_a_minute) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    for (const auto& point : campaign::chapter_for_id("SP01b")->checkpoints) try {
        if (point.name == "ChaseFlyby" &&
            !std::filesystem::exists(std::filesystem::path(stage) / "E1" / "zone.levels")) {
            std::printf("    ChaseFlyby skipped (E1 absent)\n");
            continue;
        }
        Sp01VitaSession session;
        flight_at(session, data, stage, point.name);
        CHECK_EQ(session.active_zone_index(), int(point.zone));
        HostDisplay display;
        display.open("SP01b", std::getenv("ME_FLIGHT_STAGE"));
        if (display.enabled) {
            CHECK(display.frame(session));
            if (const auto* chunks = std::getenv("ME_LEVEL_CHUNKS")) check_display_draws(display, chunks);
            std::printf("    %s: %zu submitted draws\n", point.name.c_str(), display.draws().size());
            const auto& zone = campaign::chapter_for_id("SP01b")->zones[point.zone];
            for (const auto& level : display.resident.directory().levels) {
                if (!level.vertices.bytes) continue;
                bool expected = std::find(zone.begin(), zone.end(), level.name) != zone.end();
                const auto& visible = display.resident.visible();
                bool present = std::any_of(visible.begin(), visible.end(), [&](const auto* c) {
                    return &display.resident.directory().levels[c->level] == &level;
                });
                if (present != expected) std::printf("    %s: %s visibility %d expected %d\n",
                    point.name.c_str(), level.name, present, expected);
                CHECK(present == expected);
            }
        }
        for (int tick = 0; tick < 60 * 30; ++tick) idle_tick(session, tick);
        std::printf("    %s: ok\n", point.name.c_str());
        check_no_script_gap(session.story().scene.world);
    } catch (const std::exception& e) {
        std::printf("    %s: %s\n", point.name.c_str(), e.what());
        CHECK(false);
    }
}

// Components in a set of objects that are still in the world: attached, or in
// the list of the actor that owns them. An owner alone is no tie: a part made
// for an actor has one from the start.
static size_t components_in_world(World& w, const ObjectSet& objects) {
    const Class* component = w.linker().find_class("Engine.ActorComponent");
    size_t n = 0;
    for (Object* o : objects) {
        if (!o || !o->props || !o->cls || !o->is_a(component)) continue;
        bool in_world = w.get_bool(o, "bAttached");
        const Object* owner = w.get_object(o, "Owner");
        const Property* p = owner && owner->props && owner->cls ? owner->cls->find_prop(names().make("Components")) : nullptr;
        if (p && p->pk == PropKind::Array) {
            const auto& list = *reinterpret_cast<const ScriptArray*>(owner->props + p->offset);
            auto** items = static_cast<Object**>(list.data);
            in_world = in_world || (list.num > 0 && std::find(items, items + list.num, o) != items + list.num);
        }
        n += in_world;
    }
    return n;
}

// The story streams its zones in while the previous ones are still there, so
// the levels around an arrival are never the ones it was cooked with. A
// checkpoint loads a complete zone and does not show that.
TEST(me_flight_story_streams_each_zone_from_the_one_before) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) { amrtest::skip("set ME_FLIGHT_STAGE for the live zone route"); return; }
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    std::string at;
    // Bits 0, 1, 2 omit 2284, 2210 and 2214. Restore either during a private
    // Plaza read or after transfer while gameplay is still integrating actors.
    std::vector<int> routes{0, 1};
    if (std::getenv("ME_JOIN_ROUTES")) routes = {14, 22, 6, 7, 2, 3, 4, 5, 0, 1};
    for (int missed : routes) try {
        Sp01VitaSession session;
        HostDisplay display;
        display.open("SP01b", stage);
        at = "after_intro_flight";
        if (missed < 2) flight_at(session, data, stage, at);
        else {
            Sp01VitaOptions opt;
            opt.chapter = "SP01b";
            opt.language = "FRA";
            opt.root = data;
            opt.stage = stage;
            std::string why;
            if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
                throw std::runtime_error(why);
            if (!display.enabled || !session.story().streaming->sliced())
                throw std::runtime_error("ME_JOIN_ROUTES requires ME_LEVEL_PACK and AMR_STREAM_UNITS");
            for (int i = 0; i < 1200 && session.story().active_checkpoint() == "Start"; ++i) {
                display.frame(session);
                idle_tick(session, i);
            }
            CHECK(session.story().active_checkpoint() == at);
        }
        auto& story = session.story();
        auto& w = story.scene.world;
        // The templates of a level are read before the tick in which its actors start.
        auto* particles = w.particle_life();
        const auto late = particles ? particles->late_templates() : 0;
        const auto poses = animtree_departure_poses;
        size_t strangers = 0, unheard = 0, most_heard = 0;
        size_t departures = 0, left_in_world = 0;
        w.add_unload_listener([&](const ObjectSet& removed) {
            ++departures;
            left_in_world += components_in_world(w, removed);
        });
        bool saw_private = false, restored = false;
        std::vector<int> swaps;
        auto settle = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) {
                std::vector<Object*> walk;
                const auto* controller = w.linker().find_class("Engine.Controller");
                for (Object* a : w.actors()) if (a->is_a(controller)) walk.push_back(a);
                strangers += walk != w.controllers();
                walk.clear();
                const auto *death = w.linker().find_class("Engine.SeqEvent_Death"),
                           *destroyed = w.linker().find_class("Engine.SeqEvent_Destroyed");
                for (Object* event : w.kismet()->events())
                    if ((death && event->is_a(death)) || (destroyed && event->is_a(destroyed))) walk.push_back(event);
                unheard += walk != w.kismet()->ending_events();
                most_heard = std::max(most_heard, walk.size());
                if (session.pending_zone_swap()) {
                    swaps.push_back(session.target_zone_index());
                    std::printf("    %s swap E%d to E%d\n", at.c_str(), session.active_zone_index(), swaps.back());
                }
                if (display.enabled) {
                    const bool changed = display.frame(session);
                    const auto& gate = display.resident.gate();
                    if (story.streaming->sliced()) {
                        for (const auto& pair : gate.entries()) {
                            CHECK(story.streaming->owns_display_ticket(pair.first));
                            const auto& entry = pair.second;
                            if (!entry.published) {
                                saw_private = true;
                                CHECK(!story.streaming->level_visible(entry.level));
                            } else CHECK(entry.game_ready && entry.display_ready);
                        }
                    }
                    if (changed) {
                        size_t expected = 0;
                        for (const auto& l : display.resident.directory().levels) {
                            if (!l.vertices.bytes) continue;
                            const bool shown = std::string(l.name) == "Escape_p" || story.streaming->level_visible(l.name);
                            expected += shown;
                            const auto& visible = display.resident.visible();
                            CHECK(shown == std::any_of(visible.begin(), visible.end(), [&](const auto* c) {
                                return &display.resident.directory().levels[c->level] == &l && c->complete && c->published;
                            }));
                        }
                        CHECK_EQ(expected, display.resident.visible().size());
                        SceneBindingPlan bindings(display.scene.bindings);
                        session.sync_bindings(bindings);
                        CHECK(session.bindings_complete());
                    }
                } else take_zone_swap(session, at);
                idle_tick(session, i);
            }
        };
        if (std::getenv("AMR_TRACE_ARRIVALS")) {
            std::printf("after intro f%d\n", w.frame());
            story.set_action_observer([&](Object* node, int pin) { amrtest::trace_action(w, node, pin); });
        }
        // Persistent volumes and the elevator event, docs/ME_SP01.md.
        const struct { int volume; const char* event; const char* visible; const char* gone; int zone; } steps[] = {
            {0, "Office_Checkpoint_Event", "Escape_Off-R1_Spt", "Escape_Off_CS", 3},
            {2210, nullptr, "Escape_R1", "Escape_Off", 4},
            {2284, nullptr, "Escape_Off-R1_Spt", nullptr, 4},
            {2214, nullptr, "Escape_R1-R2_Slc", "Escape_Off-R1_Spt", 6},
            {0, "Avenue_Stream_Event", "Escape_St1", "Escape_R1", 7},
            {2216, nullptr, "Escape_Plaza", "Escape_St1", 8},
        };
        settle(30);
        press_intro_lift_button(session);
        settle(360);
        if (story.streaming->sliced()) {
            for (int i = 0; i < 1500 && session.active_zone_index() != 2; ++i) settle(1);
        }
        CHECK_EQ(session.active_zone_index(), 2);
        CHECK(story.active_checkpoint() == "Office");
        for (const auto& step : steps) {
            if (((missed & 1) && step.volume == 2284) || ((missed & 4) && step.volume == 2214)) continue;
            at = step.event ? step.event : "volume " + std::to_string(step.volume);
            if (std::getenv("AMR_TRACE_ARRIVALS")) std::printf("input f%d %s\n", w.frame(), at.c_str());
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            if (step.volume == 2210) {
                // Leave the Office firefight even when skipping the touch.
                w.set_vec(pawn, "Location", w.get_vec(w.linker().resolve(w.world_info()->package, 2068), "Location"));
                if (missed & 2) continue;
            }
            if (step.event) CHECK(w.kismet()->send_remote(names().make(step.event), pawn));
            else w.kismet()->notify_touch(
                w.linker().resolve(w.world_info()->package, step.volume), pawn, true);
            if (missed >= 8 && step.volume == 2216) {
                auto& gate = display.resident.gate();
                for (int i = 0; i < 1500 && !restored; ++i) {
                    settle(1);
                    LevelStreamGate::Ticket pending = 0;
                    for (const auto& pair : gate.entries()) {
                        const auto& entry = pair.second;
                        if (entry.level == "Escape_Plaza" && entry.published == bool(missed & 16) &&
                            !story.streaming->level_visible(entry.level)) pending = pair.first;
                    }
                    if (!pending) continue;
                    std::string why;
                    if (!session.resume_checkpoint("Chase_SoftLanding", why)) throw std::runtime_error(why);
                    settle(10);
                    CHECK(!gate.entries().count(pending));
                    CHECK(story.active_checkpoint() == "Chase_SoftLanding");
                    CHECK(!story.streaming->level_loaded("Escape_Plaza"));
                    restored = true;
                }
                CHECK(restored);
                break;
            }
            settle(step.zone < 4 ? 30 : 300);
            // Do not trigger the next exchange with the previous one still
            // pending. Keep the same idle input while the loader catches up.
            if (story.streaming->sliced()) {
                // Finished can launch a successor on the next visit. Count
                // the quiet ticks already spent inside the fixed window.
                auto settled = [&] {
                    return story.streaming->level_visible(step.visible) && story.streaming->arrivals_idle() &&
                           story.streaming->state().plan().empty() && !story.changes.empty() &&
                           story.changes.back().frame + 2 <= w.frame();
                };
                for (int i = 0; i < 1500 && !settled(); ++i) settle(1);
                CHECK(settled());
            }
            std::printf("    %s: %zu levels\n", at.c_str(), story.streaming->loaded_levels().size());
            CHECK(story.streaming->level_visible(step.visible));
            if (missed < 2 && step.gone) CHECK(story.streaming->level_loaded(step.gone) == (missed && step.volume == 2214));
            std::printf("    missed=%d active=E%d expected=E%d connector=%d music=%d\n",
                        missed, session.active_zone_index(), step.zone,
                        story.streaming->level_visible("Escape_Off-R1_Spt"),
                        story.streaming->level_loaded("Edge_SL01_Mus"));
            if (missed < 2) CHECK_EQ(session.active_zone_index(), step.zone);
        }
        if (display.enabled && story.streaming->sliced()) CHECK(saw_private);
        if (missed < 2) CHECK((swaps == std::vector<int>{2,3,4,6,7,8}));
        else if (!restored) {
            CHECK(story.streaming->level_visible("Escape_Plaza"));
            CHECK(story.streaming->level_visible("Escape_Off") == bool(missed & 2));
            CHECK(story.streaming->level_visible("Escape_Off-R1_Slc") == bool(missed & 4));
        }
        if (particles) CHECK_EQ(particles->late_templates(), late);
        // The fields of a path between two levels are searched once for a class, not for each path.
        std::printf("    %llu paths between levels, %llu searches\n", (unsigned long long)me_crossings.paths,
                    (unsigned long long)me_crossings.searches);
        CHECK(me_crossings.paths > 0 && me_crossings.searches * 10 < me_crossings.paths);
        // The list of the controllers follows the list of the actors.
        CHECK_EQ(strangers, size_t(0));
        // So does the list of the events that hear the end of an actor, in the order of all events.
        std::printf("    at most %zu events hear the end of an actor\n", most_heard);
        CHECK_EQ(unheard, size_t(0));
        CHECK(most_heard > 0);
        // A waiting pose stays one, unless it names something of the level that leaves.
        std::printf("    %llu poses built by departures\n", (unsigned long long)(animtree_departure_poses - poses));
        CHECK_EQ(animtree_departure_poses, poses);
        // The navigation points of an arriving level are measured once each.
        if (auto* state = w.vm().me_state) {
            const auto& tree = state->navigation;
            std::printf("    %llu points entered, %llu measured\n", (unsigned long long)tree.entered(),
                        (unsigned long long)tree.measures());
            CHECK(tree.entered() > 0 && tree.measures() <= tree.entered());
        }
        std::printf("    route=%d private=%d restored=%d ticks=%d\n", missed, saw_private, restored, w.frame());
        std::printf("    %zu departures, %zu components left in the world\n", departures, left_in_world);
        CHECK(departures);
        CHECK_EQ(left_in_world, size_t(0));
        amrtest::trace_arrivals(story);
        CHECK(!story.streaming->stats().failed);
        check_no_script_gap(w);
    } catch (const std::exception& e) {
        std::printf("    %s: %s\n", at.c_str(), e.what());
        CHECK(false);
    }
}

// Which placement carries a component: the index of each level against a scan of all its placements. Also after a level
// left and came back, and after objects left.
TEST(me_flight_component_index_answers_as_the_scan) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage || !data) { amrtest::skip("requires the Flight stage and data"); return; }
    auto points = campaign::chapter_for_id("SP01b")->checkpoints;
    CHECK(!points.empty());
    points.push_back(points.front());
    Sp01VitaSession session;
    std::set<std::string> seen, before, left;
    size_t compared = 0, back = 0, forgotten = 0;
    for (size_t p = 0; p < points.size(); ++p) {
        if (!p) flight_at(session, data, stage, points[p].name);
        else {
            std::string why;
            if (!session.resume_checkpoint(points[p].name, why)) throw std::runtime_error(points[p].name + ": " + why);
            take_zone_swap(session, points[p].name);
        }
        for (int i = 0; i < 60; ++i) idle_tick(session, session.story().scene.world.frame());
        auto* world = &session.story().scene.collision;
        CHECK(world->size() > 0);
        std::set<std::string> here;
        world->each_level([&](const std::string& name, const CollisionGeometry& level) {
            const size_t count = level.check_components();
            CHECK(count > 0);
            here.insert(name);
            back += left.erase(name);
            if (seen.insert(name).second) compared += count;
        });
        for (const auto& name : before) if (!here.count(name)) left.insert(name);
        before = here;
    }
    // Every third component leaves. It must not be found again, and the others stay where they were.
    auto* world = &session.story().scene.collision;
    std::map<std::string, std::vector<const Object*>> gone;
    ObjectSet removed;
    world->each_level([&](const std::string& name, const CollisionGeometry& level) {
        const auto all = level.components();
        for (size_t i = 0; i < all.size(); i += 3) {
            gone[name].push_back(all[i]);
            removed.insert(const_cast<Object*>(all[i]));
        }
    });
    world->forget_objects(removed);
    world->each_level([&](const std::string& name, const CollisionGeometry& level) {
        CHECK(level.check_components(gone[name]) > 0);
        for (const auto* component : gone[name]) {
            OctreeThing thing{};
            CHECK(!level.octree_thing(component, &thing));
            ++forgotten;
        }
    });
    std::printf("    %zu levels, %zu components, %zu levels came back, %zu components left\n", seen.size(), compared, back, forgotten);
    CHECK(seen.size() > 1);
    CHECK(back > 0);
    CHECK(forgotten > 0);
}

// Chase restores E5 directly. Playing from the office can also show E5
// after the connector's twelve-second unload, before the next trigger.
TEST(me_flight_chase_swaps_once_per_completed_exchange) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage || !data) { amrtest::skip("requires the Flight stage and data"); return; }
    for (bool resume : {true, false}) {
        const std::string start = resume ? "Chase" : "After_Office";
        Sp01VitaSession session;
        flight_at(session, data, stage, start);
        auto& story = session.story();
        auto& w = story.scene.world;
        CHECK_EQ(session.active_zone_index(), resume ? 5 : 4);
        std::vector<int> swaps;
        auto frame = [&] {
            idle_tick(session, w.frame());
            if (!session.pending_zone_swap()) return;
            swaps.push_back(session.target_zone_index());
            take_zone_swap(session, start);
        };
        for (int i = 0; i < 30; ++i) frame();
        CHECK(swaps.empty());
        const struct { int volume, zone; const char* marker; } steps[] = {
            {2284, 5, "Escape_Off-R1_Spt"},
            {2214, 6, "Escape_R1-R2_Slc"},
            {0, 7, "Escape_St1"},
            {2216, 8, "Escape_Plaza"},
        };
        for (auto step : steps) {
            if (resume && step.zone == 5) continue;
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            if (step.volume)
                w.kismet()->notify_touch(w.linker().resolve(w.world_info()->package, step.volume), pawn, true);
            else CHECK(w.kismet()->send_remote(names().make("Avenue_Stream_Event"), pawn));
            const auto& zone = campaign::chapter_for_id("SP01b")->zones.at(step.zone);
            int visible = -1, complete = -1, committed = -1;
            for (int i = 0; i < (step.zone == 5 ? 420 : 300); ++i) {
                frame();
                if (visible < 0 && story.streaming->level_visible(step.marker) == (step.zone != 5))
                    visible = w.frame();
                if (complete < 0 && visible >= 0 &&
                    std::all_of(zone.begin()+1, zone.end(), [&](const auto& level) {
                        return story.streaming->level_visible(level);
                    })) complete = w.frame();
                if (committed < 0 && session.active_zone_index() == step.zone) committed = w.frame();
            }
            std::printf("    %s E%d marker f%d complete f%d swap f%d\n",
                        start.c_str(), step.zone, visible, complete, committed);
            CHECK(visible >= 0);
            // The avenue has two loads. #1445 brings St1 before #1447
            // finishes its connector to the plaza. Both belong to E7.
            CHECK_EQ(visible + (step.zone == 7 ? 1 : 0), complete);
            CHECK_EQ(complete, committed);
            CHECK_EQ(session.active_zone_index(), step.zone);
        }
        CHECK(swaps == (resume ? std::vector<int>{6,7,8} : std::vector<int>{5,6,7,8}));
        CHECK(!story.streaming->stats().failed);
        check_no_script_gap(w);
    }
}

namespace {

// Names of the voice waves that play, from the mixer events.
struct Voices {
    AudioRuntime& audio;
    std::map<uint32_t, std::string> live;
    explicit Voices(Sp01VitaSession& session) : audio(*audio_instance(*session.runtime().vm)) {
        audio.set_voice_observer([this](const AudioMixer::Event& e) {
            if (e.kind != AudioMixer::Event::Kind::Start) live.erase(e.instance);
            else if (e.wave.find("A_VO") != e.wave.npos) live[e.instance] = e.wave;
            if (std::getenv("AMR_TRACE_VOICES") && e.wave.find("A_VO") != e.wave.npos)
                std::printf("voice f%d kind=%d i%u %s\n", audio.world().frame(), int(e.kind), e.instance, e.wave.c_str());
        });
    }
    ~Voices() { audio.set_voice_observer({}); }
    bool has(const char* part) const {
        return std::any_of(live.begin(), live.end(), [&](const auto& v) { return v.second.find(part) != std::string::npos; });
    }
};

}  // namespace

// Kismet plays the dialogue of the intro next to its Matinee. PC 0x011c3910 fades it in half a
// second when the player skips, and the subtitle goes with the voice.
TEST(me_flight_skip_ends_the_voices_and_subtitles) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    Voices voices(session);
    const auto& text = session.hud()->state().subtitle;
    int now = 0;
    for (; now < 1200 && (!voices.has("SP01_2_1_1_Faith") || text.empty()); ++now) idle_tick(session, now);
    CHECK(voices.has("SP01_2_1_1_Faith") && !text.empty());
    session.press_hud(MeHudKey::Select);
    idle_tick(session, now);
    CHECK(voices.has("SP01_2_1_1_Faith"));  // a fade, not a cut
    for (int i = 0; i < 17; ++i) idle_tick(session, now);
    CHECK(!voices.has("SP01_2_1_1_Faith") && !voices.has("SP01_2_1_2_Merc"));
    CHECK(text.empty());
}

// The screen of the first lift goes from the news to an advertisement. The cook and the game must call the surface and its
// material by the same names, or the picture stays.
TEST(material_changes_of_kismet_reach_the_picture) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    auto& w = session.story().scene.world;
    const auto& params = w.vm().me_state->material_params;
    int changed = 0;
    for (const auto& [surface, materials] : amr::me::worn_materials(w.linker())) {
        const auto [mesh, section] = surface;
        if (!w.is_live(mesh->outer)) continue;
        const auto where = mesh->package->name() + '|' + mesh->path() + '|' + std::to_string(section);
        CHECK(!params.worn(where));
        for (auto* op : w.linker().objects()) {
            const auto targets = amr::me::kismet_targets(op, "SeqAct_SetMaterial");
            if (std::find(targets.begin(), targets.end(), mesh->outer) == targets.end() || amr::apt::property(op, "MaterialIndex").as<int32_t>(amr::PropKind::Int) != section) continue;
            CHECK(w.kismet()->activate_input(op, 0));
            for (int i = 0; i < 3; ++i) CHECK(session.tick_pad({}));
            auto* asked = w.get_object(op, "NewMaterial");
            const auto* now = params.worn(where);
            std::printf("    %s wears %s\n", where.c_str(), now ? now->c_str() : "nothing new");
            CHECK(now && *now == (asked ? asked->path() : "None"));
            ++changed;
        }
    }
    CHECK(changed > 0);
}

// The buttons of the first lift: Kismet sets a parameter of their material, and the renderer reads it.
// Recorded on the PC with the same start (tape sp01b_lift_buttons): the call button goes out 95 ticks
// after the press, and the arrow inside lights up 34 ticks after it.
TEST(me_flight_lift_buttons_light_up) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    auto& w = session.story().scene.world;
    const auto& params = w.vm().me_state->material_params;
    auto value = [&](const char* parameter) { return params.get(std::string("P_Generic.Elevators.") + parameter, -1); };
    auto ticks_until = [&](const char* parameter, float wanted) {
        for (int i = 1; i <= 120; ++i) {
            idle_tick(session, i);
            if (value(parameter) == wanted) return i;
        }
        return 999;
    };
    const char *call = "MI_ElevatorButton_Single:lightsingle", *arrow = "MI_ElevatorButton_Double:lightup";
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    w.set_vec(pawn, "Location", {5822, 5610, 10702});
    w.set_rot(pawn, "Rotation", {});
    w.set_rot(pc, "Rotation", {});
    for (int i = 0; i < 60; ++i) idle_tick(session, i);
    CHECK_EQ(value(call), -1.f);
    PadSample pad{};
    pad.dt = 1.f / 30;
    pad.buttons = MeCross;
    CHECK(session.tick_pad(pad));
    const int lit = ticks_until(call, 1), out = ticks_until(call, 0);
    std::printf("call button lit after %d, out after %d\n", lit, lit + out);
    CHECK_NEAR(lit + out, 95, 2);
    CHECK_EQ(value(arrow), -1.f);
    for (int i = 0; i < 150; ++i) idle_tick(session, i);
    press_intro_lift_button(session);
    const int up = ticks_until(arrow, 1);
    std::printf("arrow lit after %d\n", up);
    CHECK_NEAR(up, 34, 2);
}

namespace {

// What the player sees of the own body: a depth buffer of the skinned first-person mesh, through
// the camera, near plane and cull rule of the renderer.
struct BodyView {
    static constexpr int W = 480, H = 270;
    int front = 0, inside = 0;  // pixels of outer and of inner faces
    std::vector<uint8_t> pixels = std::vector<uint8_t>(W * H);

    void draw(const AliceMesh& mesh, const std::vector<AliceDrawVertex>& skin, const float* wvp,
              bool cull, std::vector<float>& depth) {
        for (const auto& s : mesh.sections) {
            const uint32_t flags = s.material < 0 ? 0 : mesh.materials[size_t(s.material)].flags;
            for (uint32_t i = s.first_index; i + 2 < s.first_index + s.index_count; i += 3) {
                std::array<std::array<float, 4>, 3> in;
                for (int k = 0; k < 3; ++k) {
                    const auto& v = skin[mesh.indices[i + uint32_t(k)]];
                    for (int c = 0; c < 4; ++c)
                        in[size_t(k)][size_t(c)] = v.x * wvp[c] + v.y * wvp[4 + c] + v.z * wvp[8 + c] + wvp[12 + c];
                }
                // Clip by z = -w, the near plane.
                std::vector<std::array<float, 4>> poly;
                for (size_t k = 0; k < 3; ++k) {
                    const auto &p = in[k], &q = in[(k + 1) % 3];
                    const float dp = p[2] + p[3], dq = q[2] + q[3];
                    if (dp > 0) poly.push_back(p);
                    if ((dp > 0) == (dq > 0)) continue;
                    std::array<float, 4> cut;
                    for (size_t c = 0; c < 4; ++c) cut[c] = p[c] + (q[c] - p[c]) * dp / (dp - dq);
                    poly.push_back(cut);
                }
                for (size_t k = 2; k < poly.size(); ++k) fill(poly[0], poly[k - 1], poly[k], flags, cull, depth);
            }
        }
    }
    void fill(const std::array<float, 4>& a, const std::array<float, 4>& b, const std::array<float, 4>& c,
              uint32_t flags, bool cull, std::vector<float>& depth) {
        float x[3], y[3], z[3];
        int n = 0;
        for (const auto* p : {&a, &b, &c}) {
            x[n] = ((*p)[0] / (*p)[3] * .5f + .5f) * W;
            y[n] = (.5f - (*p)[1] / (*p)[3] * .5f) * H;
            z[n++] = (*p)[2] / (*p)[3];
        }
        const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (std::abs(area) < 1e-6f) return;
        const bool back = area > 0;  // clockwise on the screen
        if (cull && back && !draws_inner_faces(flags)) return;
        const auto lim = [](float v, int most) { return std::clamp(int(v), 0, most); };
        const int x0 = lim(std::min({x[0], x[1], x[2]}), W), x1 = lim(std::max({x[0], x[1], x[2]}) + 1, W);
        const int y0 = lim(std::min({y[0], y[1], y[2]}), H), y1 = lim(std::max({y[0], y[1], y[2]}) + 1, H);
        for (int py = y0; py < y1; ++py) for (int px = x0; px < x1; ++px) {
            const float u = px + .5f, v = py + .5f;
            const float w1 = ((u - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (v - y[0])) / area;
            const float w2 = ((x[1] - x[0]) * (v - y[0]) - (u - x[0]) * (y[1] - y[0])) / area;
            if (w1 < 0 || w2 < 0 || w1 + w2 > 1) continue;
            const size_t at = size_t(py * W + px);
            const float d = z[0] + w1 * (z[1] - z[0]) + w2 * (z[2] - z[0]);
            if (d >= depth[at]) continue;
            depth[at] = d;
            pixels[at] = back && !(flags & kAliceTwoSided) ? 2 : 1;
        }
    }
    static BodyView of(Sp01VitaSession& session, bool cull) {
        std::string why;
        PlayerCameraPOV view;
        if (!session.player_view(view, why) || !session.capture_characters(why)) throw std::runtime_error(why);
        auto& cast = session.characters();
        CHECK(cast.first_person_visible());
        std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
        CHECK(cast.skin_multi(arms.data(), legs.data(), nullptr, 0));
        Camera eye;
        eye.znear = session.near_clip();
        camera_set_view(eye, view.location, view.rotation, view.fov, float(W) / H);
        float wvp[16];
        camera_view_projection(eye, float(W) / H, wvp);
        BodyView out;
        std::vector<float> depth(size_t(W * H), 1.f);
        out.draw(cast.upper, arms, wvp, cull, depth);
        out.draw(cast.parts[0], legs, wvp, cull, depth);
        for (auto p : out.pixels) { out.front += p == 1; out.inside += p == 2; }
        if (const char* dir = std::getenv("AMR_BODY_IMAGES")) {
            static int shot = 0;
            std::ofstream f(std::string(dir) + "/body" + std::to_string(shot++) + (cull ? "-cull" : "-all") + ".pgm",
                            std::ios::binary);
            f << "P5 " << W << ' ' << H << " 2\n";
            f.write(reinterpret_cast<const char*>(out.pixels.data()), long(out.pixels.size()));
            std::printf("body %d eye %.1f,%.1f,%.1f pitch %d fov %.1f near %.1f front %d inside %d\n", shot - 1,
                        view.location.x, view.location.y, view.location.z, view.rotation.pitch, view.fov,
                        session.near_clip(), out.front, out.inside);
        }
        return out;
    }
};

}  // namespace

// PC tape: at the checkpoint after_intro_flight, standing at 5700 5612, 30 ticks at each pitch.
// Pawn to eye on the PC (PlayerCamera.CameraCache less Pawn.Location) after those ticks.
TEST(me_first_person_view_down_matches_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    struct Pose { int32_t pitch; Vec3 eye; };
    const Pose poses[] = {{0, {8.97217f, 0, 65.1611f}}, {-10934, {26.1763f, 0, 57.2158f}},
                          {-13542, {30.6001f, 0, 53.0059f}}, {-15419, {31.9951f, 0, 48.0186f}},
                          {-16150, {33.0957f, 0, 47.0215f}}};
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    std::string why;
    if (!session.load_characters(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    for (int i = 0; i < 60; ++i) idle_tick(session, i);
    for (const auto& pose : poses) {
        for (int i = 0; i < 30; ++i) {
            w.set_vec(pawn, "Location", {5700, 5612, 10702});
            w.set_rot(pawn, "Rotation", {0, 0, 0});
            w.set_rot(pc, "Rotation", {pose.pitch, 0, 0});
            idle_tick(session, i);
        }
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        const Vec3 at = w.get_vec(pawn, "Location");
        // The idle animation moves the head by less than this.
        CHECK_NEAR(view.location.x - at.x, pose.eye.x, 1.5f);
        CHECK_NEAR(view.location.y - at.y, pose.eye.y, 1.5f);
        CHECK_NEAR(view.location.z - at.z, pose.eye.z, 1.5f);
        std::printf("pitch %d eye %.2f %.2f %.2f pc %.2f %.2f %.2f\n", pose.pitch, view.location.x - at.x,
                    view.location.y - at.y, view.location.z - at.z, pose.eye.x, pose.eye.y, pose.eye.z);
        const auto all = BodyView::of(session, false), drawn = BodyView::of(session, true);
        std::printf("front %d inside %d, drawn inside %d\n", all.front, all.inside, drawn.inside);
        CHECK_EQ(drawn.inside, 0);
    }
}

namespace {

// The lift at the end of the rooftops of Flight, Escape_R1-St1_Spt. The poses
// and ticks are those of the PC tapes of docs/engine/rule-script-level-reload.md.
struct FlightLift {
    Sp01VitaSession& session;
    World& w = session.story().scene.world;
    Object* pc = w.local_player()->controller();
    int now = 0;
    float step = 1.f / 30;

    Object* pawn() const { return w.get_object(pc, "Pawn"); }
    int move() const { return w.get_byte(pawn(), "MovementState"); }
    void ticks(int count, uint32_t buttons = 0, bool forward = false) {
        for (int i = 0; i < count; ++i, ++now) {
            take_zone_swap(session, "lift");
            PadSample pad{};
            pad.dt = step;
            pad.buttons = buttons;
            if (forward) pad.ly = 0;
            if (session.tick_pad(pad)) continue;
            PlayerCameraPOV view;
            std::string why;
            session.player_view(view, why);
            throw std::runtime_error("game stopped at tick " + std::to_string(now) + ": " + why);
        }
    }
    void put(Vec3 at, int yaw) {
        auto* p = pawn();
        const Rot3 rot{0, yaw, 0};
        w.set_rot(p, "Rotation", rot);
        w.set_rot(p, "DesiredRotation", rot);
        w.set_rot(pc, "Rotation", rot);
        pawn_set_slide_base(w, p, nullptr, {0, 0, 1});
        w.set_bool(p, "bJustTeleported", true);
        w.set_vec(p, "Location", at);
        w.set_vec(p, "Velocity", {});
        w.set_vec(p, "Acceleration", {});
    }
    std::vector<Object*> policemen() const {
        std::vector<Object*> out;
        for (auto* a : w.actors())
            if (w.is_live(a) && a->cls->name == names().make("TdBotPawn_Assault")) out.push_back(a);
        return out;
    }
    Object* named(const std::string& path) const {
        for (auto* a : w.actors())
            if (w.is_live(a) && a->path() == path) return a;
        throw std::runtime_error("missing " + path);
    }
    float door() const {
        return w.get_vec(named("Escape_R1-St1_Spt.TheWorld.PersistentLevel.InterpActor_2"), "Location").x;
    }
    int fired(const std::string& path) const {
        for (auto* e : w.kismet()->events())
            if (e && e->path() == path) return apt::property(e, "TriggerCount").as<int32_t>(PropKind::Int);
        throw std::runtime_error("missing " + path);
    }
    // Through the last door: the trigger calls the squad, the lift opens.
    void corridor() {
        put({8442, 43690, 3350}, 16384);
        ticks(40, 0, true);
        ticks(90);
    }
    void enter() {
        put({8450, 48200, 3350}, 16384);
        ticks(5);
        put({8505, 48512, 3350}, 0);
        ticks(5);
    }
    void die() {
        auto* victim = pawn();
        CHECK(w.event(victim, "Suicide"));
        ticks(200);
        CHECK(pawn() && pawn() != victim && w.is_live(pawn()));
    }
};

// A policeman throws himself at her when he strikes: his clip MeleeStart carries him 75 units forward, MeleeEnd 25.8 back,
// while his arms play their own clip. PC, second blow of pc-melee-blow.tsv, 30 Hz: he starts from 135.4 units and she
// loses 40 health when he stands against her.
TEST(me_edge_a_policeman_lunges_at_her_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return amrtest::skip("set ME_SP01_DATA and ME_SP01_STAGE");
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("Cops", why)) throw std::runtime_error(why);
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(90);
    Object* cop = nullptr;
    for (auto* o : w.actors()) {
        if (!o || !w.is_live(o) || o->cls->name != names().make("TdBotPawn_PatrolCop")) continue;
        if (!cop) cop = o;
        else w.event(o, "Suicide");
    }
    if (!cop) throw std::runtime_error("no policeman");
    // A policeman of a chase pushes her instead (move 84).
    w.set_bool(cop, "bChaseAI", false);
    const auto health = [&]() -> int32_t& {
        return *reinterpret_cast<int32_t*>(game.pawn()->props + apt::find_property(game.pawn()->cls, "Health")->offset);
    };
    health() = 100;
    const auto start = w.get_vec(cop, "Location");
    const int yaw = w.get_rot(cop, "Rotation").yaw;
    const double way = yaw / 32768. * 3.14159265358979;
    game.put({float(start.x + 135.4 * std::cos(way)), float(start.y + 135.4 * std::sin(way)), start.z}, yaw + 32768);
    const auto gone = [&] {
        const auto at = w.get_vec(cop, "Location");
        return float((at.x - start.x) * std::cos(way) + (at.y - start.y) * std::sin(way));
    };
    // His way since the tick in which the move begins.
    const float pc[] = {0.f, 0.f, 1.5f, 3.f, 4.5f, 2.9f, 2.9f, 3.4f, 3.9f, 4.3f, 4.6f, 4.7f, 5.f, 5.6f, 8.1f, 15.f, 25.9f, 38.1f, 50.3f, 60.4f};
    int since = -1, hit = -1;
    float back = 0.f;
    for (int tick = 0; tick < 120 && since < 45; ++tick) {
        game.ticks(1);
        if (since < 0 && w.get_byte(cop, "MovementState") != 17) continue;
        ++since;
        if (hit < 0 && health() < 100) hit = since;
        if (since < int(std::size(pc))) CHECK_NEAR(gone(), pc[since], .3f);
        back = gone();
    }
    CHECK_EQ(hit, 20);
    // PC 34.7. Ours takes .8 more forward in the tick in which she flies off; why is not known.
    CHECK_NEAR(back, 34.7f, 1.f);
}

// She hangs at the railing over the roof of News_Chopper and lets go with the stick forward. In the real game (30 Hz) jump
// does nothing there, a ceiling leaves no room, and she falls past the edge below it down to the roof.
TEST(me_edge_she_lets_go_of_the_railing_and_falls_to_the_roof_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return amrtest::skip("set ME_SP01_DATA and ME_SP01_STAGE");
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("News_Chopper", why)) throw std::runtime_error(why);
    FlightLift game{session};
    auto& w = game.w;
    game.put({-7600, -4031, 6861.1f}, -1449);
    game.ticks(60);
    actor_set_physics(w, game.pawn(), 2);
    w.event_parms(game.pawn(), "SetMove", [&](Function* fn, uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = 2; });
    game.put({-7595.9f, -4031.3f, 7113.9f}, -1449);
    const auto at = [&] { return w.get_vec(game.pawn(), "Location"); };
    const auto tick = [&](bool forward, uint32_t buttons = 0) {
        PadSample pad{};
        pad.dt = 1.f / 30;
        pad.ly = forward ? 0 : 128;
        pad.buttons = buttons;
        CHECK(session.tick_pad(pad));
    };
    for (int i = 0; i < 60 && game.move() != 3; ++i) tick(true);
    for (int i = 0; i < 18; ++i) tick(i < 3);
    CHECK_EQ(game.move(), 3);
    CHECK_NEAR(at().z, 7108.2f, .1f);
    for (int i = 0; i < 45; ++i) {
        tick(false, i % 15 < 6 ? MeL1 : 0);
        CHECK_EQ(game.move(), 3);
    }
    int let_go = -1, lands = -1;
    for (int i = 0; i < 66 && lands < 0; ++i) {
        tick(true, i < 6 ? MeL2 : 0);
        if (let_go < 0 && game.move() == 2) let_go = i;
        if (let_go >= 0) std::printf("    tick %d: %.3f %.3f %.3f move %d\n", i, double(at().x), double(at().y), double(at().z), game.move());
        if (let_go >= 0 && game.move() != 2) lands = i;
    }
    CHECK_EQ(let_go, 10);
    CHECK_EQ(lands, 27);
    CHECK_EQ(game.move(), 1);
    CHECK_NEAR(at().z, 6861.15f, .2f);
}

// She stands still and he strikes again. PC (pc-melee-blow.tsv): the same policeman of Rooftop_Action, the same place, his
// AI untouched. He starts to walk (move 42, 22 ticks) from 207 units and strikes from 135, 76 ticks after his first blow, twice.
// The test for a blow runs on a timer of .1 to .4 s with a random part: ours takes 75 to 78 ticks, by the tick of the start.
TEST(me_edge_a_policeman_strikes_again_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return amrtest::skip("set ME_SP01_DATA and ME_SP01_STAGE");
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("Rooftop_Action", why)) throw std::runtime_error(why);
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(60);
    auto* cop = game.named("Edge_p.TheWorld.PersistentLevel.TdBotPawn_PatrolCop_126");
    for (auto* o : w.actors())
        if (o && o != cop && w.is_live(o) && apt::is_a(o, "TdBotPawn")) w.event(o, "Suicide");
    const auto his = w.get_vec(cop, "Location");
    CHECK_NEAR(his.x, -9060.78f, 15.f);
    CHECK_NEAR(his.y, -2012.96f, 5.f);
    const int turned = w.get_rot(cop, "Rotation").yaw;
    const double way = turned / 32768. * 3.14159265358979;
    game.put({float(his.x + 85 * std::cos(way)), float(his.y + 85 * std::sin(way)), his.z + 2}, turned + 32768);
    int first = -1, second = -1, walks = 0, before = 0;
    float from = 0, strikes_from = 0;
    const auto ammo = [&] { return apt::property(w.get_object(cop, "Weapon"), "AmmoCount").as<int>(PropKind::Int); };
    int loaded = 0;
    bool held = true;
    for (int i = 0; i < 120 && second < 0; ++i) {
        const Vec3 c = w.get_vec(cop, "Location"), h = w.get_vec(game.pawn(), "Location");
        w.set_rot(game.pc, "Rotation", {0, int(std::atan2(c.y - h.y, c.x - h.x) / 3.14159265358979 * 32768), 0});
        game.ticks(1);
        const int move = w.get_byte(cop, "MovementState");
        const float apart = std::hypot(c.x - h.x, c.y - h.y);
        if (move == 17 && before != 17) {
            if (first < 0) first = i;
            else second = i, strikes_from = apart;
        }
        if (move == 42 && first >= 0 && !walks++) from = apart, loaded = ammo();
        if (move == 42 && first >= 0) held &= !w.get_bool(w.get_object(cop, "Controller"), "bIsOkToFire") && ammo() == loaded;
        before = move;
    }
    std::printf("    blows in ticks %d and %d, he walks from %.1f for %d ticks and strikes from %.1f\n", first, second, double(from), walks, double(strikes_from));
    CHECK(first >= 0);
    CHECK(second - first >= 75);
    CHECK(second - first <= 78);
    CHECK_EQ(walks, 22);
    CHECK(held);  // on his way back he may not fire: he runs, so TdBotPawn.Tick clears bCanFire
    CHECK_NEAR(from, 207.24f, 3.f);
    CHECK_NEAR(strikes_from, 135.44f, 14.f);  // two ticks of his walk
}

const char* const kLiftTouch = "Escape_R1_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqEvent_TdTouch_24";
const char* const kLiftRemote = "Escape_R1-R2_Slc.TheWorld.PersistentLevel.Main_Sequence.SeqEvent_RemoteEvent_11";
const char* const kLiftButton = "Escape_R1-St1_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqEvent_TdUsed_0";

// One Flight session at the last checkpoint before the lift, or a skip.
template <class Run>
void at_flight_lift(Run run) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift lift{session};
    lift.ticks(60);
    run(lift);
    check_no_script_gap(lift.w);
}

}  // namespace

// A level arrives once its display is there. The host reads the display on a real thread: while the
// player only looked whether it was done, a busy machine moved arrivals by some ticks, and the story after them.
TEST(me_flight_host_display_read_takes_one_tick_however_slow) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!std::getenv("ME_LEVEL_PACK") || !data || !stage) {
        amrtest::skip("set ME_LEVEL_PACK, ME_SP01_DATA and ME_FLIGHT_STAGE for the display reads");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    HostDisplay display;
    display.open("SP01b", stage);
    display.resident.before_read = [] { std::this_thread::sleep_for(std::chrono::milliseconds(5)); };
    int slow = 0;
    for (int i = 0; i < 12; ++i) {
        const bool pending = display.resident.pending();
        const auto reads = display.resident.reads();
        display.frame(session);
        if (!pending) continue;
        ++slow;
        CHECK(!display.resident.pending() || display.resident.reads() > reads);  // ended, perhaps the next one began
    }
    CHECK(slow > 0);
}

TEST(me_flight_display_keeps_visible_levels_through_respawn) {
    if (!std::getenv("ME_LEVEL_PACK") || !std::getenv("ME_SP01_DATA") || !std::getenv("ME_FLIGHT_STAGE")) {
        amrtest::skip("set ME_LEVEL_PACK, ME_SP01_DATA and ME_FLIGHT_STAGE for display respawn");
        return;
    }
    at_flight_lift([](FlightLift& lift) {
        auto& session = lift.session;
        auto& streaming = *session.story().streaming;
        HostDisplay display;
        display.open("SP01b", std::getenv("ME_FLIGHT_STAGE"));
        const auto& spec = *campaign::chapter_for_id("SP01b");
        const auto& dir = display.resident.directory();
        std::vector<LevelStreamGate::Ticket> last(dir.levels.size());
        SceneBindingPlan plan({});
        auto frame = [&] {
            if (display.frame(session)) plan = SceneBindingPlan(display.scene.bindings);
            session.sync_bindings(plan);
            CHECK(session.bindings_complete());
            std::vector<LevelStreamGate::Ticket> tickets(last.size());
            for (const auto* c : display.resident.visible()) {
                CHECK(c->published && c->complete);
                tickets[c->level] = c->ticket;
            }
            for (size_t i = 0; i < tickets.size(); ++i) {
                const auto& l = dir.levels[i];
                if (!l.vertices.bytes) continue;
                const bool expected = spec.persistent == l.name || streaming.level_visible(l.name);
                CHECK(bool(tickets[i]) == expected);
                if (expected && last[i]) CHECK_EQ(tickets[i], last[i]);
            }
            last.swap(tickets);
            CHECK(!display.draws().empty());
        };
        lift.corridor();
        CHECK_EQ(lift.fired(kLiftTouch), 1);
        frame();
        const auto before = last;
        auto* victim = lift.pawn();
        CHECK(lift.w.event(victim, "Suicide"));
        for (int tick = 0; tick < 200; ++tick) {
            idle_tick(session, tick);
            frame();
        }
        CHECK(lift.pawn() && lift.pawn() != victim && lift.w.is_live(lift.pawn()));
        CHECK_EQ(lift.fired(kLiftTouch), 0);
        CHECK(before == last);
    });
}

TEST(me_flight_continue_during_private_load) {
    at_flight_lift([](FlightLift& lift) {
        auto& story = lift.session.story();
        auto& stream = *story.streaming;
        stream.set_slice_units(32);
        const std::string level = "Escape_St1_Art";
        CHECK(stream.request(level, true));
        CHECK(stream.request("Escape_St1_Bac", true));
        lift.ticks(3);
        CHECK(!stream.arrivals_idle());
        std::string error;
        if (!lift.session.resume_checkpoint("Chase_SoftLanding", error)) throw std::runtime_error(error);
        CHECK(story.active_checkpoint() == "Chase_SoftLanding");
        lift.ticks(5);
        CHECK(stream.arrivals_idle() && !stream.stats().failed);
        for (const std::string name : {level, std::string("Escape_St1_Bac")}) {
            CHECK(!stream.level_loaded(name) && !stream.state().wants_loaded(name));
            CHECK(!story.scene.collision.level(name));
        }
    });
}

TEST(me_flight_death_during_private_load) {
    at_flight_lift([](FlightLift& lift) {
        auto& story = lift.session.story();
        auto& stream = *story.streaming;
        stream.set_slice_units(32);
        const std::string level = "Escape_St1_Art";
        CHECK(!stream.level_loaded(level));
        CHECK(stream.request(level, true));
        lift.ticks(3);
        CHECK(stream.state().find(level)->pending && !stream.level_visible(level));
        lift.die();
        CHECK(!stream.aborted() && !stream.stats().failed);
        CHECK(lift.pawn() && lift.w.is_live(lift.pawn()));
        CHECK_EQ(story.scene.collision.level(level) != nullptr, stream.level_loaded(level));
        CHECK(stream.release_request(level));
        lift.ticks(15);
        CHECK(!stream.level_loaded(level) && !stream.state().find(level)->pending);
        CHECK(!story.scene.collision.level(level));
    });
}

// The PC loads every visible script level again after a death, so no counter of
// a life before is left. Mark the counters of the levels and let her respawn.
void script_levels_forget_a_life(const char* chapter, const char* stage) {
    const char* data = std::getenv("ME_SP01_DATA");
    if (!stage) return;
    if (!data) throw std::runtime_error("the stage requires ME_SP01_DATA");
    constexpr int32_t mark = 77;
    size_t marked = 0;
    for (const auto& point : campaign::chapter_for_id(chapter)->checkpoints) {
        if (point.name == "ChaseFlyby") continue;
        Sp01VitaSession session;
        Sp01VitaOptions opt;
        opt.chapter = chapter;
        opt.language = "FRA";
        opt.root = data;
        opt.stage = stage;
        std::string why;
        if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
            !session.resume_checkpoint(point.name, why)) throw std::runtime_error(point.name + ": " + why);
        take_zone_swap(session, point.name);
        auto& story = session.story();
        const auto each_counter = [&](auto visit) {
            const auto& lk = story.scene.world.linker();
            for (size_t i = 0; i < lk.packages().size(); ++i) {
                const auto& name = lk.packages()[i]->name();
                const auto lower = NameTable::lower(name);
                if ((lower.find("_spt") == lower.npos && lower.find("_lw") == lower.npos) ||
                    !story.streaming->level_visible(name)) continue;
                for (auto* op : lk.package_exports(i)) {
                    if (!op || !op->cls || !op->props) continue;
                    if (op->cls->path() == "Engine.SeqAct_Switch") {
                        auto* rows = reinterpret_cast<ScriptArray*>(op->props + apt::find_property(op->cls, "Indices")->offset);
                        if (rows->num > 0) visit(name, static_cast<int32_t*>(rows->data));
                    } else if (auto* count = apt::find_property(op->cls, "TriggerCount"))
                        visit(name, reinterpret_cast<int32_t*>(op->props + count->offset));
                }
            }
        };
        for (int life = 0; life < 2; ++life) {
            each_counter([&](const std::string&, int32_t* value) { *value = mark, ++marked; });
            CHECK(story.reload_last_checkpoint());
            std::map<std::string, int> left;
            each_counter([&](const std::string& level, int32_t* value) { left[level] += *value == mark; });
            for (const auto& [level, count] : left) {
                if (count) std::printf("    %s life %d: %s keeps %d counters\n", point.name.c_str(), life, level.c_str(), count);
                CHECK_EQ(count, 0);
            }
            for (int tick = 0; tick < 30; ++tick) idle_tick(session, tick);
        }
    }
    CHECK(marked > 0);
}

TEST(me_edge_script_levels_forget_a_life) { script_levels_forget_a_life("SP01a", std::getenv("ME_SP01_STAGE")); }
TEST(me_flight_script_levels_forget_a_life) { script_levels_forget_a_life("SP01b", std::getenv("ME_FLIGHT_STAGE")); }

// The squad of the lift comes from one-shot events. The PC loads the script
// levels again after a death, so it comes back each time the player does.
TEST(me_flight_lift_squad_comes_back_after_a_death) {
    at_flight_lift([](FlightLift& lift) {
        // What the renderer keeps from frame to frame must follow the new objects.
        auto& session = lift.session;
        std::vector<SceneBinding> bindings;
        std::string why;
        if (!load_scene_bindings(session.zone_scene_path(session.target_zone_index()), &bindings, &why) ||
            !session.load_characters(why)) throw std::runtime_error(why);
        SceneBindingPlan plan(bindings);
        const auto draw = [&] {
            session.sync_bindings(plan);
            CHECK(session.bindings_complete());
            if (!session.capture_characters(why)) throw std::runtime_error(why);
        };
        for (int life = 0; life < 3; ++life) {
            draw();
            CHECK(lift.policemen().empty());
            CHECK_NEAR(lift.door(), 8448.f, .5f);
            CHECK_EQ(lift.fired(kLiftTouch), 0);
            CHECK_EQ(lift.fired(kLiftRemote), 0);  // its level is not loaded again, script resets it
            lift.corridor();
            std::printf("    life %d: %zu policemen, door at %.1f\n", life, lift.policemen().size(), double(lift.door()));
            CHECK_EQ(lift.policemen().size(), 3u);
            CHECK_NEAR(lift.door(), 8372.f, .5f);
            CHECK_EQ(lift.fired(kLiftTouch), 1);
            CHECK_EQ(lift.fired(kLiftRemote), 1);
            draw();
            lift.die();
        }
    });
}

// The player presses the button and dies in the lift. Its event is one-shot
// too: without the reload the chapter could not go on.
TEST(me_flight_lift_button_works_after_a_death_and_leads_to_the_plaza) {
    at_flight_lift([](FlightLift& lift) {
        auto& streaming = *lift.session.story().streaming;
        for (int life = 0; life < 2; ++life) {
            lift.corridor();
            lift.enter();
            CHECK_EQ(lift.fired(kLiftButton), 0);
            lift.ticks(3, MeCross);
            lift.ticks(2);
            std::printf("    life %d: move %d\n", life, lift.move());
            CHECK_EQ(lift.move(), 39);
            float widest = lift.door();
            for (int i = 0; i < 100; ++i) {
                lift.ticks(1);
                widest = std::min(widest, lift.door());
            }
            CHECK_EQ(lift.fired(kLiftButton), 1);
            // Matinee plays the opening backwards, from where it ended.
            std::printf("    life %d: door from %.1f to %.1f\n", life, double(widest), double(lift.door()));
            CHECK(widest > 8371.5f);
            CHECK_NEAR(lift.door(), 8448.f, .5f);
            if (!life) lift.die();
        }
        int arrived = -1;
        for (int i = 0; i < 60 * 30 && arrived < 0; ++i) {
            lift.ticks(1);
            if (streaming.level_visible("Escape_St1") && !streaming.level_loaded("Escape_R1")) arrived = i;
        }
        const auto at = lift.w.get_vec(lift.pawn(), "Location");
        std::printf("    Avenue after %d ticks, player at %.0f %.0f %.0f\n", arrived, double(at.x), double(at.y),
                    double(at.z));
        CHECK(arrived >= 0);
        CHECK(at.z > 3800.f);  // from 3325: the lift takes the player up
        lift.w.kismet()->notify_touch(lift.w.linker().resolve(lift.w.world_info()->package, 2216), lift.pawn(), true);
        lift.ticks(300);
        CHECK(streaming.level_visible("Escape_Plaza") && !streaming.level_loaded("Escape_St1"));
        CHECK(!streaming.stats().failed);
    });
}

// The second lift starts again from its checkpoint, some ticks after it was given.
static void lift_starts_again(int after, bool death) {
    at_flight_lift([&](FlightLift& lift) {
        auto& story = lift.session.story();
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        for (int i = 0; i < 300 && story.active_checkpoint() != "Elev_R1-St1"; ++i) lift.ticks(1);
        lift.ticks(after);
        CHECK(story.active_checkpoint() == "Elev_R1-St1");
        auto* victim = lift.pawn();
        std::printf("    ends at %.1f\n", double(lift.w.get_vec(victim, "Location").z));
        if (death) CHECK(lift.w.event(victim, "Suicide"));
        else CHECK(story.reload_last_checkpoint());
        float lowest = 1e9f, highest = 0;
        for (int i = 0; i < 700; ++i) {
            lift.ticks(1);
            if (!lift.pawn() || lift.pawn() == victim) continue;
            const float z = lift.w.get_vec(lift.pawn(), "Location").z;
            if (i % 50 == 0) std::printf("    %d: %.1f move %d %s\n", i, double(z), lift.move(), story.active_checkpoint().c_str());
            lowest = std::min(lowest, z);
            highest = std::max(highest, z);
        }
        CHECK(lowest > 3300.f);
        CHECK(highest > 4200.f);
        // The doors of the cabin opened on the way up. They stay open, and he walks out.
        std::printf("    cabin door at %.1f\n", double(lift.door()));
        CHECK_NEAR(lift.door(), 8372.f, .5f);
        lift.put(lift.w.get_vec(lift.pawn(), "Location"), -16384);
        lift.ticks(60, 0, true);
        CHECK(lift.w.get_vec(lift.pawn(), "Location").y < 48300.f);
    });
}

// The speed of a mover is the way it went in the tick, and TdMove_Jump.StartMove adds that of the Base to a jump.
// The lift of the game holds her while it rises, so the test lets her go first.
TEST(me_flight_a_jump_in_the_second_lift_has_the_speed_of_the_lift) {
    at_flight_lift([&](FlightLift& lift) {
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        auto& w = lift.w;
        auto* cabin = w.get_object(lift.pawn(), "Base");
        CHECK(cabin);
        if (!cabin) return;
        const auto height = [&] { return w.get_vec(cabin, "Location").z; };
        float rise = 0;
        const auto tick = [&](uint32_t buttons) {
            const float before = height();
            lift.ticks(1, buttons);
            rise = (height() - before) * 30.f;
            CHECK_NEAR(w.get_vec(cabin, "Velocity").z, rise, .1f);
        };
        for (int i = 0; i < 300 && rise < 100; ++i) tick(0);
        // bForceStartPos: the track starts at 0.1 s, so the first tick goes that way too.
        CHECK_NEAR(rise, 928.f / 5.f * 4.f, .3f);
        tick(0);
        CHECK_NEAR(rise, 928.f / 5.f, .1f);
        w.set_bool(lift.pawn(), "bLockBase", false);
        w.set_bool(lift.pawn(), "bAllowMoveChange", true);
        for (int i = 0; i < 10 && lift.move() == 1; ++i) tick(MeL1);
        const float jump = w.get_vec(lift.pawn(), "Velocity").z;
        std::printf("    move %d leaves at %.1f, the lift rises at %.1f\n", lift.move(), double(jump), double(rise));
        CHECK(lift.move() == 11 && jump > 700.f && jump < 630.f + rise + 1.f);
        for (int i = 0; i < 200 && rise > 0; ++i) tick(0);
        CHECK(rise == 0.f);
    });
}

// The roll-up door of the mall comes down behind the chase. The PC pushes her to the floor, then the script of the door
// says stop (bStopOnEncroach), and the door waits until she is out. Without the push it sank through her, and every step
// of hers began inside it: a player who came late stood there for 100 ticks with the stick forward.
struct MallDoor {
    FlightLift& game;
    World& w = game.w;
    Object* door = game.named("Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.InterpActor_1");
    Object* leaf = w.get_object(door, "CollisionComponent");

    float edge() const {
        Vec3 low{}, high{};
        CHECK(game.session.story().scene.collision.component_box(leaf, &low, &high));
        return low.z;
    }
    Vec3 here() const { return w.get_vec(game.pawn(), "Location"); }
    float top() const { return here().z + w.get_float(w.get_object(game.pawn(), "CylinderComponent"), "CollisionHeight"); }
    // She crouches in the doorway with the edge just over her head.
    void under_it() {
        CHECK(w.get_bool(door, "bStopOnEncroach"));
        game.ticks(30);
        const float open = edge();
        game.put({11375, 65800, 349.15f}, 16384);
        for (int i = 0; i < 90 && edge() == open; ++i) game.ticks(1, 0, i < 30);  // the touch closes it a second later
        CHECK(edge() < open);
        game.put({11800, 68688, 349.15f}, 0);
        game.ticks(30, MeL2);
        CHECK_EQ(game.move(), 15);
        game.put({11915, 68688, 320.15f}, 0);
        for (int i = 0; i < 300 && edge() > top() + 2; ++i) game.ticks(1, MeL2);
    }
};

template <class Run>
void at_mall_door(Run run) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    MallDoor mall{game};
    mall.under_it();
    run(mall);
}

TEST(me_flight_the_door_of_the_mall_waits_for_a_late_player) {
    at_mall_door([](MallDoor& mall) {
        auto& game = mall.game;
        float deepest = 0;
        for (int i = 0; i < 45; ++i) {
            game.ticks(1, MeL2);
            deepest = std::max(deepest, mall.top() - mall.edge());
        }
        const float held = mall.edge();
        std::printf("    she waits at %.2f, the door at %.2f, %.3f into her at most\n", double(mall.top()), double(held), double(deepest));
        CHECK(game.move() == 15 && mall.here().x > 11900 && mall.here().x < 11930);
        CHECK(deepest < .1f);
        CHECK(held > 377 && held < 379);  // her height over the floor, 256 + 2 * 61

        int out = 0, still = 0;
        for (; out < 60 && mall.here().x < 11960; ++out) {
            const float x = mall.here().x;
            game.ticks(1, MeL2, true);
            still += mall.here().x - x < 1;
        }
        std::printf("    out after %d ticks, %d without a step\n", out, still);
        CHECK(out < 25);
        CHECK(still <= 3);  // from rest
        game.ticks(5, 0, true);
        CHECK(mall.edge() < 330);  // it goes to where its track is
    });
}

// InterpActor.EncroachingOn stops the door only while it comes towards her: its new place (0x00c1304e, put back at
// 0x00c13778) against hers. Its track runs on, and once the middle of the door would be under hers the script lets it go.
TEST(me_flight_the_door_of_the_mall_waits_no_longer_than_its_script) {
    at_mall_door([](MallDoor& mall) {
        int waits = 0;
        for (float before = mall.edge(); waits < 120; ++waits, before = mall.edge()) {
            mall.game.ticks(1, MeL2);
            if (mall.edge() < before - 10) break;
        }
        std::printf("    let go after %d ticks, the door at %.2f, she at %.2f\n", waits, double(mall.edge()), double(mall.here().z));
        CHECK(waits > 50 && waits < 62);  // 61 units of her height at 1.1 units in a tick
        CHECK_NEAR(mall.w.get_vec(mall.door, "Location").z, 317.3f, 1.2f);  // her middle on the floor
    });
}

// A recording of the real game: she crouches at (11915, 68688) and nobody touches the pad. The door rests on her for 55
// ticks, falls through her in one tick, and four pushes put her out of the doorway, unhurt. The pushes need the hull of
// the door: a line that starts inside one gets its normal from its own way.
TEST(me_flight_the_door_of_the_mall_puts_her_out_as_on_the_pc) {
    at_mall_door([](MallDoor& mall) {
        const auto door = [&] { return mall.w.get_vec(mall.door, "Location").z; };
        const auto health = [&] {
            const auto* p = mall.game.pawn()->cls->find_prop(names().make("Health"));
            int32_t v = 0;
            std::memcpy(&v, mall.game.pawn()->props + p->offset, sizeof v);
            return v;
        };
        const int before = health();
        for (int i = 0; i < 30 && door() > 378.1f; ++i) mall.game.ticks(1, MeL2);
        CHECK_NEAR(door(), 378.067566f, 1e-4f);
        int rest = 0;
        for (; rest < 120; ++rest) {
            mall.game.ticks(1, MeL2);
            if (door() < 370) break;
        }
        CHECK_EQ(rest, 55);
        CHECK_NEAR(door(), 317.082214f, 1e-4f);
        const float pc[][2] = {{11915.0947f, 68688.2578f}, {11912.1914f, 68718.1172f}, {11909.29f, 68747.9766f}, {11906.3877f, 68777.8281f},
                               {11876.5859f, 68777.8359f}, {11876.5859f, 68777.8359f}};
        for (const auto& want : pc) {
            const Vec3 at = mall.here();
            std::printf("    door %.3f, she %.3f %.3f %.3f, on the PC %.3f %.3f\n", double(door()), double(at.x), double(at.y), double(at.z), double(want[0]), double(want[1]));
            CHECK(std::fabs(at.x - want[0]) < .01f && std::fabs(at.y - want[1]) < .01f);
            mall.game.ticks(1, MeL2);
        }
        mall.game.ticks(100, MeL2);
        const Vec3 at = mall.here();
        CHECK(std::fabs(at.x - 11876.5859f) < .01f && std::fabs(at.y - 68777.8359f) < .01f && std::fabs(at.z - 320.150024f) < .01f);
        CHECK(mall.game.move() == 15 && health() == before);
        CHECK_NEAR(door(), 255.998993f, .01f);
    });
}

// She is put against the wall under the roof with the cranes (Escape_St1), as the recorder did it in the real game.
struct FenceFall {
    FlightLift& game;
    World& w = game.w;
    FenceFall(FlightLift& lift, Vec3 from, Vec3 speed, bool on_the_wall) : game(lift) {
        game.ticks(420);  // the lift opens, before that the game refuses the moves of her hands
        game.put({11110, 48900, 3700}, -16384);
        game.ticks(60);
        game.put(from, -16384);
        actor_set_physics(w, game.pawn(), 2);
        set_move(2);
        if (on_the_wall) {
            set_move(5);
            actor_set_physics(w, game.pawn(), 12);
        }
        w.set_vec(game.pawn(), "Location", from);
        w.set_vec(game.pawn(), "Velocity", speed);
    }
    void set_move(uint8_t move) {
        w.event_parms(game.pawn(), "SetMove", [&](Function* fn, uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = move; });
    }
    Vec3 tick(int view, float forward, float strafe, bool jump) {
        w.set_rot(game.pc, "Rotation", {0, view, 0});
        take_zone_swap(game.session, "fence");
        PadSample pad{};
        pad.dt = 1.f / 30;
        pad.buttons = jump ? MeL1 : 0;
        pad.ly = uint8_t(128 - std::lround(forward * 128));
        pad.lx = uint8_t(128 + std::lround(strafe * 127));
        CHECK(game.session.tick_pad(pad));
        return w.get_vec(game.pawn(), "Location");
    }
};

// Three falls in front of the fence on the roof with the cranes, recorded in the real game (30 Hz, jump at tick 15). The
// top of the fence is an edge for her hands, at 3604.2. The roof behind it has a lower one, at 3508.2, which the PC never
// gives: the line that looks for it starts inside the fence.
TEST(me_flight_she_never_hangs_behind_the_fence_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
    struct Tick { int view; float forward, strafe; };
    struct Fall { const char* name; Vec3 from, speed; Tick first[6]; float heights[6]; int catches, climbs; };
    const Fall falls[] = {
        {"past it, beside the wall", {11038.2666f, 47604.707f, 3615.62109f}, {0, -282.539032f, -496.36554f},
         {{47138, .9141f, .622f}, {48082, .9375f, .5591f}, {49026, .9609f, .5039f}, {-15568, .9766f, .4488f}, {-14684, .9844f, .3937f}, {-13920, .9844f, .4016f}},
         {3598.187f, 3578.975f, 3557.985f, 3535.218f, 3510.673f, 3484.351f}, -1, -1},
        {"the same away from the wall", {11095, 47604.707f, 3615.62109f}, {0, -282.539032f, -496.36554f},
         {{47138, .9141f, .622f}, {48082, .9375f, .5591f}, {49026, .9609f, .5039f}, {-15568, .9766f, .4488f}, {-14684, .9844f, .3937f}, {-13920, .9844f, .4016f}},
         {3604.2f, 3604.2f, 3604.2f, 3604.2f, 3604.2f, 3604.2f}, 1, 15},
        {"higher, beside the wall", {11038.2559f, 47603.8008f, 3639.93848f}, {0, -656.166565f, -433.821564f},
         {{48143, .9375f, .5591f}, {-16449, .9609f, .5039f}, {-15525, .9766f, .4488f}, {-14662, .9688f, .4803f}, {-15153, .9609f, .5118f}, {-15645, .9453f, .5433f}},
         {3624.589f, 3608.350f, 3604.2f, 3604.2f, 3604.2f, 3604.2f}, 3, 15}};
    for (const auto& fall : falls) {
        Sp01VitaSession session;
        flight_at(session, data, stage, "Elev_R1-St1");
        FlightLift game{session};
        FenceFall her(game, fall.from, fall.speed, false);
        int caught = -1, climbs = -1;
        for (int i = 0; i < 40; ++i) {
            const auto& t = fall.first[std::min(i, 5)];
            const Vec3 at = her.tick(i < 6 ? t.view : -16384, t.forward, t.strafe, i >= 15 && i < 28);
            if (i < 6) std::printf("    %s: tick %d at %.3f %.3f %.3f move %d, on the PC z %.3f\n", fall.name, i, double(at.x), double(at.y), double(at.z), game.move(), double(fall.heights[i]));
            if (i < 6) CHECK_NEAR(at.z, fall.heights[i], .1f);
            if (game.move() == 3 && caught < 0) caught = i;
            if (game.move() == 10 && climbs < 0) climbs = i;
        }
        CHECK_EQ(caught, fall.catches);
        std::printf("    %s: hangs at tick %d, climbs at tick %d\n", fall.name, caught, climbs);
        CHECK_EQ(climbs, fall.climbs);
    }
}

// The jump key goes down in the tick in which she meets the wall. The wall jump still takes. On her way down her hands find
// the fence, she slips off it five ticks later and falls. The same recording, 30 Hz.
TEST(me_flight_a_wall_jump_on_the_last_tick_of_the_wall_run_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
    struct Tick { int view; float forward, strafe; int jump; float z; int move; };
    const Tick pc[] = {
        {46194, 0.8828f, 0.6772f, 1, 3664.01f, 12}, {47138, 0.9141f, 0.622f, 1, 3680.20f, 12}, {48082, 0.9375f, 0.5591f, 1, 3694.61f, 12},
        {49026, 0.9609f, 0.5039f, 1, 3707.25f, 12}, {-15568, 0.9766f, 0.4488f, 1, 3718.10f, 12}, {-14684, 0.9844f, 0.3937f, 1, 3727.18f, 12},
        {-13920, 0.9844f, 0.4016f, 1, 3734.48f, 12}, {-14007, 0.9766f, 0.4488f, 1, 3740.01f, 12}, {-14686, 0.9609f, 0.4882f, 1, 3743.75f, 12},
        {-15365, 0.9453f, 0.5354f, 1, 3745.72f, 12}, {-16044, 0.9375f, 0.5512f, 1, 3745.91f, 12}, {-16384, 0.9375f, 0.5512f, 1, 3744.32f, 12},
        {-16384, 0.9375f, 0.5512f, 1, 3740.95f, 12}, {-16384, 0.9375f, 0.5512f, 1, 3735.81f, 12}, {-16384, 0.9375f, 0.5512f, 1, 3728.89f, 12},
        {-16384, 0.9375f, 0.5512f, 0, 3720.19f, 12}, {-16384, 0.9375f, 0.5512f, 1, 3709.71f, 12}, {-16384, 0.9375f, 0.5512f, 1, 3697.46f, 12},
        {-16384, 0.9375f, 0.5512f, 1, 3690.99f, 12}, {-16384, 0.9375f, 0.5512f, 1, 3676.07f, 2}, {-16384, 0.9375f, 0.5512f, 1, 3660.26f, 14},
        {-16384, 0.9375f, 0.5512f, 1, 3643.56f, 14}, {-16384, 0.9375f, 0.5512f, 1, 3625.97f, 14}, {-16384, 0.9375f, 0.5512f, 1, 3607.50f, 14},
        {-16384, 0.9375f, 0.5512f, 1, 3604.20f, 14}, {-16384, 0.9375f, 0.5512f, 1, 3599.13f, 2}, {-16384, 0.9453f, 0.5512f, 1, 3592.27f, 2}};
    Sp01VitaSession session;
    flight_at(session, data, stage, "Elev_R1-St1");
    FlightLift game{session};
    FenceFall her(game, {11038.2666f, 47635.8906f, 3646.0459f}, {0, -654.023376f, -426.37204f}, true);
    int tick = 0;
    for (const auto& t : pc) {
        const Vec3 at = her.tick(t.view, t.forward, t.strafe, t.jump);
        std::printf("    tick %d at %.3f %.3f %.3f move %d, on the PC z %.2f move %d\n", tick++, double(at.x), double(at.y), double(at.z), game.move(), double(t.z), t.move);
        CHECK_NEAR(at.z, t.z, .1f);
        CHECK_EQ(game.move(), t.move);
    }
}

// The kick glitch of the speedrunners. TdMove_MeleeWallrun ends with SetMove(MOVE_Walking) and asks for no ground. So for one
// tick she walks on nothing, and a jump that is pressed for the next tick is a jump from the ground. Recorded in the real
// game: the whole of it hangs on one tick, at 30 Hz and at 60 Hz. Whatever finds out sooner that there is no floor, reads the
// button later or puts two ticks together takes it away.
struct KickGlitch {
    FlightLift& game;
    int hz;
    bool console = false;  // she falls in steps of 1/60 s, as me_main.cpp sets it
    uint32_t held = 0;
    float frame = 0;  // seconds, when the frames have no even length
    float kept = me_fall_step;
    KickGlitch(FlightLift& g, int rate, bool as_console) : game(g), hz(rate), console(as_console) { me_fall_step = console ? 1.f / 60 : 0.f; }
    ~KickGlitch() { me_fall_step = kept; }
    void set(uint8_t physics, uint8_t move) {
        actor_set_physics(game.w, game.pawn(), physics);
        game.w.event_parms(game.pawn(), "SetMove", [&](Function* fn, uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = move; });
    }
    void ticks(int count, bool forward = true) {
        for (int i = 0; i < count; ++i) {
            take_zone_swap(game.session, "kick");
            PadSample pad{};
            pad.dt = frame > 0 ? frame : 1.f / hz;
            pad.buttons = held;
            pad.ly = forward ? 0 : 128;
            CHECK(game.session.tick_pad(pad));
            std::vector<Object*> cops;  // nobody shoots at her in the record
            for (auto* a : game.w.actors())
                if (game.w.is_live(a) && a != game.pawn() && a->path().find("BotPawn") != std::string::npos) cops.push_back(a);
            for (auto* a : cops) game.w.destroy(a);
        }
    }
    // A notch of the mouse wheel: the PC reads its press and its release before the same tick (0x00417d08).
    void notch() {
        player_script_exec(game.w, game.pc, "Jump");
        player_script_exec(game.w, game.pc, "StopJump");
        ticks(1);
    }
    bool is(const char* what, int move, uint8_t physics, Vec3 at, float speed, float within) const {
        const Vec3 now = game.w.get_vec(game.pawn(), "Location"), v = game.w.get_vec(game.pawn(), "Velocity");
        const float off = std::max({std::fabs(now.x - at.x), std::fabs(now.y - at.y), std::fabs(now.z - at.z)});
        const int mode = game.w.get_byte(game.pawn(), "Physics");
        const bool good = game.move() == move && mode == physics && off < within && std::fabs(v.z - speed) < within * 30;
        std::printf("    %d Hz%s %s: move %d physics %d at %.3f %.3f %.3f speed %.2f, on the PC %d %d %.3f %.3f %.3f %.2f%s\n", hz, console ? " console" : "",
                    what, game.move(), mode, double(now.x), double(now.y), double(now.z), double(v.z), move, physics, double(at.x), double(at.y), double(at.z), double(speed), good ? "" : " <<");
        return good;
    }
};

TEST(me_flight_a_wall_kick_lets_her_jump_in_the_air_for_one_tick_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Elev_R1-St1");
    FlightLift game{session};
    for (int i = 0; i < 480; ++i) game.ticks(1);
    // The place on the tick on which she walks on nothing, and one tick later without and with a jump.
    const struct { int hz; bool console; int walks; Vec3 at; float speed; Vec3 falls; float falls_at; Vec3 jumps; float jumps_at; float within; } records[] = {
        {30, false, 24, {11361.1162f, 47604.6523f, 2918.52026f}, -1685.41785f, {11374.999f, 47604.6289f, 2918.25537f}, -29.1088562f,
         {11375.2197f, 47604.5273f, 2938.63159f}, 576.679565f, .02f},
        {60, false, 50, {11366.499f, 47604.168f, 2909.92822f}, -1690.13062f, {11372.1172f, 47603.7539f, 2909.92822f}, 0,
         {11373.5908f, 47603.8867f, 2920.20605f}, 603.339722f, .02f},
        {30, true, 24, {11361.1162f, 47604.6523f, 2918.52026f}, -1685.41785f, {11374.999f, 47604.6289f, 2918.25537f}, -29.1088562f,
         {11375.2197f, 47604.5273f, 2938.63159f}, 576.679565f, 25.f}};  // the fall in shorter steps ends some units beside the record
    for (const auto& pc : records) {
        KickGlitch her(game, pc.hz, pc.console);
        const int m = pc.hz / 30;
        for (const int press : {pc.walks - 1, pc.walks, pc.walks + 1, pc.walks + 2, -1}) {  // ticks after the kick, -1 the wheel
            her.held = 0;
            her.set(2, 2);
            game.put({11108, 48830, 3700}, -17500);
            game.w.set_float(game.pawn(), "EnterFallingHeight", 3700);
            her.ticks(45 * m, false);
            const int32_t health = 100;
            std::memcpy(game.pawn()->props + game.pawn()->cls->find_prop(names().make("Health"))->offset, &health, sizeof health);
            game.w.set_vec(game.pawn(), "Velocity", {-62, -555, 0});
            her.ticks(10 * m);
            const bool wheel = press < 0, taken = wheel || press == pc.walks + 1;
            int kicks = 0;
            for (int t = 0; t < 18 * m + pc.walks + 2; ++t) {  // from the jump on
                const int k = t - 18 * m;                      // from the kick on
                her.held = (t < 2 * m || (!wheel && k >= press) ? MeL1 : 0) | (k >= 0 && k < 3 * m ? MeSquare : 0);
                if (wheel && k > 0) her.notch();
                else her.ticks(1);
                kicks += game.move() == 62;
                if (k == pc.walks) CHECK(her.is("on nothing", 1, 1, pc.at, pc.speed, pc.within));
            }
            CHECK_EQ(kicks, pc.walks);
            const std::string what = wheel ? "the wheel" : "jump at " + std::to_string(press);
            CHECK(her.is(what.c_str(), taken ? 11 : 2, 2, taken ? pc.jumps : pc.falls, taken ? pc.jumps_at : pc.falls_at, pc.within));
        }
    }
}

// Two of them between the glass towers of The Edge, as in the runs: wall, kick, jump, the other wall, kick, jump, the first wall.
TEST(me_edge_two_wall_kicks_and_jumps_between_the_towers_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE");
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("SWAT_Response", why)) throw std::runtime_error(why);
    FlightLift game{session};
    struct Seen { int tick, move; uint8_t physics; Vec3 at; float speed; };
    const Seen pc[] = {
        {7, 4, 12, {-25314.9766f, 1820.11023f, 7280.10889f}, -140.00975f}, {8, 62, 2, {-25289.9512f, 1807.49292f, 7273.61963f}, -221.343735f},
        {30, 1, 1, {-24739.3926f, 1529.90942f, 6681.06445f}, -1394.71265f}, {31, 11, 2, {-24711.4082f, 1515.75403f, 6701.17578f}, 576.679565f},
        {34, 5, 12, {-24627.4492f, 1473.28601f, 6749.56836f}, 405.055359f}, {38, 62, 2, {-24510.959f, 1466.58679f, 6795.67383f}, 334.325714f},
        {62, 1, 1, {-23754.3496f, 1825.16187f, 6551.12988f}, -945.654663f}, {63, 11, 2, {-23719.8672f, 1825.56702f, 6571.24072f}, 576.650269f},
        {64, 4, 12, {-23685.3848f, 1825.97217f, 6586.80713f}, 466.992157f}, {80, 4, 12, {-23173.5625f, 1825.98877f, 6697.90479f}, 29.6484356f}};
    KickGlitch settle(game, 30, false);
    settle.ticks(200, false);
    for (const bool console : {false, true}) {
        KickGlitch her(game, 30, console);
        const Vec3 start{-25500, 1800, 7270};
        her.held = 0;
        her.set(2, 2);
        game.put(start, 1100);
        game.w.set_float(game.pawn(), "EnterFallingHeight", start.z);
        her.set(2, 11);
        actor_set_physics(game.w, game.pawn(), 2);
        game.w.set_vec(game.pawn(), "Location", start);
        game.w.set_vec(game.pawn(), "Velocity", {690, 75, 250});
        const auto* want = std::begin(pc);
        for (int t = 0; want != std::end(pc); ++t) {
            if (t == 31 || t == 63) game.w.set_rot(game.pc, "Rotation", {0, t == 31 ? -5000 : 5000, 0});
            her.held = ((t >= 31 && t < 35) || (t >= 63 && t < 67) ? MeL1 : 0) | ((t >= 8 && t < 11) || (t >= 38 && t < 41) ? MeSquare : 0);
            her.ticks(1);
            if (t != want->tick) continue;
            const std::string what = "tick " + std::to_string(t);
            // In the shorter steps of the console she can meet the next wall in the tick of the jump. She flies as far.
            if (console && (t == 34 || t == 63)) {
                CHECK(game.w.get_vec(game.pawn(), "Velocity").z > 350);
                her.is(what.c_str(), want->move, want->physics, want->at, want->speed, 25.f);
            } else CHECK(her.is(what.c_str(), want->move, want->physics, want->at, want->speed, console ? 25.f : .02f));
            ++want;
        }
    }
}

// The assist auto_kick_glitch: a jump button that is held through the kick counts as pressed in that one tick, and in no other.
struct AutoKickGlitch {
    explicit AutoKickGlitch(bool on) { me_auto_kick_glitch = on; }
    ~AutoKickGlitch() { me_auto_kick_glitch = false; }
};

TEST(me_flight_auto_kick_glitch_presses_a_held_jump_in_the_one_tick) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Elev_R1-St1");
    FlightLift game{session};
    for (int i = 0; i < 240; ++i) game.ticks(1);
    KickGlitch her(game, 30, true);
    struct Try { int walks = -1, kicks = 0, jumps = 0, wall_jumps = 0; double window = 0, after = 0; float up = 0; Vec3 at{}; };
    // Jump off the roof, kick after .6 s. The jump button: held all the time, let go and pressed at a tick of the kick (press >= 0),
    // or let go (-1). Seed 0: even frames. Else each frame takes 33, 34, 50 or 67 ms, as when the console drops one.
    constexpr int Held = -2;
    const auto play = [&](int press, unsigned seed) {
        Try out;
        her.frame = 0;
        her.held = 0;
        her.set(2, 2);
        game.put({11108, 48830, 3700}, -17500);
        game.w.set_float(game.pawn(), "EnterFallingHeight", 3700);
        her.ticks(45, false);
        const int32_t health = 100;
        std::memcpy(game.pawn()->props + game.pawn()->cls->find_prop(names().make("Health"))->offset, &health, sizeof health);
        game.w.set_vec(game.pawn(), "Velocity", {-62, -555, 0});
        her.ticks(10);
        std::minstd_rand dice(seed);
        double clock = 0, kicked = 0;
        for (int t = 0, k = -1; t < 60 && (out.walks < 0 || k < out.walks + 1); ++t) {
            if (k < 0 && clock > .59 && game.move() == 5) k = 0, kicked = clock;
            else if (k >= 0) ++k;
            constexpr float lengths[] = {.033f, .034f, .050f, .067f};
            her.frame = seed ? lengths[dice() >> 8 & 3] : 0;
            her.held = (t < 2 || press == Held || (press >= 0 && k >= press) ? MeL1 : 0) | (k >= 0 && k < 3 ? MeSquare : 0);
            const int before = game.move();
            her.ticks(1);
            const double length = seed ? her.frame : 1. / 30;
            clock += length;
            out.kicks += game.move() == 62;
            if (out.walks >= 0 && k == out.walks + 1) out.window = length;
            if (out.walks < 0 && before == 62 && game.move() == 1) out.walks = k, out.after = clock - kicked;
            if (k > 0 && before != 11 && game.move() == 11) ++out.jumps;
            if (game.move() == 12) ++out.wall_jumps;
        }
        out.up = game.w.get_vec(game.pawn(), "Velocity").z;
        out.at = game.w.get_vec(game.pawn(), "Location");
        return out;
    };
    const auto same = [](const Try& a, const Try& b) { return a.at.x == b.at.x && a.at.y == b.at.y && a.at.z == b.at.z && a.up == b.up; };
    double shortest = 1, longest = 0;
    int least = 99, most = 0;
    for (unsigned seed = 0; seed < 13; ++seed) {
        const auto held = play(Held, seed);
        CHECK(held.walks > 0);
        CHECK_EQ(held.jumps, 0);  // without the assist a held button stays a held button
        const auto exact = play(held.walks + 1, seed), early = play(held.walks, seed), late = play(held.walks + 2, seed);
        AutoKickGlitch on(true);
        const auto helped = play(Held, seed), open = play(-1, seed), pressed = play(held.walks + 1, seed);
        std::printf("    seed %u: she walks at tick %d, %.0f ms after the kick, the window is %.0f ms: jumps held %d, early %d, exact %d, late %d; assist: held %d, let go %d, up %.1f\n",
                    seed, held.walks, held.after * 1000, held.window * 1000, held.jumps, early.jumps, exact.jumps, late.jumps, helped.jumps, open.jumps, double(helped.up));
        CHECK_EQ(early.jumps, 0);
        CHECK_EQ(exact.jumps, 1);
        CHECK_EQ(late.jumps, 0);
        CHECK_EQ(helped.jumps, 1);
        CHECK_EQ(open.jumps, 0);
        CHECK(same(helped, exact));  // the same jump as with the button
        CHECK(same(pressed, exact));
        CHECK_EQ(helped.wall_jumps, 0);
        shortest = std::min(shortest, held.window), longest = std::max(longest, held.window);
        least = std::min(least, held.walks), most = std::max(most, held.walks);
    }
    std::printf("    windows of %.0f to %.0f ms, %d to %d ticks after the kick\n", shortest * 1000, longest * 1000, least, most);
    CHECK(shortest < .04 && longest > .06);  // the frames of all lengths were in the one tick
}

TEST(me_edge_auto_kick_glitch_chains_with_the_jump_held) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE");
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("SWAT_Response", why)) throw std::runtime_error(why);
    FlightLift game{session};
    KickGlitch settle(game, 30, false);
    settle.ticks(200, false);
    // Jump is held from before the first wall to the end. The player only kicks on each wall and looks at the other one.
    for (const bool assist : {false, true}) for (const bool console : {false, true}) for (const unsigned seed : {0u, 1u, 2u, 3u}) {
        AutoKickGlitch on(assist);
        KickGlitch her(game, 30, console);
        const Vec3 start{-25500, 1800, 7270};
        her.held = 0;
        her.ticks(1);  // a new pawn does not take a button that was down before her
        her.set(2, 2);
        game.put(start, 1100);
        game.w.set_float(game.pawn(), "EnterFallingHeight", start.z);
        her.set(2, 11);
        actor_set_physics(game.w, game.pawn(), 2);
        game.w.set_vec(game.pawn(), "Location", start);
        game.w.set_vec(game.pawn(), "Velocity", {690, 75, 250});
        std::minstd_rand dice(seed);
        int kicks = 0, chained = 0, wall_jumps = 0, last_side = 0;
        std::string way;
        for (int t = 0, on_wall = 0; t < 170; ++t) {
            const int before = game.move();
            if (before == 4 || before == 5) last_side = before;
            on_wall = before == 4 || before == 5 ? on_wall + 1 : 0;
            constexpr float lengths[] = {.033f, .034f, .050f, .067f};
            her.frame = seed ? lengths[dice() >> 8 & 3] : 0;
            her.held = MeL1 | (on_wall == (kicks ? 3 : 1) ? MeSquare : 0);
            her.ticks(1);
            const int now = game.move();
            if (now == before) continue;
            way += " " + std::to_string(now) + "@" + std::to_string(t);
            kicks += now == 62;
            wall_jumps += now == 12;
            if (now == 2 && kicks) break;  // past the walls, or without the jump
            if (before == 1 && kicks) {
                const float up = game.w.get_vec(game.pawn(), "Velocity").z;
                if (up < 350) break;
                ++chained;
                game.w.set_rot(game.pc, "Rotation", {0, last_side == 4 ? -5000 : 5000, 0});
            }
        }
        const Vec3 at = game.w.get_vec(game.pawn(), "Location");
        std::printf("    assist %d%s seed %u: %d kicks, %d jumps in the air, %d wall jumps, to %.0f %.0f %.0f:%s\n", assist, console ? " console" : "", seed,
                    kicks, chained, wall_jumps, double(at.x), double(at.y), double(at.z), way.c_str());
        if (assist) CHECK(chained >= 2);
        else CHECK_EQ(chained, 0);
        CHECK_EQ(wall_jumps, 0);
    }
}

// Three jumps while she goes round the outside corner of a ledge (Chase_SolarPanels), recorded in the real game at 30 Hz.
// The pull up starts on top of the corner clip, and for five ticks the weights of both mix the way that she goes. The first
// jump comes so early that this lets her fall in front of the ledge. With the pull up alone she stands on the roof.
TEST(me_flight_a_jump_in_a_ledge_corner_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
    struct Seen { int tick, move; Vec3 at; };  // the tick after the jump key goes down
    const struct { int press; Seen pc[3]; } jumps[] = {
        {29, {{6, 10, {9031.6123f, 38458.9727f, 4141.44824f}}, {18, 10, {9025.1875f, 38390.3164f, 4177.55957f}}, {32, 2, {9025.03711f, 38386.4453f, 4089.08252f}}}},
        {41, {{4, 10, {9036.72168f, 38511.3047f, 4122.43262f}}, {19, 10, {9036.72168f, 38497.4844f, 4209.44873f}}, {44, 10, {9040.61719f, 38454.8594f, 4290}}}},
        {53, {{2, 10, {9062.29395f, 38530.2656f, 4110.97656f}}, {22, 10, {9062.29297f, 38510.7305f, 4228.36133f}}, {42, 10, {9062.27344f, 38473.9453f, 4293.80371f}}}}};
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    const auto tick = [&](bool right, bool jump) {
        take_zone_swap(session, "corner");
        PadSample pad{};
        pad.dt = 1.f / 30;
        pad.lx = right ? 255 : 128;
        pad.buttons = jump ? MeL1 : 0;
        CHECK(session.tick_pad(pad));
        std::vector<Object*> shooters;  // the man in the helicopter is not part of the record
        for (auto* a : w.actors())
            if (w.is_live(a) && a != game.pawn() && a->path().find("BotPawn") != std::string::npos) shooters.push_back(a);
        for (auto* a : shooters) w.destroy(a);
    };
    for (int i = 0; i < 60; ++i) tick(false, false);
    for (const auto& jump : jumps) {
        actor_set_physics(w, game.pawn(), 2);
        w.event_parms(game.pawn(), "SetMove", [&](Function* fn, uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = 2; });
        game.put({9025.3f, 38430, 4125.2f}, 0);
        w.set_rot(game.pc, "Rotation", {0, 0, 0});
        w.set_float(game.pawn(), "EnterFallingHeight", 4125.2f);
        w.set_vec(game.pawn(), "Velocity", {});
        for (int i = 0; i < 30; ++i) tick(false, false);
        CHECK_EQ(game.move(), 3);
        for (int i = 0; i < jump.press; ++i) tick(true, false);
        const auto* want = std::begin(jump.pc);
        for (int i = 0; want != std::end(jump.pc); ++i) {
            tick(i < 6, i < 6);
            if (i != want->tick) continue;
            const Vec3 now = w.get_vec(game.pawn(), "Location");
            const float off = std::max({std::fabs(now.x - want->at.x), std::fabs(now.y - want->at.y), std::fabs(now.z - want->at.z)});
            std::printf("    jump at %d, tick %d: %.3f %.3f %.3f move %d, on the PC %.3f %.3f %.3f move %d\n", jump.press, i, double(now.x),
                        double(now.y), double(now.z), game.move(), double(want->at.x), double(want->at.y), double(want->at.z), want->move);
            CHECK_EQ(game.move(), want->move);
            CHECK(off < .1f);
            ++want;
        }
    }
}

// She climbs over the fence of the roof with the cranes (Escape_St1) and looks to her left, recorded in the real game at 30 Hz.
// Her body follows the view when the script lets the camera go. Her path stays straight while the mesh follows her legs. After
// that it turns with her body, two ticks behind, and a wall lets her slide.
TEST(me_flight_a_pull_up_over_a_fence_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Elev_R1-St1");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(420);  // the lift opens, before that the game refuses the moves of her hands
    game.put({11110, 48900, 3700}, -16384);
    game.ticks(60);
    game.put({11038.2559f, 47603.8008f, 3639.93848f}, -16384);
    actor_set_physics(w, game.pawn(), 2);
    w.event_parms(game.pawn(), "SetMove", [&](Function* fn, uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = 2; });
    w.set_vec(game.pawn(), "Location", {11038.2559f, 47603.8008f, 3639.93848f});
    w.set_vec(game.pawn(), "Velocity", {0, -656.166565f, -433.821564f});
    const auto tick = [&](int view, bool jump, uint8_t aside = 128) {
        w.set_rot(game.pc, "Rotation", {0, view, 0});
        take_zone_swap(session, "fence");
        PadSample pad{};
        pad.dt = 1.f / 30;
        pad.buttons = jump ? MeL1 : 0;
        pad.lx = aside;
        pad.ly = aside == 128 ? 6 : 2;
        CHECK(session.tick_pad(pad));
        return w.get_vec(game.pawn(), "Location");
    };
    for (int i = 0; i < 15; ++i) tick(i ? -16384 : 48143, false);
    CHECK_EQ(game.move(), 3);
    w.set_vec(game.pawn(), "Location", {11038.0869f, 47604.625f, 3604.19995f});  // .17 beside it, by the way of her fall
    constexpr int views[] = {-15440, -14496, -13552, -13280, -13039, -12819, -12617, -12429, -12251, -12084};  // from tick 9
    constexpr struct { int tick; Vec3 at; int yaw; } pc[] = {
        {1, {11038.0869f, 47600.8984f, 3613.39844f}, -16384}, {8, {11038.0869f, 47575.0391f, 3678.05762f}, -16384},
        {14, {11038.0869f, 47529.0039f, 3706.97754f}, -16384}, {18, {11038.0869f, 47498.0391f, 3690.26855f}, -15811},
        {19, {11038.0869f, 47487.082f, 3682.5874f}, -15238}, {20, {11038.7002f, 47475.9062f, 3674.00293f}, -14665},
        {21, {11039.9473f, 47464.582f, 3674.00293f}, -14092}, {22, {11041.8408f, 47453.1758f, 3674.00293f}, -13519},
        {23, {11044.3896f, 47441.7617f, 3674.00293f}, -12946}, {24, {11047.5869f, 47441.4961f, 3674.00293f}, -12372},
        {25, {11051.4229f, 47441.4805f, 3674.00293f}, -12084}, {28, {11065.3936f, 47441.4492f, 3674.00293f}, -12084}};
    float worst = 0;
    const auto* want = std::begin(pc);
    for (int i = 0; want != std::end(pc); ++i) {
        const Vec3 now = tick(i < 9 ? -16384 : views[std::min(i - 9, 9)], i < 13);
        if (i != want->tick) continue;
        const int yaw = int(int16_t(w.get_rot(game.pawn(), "Rotation").yaw));
        const float off = std::max({std::fabs(now.x - want->at.x), std::fabs(now.y - want->at.y), std::fabs(now.z - want->at.z)});
        std::printf("    tick %d: %.3f %.3f %.3f yaw %d move %d, on the PC %.3f %.3f %.3f yaw %d\n", i, double(now.x), double(now.y),
                    double(now.z), yaw, game.move(), double(want->at.x), double(want->at.y), double(want->at.z), want->yaw);
        CHECK_EQ(game.move(), 10);
        CHECK(off < .1f);
        CHECK(std::abs(yaw - want->yaw) < 2);
        worst = std::max(worst, off);
        ++want;
    }
    std::printf("    at most %.4f from the PC\n", double(worst));
    // The move ends. The stick counts from the next tick on: along the wall first, then away from it.
    constexpr struct { Vec3 at, speed; } walk[] = {
        {{11070.1113f, 47441.4492f, 3674.00293f}, {141.533188f, 0.f, 0}}, {{11074.2285f, 47440.8984f, 3676.15283f}, {123.515617f, -16.5234356f, 0}},
        {{11077.8945f, 47440.9102f, 3677.15015f}, {109.980461f, 0.35156247f, 0}}, {{11081.249f, 47440.8711f, 3677.15015f}, {100.634758f, -1.17187488f, 0}},
        {{11084.3906f, 47440.8516f, 3677.15015f}, {94.2480392f, -0.58593744f, 0}}, {{11087.3848f, 47440.8359f, 3677.15015f}, {89.8242111f, -0.46874997f, 0}},
        {{11120.7451f, 47437.9375f, 3677.15015f}, {84.0122375f, -90.0562592f, 0}}, {{11124.3037f, 47434.125f, 3677.15015f}, {106.757805f, -114.374992f, 0}},
        {{11128.6191f, 47429.5f, 3677.15015f}, {129.462875f, -138.749985f, 0}}, {{11133.6924f, 47424.0625f, 3677.15015f}, {152.19725f, -163.124985f, 0}},
        {{11139.5234f, 47417.8125f, 3677.15015f}, {174.931625f, -187.499985f, 0}}, {{11146.1123f, 47410.75f, 3677.15015f}, {197.666f, -211.874985f, 0}},
        {{11153.4531f, 47402.8828f, 3677.15015f}, {220.224594f, -236.01561f, 0}}, {{11161.4316f, 47394.332f, 3677.15015f}, {239.355453f, -256.523407f, 0}},
        {{11169.9521f, 47385.1992f, 3677.15015f}, {255.615219f, -273.984344f, 0}}, {{11178.9102f, 47375.5977f, 3677.15015f}, {268.740204f, -288.046844f, 0}},
        {{11188.21f, 47365.6289f, 3677.15015f}, {278.99411f, -299.062469f, 0}}, {{11197.7764f, 47355.375f, 3677.15015f}, {286.992157f, -307.617157f, 0}},
        {{11207.5508f, 47344.8984f, 3677.15015f}, {293.232391f, -314.296844f, 0}}, {{11217.4873f, 47334.2461f, 3677.15015f}, {298.095673f, -319.570282f, 0}},
        {{11227.5762f, 47323.4336f, 3677.15015f}, {302.665985f, -324.374969f, 0}}, {{11237.8154f, 47312.457f, 3677.15015f}, {307.177704f, -329.296844f, 0}},
        {{11248.207f, 47301.3203f, 3677.15015f}, {311.748016f, -334.101532f, 0}}, {{11258.749f, 47290.0195f, 3677.15015f}, {316.259735f, -339.023407f, 0}},
        {{11269.4434f, 47278.5547f, 3677.15015f}, {320.830048f, -343.945282f, 0}}, {{11280.29f, 47266.9297f, 3677.15015f}, {325.40036f, -348.749969f, 0}},
        {{11291.2871f, 47255.1406f, 3677.15015f}, {329.912079f, -353.671844f, 0}}, {{11302.4365f, 47243.1914f, 3677.15015f}, {334.482391f, -358.476532f, 0}},
        {{11313.7363f, 47231.0781f, 3677.15015f}, {338.99411f, -363.398407f, 0}}, {{11325.1885f, 47218.8047f, 3677.15015f}, {343.564423f, -368.203094f, 0}},
        {{11336.6924f, 47206.3672f, 3691.00024f}, {345.117157f, -373.124969f, 0}}, {{11348.3945f, 47193.8242f, 3693.15015f}, {351.064423f, -376.289032f, 0}}};
    worst = 0;
    int n = 29;
    for (const auto& on_pc : walk) {
        const Vec3 now = tick(-12084, false, 172), v = w.get_vec(game.pawn(), "Velocity");
        const float off = std::max({std::fabs(now.x - on_pc.at.x), std::fabs(now.y - on_pc.at.y), std::fabs(now.z - on_pc.at.z)});
        std::printf("    tick %d: %.3f %.3f %.3f speed %.2f %.2f move %d, on the PC %.3f %.3f %.3f speed %.2f %.2f\n", n++, double(now.x), double(now.y),
                    double(now.z), double(v.x), double(v.y), game.move(), double(on_pc.at.x), double(on_pc.at.y), double(on_pc.at.z), double(on_pc.speed.x), double(on_pc.speed.y));
        CHECK_EQ(game.move(), 1);
        worst = std::max(worst, off);
    }
    std::printf("    walking: at most %.4f from the PC\n", double(worst));
    CHECK(worst < .1f);
}

// A policeman follows the player into the lift and ends the game there, just
// after the lift has given its checkpoint.
TEST(me_flight_lift_carries_the_player_after_a_death_at_its_checkpoint) { lift_starts_again(26, true); }
// The menu, with the lift on its way up and the next checkpoint not reached.
TEST(me_flight_lift_carries_the_player_after_a_restart_on_its_way_up) { lift_starts_again(80, false); }

static bool menu_offers_restart(sp01::Session& story) {
    CHECK(story.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    const auto rows = story.hud()->state().items.size();
    CHECK(story.press_hud(MeHudKey::Circle) == MeHudAction::Resume);
    return rows == 2;  // to resume, to restart
}

// The lift holds the player from its button until the next level is there. A restart
// before that can leave the player held for good on the PC, see lift_lets_go. The menu does not offer it.
TEST(me_flight_menu_offers_no_restart_while_the_lift_holds_the_player) {
    at_flight_lift([](FlightLift& lift) {
        auto& story = lift.session.story();
        CHECK(menu_offers_restart(story));
        lift.corridor();
        CHECK(menu_offers_restart(story));
        lift.enter();
        CHECK(lift.w.get_bool(lift.pc, "bDisableLoadFromLastCheckpoint"));  // the script alone does not refuse it
        CHECK(menu_offers_restart(story));
        lift.ticks(3, MeCross);
        story.streaming->set_slice_units(512);  // the level needs longer than the ride, as on the PC
        const auto held = [&] { return !lift.w.get_bool(lift.pawn(), "bAllowMoveChange"); };
        int before = 0, refused = 0, ride = 0;
        for (; before < 300 && !held(); ++before) lift.ticks(1);
        for (; ride < 9000 && held(); ++ride) {
            refused += !menu_offers_restart(story);
            lift.ticks(1);
        }
        std::printf("    held %d ticks after the button, refused in %d of %d ticks, now %s\n", before, refused, ride,
                    story.active_checkpoint().c_str());
        CHECK(ride > 300);
        CHECK_EQ(refused, ride);  // the script allows it again in the tick in which the lift lets go
        CHECK(menu_offers_restart(story));
    });
}

// The PC, and ME_LIFT_RESTART_OFF here: a death leaves the level exchange of the lift running.
struct LiftRestartOff {
    bool before = std::exchange(sp01::lift_restart_off, true);
    ~LiftRestartOff() { sp01::lift_restart_off = before; }
};

// A death at the start of the ride, and a level that needs longer than the ride: the level
// script holds the player for good, on the PC too. The restart is then the way out.
TEST(me_flight_menu_frees_a_player_whom_the_lift_holds_for_good) {
    const LiftRestartOff as_on_the_pc;
    at_flight_lift([](FlightLift& lift) {
        auto& story = lift.session.story();
        const auto held = [&] { return !lift.w.get_bool(lift.pawn(), "bAllowMoveChange"); };
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        for (int i = 0; i < 300 && story.active_checkpoint() != "Elev_R1-St1"; ++i) lift.ticks(1);
        lift.ticks(20);
        story.streaming->set_slice_units(512);
        lift.die();
        int wait = 0, offered = 0, loading = 0;
        for (; wait < 9000 && story.active_checkpoint() != "Avenue"; ++wait) {
            const bool busy = !story.streaming->arrivals_idle() && !held();
            loading += busy;
            offered += busy && menu_offers_restart(story);
            lift.ticks(1);
        }
        std::printf("    Avenue after %d ticks, %d of them free while it loads, restart offered in %d\n", wait, loading, offered);
        CHECK(loading > 200);
        CHECK_EQ(offered, loading);
        lift.ticks(300);
        CHECK(held());
        CHECK(menu_offers_restart(story));
        CHECK(story.press_hud(MeHudKey::Start) == MeHudAction::Pause);
        story.press_hud(MeHudKey::Down);
        CHECK(story.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
        int until = 0;
        for (; until < 900 && held(); ++until) lift.ticks(1);
        std::printf("    free %d ticks after the restart\n", until);
        CHECK(until < 900);
        CHECK(story.active_checkpoint() == "Avenue");
    });
}

// A death or a restart while a lift holds the player and the next levels are still on their way, with
// the loading time of a console. She starts at her checkpoint with its levels, as after Continue.
enum class LiftMoment { FirstTick, Loading, LastTick };
static void lift_lets_go(FlightLift& lift, LiftMoment moment, bool death, const char* expected, int last = 0) {
    auto& story = lift.session.story();
    auto& w = lift.w;
    const auto held = [&] { return lift.pawn() && !w.get_bool(lift.pawn(), "bAllowMoveChange"); };
    story.streaming->set_slice_units(512);
    for (int i = 0; i < 300 && !held(); ++i) lift.ticks(1);
    CHECK(held());
    int ride = 0;
    if (moment == LiftMoment::Loading)
        for (; ride < 9000 && (story.active_checkpoint() != expected || !me_loading_level(w)); ++ride) lift.ticks(1);
    if (moment == LiftMoment::LastTick) for (; ride < last; ++ride) lift.ticks(1);
    CHECK(held());
    CHECK(story.active_checkpoint() == expected);

    auto* victim = lift.pawn();
    if (death) CHECK(w.event(victim, "Suicide"));
    else CHECK(story.reload_last_checkpoint());
    int wait = 0;
    for (; wait < 3000 && (!lift.pawn() || lift.pawn() == victim); ++wait) lift.ticks(1);
    std::printf("    %s: %d ticks held, %d until the new start\n", expected, ride, wait);
    CHECK(wait < 3000);
    CHECK(story.active_checkpoint() == expected);
    const auto levels = sp01::restore_levels(w, sp01::checkpoint(w, expected));
    for (const std::string level : campaign::chapter_for_id("SP01b")->sublevels)
        if (std::find(levels.begin(), levels.end(), level) != levels.end()) CHECK(story.streaming->level_visible(level));
        else if (moment != LiftMoment::FirstTick && !std::strcmp(expected, "Elev_R1-St1")) CHECK(!story.streaming->level_loaded(level));
}
// She rides again, the lift lets go once, and nothing holds her or takes the floor afterwards.
static void rides_up(FlightLift& lift, float top) {
    const auto held = [&] { return !lift.w.get_bool(lift.pawn(), "bAllowMoveChange"); };
    lift.ticks(3);
    CHECK(held());
    int ride = 0;
    for (; ride < 400 && held(); ++ride) lift.ticks(1);
    std::printf("    free after %d ticks\n", ride);
    CHECK(ride < 400);
    for (int i = 0; i < 600; ++i) {
        lift.ticks(1);
        CHECK(!held());
    }
    CHECK(lift.w.get_vec(lift.pawn(), "Location").z > top);
}
// The checkpoint is still the one before the lift, and so is the world: the lift has forgotten her.
static void stays_below(FlightLift& lift, const char* expected) {
    auto& story = lift.session.story();
    const auto levels = sp01::restore_levels(lift.w, sp01::checkpoint(lift.w, expected));
    for (int i = 0; i < 300; ++i) {
        lift.ticks(1);
        CHECK(story.active_checkpoint() == expected);
        CHECK(lift.w.get_bool(lift.pawn(), "bAllowMoveChange"));
        for (size_t k = 1; k < levels.size(); ++k) CHECK(story.streaming->level_visible(levels[k]));
    }
}
// How many ticks the second lift holds her with slow levels. The PC clears the flag of the script and lets her go in one
// tick, so nothing in the world announces the last held tick: an undisturbed ride counts it.
static int second_lift_holds() {
    int ride = 0;
    at_flight_lift([&](FlightLift& lift) {
        const auto held = [&] { return !lift.w.get_bool(lift.pawn(), "bAllowMoveChange"); };
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        lift.session.story().streaming->set_slice_units(512);
        for (int i = 0; i < 300 && !held(); ++i) lift.ticks(1);
        for (; ride < 9000 && held(); ++ride) lift.ticks(1);
    });
    return ride;
}
static void second_lift_lets_go(LiftMoment moment, bool death) {
    const int last = moment == LiftMoment::LastTick ? second_lift_holds()-1 : 0;
    if (last < 0) return;  // no data, at_flight_lift said so
    at_flight_lift([&](FlightLift& lift) {
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        const bool before = moment == LiftMoment::FirstTick;
        lift_lets_go(lift, moment, death, before ? "Chase_SolarPanels" : "Elev_R1-St1", last);
        if (!before) return rides_up(lift, 4200.f);
        stays_below(lift, "Chase_SolarPanels");
        lift.corridor();  // she can take it again
        lift.enter();
        lift.ticks(3, MeCross);
        for (int i = 0; i < 9000 && lift.session.story().active_checkpoint() != "Avenue"; ++i) lift.ticks(1);
        lift.ticks(30);
        CHECK(lift.session.story().active_checkpoint() == "Avenue");
        CHECK(lift.w.get_bool(lift.pawn(), "bAllowMoveChange"));
        CHECK(lift.w.get_vec(lift.pawn(), "Location").z > 4200.f);
    });
}
TEST(me_flight_lift_lets_go_after_a_restart_on_its_first_tick) { second_lift_lets_go(LiftMoment::FirstTick, false); }
TEST(me_flight_lift_lets_go_after_a_death_while_it_loads) { second_lift_lets_go(LiftMoment::Loading, true); }
TEST(me_flight_lift_lets_go_after_a_restart_while_it_loads) { second_lift_lets_go(LiftMoment::Loading, false); }
// The lift has asked for a next level that is not there yet, and all levels of her checkpoint still stand, though one
// is to go: nothing to wait for. The new start comes in that tick, before the old world plays on. Found by a review.
TEST(me_flight_lift_restart_leaves_no_tick_to_the_old_world) {
    at_flight_lift([](FlightLift& lift) {
        auto& story = lift.session.story();
        auto& w = lift.w;
        auto& stream = *story.streaming;
        const auto levels = sp01::restore_levels(w, sp01::checkpoint(w, story.active_checkpoint()));
        std::vector<std::string> hers, others;
        for (const std::string level : campaign::chapter_for_id("SP01b")->sublevels)
            (std::find(levels.begin(), levels.end(), level) != levels.end() ? hers : others).push_back(level);
        const auto rest = [&] {
            return std::count_if(others.begin(), others.end(), [&](const auto& level) { return stream.level_loaded(level); });
        };
        lift.corridor();
        for (const auto& level : others) stream.release_request(level);
        for (int i = 0; i < 900 && rest(); ++i) lift.ticks(1);
        lift.enter();
        lift.ticks(3, MeCross);
        for (int i = 0; i < 300 && w.get_bool(lift.pawn(), "bAllowMoveChange"); ++i) lift.ticks(1);
        CHECK(!w.get_bool(lift.pawn(), "bAllowMoveChange"));
        for (const auto& level : others) stream.release_request(level);
        std::printf("    checkpoint %s, %zu levels of hers, %d others there\n", story.active_checkpoint().c_str(), hers.size(), int(rest()));
        CHECK(!hers.empty() && !others.empty());
        CHECK_EQ(int(rest()), 0);
        for (const auto& level : hers) CHECK(stream.level_visible(level));
        if (hers.empty() || others.empty()) return;
        stream.set_slice_units(1);
        CHECK(stream.request(others.front(), true));
        CHECK(stream.release_request(hers.back()));

        auto* old = lift.pawn();
        CHECK(w.event(w.get_object(w.world_info(), "Game"), "ResetLevel"));
        CHECK(w.get_bool(w.world_info(), "bReloadScriptLevels"));
        const int frame = w.frame();
        int waits = 0;
        for (; waits < 3000 && w.frame() == frame; ++waits) lift.ticks(1);
        std::printf("    the world goes on after %d ticks\n", waits);
        CHECK(!w.get_bool(w.world_info(), "bReloadScriptLevels"));
        CHECK(lift.pawn() && lift.pawn() != old);
    });
}
TEST(me_flight_lift_lets_go_after_a_restart_on_its_last_tick) { second_lift_lets_go(LiftMoment::LastTick, false); }

static void first_lift_lets_go(LiftMoment moment, bool death) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "RPA_Lower");
    FlightLift lift{session};
    const auto take = [&] {
        lift.ticks(60);
        lift.put({5782, 5610, 10720}, 0);
        lift.ticks(5);
        lift.ticks(3, MeCross);
        lift.ticks(100);
        lift.put({6058, 5592, 10720}, -16384);
        lift.ticks(5);
        lift.ticks(3, MeCross);
    };
    take();
    if (moment == LiftMoment::FirstTick) {
        lift_lets_go(lift, moment, death, "RPA_Lower");
        stays_below(lift, "RPA_Lower");
        take();
    } else {
        lift_lets_go(lift, moment, death, "Office");
        return rides_up(lift, 12300.f);
    }
    for (int i = 0; i < 300 && lift.w.get_bool(lift.pawn(), "bAllowMoveChange"); ++i) lift.ticks(1);
    for (int i = 0; i < 9000 && !lift.w.get_bool(lift.pawn(), "bAllowMoveChange"); ++i) lift.ticks(1);
    lift.ticks(30);
    CHECK(session.story().active_checkpoint() == "Office");
    CHECK(lift.w.get_bool(lift.pawn(), "bAllowMoveChange"));
    CHECK(lift.w.get_vec(lift.pawn(), "Location").z > 12300.f);
}
TEST(me_flight_first_lift_lets_go_after_a_restart_on_its_first_tick) { first_lift_lets_go(LiftMoment::FirstTick, false); }
TEST(me_flight_first_lift_lets_go_after_a_death_while_it_loads) { first_lift_lets_go(LiftMoment::Loading, true); }

// The pause of the PC has no restart: a player whom the lift holds for good leaves for the menu and continues.
TEST(me_flight_quit_and_continue_free_a_player_whom_the_lift_holds_for_good) {
    const LiftRestartOff as_on_the_pc;
    std::string saved;
    at_flight_lift([&](FlightLift& lift) {
        auto& story = lift.session.story();
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        for (int i = 0; i < 300 && story.active_checkpoint() != "Elev_R1-St1"; ++i) lift.ticks(1);
        lift.ticks(20);
        story.streaming->set_slice_units(512);
        lift.die();
        for (int wait = 0; wait < 9000 && story.active_checkpoint() != "Avenue"; ++wait) lift.ticks(1);
        lift.ticks(300);
        CHECK(!lift.w.get_bool(lift.pawn(), "bAllowMoveChange"));  // held for good
        saved = story.active_checkpoint();
    });
    if (saved.empty()) return;
    CHECK(saved == "Avenue");  // DefaultGame.ini lists it, so the PC saves it
    // She starts in the cabin and the lift goes up again. The level above comes sooner, then later than the lift.
    for (const int units : {0, 512}) {
        Sp01VitaSession session;
        flight_at(session, std::getenv("ME_SP01_DATA"), std::getenv("ME_FLIGHT_STAGE"), saved);
        if (units) session.story().streaming->set_slice_units(units);
        FlightLift lift{session};
        const auto held = [&] { return !lift.w.get_bool(lift.pawn(), "bAllowMoveChange"); };
        int first = -1, last = -1, calm = 0, until = 0;
        for (; until < 9000 && calm < 300; ++until) {
            lift.ticks(1);
            if (held()) first = first < 0 ? until : first, last = until;
            calm = last >= 0 && !held() && session.story().streaming->arrivals_idle() ? calm + 1 : 0;
        }
        const auto from = lift.w.get_vec(lift.pawn(), "Location");
        std::printf("    units %d: held from tick %d to %d, stopped at %d, now at %.0f %.0f %.0f\n", units, first, last, until, double(from.x),
                    double(from.y), double(from.z));
        CHECK(until < 9000);
        CHECK(from.z > 3800.f);
        lift.put(from, -16384);
        float far = 0.f, high = from.z;
        for (int i = 0; i < 90; ++i) {
            lift.ticks(1, i >= 45 && i < 50 ? MeL1 : 0, true);
            const auto at = lift.w.get_vec(lift.pawn(), "Location");
            far = std::max(far, std::hypot(at.x - from.x, at.y - from.y)), high = std::max(high, at.z);
        }
        std::printf("    went %.0f, rose %.0f\n", double(far), double(high - from.z));
        CHECK(far > 200.f);
        CHECK(high > from.z + 30.f);  // another move than running: the lift forbids it to a held player
    }
}

TEST(me_flight_menu_offers_the_restart_at_every_checkpoint) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    for (const auto& point : campaign::chapter_for_id("SP01b")->checkpoints) {
        if (point.name == "Start") continue;
        if (point.name == "ChaseFlyby" && !std::filesystem::exists(std::filesystem::path(stage) / "E1" / "zone.levels")) {
            std::printf("    ChaseFlyby skipped (E1 absent)\n");
            continue;
        }
        Sp01VitaSession session;
        flight_at(session, data, stage, std::string(point.name));
        std::printf("    %s\n", std::string(point.name).c_str());
        CHECK(menu_offers_restart(session.story()));
    }
}

// The first lift takes the player up again from the Office checkpoint. Kate's cutscene starts in front of
// it. When it goes on after a restart, one of its events puts the player on a rig, in a wall of the lift.
static void first_lift_starts_again(bool cutscene, bool death, bool walk) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    FlightLift lift{session};
    const auto playing = [&] {
        for (auto* seq : lift.w.kismet()->sequences())
            for (auto* op : lift.w.kismet()->sequence_objects(seq))
                if (op && op->path().rfind("Escape_Off_CS.", 0) == 0 && op->cls->path() == "Engine.SeqAct_Interp" &&
                    lift.w.get_bool(op, "bActive")) return true;
        return false;
    };
    lift.ticks(240);
    if (cutscene) {  // walk through its trigger, in front of the lift
        lift.put({6010, 5700, 12381}, 32768);
        lift.ticks(330, 0, true);
    } else {
        lift.put({5698, 5690, 12381}, 32768);
        lift.ticks(60);
    }
    CHECK(session.story().active_checkpoint() == "Office");
    CHECK_EQ(playing(), cutscene);
    auto* victim = lift.pawn();
    if (death) CHECK(lift.w.event(victim, "Suicide"));
    else CHECK(session.story().reload_last_checkpoint());
    float lowest = 1e9f, highest = 0;
    for (int i = 0; i < 400; ++i) {
        lift.ticks(1, 0, walk);
        if (!lift.pawn() || lift.pawn() == victim) continue;
        const Vec3 at = lift.w.get_vec(lift.pawn(), "Location");
        if (i % 50 == 0) std::printf("    %d: %.1f %.1f %.1f move %d\n", i, double(at.x), double(at.y), double(at.z), lift.move());
        lowest = std::min(lowest, at.z);
        highest = std::max(highest, at.z);
    }
    CHECK(lowest > 10690.f);
    CHECK(highest > 12370.f);
    lift.ticks(60, 0, true);
    CHECK(lift.w.get_vec(lift.pawn(), "Location").x < 5900.f);
}

TEST(me_flight_first_lift_starts_again_after_a_restart) { first_lift_starts_again(false, false, false); }
TEST(me_flight_first_lift_starts_again_after_a_restart_walking) { first_lift_starts_again(false, false, true); }
TEST(me_flight_first_lift_starts_again_after_a_death) { first_lift_starts_again(false, true, false); }
TEST(me_flight_first_lift_starts_again_after_a_death_walking) { first_lift_starts_again(false, true, true); }
TEST(me_flight_first_lift_starts_again_after_a_restart_in_a_cutscene) { first_lift_starts_again(true, false, false); }
TEST(me_flight_first_lift_starts_again_after_a_death_in_a_cutscene_walking) { first_lift_starts_again(true, true, true); }

namespace {

Object* office_actor(World& w) {
    for (Object* a : w.actors())
        if (a && a->package && a->package->name() == "Escape_Off_Spt") return a;
    throw std::runtime_error("no actor in the office");
}

Object* spawn_actor(World& w, const char* cls, Object* owner = nullptr) {
    std::string why;
    if (auto* a = w.spawn(w.linker().find_class(cls), owner, Name{}, {}, {}, nullptr, &why)) return a;
    throw std::runtime_error("spawn: " + why);
}

// By name: a freed address can serve again.
bool script_made(Sp01VitaSession& session, Name name) {
    bool found = false;
    session.runtime().vm->for_each_created([&](Object& o) { found |= o.name == name && o.outer && o.outer->cls &&
        names().str(o.outer->cls->name) == "Level"; });
    return found;
}

void die_once(Sp01VitaSession& session) {
    CHECK(session.story().reload_last_checkpoint());
    for (int tick = 0; tick < 5; ++tick) idle_tick(session, tick);
}

// What script made and still holds, and the actors that are alive.
struct ScriptObjects {
    size_t objects = 0, bytes = 0, actors = 0;
    std::map<std::string, int> classes;
    ScriptObjects(World& w, Vm& vm) : actors(w.actors().size()) {
        vm.for_each_created([&](Object& o) {
            ++objects;
            bytes += sizeof o + size_t(o.props_size);
            ++classes[o.cls->path()];
        });
    }
    void print(const std::string& where) const {
        std::printf("    %s: %zu actors, %zu script objects, %zu bytes\n", where.c_str(), actors, objects, bytes);
    }
};

// The original keeps a few small actors that nobody destroys: the emitter for
// slides of each pawn that ended, the AI teams of each start, and components
// that script made in the persistent level. Everything else must stay flat; a
// fight differs a little from one life to the next.
void check_flat(const ScriptObjects& first, const ScriptObjects& last, size_t bytes) {
    static const std::set<std::string> kept = {
        "TdGame.TdEmitter", "Engine.ParticleSystemComponent", "Engine.SpriteComponent", "Engine.ArrowComponent",
        "TdGame.AITeam", "TdGame.TdParticleSystemComponent"};
    for (const auto& [name, count] : last.classes) {
        const auto it = first.classes.find(name);
        const int before = it == first.classes.end() ? 0 : it->second;
        if (count <= before) continue;
        std::printf("      %s: %d, then %d\n", name.c_str(), before, count);
        if (!kept.count(name)) CHECK(count <= before + before / 20 + 1);
    }
    CHECK(last.actors <= first.actors + first.actors / 50);
    CHECK(last.bytes <= first.bytes + bytes);
}

}  // namespace

// What script makes for an actor of a level leaves with that level, without a
// call to script.
TEST(me_flight_spawned_actors_leave_with_their_level) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto& w = session.story().scene.world;
    Object* owner = office_actor(w);
    Object* global = spawn_actor(w, "Engine.TeamInfo");
    Object* local = spawn_actor(w, "Engine.TeamInfo", owner);
    Object* child = spawn_actor(w, "Engine.TeamInfo", local);
    CHECK(global->outer == w.world_info()->outer);
    CHECK(local->outer == owner->outer && child->outer == owner->outer);
    w.set_object(global, "Instigator", local);
    // Controller.Destroyed ends its PlayerReplicationInfo.
    Object* controller = spawn_actor(w, "Engine.AIController", owner);
    Object* info = spawn_actor(w, "Engine.PlayerReplicationInfo");
    w.set_object(controller, "PlayerReplicationInfo", info);
    CHECK(controller->outer == owner->outer);
    for (int tick = 0; tick < 5; ++tick) idle_tick(session, tick);
    const Name made[] = {local->name, child->name, controller->name};
    for (const auto& name : made) CHECK(script_made(session, name));
    CHECK(w.get_object(global, "Instigator") == local);
    die_once(session);
    for (const auto& name : made) CHECK(!script_made(session, name));
    CHECK(w.is_live(global) && !w.get_object(global, "Instigator"));
    CHECK(w.is_live(info));
    check_no_script_gap(w);
}

// The factories of a level make their policemen in the persistent level, as on
// the PC. When the level leaves, its actions end them (RemoveFromWorld
// 0x00b85110, CleanUp 0x01254e30). Before, they fell for ever through the floor
// that had left with the street.
TEST(me_flight_policemen_leave_with_the_team_of_their_level) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Avenue");
    auto& w = session.story().scene.world;
    auto& streaming = *session.story().streaming;
    auto& kismet = *w.kismet();
    std::vector<Object*> factories;
    for (auto* seq : kismet.sequences())
        for (auto* op : kismet.sequence_objects(seq))
            if (op && op->package && op->package->name() == "Escape_St1_Spt" && apt::is_a(op, "SeqAct_TdActorFactory"))
                factories.push_back(op);
    CHECK(factories.size() > 1);
    const auto policemen = [&] {
        std::vector<Object*> out;
        for (auto* a : w.actors()) if (a->is_a(w.linker().find_class("TdGame.TdBotPawn"))) out.push_back(a);
        return out;
    };
    const auto team_of = [&](Object* pawn) { return w.get_object(w.get_object(pawn, "Controller"), "Team"); };
    const auto made_here = [&](Object* pawn) {
        for (auto* op : factories) if (w.get_object(op, "Team") && w.get_object(op, "Team") == team_of(pawn)) return true;
        return false;
    };
    std::vector<Object*> men;
    for (size_t next = 0; next < factories.size() && men.size() < 3; ++next) {
        kismet.activate_input(factories[next], 0);
        for (int tick = 0; tick < 40 + 4*11; ++tick) idle_tick(session, tick);  // 11 ticks set up each man
        men.clear();
        for (auto* pawn : policemen()) if (made_here(pawn)) men.push_back(pawn);
    }
    std::printf("    %zu factories, %zu policemen\n", factories.size(), men.size());
    CHECK(men.size() >= 3);
    // What hangs on them: controller, weapon, team.
    std::vector<Name> leave;
    const auto expect = [&](Object* actor) { if (actor) leave.push_back(actor->name); };
    Object* free_man = men.back();
    men.pop_back();
    for (auto* pawn : men) {
        CHECK(pawn->outer == w.world_info()->outer);
        expect(pawn), expect(w.get_object(pawn, "Controller")), expect(w.get_object(pawn, "Weapon"));
        expect(team_of(pawn));
    }
    CHECK(leave.size() == men.size() * 4);
    // One is far away, one is in no team any more, as the dead are.
    w.set_vec(men.front(), "Location", {3000.f, 72000.f, 400.f});
    auto* controller = w.get_object(free_man, "Controller");
    w.call_with_object(team_of(free_man), names().make("RemoveMember"), controller, "RemoveMember");
    const Name stays = free_man->name;
    const auto alive = [&](Name name) {
        return std::any_of(w.actors().begin(), w.actors().end(), [&](Object* a) { return a->name == name; });
    };
    for (const auto& name : leave) CHECK(alive(name));
    const auto before = destroy_reads;
    // The way to the Plaza (as after the lift): the street leaves.
    kismet.notify_touch(w.linker().resolve(w.world_info()->package, 2216),
                        w.get_object(w.local_player()->controller(), "Pawn"), true);
    int left = -1;
    for (int tick = 0; tick < 600 && left < 0; ++tick) {
        idle_tick(session, tick);
        if (streaming.level_visible("Escape_St1_Spt")) for (const auto& name : leave) CHECK(alive(name));
        else left = tick;
    }
    std::printf("    the street leaves at tick %d\n", left);
    CHECK(left >= 0);
    for (const auto& name : leave) {
        if (alive(name)) std::printf("    still here: %s\n", names().str(name).c_str());
        CHECK(!alive(name));
    }
    CHECK(alive(stays));
    // The end of an actor looks at the events that can hear it, and for the
    // actor near the end of the lists. It does not read them all.
    const auto ended = destroy_reads.actors - before.actors;
    const auto events = destroy_reads.events - before.events, slots = destroy_reads.slots - before.slots;
    std::printf("    %llu actors ended: %llu events read of %zu, %llu slots read of %zu\n", (unsigned long long)ended,
                (unsigned long long)events, kismet.events().size(), (unsigned long long)slots, w.actors().size());
    CHECK(ended >= leave.size());
    CHECK(events * 10 < ended * kismet.events().size());
    CHECK(slots < ended * w.actors().size());
    for (int tick = 0; tick < 60; ++tick) idle_tick(session, tick);
    CHECK(!streaming.level_loaded("Escape_St1_Spt") && !streaming.stats().failed);
    check_no_script_gap(w);
}

// A man joins the team of his factory at the end of his setup. When the level
// leaves before, he goes with it too, and does not stay hidden in the game.
TEST(me_flight_level_takes_the_policeman_it_sets_up) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "After_Office");
    auto& w = session.story().scene.world;
    auto& kismet = *w.kismet();
    const std::string level = "Escape_Off-R1_Spt.TheWorld.PersistentLevel";
    auto* factory = w.linker().find(level + ".Main_Sequence.SeqAct_TdActorFactory_0");
    CHECK(factory);
    kismet.activate_input(factory, 0);
    for (int tick = 0; tick < 5; ++tick) idle_tick(session, tick);
    auto* pawn = w.get_object(factory, "DeferPawn");
    CHECK(w.is_live(pawn));
    if (!w.is_live(pawn)) return;
    auto* controller = w.get_object(pawn, "Controller");
    CHECK(w.is_live(controller));
    kismet.clean_up_level(w.linker().find(level));
    CHECK(!w.is_live(pawn) && !w.is_live(controller));
    for (int tick = 0; tick < 60; ++tick) idle_tick(session, tick);
    for (auto* actor : w.actors())
        CHECK(!w.is_live(actor) || !actor->is_a(w.linker().find_class("TdGame.TdBotPawn")) ||
              w.get_object(w.get_object(actor, "Controller"), "Team") != w.get_object(factory, "Team"));
    CHECK(!w.get_object(factory, "DeferPawn") && !w.get_bool(factory, "bIsSpawning"));
}

// The two waves of After_Office have two ways to start: a delay and a trigger.
// Both ways are taken in play. A factory whose men live does not make them again
// (0x00e11d1c, 0x0125b92c); it can once they have all died.
TEST(me_flight_a_wave_comes_once_while_its_policemen_live) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "After_Office");
    auto& w = session.story().scene.world;
    auto& kismet = *w.kismet();
    auto* factory = w.linker().find("Escape_Off-R1_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_0");
    CHECK(factory);
    const auto men = [&] {
        std::vector<Object*> out;
        for (auto* a : w.actors())
            if (a->is_a(w.linker().find_class("TdGame.TdBotPawn")) && w.is_live(a) && apt::property(a, "Health").as<int32_t>(PropKind::Int) > 0) out.push_back(a);
        return out;
    };
    const auto spawn = [&] {
        kismet.activate_input(factory, 0);
        for (int tick = 0; tick < 30 + 4*11; ++tick) {  // 11 ticks set up each man
            w.set_bool(w.local_player()->controller(), "bGodMode", true);  // she stands still in front of them
            idle_tick(session, tick);
        }
        return men().size();
    };
    const size_t before = men().size(), wave = 4;
    CHECK_EQ(spawn(), before + wave);
    CHECK_EQ(spawn(), before + wave);
    auto* team = w.get_object(factory, "Team");
    CHECK(team);
    size_t killed = 0;
    for (auto* pawn : men())
        if (auto* controller = w.get_object(pawn, "Controller"); controller && w.get_object(controller, "Team") == team) {
            CHECK(w.event(pawn, "Suicide"));
            if (++killed == wave - 1) {
                idle_tick(session, 0);
                CHECK_EQ(spawn(), before + 1);
            }
        }
    CHECK_EQ(killed, wave);
    idle_tick(session, 0);
    CHECK(!w.get_bool(factory, "bIsSpawning"));
    CHECK_EQ(spawn(), before + wave);
    // Disable ends the action, and with it the count.
    kismet.activate_input(factory, 2);
    idle_tick(session, 0);
    CHECK(!w.get_bool(factory, "bIsSpawning"));
    kismet.activate_input(factory, 1);
    CHECK_EQ(spawn(), before + 2 * wave);
    check_no_script_gap(w);
}

// Actors of a level that use the same animation tree each work on a copy. The
// tree itself stays in its package for the next level, so it points to no one.
TEST(me_flight_placed_actors_copy_their_animation_tree) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto& w = session.story().scene.world;
    const auto* mesh = w.linker().find_class("Engine.SkeletalMeshComponent");
    const std::set<Object*> actors(w.actors().begin(), w.actors().end());
    std::vector<Object*> placed;
    Object* shared = nullptr;
    for (Object* o : w.linker().objects()) {
        if (!o || !o->package || !o->is_a(mesh) || !actors.count(o->outer)) continue;
        placed.push_back(o);
        if (!shared) shared = w.get_object(o, "AnimTreeTemplate");
    }
    CHECK(shared && placed.size() > 1);
    std::set<Object*> seen;
    for (Object* o : placed) {
        // Flight has one such actor. Give the others the same tree.
        w.set_object(o, "AnimTreeTemplate", shared);
        auto* tree = animtree_runtime(w, o);
        CHECK(tree->graph_ready() && w.get_object(o, "Animations") != shared);
        for (Object* n : tree->nodes()) CHECK(!n->package && n != shared && seen.insert(n).second);
    }
    std::printf("    %zu actors, %zu nodes\n", placed.size(), seen.size());
    for (int tick = 0; tick < 30; ++tick) idle_tick(session, tick);
    for (Object* n : seen) CHECK(!w.get_object(n->archetype, "SkelComponent"));
}

// RemoveFromWorld (0x00b85110) tells no script: no Destroyed and LostChild
// for an actor of the level, no Detach and BaseChange for what stands on it.
TEST(me_flight_a_level_leaves_without_a_script_call) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto& w = session.story().scene.world;
    auto& vm = *session.runtime().vm;
    ObjectSet exports;
    std::set<const Package*> levels;
    for (Object* a : w.actors())
        if (a && a->package && a->package != w.world_info()->package) levels.insert(a->package);
    for (Object* o : w.linker().objects()) if (o && levels.count(o->package)) exports.insert(o);
    // Script gives an actor of the level one more part.
    Object* door = nullptr;
    for (Object* a : w.actors())
        if (a && exports.count(a) && a->is_a(w.linker().find_class("Engine.InterpActor"))) { door = a; break; }
    CHECK(door);
    Object* part = vm.new_object(w.linker().find_class("Engine.StaticMeshComponent"), door, {});
    vm.call(door, vm.find_function(door, names().make("AttachComponent")), reinterpret_cast<uint8_t*>(&part));
    CHECK(w.get_bool(part, "bAttached") && w.get_object(part, "Owner") == door);
    const auto removed = w.level_unload_candidates(exports);
    CHECK(removed.count(part));
    // The level holds an actor with each kind of link that script hears about.
    size_t actors = 0, based = 0, owned = 0, bodies = 0;
    for (Object* a : w.actors()) {
        const bool leaves = removed.count(a);
        actors += leaves;
        based += w.get_object(a, "Base") && (leaves || removed.count(w.get_object(a, "Base")));
        owned += leaves && w.get_object(a, "Owner");
        const auto* destroyed = leaves ? vm.find_function(a, names().make("Destroyed")) : nullptr;
        bodies += destroyed && destroyed->outer != w.linker().find_class("Engine.Actor");
    }
    std::printf("    %zu actors leave, %zu links to a base, %zu owned, %zu with a Destroyed of their own\n",
                actors, based, owned, bodies);
    CHECK(actors && based && owned && bodies);
    CHECK(components_in_world(w, removed));
    const auto calls = vm.stats().calls;
    w.remove_level(removed);
    CHECK_EQ(vm.stats().calls, calls);
    CHECK_EQ(components_in_world(w, removed), size_t(0));
    CHECK(!w.get_bool(part, "bAttached") && !w.get_object(part, "Owner"));
    for (Object* a : w.actors()) CHECK(!removed.count(a) && !removed.count(w.get_object(a, "Base")));
}

// AddToWorld (0x00b84e51) starts the GameSequences of the level. A prefab in
// its package keeps its own graph as a template: only the copy that the level
// holds for a placed prefab runs.
TEST(me_flight_prefab_graphs_stay_templates) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto& w = session.story().scene.world;
    const auto* sequence = w.linker().find_class("Engine.Sequence");
    const auto* level = w.linker().find_class("Engine.Level");
    const auto* prefab = w.linker().find_class("Engine.Prefab");
    const auto* loaded = w.linker().find_class("Engine.SeqEvent_LevelLoaded");
    const auto owner = [&](const Object* o) {
        while (o && (o->is_a(sequence) || o->is_a(loaded))) o = o->outer;
        return o;
    };
    const auto triggers = [](Object* o) { return apt::property(o, "TriggerCount").as<int32_t>(PropKind::Int); };
    const auto& running = w.kismet()->sequences();
    const std::set<Object*> started(running.begin(), running.end());
    size_t templates = 0, events = 0, roots = 0, fired = 0, copies = 0;
    for (Object* o : w.linker().objects()) {
        if (!o || o->kind != ObjKind::Object || !o->package || !o->props) continue;
        const Object* top = o->is_a(sequence) || o->is_a(loaded) ? owner(o) : nullptr;
        if (!top) continue;
        const bool graph = o->is_a(sequence);
        if (top->is_a(prefab)) {
            templates += graph;
            events += !graph;
            if (graph) CHECK(!started.count(o));
            else CHECK_EQ(triggers(o), 0);
        } else if (top->is_a(level) && session.story().streaming->level_loaded(o->package->name())) {
            // Each level that is there runs its graph, with those of its prefabs.
            roots += graph && o->outer == top;
            copies += graph && o->outer != top;
            fired += !graph && triggers(o) > 0;
            if (graph) CHECK(started.count(o));
        }
    }
    std::printf("    %zu graphs and %zu level loaded events in prefabs; levels: %zu graphs, %zu nested, %zu events fired\n",
                templates, events, roots, copies, fired);
    CHECK(templates && events && roots && copies && fired);
}

// 0x00c108f0 asks every graph of every level that is in when the match starts. Counted on the PC with its calls of
// 0x00e378f0, one for each graph, while each point loads: 43 graphs at the start, 126 in the office, 75 on the plaza, 84 on the roofs.
TEST(me_flight_match_starts_with_the_levels_of_the_checkpoint) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    for (const auto& [point, graphs] : std::vector<std::pair<const char*, size_t>>{{"after_intro_flight", 43}, {"Office", 126}, {"Plaza", 75}, {"Chase", 84}}) {
        Sp01VitaSession session;
        flight_at(session, data, stage, point);
        auto& w = session.story().scene.world;
        for (int i = 0; i < 5; ++i) idle_tick(session, i);  // the first one starts the match
        size_t startups = 0;
        for (Object* event : w.kismet()->events()) {
            if (event->cls->path() != "Engine.SeqEvent_LevelStartup") continue;
            ++startups;
            CHECK_EQ(apt::property(event, "TriggerCount").as<int32_t>(PropKind::Int), 1);
        }
        const float light = w.vm().me_state->material_params.get("P_SP01.SP01_Bonger_01.MI_SP01_BongerLight_01:bonger", -1);
        std::printf("    %s: %zu graphs, the last start asked %zu, %zu startup events, progress light %g\n", point,
                    w.kismet()->sequences().size(), w.kismet()->match_sequences(), startups, light);
        CHECK_EQ(w.kismet()->match_sequences(), graphs);  // more can stream in just after
        CHECK_EQ(startups, size_t(std::string(point) == "Office"));
    }
}

// A destroyed actor goes at the next collection of a level: its references
// are None in a property, an array and a delegate. A part that something
// alive still uses keeps it.
TEST(me_flight_destroyed_actors_go_with_the_next_level) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto& w = session.story().scene.world;
    auto& vm = *session.runtime().vm;
    const auto team = [&] { return spawn_actor(w, "Engine.TeamInfo"); };
    Object *live = team(), *ended = team(), *used = team(), *user = team();
    // An object of the first class that has such a property.
    const auto holder = [&](PropKind kind) -> std::pair<Object*, const Property*> {
        const auto* actor = w.linker().find_class("Engine.Actor");
        for (Object* o : w.linker().objects()) {
            if (!o || o->kind != ObjKind::Class || o->is_a(actor)) continue;
            auto* c = static_cast<Class*>(o);
            for (auto* p : c->all_props)
                if (p->pk == kind && (kind != PropKind::Array || (prop_inner(p) && prop_inner(p)->pk == PropKind::Object)))
                    return {vm.new_object(c, live, Name{}), p};
        }
        throw std::runtime_error("no class with such a property");
    };
    w.set_object(live, "Instigator", ended);
    const auto [array, array_field] = holder(PropKind::Array);
    auto& list = *reinterpret_cast<ScriptArray*>(array->props + array_field->offset);
    array_resize(list, 2, sizeof(Object*));
    auto** items = static_cast<Object**>(list.data);
    items[0] = ended;
    items[1] = live;
    note_store(array, array_field, reinterpret_cast<uint8_t*>(&list));
    const auto [caller, callback_field] = holder(PropKind::Delegate);
    auto& callback = *reinterpret_cast<ScriptDelegate*>(caller->props + callback_field->offset);
    callback = {ended, names().make("Reset")};
    note_store(caller, callback_field, reinterpret_cast<uint8_t*>(&callback));
    Object* part = vm.new_object(used->cls, used, Name{});
    w.set_object(user, "Instigator", part);
    CHECK(w.destroy(ended) && w.destroy(used));
    for (int tick = 0; tick < 5; ++tick) idle_tick(session, tick);
    const Name gone = ended->name, held = used->name;
    CHECK(script_made(session, gone) && script_made(session, held));
    CHECK(w.get_object(live, "Instigator") == ended && items[0] == ended && callback.object == ended);

    die_once(session);
    CHECK(!script_made(session, gone));
    CHECK(!w.get_object(live, "Instigator"));
    CHECK(list.num == 2 && !items[0] && items[1] == live);
    CHECK(!callback.object && callback.function == Name{});
    CHECK(script_made(session, held) && w.get_object(user, "Instigator") == part && part->outer == used);
    w.set_object(user, "Instigator", nullptr);
    die_once(session);
    CHECK(!script_made(session, held) && w.is_live(live) && w.is_live(user));
    check_no_script_gap(w);
}

// PC: the component of an animation notify is a part of the actor, and the
// collection stops its voice. The one of Actor.PlaySound is nobody's: the
// sound goes on. Neither holds the actor.
TEST(me_flight_sounds_of_a_collected_actor_end_as_on_the_pc) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto& w = session.story().scene.world;
    auto& vm = *session.runtime().vm;
    auto* audio = audio_instance(vm);
    if (!audio || !audio->ready()) throw std::runtime_error("Flight mixer");
    auto* cue = audio->find_cue("Escape_Off_Spt.A_SP01B.Arriving_Elevators.Ding");
    if (!cue) throw std::runtime_error("missing cue");
    // At the player's place: a sound that Actor.PlaySound starts out of reach does not exist (0x00EF4480).
    const Vec3 here = w.get_vec(w.get_object(w.local_player()->controller(), "Pawn"), "Location");
    uint32_t last = 0;
    audio->set_voice_observer([&](const AudioMixer::Event& e) {
        if (e.kind == AudioMixer::Event::Kind::Start && e.cue.find("Ding") != std::string::npos) last = e.instance;
    });
    const auto started = [&] {
        idle_tick(session, 0);  // a voice starts in the mixer
        CHECK(last != 0);
        return std::exchange(last, 0u);
    };
    const auto notify = [&](Object* actor) {
        auto* sound = vm.new_object(w.linker().find_class("Engine.AnimNotify_Sound"), nullptr, Name{});
        w.set_object(sound, "SoundCue", cue);
        w.set_bool(sound, "bFollowActor", true);
        CHECK(audio_anim_notify(w, actor, nullptr, sound, nullptr, 0));
        return started();
    };
    const auto play = [&](Object* actor) {
        CHECK(w.event_parms(actor, "PlaySound", [&](Function* fn, uint8_t* parms) {
            bool given = false;
            for (auto* prop : fn->all_props) {
                if (prop->pk == PropKind::Object && !given) given = true, std::memcpy(parms + prop->offset, &cue, sizeof cue);
                if (prop->name == names().make("SoundLocation")) std::memcpy(parms + prop->offset, &here, sizeof here);
            }
            CHECK(given);
        }));
        return started();
    };
    const auto own = [&](Object* actor) {
        CHECK(audio->create_component(actor, cue, true, false, nullptr));
        return started();
    };
    auto team = [&] {
        auto* actor = spawn_actor(w, "Engine.TeamInfo");
        w.set_vec(actor, "Location", here);
        return actor;
    };
    Object *speaker = team(), *player = team(), *holder = team(), *live = team();
    const auto voice = notify(speaker), loose = play(player), part = own(holder);
    const auto other_voice = notify(live), other_loose = play(live), other_part = own(live);
    CHECK(w.destroy(speaker) && w.destroy(player) && w.destroy(holder));
    const auto& mix = audio->mixer();
    CHECK(mix.playing(voice) && mix.playing(loose) && mix.playing(part));  // the end of the actor stops nothing

    const auto dead = w.collect_dead_actors();
    std::printf("    %zu actors collected, %zu held\n", dead.actors, dead.kept);
    CHECK_EQ(dead.kept, size_t(0));
    CHECK(dead.actors >= 3);
    CHECK(!mix.playing(voice) && !mix.playing(part));
    CHECK(mix.playing(loose));
    CHECK(mix.playing(other_voice) && mix.playing(other_loose) && mix.playing(other_part));
    // Nobody died since: the next collection reads nothing.
    const auto reads = destroy_reads.created;
    CHECK_EQ(w.collect_dead_actors().actors, size_t(0));
    CHECK(destroy_check || destroy_reads.created == reads);
    for (int tick = 0; tick < 30; ++tick) idle_tick(session, tick);
    audio->set_voice_observer({});
    check_no_script_gap(w);
}

// The sounds of a zone leave with it. When the player goes back, the first
// play reads each one again, as on the first visit.
TEST(me_flight_sounds_of_a_zone_leave_and_come_back) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto* mix = audio_instance(*session.runtime().vm);
    if (!mix || !mix->ready()) throw std::runtime_error("Flight mixer");
    const auto read = [&] {
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!mix->mixer().prefetch_finished() && std::chrono::steady_clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(mix->mixer().prefetch_finished());
        return mix->mixer().encoded_bytes();
    };
    const auto go = [&](const std::string& point) {
        std::string why;
        if (!session.resume_checkpoint(point, why)) throw std::runtime_error(point + ": " + why);
        take_zone_swap(session, point);
        const auto bytes = read();
        for (int tick = 0; tick < 30; ++tick) idle_tick(session, tick);
        std::printf("    %s: %zu bytes of sound, %d reads outside the plan\n", point.c_str(), bytes,
                    mix->stats().bank_fallback_reads);
        return bytes;
    };
    const char* const ding = "Escape_Off_Spt.A_SP01B.Arriving_Elevators.Ding";
    const auto play = [&] {
        auto* cue = mix->find_cue(ding);
        if (!cue) throw std::runtime_error("missing cue");
        const int reads = mix->stats().bank_fallback_reads;
        CHECK(mix->play_director_cue(cue, 1.f, 1.f) != 0);
        return mix->stats().bank_fallback_reads - reads;
    };
    go("Office");
    play();
    CHECK_EQ(play(), 0);
    const auto office = mix->mixer().encoded_bytes();
    const auto avenue = go("Avenue");
    CHECK(!mix->find_cue(ding));
    // A voice that still played at the unload kept its wave until now.
    const std::unordered_set<std::string> left = {"Escape_Off_Spt", "Escape_Off_Aud"};
    CHECK(mix->release_waves(left) < 1024 * 1024);
    CHECK_EQ(mix->release_waves(left), 0u);
    CHECK_EQ(mix->release_waves({"Edge_SB01_Mus"}), 0u);  // still loaded
    const int reads = mix->stats().bank_fallback_reads;
    go("Office");
    play();
    // Freed, so read again: in this tick, or by the thread that read the zone ahead.
    CHECK(!sound_inline || mix->stats().bank_fallback_reads > reads);
    CHECK_EQ(play(), 0);
    CHECK(mix->mixer().encoded_bytes() <= office + office / 10);
    CHECK(avenue <= AudioPrefetch::kMaxBankWarm);
    CHECK_EQ(mix->stats().errors, 0);
    check_no_script_gap(session.story().scene.world);
}

// The levels with scripts load again after each death. The pawn that died,
// the policemen, and the emitters and timers of these levels must go.
TEST(me_flight_ten_deaths_keep_nothing) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    auto& w = session.story().scene.world;
    std::vector<ScriptObjects> after;
    for (int death = 0; death < 10; ++death) {
        for (int tick = 0; tick < 90; ++tick) idle_tick(session, tick);
        CHECK(session.story().reload_last_checkpoint());
        for (int tick = 0; tick < 30; ++tick) idle_tick(session, tick);
        after.emplace_back(w, *session.runtime().vm);
        after.back().print("death " + std::to_string(death + 1));
    }
    // A dead pawn is 0.2 MB and one more loop of wind.
    check_flat(after[1], after.back(), 8 * 4096);
    check_no_script_gap(w);
}

// The same zones again, in one session, end at the same size.
TEST(me_flight_three_passes_keep_nothing) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    auto& w = session.story().scene.world;
    std::vector<ScriptObjects> after;
    for (int pass = 0; pass < 3; ++pass) {
        for (const auto& point : campaign::chapter_for_id("SP01b")->checkpoints) {
            if (point.name == "ChaseFlyby") continue;
            std::string why;
            if (!session.resume_checkpoint(point.name, why)) throw std::runtime_error(point.name + ": " + why);
            take_zone_swap(session, point.name);
            for (int tick = 0; tick < 30; ++tick) idle_tick(session, tick);
        }
        // The last breath of a player holds the player for up to 2.4 seconds, longer
        // than a life of this case. How many are held is chance: let them end.
        for (int tick = 0; tick < 90; ++tick) idle_tick(session, tick);
        w.collect_dead_actors();
        after.emplace_back(w, *session.runtime().vm);
        after.back().print("pass " + std::to_string(pass + 1));
    }
    check_flat(after[1], after[2], 128 * 1024);
    check_no_script_gap(w);
}

// A policeman stands between the player and the button. The movement trace
// of the PC does not carry the Pawns flag, so it does not see him.
TEST(me_flight_lift_button_works_with_a_policeman_at_it) {
    at_flight_lift([](FlightLift& lift) {
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        const auto squad = lift.policemen();
        CHECK(!squad.empty());
        if (squad.empty()) return;
        lift.w.set_vec(squad.front(), "Location", {8532, 48491, 3325.15f});
        lift.w.set_vec(squad.front(), "Velocity", {});
        lift.ticks(4);
        CHECK_EQ(lift.move(), 39);
        CHECK_EQ(lift.fired(kLiftButton), 1);
    });
}

// The squad must fight and be seen. An action whose BotTemplate is the Default
// placeholder once gave three unarmed bots with a mesh that no pack holds: they
// walked up to the player, held her against a wall and nobody could see them.
TEST(me_flight_lift_squad_is_armed_and_drawn) {
    at_flight_lift([](FlightLift& lift) {
        std::string why;
        auto& w = lift.w;
        if (!lift.session.load_characters(why)) throw std::runtime_error(why);
        lift.corridor();
        const auto squad = lift.policemen();
        CHECK_EQ(squad.size(), 3u);
        std::vector<Vec3> from;
        for (auto* bot : squad) from.push_back(w.get_vec(bot, "Location"));
        // The first frames spread the skinning over the squad.
        for (int i = 0; i < 4; ++i) {
            lift.ticks(1);
            if (!lift.session.capture_characters(why)) throw std::runtime_error(why);
        }
        const auto& cast = lift.session.characters();
        size_t drawn = 0, guns = 0;
        for (auto* bot : squad) {
            auto* pilot = w.get_object(bot, "Controller");
            auto* tmpl = pilot ? w.get_object(pilot, "myTemplate") : nullptr;
            auto* body = w.get_object(bot, "Mesh3p");
            auto* mesh = body ? w.get_object(body, "SkeletalMesh") : nullptr;
            auto* gun = w.get_object(bot, "Weapon");
            CHECK(tmpl && tmpl->cls->path() == "TdGame.AITemplate_Assault");
            CHECK(mesh && mesh->path() == "CH_TKY_Cop_SWAT.CH_TKY_Cop_SWAT");
            CHECK(gun && gun->cls->path() == "TdSharedContent.TdWeapon_AssaultRifle_FNSCARL");
            for (size_t row = 0; row < cast.live_npc_count(); ++row) {
                const auto& live = cast.live_npc(row);
                if (live.actor != bot) continue;
                CHECK(live.live_pose);
                CHECK(cast.npc_mesh_name(size_t(live.mesh)) == "cop-swat.vsk");
                drawn += cast.draw_mesh(row) >= 0;
            }
        }
        for (size_t slot = Sp01VitaCharacters::kPlayerWeapon + 1; slot < Sp01VitaCharacters::kFirstProp; ++slot)
            guns += cast.draw_mesh(slot) >= 0;
        for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
        std::printf("    lift squad: %zu drawn, %zu rifles\n", drawn, guns);
        CHECK_EQ(drawn, 3u);
        CHECK(guns >= 3u);
        CHECK(cast.undrawn().empty());
        // Unarmed, they stood on their spots and closed the lift for good.
        int left = 0;
        for (int i = 0; i < 10 * 30 && w.is_live(lift.pawn()); ++i) lift.ticks(1);
        for (size_t i = 0; i < squad.size(); ++i) {
            if (!w.is_live(squad[i])) continue;
            const auto at = w.get_vec(squad[i], "Location");
            left += std::hypot(at.x - from[i].x, at.y - from[i].y) > 100.f;
        }
        CHECK(left >= 2);
    });
}

// The pilot gives up its move when another attack node is better, and the aircraft can be far from
// every node at that moment. It must forget the old route and fly on to the new node. A route that
// stays sends it nowhere: it then hangs between the roofs until the level leaves.
TEST(me_flight_helicopter_changes_its_mind_far_from_every_node) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase");
    auto& w = session.story().scene.world;
    auto* player = w.local_player()->controller();
    w.set_bool(player, "bGodMode", true);
    auto* vehicle = w.linker().find_class("TdGame.TdVehicle_Helicopter");
    auto* volume = w.linker().find_class("Engine.VolumePathNode");
    const auto length = [](Vec3 v) { return std::hypot(v.x, v.y, v.z); };
    const auto from = [](Vec3 a, Vec3 b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; };
    const Vec3 home = w.get_vec(w.get_object(player, "Pawn"), "Location");
    int side = 0, changes = 0, kept = 0, hung = 0, longest = 0, since = 0;
    for (int tick = 0; tick < 2400; ++tick) {
        size_t at = 0;
        Object* heli = w.next_actor_of_class(vehicle, &at);
        auto* pilot = heli ? w.get_object(heli, "Controller") : nullptr;
        // The player is held at the start of the chase or below the attack node farthest from it.
        Vec3 spot = home;
        if (pilot && side) {
            const auto nodes = apt::property(pilot, "AttackNodes");
            for (int i = 0; i < nodes.array().num; ++i) {
                Vec3 place = w.get_vec(nodes.element(i).object(), "Location");
                place.z -= 1500.f;
                if (length(from(place, home)) > length(from(spot, home))) spot = place;
            }
        }
        w.set_vec(w.get_object(player, "Pawn"), "Location", spot);
        w.set_vec(w.get_object(player, "Pawn"), "Velocity", {});
        idle_tick(session, tick);
        if (!pilot || !w.is_live(pilot)) continue;
        const Vec3 here = w.get_vec(heli, "Location");
        float nearest = 1.e9f;
        size_t next = 0;
        while (Object* node = w.next_actor_of_class(volume, &next))
            nearest = std::min(nearest, length(from(here, w.get_vec(node, "Location"))));
        const float speed = length(w.get_vec(heli, "Velocity"));
        hung = nearest > 1200.f && speed < 150.f ? hung + 1 : 0;
        longest = std::max(longest, hung);
        const auto route = [&] { return apt::property(pilot, "RouteCache").array().num; };
        if (++since < 90 || nearest <= 1200.f || speed < 800.f || !route()) continue;
        side = !side;
        w.event(pilot, "OnAIAbortMoveToActor");
        kept += route() != 0;
        ++changes;
        since = 0;
    }
    std::printf("    %d moves given up far from every node, %d kept their route, %d ticks at rest there\n", changes,
                kept, longest);
    CHECK(changes > 3);
    CHECK_EQ(kept, 0);
    CHECK(longest < 90);
}

// The skin of a far actor is some frames old. The aircraft and its gunners are drawn where they are now.
TEST(me_flight_helicopter_is_drawn_where_it_flies) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase");
    std::string why;
    if (!session.load_characters(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto* controller = w.local_player()->controller();
    w.set_bool(controller, "bGodMode", true);
    auto* type = w.linker().find_class("TdGame.TdVehicle_Helicopter");
    const auto apart = [](Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
    struct Seen { int ticks = 0, poses = 0; float drawn = 0, stale = 0; Vec3 last{}; } aircraft, gunners;
    auto& cast = session.characters();
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    std::vector<std::vector<AliceDrawVertex>> storage;
    std::vector<AliceDrawVertex*> streams;
    for (const size_t size : cast.draw_capacities()) storage.emplace_back(size);
    for (auto& stream : storage) streams.push_back(stream.data());
    for (int tick = 0; tick < 900; ++tick) {
        size_t at = 0;
        Object* heli = w.next_actor_of_class(type, &at);
        PlayerCameraPOV view;
        if (heli && session.player_view(view, why)) {
            const Vec3 p = w.get_vec(heli, "Location");
            const float to[] = {p.x - view.location.x, p.y - view.location.y, p.z - view.location.z};
            int32_t look[3];
            vector_to_rot(to, look);
            w.set_rot(controller, "Rotation", {look[0], look[1], 0});
        }
        idle_tick(session, tick);
        if (!session.capture_characters(why)) throw std::runtime_error(why);
        if (!cast.skin_multi(arms.data(), legs.data(), streams.data(), streams.size()))
            throw std::runtime_error("no skin");
        for (size_t slot = 0; slot < cast.live_npc_count(); ++slot) {
            const auto& row = cast.live_npc(slot);
            const bool vehicle = row.kind == Sp01NpcMeshKind::Helicopter;
            auto* asset = w.get_object(row.component, "SkeletalMesh");
            // The gunners by the body they wear: which file has it is for the pack to say.
            const bool gunner = asset && NameTable::lower(asset->path()) == "ch_tky_cop_support.sk_tky_cop_support_lowpoly";
            if (!row.visible || row.matinee || (!vehicle && !gunner)) continue;
            const auto* tree = vehicle ? nullptr : animtree_runtime(w, row.component);
            const auto* mesh = tree ? tree->mesh() : nullptr;
            // Origin and RotOrigin of SK_SWAT_Blackhawk_01 in its package: it was modelled on its side.
            Vec3 origin{};
            Rot3 import{0, -16384, 16384};
            if (vehicle) {
                CHECK(asset->path() == "SWAT_Blackhawk.SK_SWAT_Blackhawk_01");
                CHECK(cast.npc_mesh_name(size_t(row.mesh)) == "helicopter-swat.vsk");
            } else {
                if (!mesh) throw std::runtime_error("no mesh for a drawn gunner");
                origin = mesh->mesh_origin;
                import = {mesh->rot_origin[0], mesh->rot_origin[1], mesh->rot_origin[2]};
            }
            Mat4 now;
            if (!animtree_mesh_matrix(w, row.component, origin, import, now))
                throw std::runtime_error("no place for a drawn aircraft");
            const auto* carry = cast.draw_carry(slot);
            auto& seen = vehicle ? aircraft : gunners;
            for (const Vec3 point : {Vec3{}, Vec3{500, 0, 0}, Vec3{0, 0, 200}}) {
                const Vec3 real = mat4_point(now, point), old = mat4_point(row.placement, point);
                seen.stale = std::max(seen.stale, apart(old, real));
                seen.drawn = std::max(seen.drawn, apart(carry ? mat4_point(*carry, old) : old, real));
            }
            ++seen.ticks;
            if (vehicle) {
                const Vec3 pose = mat4_point(row.placement, {});
                seen.poses += apart(pose, seen.last) > 0;
                seen.last = pose;
            }
        }
    }
    for (const auto* seen : {&aircraft, &gunners})
        std::printf("    drawn on %d ticks, %d poses, off %.2f, the last skin off %.1f\n", seen->ticks, seen->poses,
                    double(seen->drawn), double(seen->stale));
    CHECK(aircraft.ticks > 300 && gunners.ticks > 100);
    CHECK(aircraft.drawn < 1.f && gunners.drawn < 1.f);
    // It is not skinned more often for that.
    CHECK(aircraft.poses < aircraft.ticks * 2 / 3 && aircraft.stale > 50.f);
}

namespace {
// Twelve guards of the plaza, placed before or behind the camera at will. No tick between two
// pictures: nobody arrives or leaves, so the list of the actors does not change either.
struct GuardPictures {
    Sp01VitaSession& session;
    World& w;
    Sp01VitaCharacters& cast;
    std::vector<Object*> guards;
    Object* pawn;
    std::vector<AliceDrawVertex> arms, legs;
    std::vector<std::vector<AliceDrawVertex>> buffers;
    std::vector<AliceDrawVertex*> outputs;
    // The renderer samples the light of a row for the man in it.
    std::array<Sp01VitaCharacters::TakenRow, Sp01VitaCharacters::kMaxLiveNpcs> taken;
    std::array<const Object*, Sp01VitaCharacters::kMaxLiveNpcs> lit{};
    int other_light = 0;

    explicit GuardPictures(Sp01VitaSession& s) : session(s), w(s.story().scene.world), cast(s.characters()) {
        std::string why;
        if (!session.load_characters(why)) throw std::runtime_error(why);
        auto* factory_class = w.linker().find_class("TdGame.SeqAct_TdActorFactory");
        // Without the --bots bodies the pack cannot draw the crew of a helicopter.
        const auto cooked = [&](Object* bot) {
            Object* body = w.get_object(bot, "Mesh3p");
            Object* mesh = body ? w.get_object(body, "SkeletalMesh") : nullptr;
            return mesh && cast.bot_rig(NameTable::lower(mesh->path()), "") >= 0;
        };
        // From as many actions as it takes.
        for (auto* o : std::vector<Object*>(w.linker().objects().begin(), w.linker().objects().end())) {
            if (guards.size() >= 12) break;
            if (!o || !factory_class || !o->is_a(factory_class) || !o->package) continue;
            w.kismet()->activate_input(o, 0);
            for (int i = 0; i < 14; ++i) idle_tick(session, 0);
            guards.clear();
            auto* bots = w.linker().find_class("TdGame.TdBotPawn");
            for (auto* a : w.actors())
                if (a && w.is_live(a) && a->is_a(bots) && !w.get_bool(a, "bHidden") && cooked(a)) guards.push_back(a);
        }
        if (guards.size() < 12) throw std::runtime_error("only " + std::to_string(guards.size()) + " guards");
        pawn = w.get_object(w.local_player()->controller(), "Pawn");
        arms.resize(cast.upper.vertices.size());
        legs.resize(cast.parts[0].vertices.size());
        for (auto size : cast.draw_capacities()) buffers.emplace_back(size);
        for (auto& row : buffers) outputs.push_back(row.data());
    }
    int row_of(const Object* actor) const {
        for (size_t i = 0; i < cast.live_npc_count(); ++i)
            if (cast.live_npc(i).actor == actor) return int(i);
        return -1;
    }
    // Guards from..to stand 1500 units before the camera and the others 600 behind it.
    std::vector<Object*> place(size_t from, size_t to) {
        PlayerCameraPOV view;
        std::string why;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        float ahead[3];
        rot_to_vector(0, view.rotation.yaw, ahead);
        const Vec3 at = w.get_vec(pawn, "Location");
        int before = 0, behind = 0;
        for (size_t i = 0; i < guards.size(); ++i) {
            const bool shown = i >= from && i < to;
            const float along = shown ? 1500.f : -600.f, side = 60.f * float(shown ? before++ : behind++) - 200.f;
            w.set_vec(guards[i], "Location", {at.x + along * ahead[0] - side * ahead[1],
                                              at.y + along * ahead[1] + side * ahead[0], at.z});
        }
        return {guards.begin() + from, guards.begin() + to};
    }
    void picture() {
        std::string why;
        if (!session.capture_characters(why)) throw std::runtime_error(why);
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size()));
        for (size_t i = 0; i < cast.live_npc_count(); ++i) {
            if (cast.draw_mesh(i) < 0) continue;
            bool keep_light = false;
            if (cast.take_row(i, taken[i], &keep_light) && !keep_light) lit[i] = cast.live_npc(i).actor;
            other_light += lit[i] != cast.live_npc(i).actor;
        }
    }
    // The budget skins three bodies per picture.
    void pictures() { for (int i = 0; i < 5; ++i) picture(); }
};
}  // namespace

// The cast has eight rows for guards. Nine or more live at a time in Flight, and a guard behind the
// player once kept his row while one in front of her had none.
TEST(me_flight_a_guard_in_the_picture_always_has_a_row) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    GuardPictures scene(session);
    // Other men each time: 4, then 8, then 4 others.
    for (const auto& [from, to] : {std::pair{0, 4}, {0, 8}, {8, 12}}) {
        const auto front = scene.place(size_t(from), size_t(to));
        scene.pictures();
        int drawn = 0;
        for (auto* guard : front) {
            const int row = scene.row_of(guard);
            const bool shown = row >= 0 && scene.cast.draw_mesh(size_t(row)) >= 0;
            if (!shown) std::printf("    not drawn: %s, row %d\n", names().str(guard->name).c_str(), row);
            drawn += shown;
        }
        std::printf("    %zu guards before the camera, %d drawn\n", front.size(), drawn);
        CHECK_EQ(drawn, int(front.size()));
    }
    // Nine before the camera: eight rows, and two men at nearly the same distance do not take a row
    // from each other in turn.
    const auto front = scene.place(0, 9);
    scene.pictures();
    std::vector<bool> without;
    for (auto* guard : front) without.push_back(scene.row_of(guard) < 0);
    CHECK_EQ(std::count(without.begin(), without.end(), true), 1);
    const Vec3 home = scene.w.get_vec(scene.pawn, "Location");
    int changes = 0;
    for (int i = 0; i < 20; ++i) {
        scene.w.set_vec(scene.pawn, "Location", {home.x + (i % 2 ? 40.f : 0.f), home.y + (i % 2 ? 0.f : 40.f), home.z});
        scene.picture();
        for (size_t j = 0; j < front.size(); ++j) changes += (scene.row_of(front[j]) < 0) != without[j];
    }
    scene.w.set_vec(scene.pawn, "Location", home);
    CHECK_EQ(changes, 0);
}

// A row that passed from one guard to another with the same mesh kept the light of the first.
TEST(me_flight_a_guard_has_his_own_light) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    GuardPictures scene(session);
    int passed = 0;
    for (const auto& [from, to] : {std::pair{0, 4}, {4, 8}, {8, 12}, {0, 8}}) {
        std::vector<std::pair<const Object*, int>> before;
        for (size_t i = 0; i < scene.cast.live_npc_count(); ++i)
            before.push_back({scene.cast.live_npc(i).actor, scene.cast.live_npc(i).mesh});
        scene.place(size_t(from), size_t(to));
        scene.pictures();
        for (size_t i = 0; i < std::min(before.size(), scene.cast.live_npc_count()); ++i)
            passed += before[i].first != scene.cast.live_npc(i).actor && before[i].second == scene.cast.live_npc(i).mesh;
    }
    std::printf("    %d rows passed to another guard with the same mesh, %d pictures with the light of the first\n",
                passed, scene.other_light);
    CHECK(passed > 0);
    CHECK_EQ(scene.other_light, 0);
}

TEST(me_rows_go_to_the_guards_in_the_picture) {
    const auto far = [](float distance) { return distance * distance; };
    using Rows = std::vector<size_t>;
    // In the picture before outside, even when he is further away.
    CHECK(choose_rows({{false, true, true, far(100)}, {true, false, true, far(5000)}}, 1) == Rows{1});
    // The nearest in the picture, and a holder until another one is a fifth nearer.
    CHECK(choose_rows({{true, false, true, far(1000)}, {true, false, true, far(900)}}, 1) == Rows{1});
    CHECK(choose_rows({{true, true, true, far(1000)}, {true, false, true, far(900)}}, 1) == Rows{0});
    CHECK(choose_rows({{true, true, true, far(1000)}, {true, false, true, far(800)}}, 1) == Rows{1});
    CHECK(choose_rows({{true, false, true, far(800)}, {true, true, true, far(1000)}}, 1) == Rows{0});
    // Outside: a holder keeps his row, then the men who are not hidden, then the nearest.
    CHECK(choose_rows({{false, false, true, far(100)}, {false, true, true, far(4000)}}, 1) == Rows{1});
    CHECK(choose_rows({{false, false, false, far(100)}, {false, false, true, far(4000)}}, 1) == Rows{1});
    CHECK(choose_rows({{false, false, true, far(200)}, {false, false, true, far(100)}}, 1) == Rows{1});
    // As many as there are, in their order.
    CHECK(choose_rows({{false, false, true, 1}, {true, false, true, 9}, {false, true, true, 4}}, 2) == (Rows{1, 2}));
    CHECK(choose_rows({{false, false, true, 1}}, 8) == Rows{0});
    CHECK(choose_rows({}, 8).empty());
}

// A pawn that the pack cannot draw still has its collision. It must leave a
// line for the console log, whatever the template that gave it its mesh.
TEST(me_flight_bot_without_a_cooked_mesh_is_reported) {
    at_flight_lift([](FlightLift& lift) {
        std::string why;
        auto& w = lift.w;
        if (!lift.session.load_characters(why)) throw std::runtime_error(why);
        lift.corridor();
        const auto squad = lift.policemen();
        auto* fixer = w.linker().find("CH_TKY_Crim_Fixer.SK_TKY_Crim_Fixer");
        CHECK(!squad.empty() && fixer);
        if (squad.empty() || !fixer) return;
        const auto lines = [&] {
            size_t n = 0;
            for (const auto& line : lift.session.characters().undrawn())
                n += line == fixer->path() + " TdSpContent.TdBotPawn_Assault: no cooked mesh";
            return n;
        };
        if (!lift.session.capture_characters(why)) throw std::runtime_error(why);
        CHECK_EQ(lines(), 0u);
        w.set_object(w.get_object(squad.front(), "Mesh3p"), "SkeletalMesh", fixer);
        CHECK(lift.session.load_characters(why));  // binds the cast again
        CHECK_EQ(lines(), 1u);
    });
}

// The people that a scene of the zone moves have a cooked body, whoever they are. ME_STORY_SCENE names the chapter, the
// checkpoint and the level of the scenes, by default the last ones of the game. ME_STORY_STAGE/sp09 has the bodies.
TEST(me_story_the_people_of_a_scene_are_drawn) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    const char* wish = std::getenv("ME_STORY_SCENE");
    std::istringstream words(wish ? wish : "SP09 End_game Scraper_Heli_Spt");
    std::string point, level, why;
    Sp01VitaOptions opt;
    words >> opt.chapter >> point >> level;
    opt.stage = std::string(stage ? stage : "") + "/" + NameTable::lower(opt.chapter);
    if (!data || !stage || !table || level.empty() || !std::filesystem::exists(opt.stage + "/characters/cast.list")) {
        amrtest::skip("needs ME_SP01_DATA, ME_STORY_TABLE and ME_STORY_STAGE with the bodies of the chapter of ME_STORY_SCENE");
        return;
    }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    opt.language = "INT";
    opt.root = data;
    Sp01VitaSession session;
    if (!session.boot(opt, why) || !session.start(why) || !session.resume_checkpoint(point, why)) throw std::runtime_error(point + ": " + why);
    take_zone_swap(session, point);
    if (!session.load_characters(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& cast = session.characters();
    std::map<Object*, std::set<Object*>> scenes;
    for (const auto& target : w.kismet()->matinee()->skeletal_targets(level))
        if (target.op && target.actor) scenes[target.op].insert(target.actor);
    CHECK(!scenes.empty());
    std::map<std::string, std::string> files;
    for (const auto& [op, actors] : scenes) {
        CHECK(w.kismet()->activate_input(op, 0));
        for (int tick = 0; tick < 3; ++tick) {
            idle_tick(session, 0);
            for (auto* actor : actors) w.set_bool(actor, "bHidden", false);
            if (!session.capture_characters(why)) throw std::runtime_error(why);
            for (size_t i = 0; i < cast.live_npc_count(); ++i) {
                const auto& row = cast.live_npc(i);
                if (!row.matinee || !actors.count(row.actor)) continue;
                const auto* mesh = apt::property(row.component, "SkeletalMesh").object();
                if (mesh) files[mesh->path()] = cast.npc_mesh_name(size_t(row.mesh));
            }
        }
    }
    for (const auto& [mesh, file] : files) std::printf("    %s: %s\n", mesh.c_str(), file.c_str());
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    CHECK(!files.empty());
    for (const auto& line : cast.undrawn()) CHECK(line.find("no cooked mesh") == std::string::npos);
}

// Every kind of man that the zone of a checkpoint makes: his body, his weapon and his shield are in the picture, and he
// stands in his own pose. ME_STORY_GUARDS names the chapter and the checkpoint, ME_GUARDS_STAGE the package of that chapter.
TEST(me_story_every_man_of_the_zone_is_drawn) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_GUARDS_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    const char* wish = std::getenv("ME_STORY_GUARDS");
    if (!data || !stage || !table || !wish) { amrtest::skip("needs ME_SP01_DATA, ME_GUARDS_STAGE, ME_STORY_TABLE and ME_STORY_GUARDS"); return; }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    std::istringstream words(wish);
    std::string point, why;
    Sp01VitaOptions opt;
    words >> opt.chapter >> point;
    opt.language = "INT";
    opt.root = data;
    opt.stage = stage;
    Sp01VitaSession session;
    if (!session.boot(opt, why) || !session.start(why) || !session.resume_checkpoint(point, why)) throw std::runtime_error(point + ": " + why);
    take_zone_swap(session, point);
    if (!session.load_characters(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& cast = session.characters();
    std::map<const Class*, std::vector<Object*>> kinds;
    for (auto* o : w.linker().objects()) {
        if (!o || o->export_index < 0 || !apt::is_a(o, "SeqAct_ActorFactory") || o->flags & RF_ClassDefaultObject) continue;
        auto* factory = apt::property(o, "Factory").object();
        if (factory && apt::is_a(factory, "TdActorFactoryAI")) kinds[td_factory_template(w.linker(), o, factory)].push_back(o);
    }
    CHECK(!kinds.empty());
    // What he holds, his shield too, has his light. With the light of the levels on.
    struct LevelLight { bool before = rooftop_light; LevelLight() { rooftop_light = false; } ~LevelLight() { rooftop_light = before; } } level_light;
    size_t men_undrawn = 0, lit = 0;
    // One row can be larger than the others, for a rare large body.
    const auto rows_of = cast.draw_capacities();
    CHECK(rows_of.size() > Sp01VitaCharacters::kPlayerWeapon + 1);
    size_t total = 0;
    for (size_t i = 0; i < rows_of.size() && i < Sp01VitaCharacters::kFirstProp; ++i) total += rows_of[i];
    for (size_t i = 1; i < Sp01VitaCharacters::kPlayerWeapon; ++i) CHECK(rows_of[i] == rows_of[1] && rows_of[i] <= rows_of[0]);
    std::printf("    rows: first body %zu, other bodies %zu, bodies and weapons %zu vertices\n", rows_of[0], rows_of[1], total);
    for (const auto& [type, factories] : kinds) {
        const auto look = sp01::template_look(w.linker(), type);
        size_t next = 0;
        Object* man = nullptr;
        size_t row = 0;
        bool body = false, gun = false, shield = false;
        for (int tick = 0, last = 150; tick < last && !(body && gun && (shield || !look.shield)); ++tick) {
            // One factory can wait for a place out of sight, or put its men in a helicopter: then the next one.
            if (!man && next < factories.size() && tick == int(next) * 60) {
                CHECK(w.kismet()->activate_input(factories[next++], 0));
                last = tick + 150;
            }
            idle_tick(session, 0);
            const auto& spawned = w.kismet()->spawned();
            // The checkpoint can have made him already, and the level makes other men and aircraft.
            for (size_t i = spawned.size(); i > 0 && !man; --i) {
                auto* pawn = spawned[i - 1].pawn;
                auto* figure = w.is_live(pawn) && w.prop_of(pawn, "Mesh3p") ? w.get_object(w.get_object(pawn, "Mesh3p"), "SkeletalMesh") : nullptr;
                if (figure && look.body && NameTable::lower(figure->path()) == NameTable::lower(look.body->path())) man = pawn;
            }
            if (!man) continue;
            auto at = w.get_vec(w.get_object(w.local_player()->controller(), "Pawn"), "Location");
            at.x += 100;
            w.set_vec(man, "Location", at);
            if (!session.capture_characters(why)) throw std::runtime_error(why);
            for (row = 0; row < cast.live_npc_count() && cast.live_npc(row).actor != man;) ++row;
            if (row == cast.live_npc_count() || cast.draw_mesh(row) < 0) continue;
            body = cast.live_npc(row).live_pose;
            const auto shown = [&](const char* holder, const char* mesh) {
                auto* component = apt::property(w.get_object(man, holder), mesh).object();
                for (size_t slot = Sp01VitaCharacters::kPlayerWeapon + 1; component && slot < Sp01VitaCharacters::kFirstProp; ++slot)
                    if (cast.draw_component(slot) == component && cast.draw_mesh(slot) >= 0) {
                        const auto *his = cast.draw_shade(row), *its = cast.draw_shade(slot);
                        CHECK(his && its);
                        if (his && its) for (int k = 0; k < 3; ++k) CHECK(its->ambient[k] == his->ambient[k] && its->lamp[k] == his->lamp[k]);
                        ++lit;
                        return true;
                    }
                return false;
            };
            gun = shown("Weapon", "Mesh");
            shield = shown("myShield", "Mesh3p");
        }
        std::printf("    %s: man=%d body=%s live=%d weapon=%d shield=%d of %d\n", type->path().c_str(), man != nullptr,
                    row < cast.live_npc_count() ? cast.npc_mesh_name(size_t(cast.live_npc(row).mesh)).c_str() : "none", body, gun, shield, look.shield != nullptr);
        CHECK(man && body && gun);
        CHECK_EQ(shield, look.shield != nullptr);
    }
    for (const auto& line : cast.undrawn()) {
        std::printf("    not drawn: %s\n", line.c_str());
        men_undrawn += line.find("TdBotPawn") != line.npos || line.find("TdWeapon") != line.npos;  // not the rats of a cut scene
    }
    CHECK_EQ(men_undrawn, 0u);
    CHECK(lit > 0);
}

// A man of each template of the chapter fights her for 40 s, one after the other: what he does, and no script stops.
// She stands in his sight, looks past him, and moves to one side for the second half. Same variables as above.
TEST(me_story_every_man_of_the_zone_fights) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_GUARDS_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    const char* wish = std::getenv("ME_STORY_GUARDS");
    if (!data || !stage || !table || !wish) { amrtest::skip("needs ME_SP01_DATA, ME_GUARDS_STAGE, ME_STORY_TABLE and ME_STORY_GUARDS"); return; }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    std::istringstream words(wish);
    std::string point, why;
    Sp01VitaOptions opt;
    words >> opt.chapter >> point;
    opt.language = "INT";
    opt.root = data;
    opt.stage = stage;
    Sp01VitaSession session;
    if (!session.boot(opt, why) || !session.start(why) || !session.resume_checkpoint(point, why)) throw std::runtime_error(point + ": " + why);
    take_zone_swap(session, point);
    FlightLift game{session};
    auto& w = game.w;
    const auto* bots = w.linker().find_class("TdGame.TdBotPawn");
    std::map<const Class*, std::vector<Object*>> kinds;
    for (auto* o : w.linker().objects()) {
        if (!o || o->export_index < 0 || !apt::is_a(o, "SeqAct_ActorFactory") || o->flags & RF_ClassDefaultObject) continue;
        auto* factory = apt::property(o, "Factory").object();
        if (factory && apt::is_a(factory, "TdActorFactoryAI")) kinds[td_factory_template(w.linker(), o, factory)].push_back(o);
    }
    CHECK(!kinds.empty());
    const auto gaps = [&] { return w.event_errors().size() + w.vm().missing_natives().size(); };
    for (const auto& [type, factories] : kinds) {
        const auto look = sp01::template_look(w.linker(), type);
        const auto his_type = [&](Object* pawn) {
            auto* figure = w.is_live(pawn) && pawn->is_a(bots) ? w.get_object(w.get_object(pawn, "Mesh3p"), "SkeletalMesh") : nullptr;
            return figure && look.body && NameTable::lower(figure->path()) == NameTable::lower(look.body->path());
        };
        Object* man = nullptr;
        size_t next = 0;
        for (int tick = 0; tick < 60 * int(factories.size()) + 90 && !man; ++tick) {
            if (next < factories.size() && tick == int(next) * 60) CHECK(w.kismet()->activate_input(factories[next++], 0));
            game.ticks(1);
            const auto& spawned = w.kismet()->spawned();
            for (size_t i = spawned.size(); i > 0 && !man; --i)
                if (his_type(spawned[i - 1].pawn)) man = spawned[i - 1].pawn;
        }
        CHECK(man);
        if (!man) continue;
        game.ticks(20);
        // A node of the way that he sees.
        const Vec3 at = w.get_vec(man, "Location");
        Object* place = nullptr;
        float best = 1e9f;
        for (auto* o : w.actors()) {
            if (!w.is_live(o) || o->cls->name != names().make("PathNode")) continue;
            const Vec3 p = w.get_vec(o, "Location");
            const float d = std::hypot(p.x - at.x, p.y - at.y);
            SweepHit hit;
            if (d < 600 || std::abs(p.z - at.z) > 150 || std::abs(d - 1100) >= best || me_trace::world_ray(man, {at.x, at.y, at.z + 40}, p, 0xa2286, hit)) continue;
            best = std::abs(d - 1100), place = o;
        }
        Vec3 spot = place ? w.get_vec(place, "Location") : at;
        // No node: the free way of eight, half as far. The floor there is a guess, so he can also be out of reach.
        for (int k = 0; k < 8 && !place && spot.x == at.x && spot.y == at.y; ++k) {
            const float a = float(k) * .785398f;
            const Vec3 p{at.x + 500 * std::cos(a), at.y + 500 * std::sin(a), at.z};
            SweepHit hit;
            if (!me_trace::world_ray(man, at, p, 0xa2286, hit) && me_trace::world_ray(man, p, {p.x, p.y, p.z - 200}, 0xa2286, hit)) spot = p;
        }
        const bool beside = spot.x != at.x || spot.y != at.y;
        if (beside) game.put(spot, 0);
        const size_t gap = gaps();
        std::map<std::string, int> states;
        std::set<int> moves;
        int shots = 0, hurt = 0, blows = 0, wall = 0, ammo = -1, held = 0;
        const Vec3 start = w.get_vec(man, "Location");
        float walked = 0;
        int t = 0;
        for (; t < 1200 && w.is_live(man) && w.is_live(game.pawn()); ++t) {
            const Vec3 h = w.get_vec(man, "Location"), me = w.get_vec(game.pawn(), "Location");
            w.set_rot(game.pc, "Rotation", {0, int(std::atan2(h.y - me.y, h.x - me.x) / 3.14159265358979 * 32768) + (t % 400 < 300 ? 12000 : 0), 0});
            *reinterpret_cast<int32_t*>(game.pawn()->props + apt::find_property(game.pawn()->cls, "Health")->offset) = 1000;
            game.ticks(1, 0, t >= 600 && t % 60 < 20);
            if (!w.is_live(man) || !w.is_live(game.pawn())) break;
            const int health = apt::property(game.pawn(), "Health").as<int32_t>(PropKind::Int);
            if (health < 1000) ++hurt, blows += health == 975 || health == 960;
            auto* bot = w.get_object(man, "Controller");
            const auto* frame = bot ? w.script_state(bot) : nullptr;
            const std::string state = frame && frame->state ? names().str(frame->state->name) : "-";
            ++states[state];
            // The level holds him until its own scripts let him go. Here nothing of the level plays, so he is let go.
            if ((state == "WaitingForKismetCommand" || state == "AnimationPlayback") && ++held == 60) {
                w.set_bool(bot, "scriptingActivated", false);
                session.runtime().vm->goto_state(bot, names().make("WhatToDo"), Name{}, false, false);
                held = 0;
            }
            moves.insert(w.get_byte(man, "MovementState"));
            const int now = apt::property(w.get_object(man, "Weapon"), "AmmoCount").as<int32_t>(PropKind::Int);
            if (ammo > now) ++shots;
            ammo = now;
            wall += bot && w.prop_of(bot, "ShieldMaster") && w.get_object(bot, "ShieldMaster");
            const Vec3 to = w.get_vec(man, "Location");
            walked = std::max(walked, std::hypot(to.x - start.x, to.y - start.y));
        }
        if (states.count("WhatToDo") && states["WhatToDo"] > 100) {
            auto* bot = w.is_live(man) ? w.get_object(man, "Controller") : nullptr;
            auto* manager = bot ? w.get_object(bot, "AIManager") : nullptr;
            std::printf("    he waits: seen %d, team %d, she is invisible to them %d, enemy %d\n", bot && w.get_bool(bot, "bPlayerSeenForReal"),
                        bot && w.get_object(bot, "Team"), manager && w.get_bool(manager, "bPlayerInvisibleToAI"), bot && w.get_object(bot, "Enemy"));
        }
        std::printf("    %s: %d ticks, place %s, went %.0f, shots %d, hurt %d, blows %d, in a shield wall %d, moves", type->path().c_str(), t, place ? "node" : beside ? "beside" : "none", double(walked), shots, hurt, blows, wall);
        for (int m : moves) std::printf(" %d", m);
        std::printf(", states");
        for (const auto& [name, n] : states) std::printf(" %s:%d", name.c_str(), n);
        std::printf("\n");
        CHECK_EQ(gaps(), gap);
        for (auto* o : w.actors())
            if (o && w.is_live(o) && o->is_a(bots)) w.event(o, "Suicide");
        game.ticks(5);
    }
    check_no_script_gap(w);
}

// Convoy_Mall_Spt Trigger_0: the factory shuffles its points before each man and can draw one point twice. SpawnActor of
// the PC destroys a man who would stand in another and the factory takes its next point.
TEST(me_story_nobody_is_born_inside_another) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    const std::string stage_of = std::string(stage ? stage : "") + "/sp08";
    if (!data || !stage || !table || !std::filesystem::exists(stage_of)) {
        amrtest::skip("needs ME_SP01_DATA, ME_STORY_TABLE and ME_STORY_STAGE with SP08");
        return;
    }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    int born = 0, inside = 0;
    for (uint32_t run = 0; run < 12; ++run) {
        const uint32_t seed = run % 6 + 1;
        const std::string point = run < 6 ? "CP_Vent" : "Atrium_soft_cp";
        Sp01VitaOptions opt;
        opt.chapter = "SP08";
        opt.language = "INT";
        opt.root = data;
        opt.stage = stage_of;
        std::string why;
        Sp01VitaSession session;
        if (!session.boot(opt, why) || !session.start(why) || !session.resume_checkpoint(point, why)) throw std::runtime_error(point + ": " + why);
        take_zone_swap(session, point);
        FlightLift game{session};
        auto& w = game.w;
        core_natives_seed(seed);
        const auto* bots = w.linker().find_class("TdGame.TdBotPawn");
        std::set<Object*> known;
        const auto men = [&] {
            std::vector<Object*> out;
            for (auto* a : w.actors())
                if (a && w.is_live(a) && a->is_a(bots)) out.push_back(a);
            return out;
        };
        for (auto* man : men()) known.insert(man);
        game.put(w.get_vec(game.named("Convoy_Mall_Spt.TheWorld.PersistentLevel.Trigger_0"), "Location"), 0);
        const auto size = [&](Object* man) {
            auto* cylinder = w.get_object(man, "CylinderComponent");
            return std::pair{w.get_float(cylinder, "CollisionRadius"), w.get_float(cylinder, "CollisionHeight")};
        };
        for (int tick = 0; tick < 240; ++tick) {
            game.ticks(1);
            const auto now = men();
            for (auto* man : now) {
                if (!known.insert(man).second) continue;
                ++born;
                const Vec3 at = w.get_vec(man, "Location");
                for (auto* other : now) {
                    if (other == man) continue;
                    const Vec3 to = w.get_vec(other, "Location");
                    const auto [r, h] = size(man);
                    const auto [other_r, other_h] = size(other);
                    if (std::hypot(to.x - at.x, to.y - at.y) >= r + other_r - 1 || std::abs(to.z - at.z) >= h + other_h - 1) continue;
                    ++inside;
                    std::printf("    %s seed %u tick %d: %s inside %s\n", point.c_str(), seed, tick, names().str(man->name).c_str(), names().str(other->name).c_str());
                }
            }
        }
    }
    std::printf("    %d men born, %d inside another\n", born, inside);
    CHECK(born >= 24);
    CHECK_EQ(inside, 0);
}

// The final fight starts from the saved checkpoint. Let the checkpoint send
// both remote events, so the test also covers the switch that releases the AI.
TEST(me_story_boat_checkpoint_spawns_and_releases_celeste) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    const std::string boat = std::string(stage ? stage : "") + "/sp07";
    if (!data || !stage || !table || !std::filesystem::exists(boat)) {
        amrtest::skip("needs ME_SP01_DATA, ME_STORY_TABLE and ME_STORY_STAGE with SP07");
        return;
    }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    Sp01VitaOptions opt;
    opt.chapter = "SP07";
    opt.root = data;
    opt.stage = boat;
    std::string why;
    std::vector<int> actions;
    Sp01VitaSession session;
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    auto& story = session.story();
    story.set_action_observer([&](Object* op, int pin) {
        if (pin || !op || !op->package || op->package->name() != "Boat_End_Spt") return;
        const int id = op->export_index + 1;
        if (id == 3260 || id == 3256 || id == 3240) actions.push_back(id);
    });
    if (!session.resume_checkpoint("Celeste", why)) throw std::runtime_error(why);
    take_zone_swap(session, "Celeste");
    for (int i = 0; i < 60; ++i) idle_tick(session, i);
    CHECK((actions == std::vector<int>{3260, 3256, 3240}));  // boss trigger, factory, AI release
    auto& w = story.scene.world;
    int live = 0;
    for (const auto& pair : w.kismet()->spawned()) {
        if (!w.is_live(pair.pawn) || !apt::is_a(pair.pawn, "TdBotPawn_Celeste")) continue;
        ++live;
        CHECK(w.is_live(pair.controller));
        CHECK(w.get_object(pair.pawn, "Controller") == pair.controller);
        CHECK(pair.controller && w.get_object(pair.controller, "Pawn") == pair.pawn);
        CHECK(!w.get_bool(pair.pawn, "bHidden"));
        CHECK(apt::property(pair.pawn, "Health").as<int32_t>(PropKind::Int) > 0);
    }
    CHECK_EQ(live, 1);
}

// The sniper on the roof before her at the start of chapter 6 is 158 m away. The PC draws a person at any distance.
TEST(me_story_a_far_sniper_is_drawn) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    const std::string stage_of = std::string(stage ? stage : "") + "/sp06";
    if (!data || !stage || !table || !std::filesystem::exists(stage_of + "/characters/bodies.list")) {
        amrtest::skip("needs ME_SP01_DATA, ME_STORY_TABLE and ME_STORY_STAGE with the bodies of SP06");
        return;
    }
    std::ifstream rows(table);
    campaign::add_chapters(rows);
    Sp01VitaOptions opt;
    opt.chapter = "SP06";
    opt.language = "INT";
    opt.root = data;
    opt.stage = stage_of;
    std::string why;
    Sp01VitaSession session;
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    take_zone_swap(session, "Start_point");
    if (!session.load_characters(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& cast = session.characters();
    int seen = 0, drawn = 0;
    float nearest = 1e9f;
    for (int tick = 0; tick < 300; ++tick) {
        idle_tick(session, tick);
        if (!session.capture_characters(why)) throw std::runtime_error(why);
        PlayerCameraPOV pov;
        if (!session.player_view(pov, why)) throw std::runtime_error(why);
        Camera eye;
        camera_set_view(eye, pov.location, pov.rotation, pov.fov, 960.f / 544.f);
        const auto frustum = frustum_from_camera(eye, 960.f / 544.f);
        for (const auto& pair : w.kismet()->spawned()) {
            if (!w.is_live(pair.pawn) || pair.pawn->cls->path() != "TdSpContent.TdBotPawn_SniperCop" || w.get_bool(pair.pawn, "bHidden")) continue;
            const Vec3 p = w.get_vec(pair.pawn, "Location");
            if (!sphere_in_frustum(frustum, p, 0.f)) continue;
            nearest = std::min(nearest, std::hypot(p.x - pov.location.x, p.y - pov.location.y));
            ++seen;
            for (size_t row = 0; row < cast.live_npc_count(); ++row) drawn += cast.live_npc(row).actor == pair.pawn && cast.draw_mesh(row) >= 0;
        }
    }
    std::printf("    in the picture %d ticks, drawn %d, nearest %.0f\n", seen, drawn, double(nearest));
    CHECK(seen > 100);
    CHECK(nearest > 12000);
    CHECK(drawn >= seen - 5);  // he is posed first
}

// E7 places one officer with a shotgun. His body has the bones of the other
// patrol body in another order, so it needs a mesh of its own: the renderer
// refuses one skeleton for the other. That refusal must leave a line too.
TEST(me_flight_shotgun_officer_is_drawn_with_his_own_bones) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Elev_R1-St1");
    std::string why;
    if (!session.load_characters(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    Object* factory = nullptr;
    for (auto* o : w.linker().objects())
        if (o && o->export_index + 1 == 14254 && o->package && o->package->name() == "Escape_St1_Spt") factory = o;
    CHECK(factory && w.kismet()->activate_input(factory, 0));
    auto& cast = session.characters();
    const Object* officer = nullptr;
    int mesh = -1;
    bool live = false;
    auto play = [&] {
        idle_tick(session, 0);
        // Beside the player, where the capture does not ask for the camera.
        auto at = w.get_vec(w.get_object(w.local_player()->controller(), "Pawn"), "Location");
        at.x += 100;
        for (const auto& pair : w.kismet()->spawned()) {
            if (!w.is_live(pair.pawn) || pair.pawn->cls->path() != "TdSpContent.TdBotPawn_PatrolCop_Remington") continue;
            officer = pair.pawn;
            w.set_vec(pair.pawn, "Location", at);
        }
        if (!session.capture_characters(why)) throw std::runtime_error(why);
        mesh = -1;
        for (size_t row = 0; row < cast.live_npc_count(); ++row)
            if (officer && cast.live_npc(row).actor == officer) mesh = cast.draw_mesh(row), live = cast.live_npc(row).live_pose;
    };
    for (int i = 0; i < 30 && !(mesh >= 0 && live); ++i) play();
    CHECK(officer);
    CHECK(mesh >= 0 && live);
    if (mesh < 0) return;
    const auto& name = cast.npc_mesh_name(size_t(mesh));
    CHECK(name == "body-ch_tky_cop_patrol-sk_tky_cop_patrol_pk.vsk" || name == "cop-patrol-riot.vsk");
    CHECK(cast.undrawn().empty());
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());

    // Two bones change places, as between the two patrol bodies.
    auto& bones = cast.npcs[size_t(mesh)].bones;
    std::swap(bones[13].name, bones[16].name);
    for (int i = 0; i < 30 && cast.undrawn().empty(); ++i) play();
    CHECK_EQ(cast.undrawn().size(), 1u);
    CHECK_EQ(mesh, -1);
    if (!cast.undrawn().empty())
        CHECK(cast.undrawn().front() == "CH_TKY_Cop_Patrol.SK_TKY_Cop_Patrol_PK "
                                        "TdSpContent.TdBotPawn_PatrolCop_Remington: another skeleton");
}

namespace {

constexpr const char* kShotgun = "WP_Remington870.SK_Remington870";
constexpr const char* kShotgunClass = "TdSharedContent.TdWeapon_Shotgun_Remington870";

// Flight at the first checkpoint of E7, with the officers of one factory.
struct ShotgunOfficers {
    Sp01VitaSession session;
    World* w = nullptr;
    std::string why;

    ShotgunOfficers(const char* data, const char* stage, const char* point, const char* package, int action,
                    bool one_renderer = false) {
        flight_at(session, data, stage, point);
        w = &session.story().scene.world;
        session.characters().keep_weapons(one_renderer);
        if (!session.load_characters(why)) throw std::runtime_error(why);
        if (action) start(package, action);  // else the level starts its own factory
    }
    void start(const char* package, int action) {
        Object* factory = nullptr;
        for (auto* o : w->linker().objects())
            if (o && o->export_index + 1 == action && o->package && o->package->name() == package) factory = o;
        CHECK(factory && w->kismet()->activate_input(factory, 0));
    }
    Object* player() { return w->get_object(w->local_player()->controller(), "Pawn"); }
    Object* bot() {
        for (const auto& pair : w->kismet()->spawned())
            if (w->is_live(pair.pawn) && apt::property(pair.pawn, "Health").as<int>(PropKind::Int) > 0) return pair.pawn;
        return nullptr;
    }
    void tick(uint32_t buttons = 0) {
        PadSample pad{};
        pad.dt = 1.f / 30;
        pad.buttons = buttons;
        PlayerCameraPOV view;
        if (!session.tick_pad(pad) || !session.player_view(view, why) || !session.capture_characters(why))
            throw std::runtime_error(why);
    }
    void put(Vec3 at, int yaw) {
        auto* p = player();
        const Rot3 turn{0, yaw, 0};
        for (const char* field : {"Rotation", "DesiredRotation"}) w->set_rot(p, field, turn);
        w->set_rot(w->local_player()->controller(), "Rotation", turn);
        pawn_set_slide_base(*w, p, nullptr, {0, 0, 1});
        w->set_bool(p, "bJustTeleported", true);
        w->set_vec(p, "Location", at);
        w->set_vec(p, "Velocity", {});
        w->set_vec(p, "Acceleration", {});
        actor_set_physics(*w, p, 2);  // falling: the lift must let go of her
    }
    // Beside the player, where the capture does not ask for the camera.
    void near_player(Object* bot) {
        auto at = w->get_vec(player(), "Location");
        at.x += 100;
        w->set_vec(bot, "Location", at);
    }
    // The cooked mesh in one weapon row, or null.
    const AliceMesh* row(size_t slot) {
        const auto& cast = session.characters();
        const int mesh = cast.draw_mesh(slot);
        return mesh < 0 ? nullptr : &cast.npcs[size_t(mesh)];
    }
    static size_t weapons(Sp01VitaSession& game) { return game.characters().weapon_mesh_count(); }
    // Each lighter mesh must still follow its detailed one, however many weapons
    // came and went before them. Returns how many levels the weapons have.
    static size_t lighter_weapons(const Sp01VitaCharacters& cast) {
        const size_t detailed = cast.npc_mesh_count() + cast.weapon_mesh_count();
        size_t row = detailed, weapons = 0;
        for (size_t i = 0; i < detailed; ++i) {
            const auto& full = cast.npcs[i];
            for (int level = 1; level < full.levels; ++level, ++row) {
                CHECK(row < cast.npcs.size());
                if (row >= cast.npcs.size()) return 0;
                const auto& mesh = cast.npcs[row];
                CHECK_EQ(mesh.level, level);
                CHECK_EQ(mesh.levels, full.levels);
                CHECK_EQ(cast.base_mesh(int(row)), int(i));
                CHECK(!mesh.vertices.empty() && mesh.vertices.size() < full.vertices.size());
                CHECK_EQ(mesh.bones.size(), full.bones.size());
                weapons += i >= cast.npc_mesh_count();
            }
        }
        CHECK_EQ(row, cast.npcs.size());
        return weapons;
    }
};

bool flight_data(const char*& data, const char*& stage) {
    data = std::getenv("ME_SP01_DATA");
    stage = std::getenv("ME_FLIGHT_STAGE");
    if (data && stage) return true;
    std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
    return false;
}

}  // namespace

namespace {

// A spawn point whose policeman does not rise by 43 units on the PC.
struct SpawnRise { float x, y, rise; };

struct SpawnPoint { Vec3 at; float rise; };

// The actions that make policemen in the loaded levels, with their points.
std::vector<std::pair<Object*, std::vector<Object*>>> policeman_factories(World& w) {
    std::vector<std::pair<Object*, std::vector<Object*>>> out;
    auto* ai = w.linker().find_class("TdGame.TdActorFactoryAI");
    const auto count = [](const apt::Value& list) { return list.as<ScriptArray>(PropKind::Array).num; };
    for (auto* action : w.linker().objects()) {
        if (!action || action->export_index < 0 || !action->cls ||
            !action->cls->find_prop(names().make("SpawnPoints")) || action->path().find("Default__") != std::string::npos)
            continue;
        auto* factory = apt::property(action, "Factory").object();
        if (!factory || !factory->is_a(ai)) continue;
        std::set<Object*> points;
        const auto links = apt::property(action, "VariableLinks");
        for (int i = 0; i < count(links); ++i) {
            const auto link = links.element(i);
            if (names().str(link.field("PropertyName").as<Name>(PropKind::Name)) != "SpawnPoints") continue;
            const auto variables = link.field("LinkedVariables");
            for (int k = 0; k < count(variables); ++k) {
                auto* variable = variables.element(k).object();
                if (!variable) continue;
                points.insert(apt::property(variable, "ObjValue").object());
                const auto list = apt::property(variable, "ObjList");
                for (int n = 0; n < count(list); ++n) points.insert(list.element(n).object());
            }
        }
        points.erase(nullptr);
        out.emplace_back(action, std::vector<Object*>(points.begin(), points.end()));
    }
    return out;
}

// Every spawn point of the policemen against UWorld::FindSpot of the PC game,
// asked at the same checkpoint. Returns the points.
std::vector<SpawnPoint> check_spawn_points(World& w, size_t expected, const std::vector<SpawnRise>& others) {
    auto* policeman = w.linker().find_class("TdGame.TdBotPawn")->cdo;
    std::set<Object*> nodes;
    for (const auto& factory : policeman_factories(w)) nodes.insert(factory.second.begin(), factory.second.end());
    std::vector<SpawnPoint> out;
    std::set<std::tuple<float, float, float>> places;
    for (auto* node : nodes) {
        const auto from = w.get_vec(node, "Location");
        float rise = 43;
        for (const auto& other : others)
            if (std::abs(other.x - from.x) < 1 && std::abs(other.y - from.y) < 1) rise = other.rise;
        auto to = from;
        CHECK(actor_test_spot(w, policeman, to));
        if (std::abs(to.z - from.z - rise) > .01f || to.x != from.x || to.y != from.y)
            std::printf("    %s: rises %.3f, PC %.3f\n", node->path().c_str(), double(to.z - from.z), double(rise));
        CHECK(std::abs(to.z - from.z - rise) <= .01f && to.x == from.x && to.y == from.y);
        places.insert({from.x, from.y, from.z});
        out.push_back({from, rise});
    }
    CHECK_EQ(places.size(), expected);
    return out;
}

void check_zone_spawn_points(const char* point, size_t expected, const std::vector<SpawnRise>& others) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    Sp01VitaSession session;
    flight_at(session, data, stage, point);
    for (int i = 0; i < 20; ++i) idle_tick(session, i);
    check_spawn_points(session.story().scene.world, expected, others);
}

}  // namespace

// A path node is at the height of the scout, 43 units too low for a policeman.
// UWorld::SpawnActor (PC 00c15774) puts him on the floor.
TEST(me_flight_spawn_points_of_the_office_are_at_the_pc_height) {
    check_zone_spawn_points("Office_AfterCS", 21u,
        {{6128, 6024, 0}, {7176, 7656, 0}, {7176, 7112, 0}, {7176, 7352, 0}});
}

// AActor::ShouldTrace (PC 00b92180) with the flags of a policeman's eyes. The glass of the
// Office carries bIgnoreForAITraces. Eyes, places of the player and EnemyVisible are rows of
// PC recordings; a concrete support in line with the glass still hides him.
TEST(me_flight_office_policemen_see_through_the_glass) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    auto& w = session.story().scene.world;
    for (int i = 0; i < 20; ++i) idle_tick(session, i);
    auto* player = w.get_object(w.local_player()->controller(), "Pawn");
    CHECK(player != nullptr);
    if (!player) return;
    struct Row { Vec3 eye, target; bool visible; };
    const Row rows[] = {
        {{5733, 4735, 12431}, {8359, 3316, 12453}, true},  {{5616, 4622, 12431}, {8360, 3372, 12453}, true},
        {{5594, 4778, 12431}, {8360, 3372, 12453}, true},  {{5546, 4805, 12431}, {8360, 3462, 12453}, true},
        {{5511, 4848, 12431}, {8360, 3558, 12453}, true},  {{5268, 4731, 12431}, {8360, 3372, 12453}, true},
        {{5246, 4760, 12431}, {8360, 3510, 12453}, true},  {{5741, 4404, 12431}, {8359, 3316, 12453}, false},
        {{5438, 4498, 12431}, {8359, 3316, 12453}, false}, {{5434, 4508, 12431}, {8359, 3316, 12453}, false}};
    for (const auto& row : rows) {
        SweepHit hit;
        const bool visible = !me_trace::world_ray(player, row.eye, row.target, 0xa2286, hit, player);
        if (visible != row.visible)
            std::printf("    from %.0f %.0f to %.0f %.0f: visible %d, PC %d\n", double(row.eye.x), double(row.eye.y),
                        double(row.target.x), double(row.target.y), int(visible), int(row.visible));
        CHECK_EQ(visible, row.visible);
        // A bullet of the same policeman meets the glass or the support.
        CHECK(me_trace::world_ray(player, row.eye, row.target, 0x2286, hit));
    }
}

TEST(me_flight_spawn_points_after_the_office_are_at_the_pc_height) {
    check_zone_spawn_points("After_Office", 21u, {{8408, 48557, 0}, {8448, 48434, 0}, {8477, 48487, 0}});
}

TEST(me_flight_spawn_points_of_the_solar_panels_are_at_the_pc_height) {
    check_zone_spawn_points("Chase_SolarPanels", 16u, {{8408, 48557, 47}, {8448, 48434, 47}, {8477, 48487, 47},
        {1590, 1604, 0}, {1386, 1478, 0}, {1559, 1441, 0}, {1421, 1627, 0}});
}

TEST(me_flight_spawn_points_of_plaza_are_at_the_pc_height) {
    check_zone_spawn_points("Plaza", 18u, {{11704, 67744, 0}, {11696, 67520, 0}, {11696, 67352, 0}});
}

TEST(me_flight_officers_of_the_avenue_are_born_on_the_floor) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    Sp01VitaSession session;
    flight_at(session, data, stage, "Elev_R1-St1");
    auto& w = session.story().scene.world;
    for (int i = 0; i < 20; ++i) idle_tick(session, i);
    const auto points = check_spawn_points(w, 26u,
        {{-4480, 56159, 0}, {11704, 67744, 0}, {11696, 67520, 0}, {11696, 67352, 0}});

    std::set<Object*> known;
    for (const auto& pair : w.kismet()->spawned()) known.insert(pair.pawn);
    size_t born = 0;
    for (const auto& factory : policeman_factories(w)) {
        CHECK(w.kismet()->activate_input(factory.first, 0));
        for (int i = 0; i < 110; ++i) {
            idle_tick(session, i);
            for (const auto& pair : w.kismet()->spawned()) {
                if (!w.is_live(pair.pawn) || !known.insert(pair.pawn).second) continue;
                const auto at = w.get_vec(pair.pawn, "Location");
                const SpawnPoint* from = nullptr;
                for (const auto& point : points)
                    if (std::abs(point.at.x - at.x) < 1 && std::abs(point.at.y - at.y) < 1) from = &point;
                CHECK(from != nullptr);
                if (!from) continue;
                // His first tick may already lower him to the floor.
                const float above = at.z - from->at.z - from->rise;
                if (above < -1 || above > .01f)
                    std::printf("    %s: born %.3f from the PC height\n", factory.first->path().c_str(), double(above));
                CHECK(above >= -1 && above <= .01f);
                ++born;
            }
        }
    }
    CHECK_EQ(born, 25u);
}

// The shotgun is in the package of one zone. Its mesh must come with that zone,
// go with it, and hang on the hand of the officer as in the PC game.
TEST(me_flight_shotgun_is_in_the_hands_of_the_officer) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "Escape_St1_Spt", 14254);
    auto& w = *game.w;
    auto& cast = game.session.characters();
    CHECK_EQ(ShotgunOfficers::weapons(game.session), 4u);  // the pistol, the rifle, the shotgun, the machine gun
    const AliceMesh* gun = nullptr;
    Object* bot = nullptr;
    for (int i = 0; i < 60 && !gun; ++i) {
        game.tick();
        if (!(bot = game.bot())) continue;
        game.near_player(bot);
        for (size_t slot = Sp01VitaCharacters::kPlayerWeapon + 1; slot < Sp01VitaCharacters::kFirstProp; ++slot)
            if (!gun) gun = game.row(slot);
    }
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    CHECK(cast.undrawn().empty());
    CHECK(gun && gun->vertices.size() == 3593);
    if (!gun || !bot) return;

    auto* body = w.get_object(bot, "Mesh3p");
    auto* weapon = w.get_object(bot, "Weapon");
    auto* mesh = apt::property(weapon, "Mesh").object();
    CHECK(weapon->cls->path() == kShotgunClass);
    CHECK(w.get_object(mesh, "SkeletalMesh")->path() == kShotgun);
    CHECK(names().str(w.skeletal_attachment(mesh).socket) == "WeaponSocket");
    auto* tree = animtree_runtime(w, body);
    std::vector<BoneXform> bones;
    int hand = -1;
    CHECK(tree && tree->live_render_bones(&bones) && tree->find_bone_index(names().make("RightWeapon"), &hand));
    MeWeaponPose held;
    CHECK(held.capture(w, body, false, Mat4{}));
    CHECK_EQ(hand, 55);
    CHECK_EQ(held.pose.size(), 8u);
    if (hand < 0 || held.pose.size() != 8) return;
    // PC, 51 drawn poses of 2026-12-22: LocalToWorld of the shotgun over that of
    // bone 55 is the identity, within 0.003 units. Its bones 0 to 6 never move.
    const auto grip = mat4_mul(mat4_rigid_inverse(mat4_from_xform(bones[size_t(hand)])), held.placement);
    for (int i = 0; i < 16; ++i) CHECK_NEAR(grip.m[i], Mat4{}.m[i], 1.e-4);
    const Vec3 pc[] = {{0, 0, 0}, {0, 0, 0}, {0, -4.735f, 31.724f}, {0, -9.347f, 94.679f}, {0, -3.097f, 1.963f},
                       {0, -5.339f, 63.168f}, {1.327f, -4.095f, 9.365f}};
    for (size_t i = 0; i < 7; ++i) {
        CHECK_NEAR(held.pose[i].pos.x, pc[i].x, 2.e-3);
        CHECK_NEAR(held.pose[i].pos.y, pc[i].y, 2.e-3);
        CHECK_NEAR(held.pose[i].pos.z, pc[i].z, 2.e-3);
    }
}

namespace {

bool holds_shotgun(ShotgunOfficers& game) {
    auto* gun = game.w->get_object(game.player(), "Weapon");
    return gun && gun->cls->path() == kShotgunClass;
}

// From Elev_R1-St1. Returns the tick at which the shotgun is hers, or -1.
int take_shotgun(ShotgunOfficers& game) {
    auto& w = *game.w;
    // The steps of the PC recording: the lift shaft starts the officers, they
    // come to the player, then she stands 75 units behind one of them.
    for (int i = 0; i < 30; ++i) game.tick();
    game.put({15056, 54880, 928}, 16384);
    for (int i = 0; i < 135; ++i) game.tick();
    game.put({15500, 62250, 1400}, 16384);
    for (int i = 0; i < 45; ++i) game.tick();
    CHECK_EQ(w.kismet()->spawned().size(), 2u);
    int taken = -1;
    for (int i = 0; i < 300 && taken < 0; ++i) {
        auto* bot = game.bot();
        if (i % 12 == 0 && bot && w.get_byte(game.player(), "MovementState") == 1) {
            const int yaw = w.get_rot(bot, "Rotation").yaw;
            auto at = w.get_vec(bot, "Location");
            at.x -= 75 * UeMath::get().cos_u(yaw);
            at.y -= 75 * UeMath::get().sin_u(yaw);
            game.put(at, yaw);
        }
        game.tick(i % 12 < 3 ? MeTriangle : 0);
        if (holds_shotgun(game)) taken = i;
    }
    return taken;
}

}  // namespace

// On PC, from behind the officer: move 18 for 58 ticks, then the shotgun is in
// Faith's hands. The same button drops it as a pickup with its five shells.
TEST(me_flight_player_takes_and_drops_the_shotgun) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    auto& cast = game.session.characters();
    const int taken = take_shotgun(game);
    std::printf("    shotgun taken at tick %d\n", taken);
    CHECK_EQ(taken, 58);  // as on PC
    if (taken < 0) return;
    for (int i = 0; i < 30; ++i) game.tick();
    const auto* seen = game.row(Sp01VitaCharacters::kPlayerWeapon);
    CHECK(seen && seen->vertices.size() == 3593);
    for (int i = 0; i < 60 && holds_shotgun(game); ++i) game.tick(i < 3 ? MeTriangle : 0);
    CHECK(!holds_shotgun(game));
    game.tick();
    CHECK(!game.row(Sp01VitaCharacters::kPlayerWeapon));
    const auto* pickup = w.linker().find_class("TdGame.TdPickup");
    int shells = -1;
    for (auto* o : w.actors())
        if (w.is_live(o) && o->is_a(pickup)) shells = apt::property(o, "AmmoCount").as<int>(PropKind::Int);
    CHECK_EQ(shells, 5);
    CHECK(cast.undrawn().empty());

    // It lies on the ground. The same button, beside it, puts it back in her hands with its shells.
    Object* lying = nullptr;
    for (auto* o : w.actors())
        if (w.is_live(o) && o->is_a(pickup)) lying = o;
    if (!lying) { CHECK(false); return; }
    // The button disarms first, so no other officer may stand in reach.
    const auto* officer = w.linker().find_class("TdGame.TdBotPawn");
    const auto* body = w.vm().me_state->rigid_bodies.find(w.get_object(lying, "CollisionComponent"));
    int rests = -1;
    for (int i = 0; i < 150; ++i) {
        for (auto* o : w.actors())
            if (w.is_live(o) && o->is_a(officer)) w.set_vec(o, "Location", {15056, 54880, 928});
        if (rests < 0 && body && body->asleep) rests = i;
        game.tick();
    }
    CHECK(w.is_live(lying));
    const auto at = w.get_vec(lying, "Location"), her = w.get_vec(game.player(), "Location");
    std::printf("    the weapon rests after %d ticks\n", rests);
    CHECK(rests > 0);
    CHECK(at.z < her.z - 60.f);  // on the ground
    const auto touches = [&](Object* o) {
        auto list = apt::property(game.player(), "Touching");
        for (int i = 0; i < list.array().num; ++i)
            if (list.element(i).object() == o) return true;
        return false;
    };
    std::printf("    pickup at %.1f %.1f %.1f, she at %.1f %.1f %.1f, collides %d, touched %d\n", double(at.x), double(at.y), double(at.z),
                double(her.x), double(her.y), double(her.z), w.get_bool(lying, "bCollideActors"), int(touches(lying)));
    int back = -1;
    for (int i = 0; i < 60 && back < 0; ++i) {
        game.tick(i < 3 ? MeTriangle : 0);
        if (holds_shotgun(game)) back = i;
    }
    std::printf("    shotgun picked up at tick %d\n", back);
    CHECK(back >= 0);
    if (back >= 0) CHECK_EQ(apt::property(w.get_object(game.player(), "Weapon"), "AmmoCount").as<int>(PropKind::Int), 5);
}

namespace {

// The rows of the renderer as the game fills them, and what they hold of one component.
struct DrawnRows {
    ShotgunOfficers& game;
    std::vector<std::vector<vita::AliceDrawVertex>> rows;
    std::vector<vita::AliceDrawVertex> arms, legs;
    std::vector<vita::AliceDrawVertex*> outputs;
    Sp01VitaCharacters::NpcSkinSlot bank;
    std::vector<Sp01VitaCharacters::TakenRow> taken;
    size_t slot = 0, lit = 0;  // of the component, and how often its light was read
    Vec3 middle{};
    float low = 0;

    explicit DrawnRows(ShotgunOfficers& g) : game(g) {
        auto& cast = game.session.characters();
        for (const size_t size : cast.draw_capacities()) rows.emplace_back(size);
        for (auto& row : rows) outputs.push_back(row.data());
        arms.resize(cast.upper.vertices.size());
        legs.resize(cast.parts[0].vertices.size());
        taken.resize(rows.size());
    }
    // False when no row draws it.
    bool find(const Object* component) {
        auto& cast = game.session.characters();
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
        slot = 0;
        for (size_t i = 0; i < rows.size(); ++i) {
            const int mesh = cast.draw_mesh(i);
            if (mesh < 0) continue;
            bool keep_light = false;
            const bool other = cast.take_row(i, taken[i], &keep_light);
            if (taken[i].component != component) continue;
            CHECK_EQ(slot, 0u);
            slot = i;
            lit += other && !keep_light;
            const size_t count = cast.npcs[size_t(mesh)].vertices.size();
            middle = {}, low = 1.e9f;
            for (size_t v = 0; v < count; ++v) {
                middle = {middle.x + rows[i][v].x / count, middle.y + rows[i][v].y / count, middle.z + rows[i][v].z / count};
                low = std::min(low, rows[i][v].z);
            }
        }
        return slot != 0;
    }
};

}  // namespace

// The PC draws a TdPickup with the mesh of the weapon, where its body is, until it goes.
TEST(me_flight_a_dropped_weapon_is_drawn) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    auto& cast = game.session.characters();
    if (take_shotgun(game) < 0) { CHECK(false); return; }
    for (int i = 0; i < 30; ++i) game.tick();
    const auto *pickup = w.linker().find_class("TdGame.TdPickup"), *officer = w.linker().find_class("TdGame.TdBotPawn");
    auto* eyes = w.local_player()->controller();
    DrawnRows drawn(game);
    Object* lying = nullptr;
    const auto look = [&](int turn) {  // at the weapon, or away from it
        const Vec3 from = w.get_vec(game.player(), "Location"), at = w.get_vec(lying ? lying : game.player(), "Location"),
                   to{at.x - from.x, at.y - from.y, at.z - from.z - 60.f};
        if (lying) w.set_rot(eyes, "Rotation", {int(std::atan2(to.z, std::hypot(to.x, to.y)) * 10430.378f),
                                                int(std::atan2(to.y, to.x) * 10430.378f) + turn, 0});
    };
    int fell = 0, missed = 0, rests = -1;
    uint64_t serial = 0;
    for (int i = 0; i < 150; ++i) {
        for (auto* o : w.actors()) {
            if (!w.is_live(o)) continue;
            if (o->is_a(officer)) w.set_vec(o, "Location", {15056, 54880, 928});
            else if (o->is_a(pickup)) lying = o;
        }
        look(0);
        game.tick(i < 3 ? MeTriangle : 0);
        if (!lying) continue;
        auto* component = w.get_object(lying, "CollisionComponent");
        const auto* body = w.vm().me_state->rigid_bodies.find(component);
        if (!body) { CHECK(false); return; }
        if (!drawn.find(component)) {
            ++missed;
            continue;
        }
        CHECK(drawn.slot > Sp01VitaCharacters::kPlayerWeapon && drawn.slot < Sp01VitaCharacters::kFirstProp);
        const int mesh = cast.base_mesh(cast.draw_mesh(drawn.slot));
        CHECK_EQ(cast.npcs[size_t(mesh)].vertices.size(), 3593u);
        CHECK_EQ(cast.draw_red(drawn.slot), 0.f);
        CHECK_EQ(w.get_float(lying, "LastRenderTime"), float(w.time()));
        const auto at = w.get_vec(lying, "Location");
        const Vec3 off{drawn.middle.x - at.x, drawn.middle.y - at.y, drawn.middle.z - at.z};
        CHECK(std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z) < 60.f);
        const uint64_t now = drawn.bank.rows[drawn.slot].serial;
        if (body->asleep && rests >= 0 && i > rests + 1) CHECK_EQ(now, serial);  // nothing is skinned again
        else ++fell;
        if (body->asleep && rests < 0) rests = i;
        serial = now;
    }
    if (!lying) { CHECK(false); return; }
    auto* component = w.get_object(lying, "CollisionComponent");
    const float floor = w.get_vec(game.player(), "Location").z - w.get_float(w.get_object(game.player(), "CylinderComponent"), "CollisionHeight");
    std::printf("    drawn in the air for %d ticks, at rest from %d, out of the picture %d, lowest point %.2f over her floor\n", fell, rests,
                missed, double(drawn.low - floor));
    CHECK(rests > 0 && fell > 10 && missed < 5);
    CHECK(std::fabs(drawn.low - floor) < 6.f);
    CHECK_EQ(drawn.lit, 2u);  // when it leaves her hand and where it lies
    // With the light of the levels it has that of the place where it lies, as its own mesh asks for it: nobody holds it.
    {
        struct LevelLight { bool before = rooftop_light; LevelLight() { rooftop_light = false; } ~LevelLight() { rooftop_light = before; } } on;
        for (int i = 0; i < 90; ++i) look(0), game.tick();
        CHECK(drawn.find(component));
        const auto* shade = cast.draw_shade(drawn.slot);
        CHECK(shade != nullptr);
        if (!shade) return;
        auto& lights = w.vm().me_state->character_lights;
        const auto settings = CharacterLights::settings(w, component);
        const auto place = cast.dropped_place(component);
        auto sum = lights.sum(w, lying, place, settings, false);
        sum.add(lights.sum(w, lying, place, settings, true));
        const auto want = character_shade(sum);
        std::printf("    its light: environment %d, ambient %.3f %.3f %.3f, lamp %.3f %.3f %.3f\n", int(settings.environment), double(shade->ambient[0]),
                    double(shade->ambient[1]), double(shade->ambient[2]), double(shade->lamp[0]), double(shade->lamp[1]), double(shade->lamp[2]));
        for (int k = 0; k < 3; ++k) {
            CHECK_NEAR(shade->ambient[k], want.ambient[k], .01f);
            CHECK_NEAR(shade->lamp[k], want.lamp[k], .01f);
        }
        CHECK(shade->ambient[0] + shade->lamp[0] > .01f);
    }

    // A blast of the level. At rest the script took it out of the collision tree (TdPickup.CheckForRigidBodySleepState), so
    // the blast does not reach it. One that is still loose flies: the same body, and the picture goes with it.
    // The body of a loose prop is an option, and so is the blast that asks the collision tree.
    struct NewBlast { bool before = loose_old; NewBlast() { loose_old = false; } ~NewBlast() { loose_old = before; } } new_blast;
    auto& bodies = w.vm().me_state->rigid_bodies;
    const auto count = [&] {
        int mine = 0;
        bodies.pickups([&](const Object* actor, const Object* part, const auto&) { mine += actor == lying && part == component; });
        return mine;
    };
    const size_t all = bodies.size();
    CHECK_EQ(count(), 1);
    const Vec3 rest = w.get_vec(lying, "Location"), under{rest.x, rest.y, rest.z - 40};
    auto* charge = const_cast<Vm&>(w.vm()).new_object(w.linker().find_class("Engine.RB_RadialImpulseComponent"), w.world_info(), Name{});
    CHECK(charge != nullptr);
    if (!charge) return;
    w.set_float(charge, "ImpulseRadius", 400);
    w.set_float(charge, "ImpulseStrength", 150);
    w.set_bool(charge, "bVelChange", true);
    for (const bool loose : {false, true}) {
        for (const char* flag : {"CollideActors", "BlockRigidBody"}) {
            CHECK(!w.get_bool(component, flag));
            if (loose) w.set_bool(component, flag, true);
        }
        w.event_parms(charge, "FireImpulse", [&](Function* fn, uint8_t* parms) {
            std::memcpy(parms + fn->find_prop(names().make("Origin"))->offset, &under, sizeof under);
        });
        int thrown = 0;
        float highest = rest.z;
        for (int i = 0; i < 150; ++i) {
            look(0);
            game.tick();
            if (!drawn.find(component)) { CHECK(false); break; }
            const auto at = w.get_vec(lying, "Location");
            CHECK(std::hypot(drawn.middle.x - at.x, drawn.middle.y - at.y, drawn.middle.z - at.z) < 60.f);
            thrown += !bodies.find(component)->asleep;
            highest = std::max(highest, at.z);
        }
        serial = drawn.bank.rows[drawn.slot].serial;
        const auto at = w.get_vec(lying, "Location");
        std::printf("    a blast under it, %s: awake for %d ticks, %.1f up, ends %.1f higher\n", loose ? "loose" : "at rest", thrown, double(highest - rest.z), double(at.z - rest.z));
        CHECK(bodies.find(component)->asleep);
        CHECK(loose ? thrown > 10 && highest > rest.z + 2 && std::fabs(at.z - rest.z) < 8 : !thrown && at.x == rest.x && at.y == rest.y && at.z == rest.z);
        CHECK_EQ(count(), 1);
        CHECK_EQ(bodies.size(), all);
    }

    // Away from it there is no row, and nothing to skin when it comes back.
    look(32768);
    game.tick();
    CHECK(!drawn.find(component));
    look(0);
    game.tick();
    CHECK(drawn.find(component));
    CHECK_EQ(drawn.bank.rows[drawn.slot].serial, serial);
    CHECK(cast.undrawn().empty());

    // A mesh that the pack does not have is named, once.
    auto* cooked = w.get_object(component, "SkeletalMesh");
    w.set_object(component, "SkeletalMesh", w.get_object(w.get_object(game.player(), "Mesh1p"), "SkeletalMesh"));
    for (int i = 0; i < 2; ++i) {
        look(0);
        game.tick();
        CHECK(!drawn.find(component));
    }
    CHECK_EQ(cast.undrawn().size(), 1u);
    if (!cast.undrawn().empty()) CHECK(cast.undrawn().front().find("no cooked weapon") != std::string::npos);
    w.set_object(component, "SkeletalMesh", cooked);

    // An empty weapon goes when nobody has seen it for a tenth of a second, not before (TdPickup.FadeOut.Tick).
    w.event(lying, "Timer");  // the last second of its time
    CHECK(w.script_state(lying)->state && w.script_state(lying)->state->name == names().make("FadeOut"));
    for (int i = 0; i < 60; ++i) {
        look(0);
        game.tick();
    }
    CHECK(w.is_live(lying));
    vita::dropped_weapons_off = true;
    look(0);
    game.tick();
    CHECK(!drawn.find(component));
    game.tick();
    CHECK(w.is_live(lying));
    for (int i = 0; i < 4; ++i) game.tick();
    CHECK(!w.is_live(lying));
    vita::dropped_weapons_off = false;
}

// Five weapons at one place and four rows, or fewer when armed guards take them.
TEST(me_flight_dropped_weapons_share_the_rows) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    auto& cast = game.session.characters();
    if (take_shotgun(game) < 0) { CHECK(false); return; }
    for (int i = 0; i < 30; ++i) game.tick();
    auto* kind = w.linker().find_class("TdGame.TdPickup");
    // She throws hers away. The five are copies of it.
    Object* thrown = nullptr;
    for (int i = 0; i < 40; ++i) {
        game.tick(i < 3 ? MeTriangle : 0);
        for (auto* o : w.actors()) if (!thrown && w.is_live(o) && o->is_a(kind)) thrown = o;
    }
    auto* gun = thrown ? w.get_object(thrown, "PickMesh") : nullptr;
    const auto view = w.get_rot(w.local_player()->controller(), "Rotation");
    const float yaw = float(view.yaw) / 10430.378f;
    const Vec3 her = w.get_vec(game.player(), "Location"), ahead{her.x + 300 * std::cos(yaw), her.y + 300 * std::sin(yaw), her.z + 40};
    if (thrown) w.destroy(thrown);
    std::vector<Object*> parts, pickups;
    for (int i = 0; i < 5; ++i) {
        std::string why;
        auto* lying = w.spawn(kind, nullptr, Name{}, ahead, {}, nullptr, &why);
        if (!gun || !lying) { CHECK(false); return; }
        w.event_parms(lying, "SetPickupMesh", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props) if (names().str(p->name) == "PickupMesh") std::memcpy(args + p->offset, &gun, sizeof gun);
        });
        pickups.push_back(lying);
        parts.push_back(w.get_object(lying, "PickMesh"));
        if (!parts.back() || !w.vm().me_state->rigid_bodies.of(w, parts.back())) {
            auto* p = parts.back();
            std::printf("    no body: mesh %d, physics asset %d, physics %d, owner %d, asset %s, read %d\n", p != nullptr, p && w.get_object(p, "PhysicsAsset"), w.get_byte(lying, "Physics"),
                        p && w.get_object(p, "Owner") == lying, p && w.get_object(p, "SkeletalMesh") ? w.get_object(p, "SkeletalMesh")->path().c_str() : "-",
                        p && animtree_cached_mesh(w.linker(), w.get_object(p, "SkeletalMesh")) != nullptr);
            CHECK(false);
            return;
        }
        w.vm().me_state->rigid_bodies.sleep(w, parts.back());  // they stay where they are
    }
    // Which of the five are in the picture, as digits.
    const auto drawn = [&](size_t rows) {
        cast.dropped_rows = rows;
        w.set_rot(w.local_player()->controller(), "Rotation", {0, view.yaw, 0});
        game.tick();
        std::string which;
        for (size_t k = 0; k < parts.size(); ++k)
            for (size_t i = Sp01VitaCharacters::kPlayerWeapon + 1; i < Sp01VitaCharacters::kFirstProp; ++i)
                if (cast.draw_mesh(i) >= 0 && cast.draw_component(i) == parts[k]) which += char('0' + k);
        return which;
    };
    const auto move = [&](size_t k, float nearer) {
        const auto at = w.get_vec(pickups[k], "Location");
        const Vec3 to{at.x - nearer * std::cos(yaw), at.y - nearer * std::sin(yaw), at.z};
        w.vm().me_state->rigid_bodies.place(w, parts[k], &to, nullptr);
    };
    std::string all;
    for (int i = 0; i < 3; ++i) all = drawn(4);
    std::printf("    of five at one place: %s\n", all.c_str());
    CHECK(all == "0123");  // the order in which they were made, not that of the addresses

    // The guards take two rows while the two last ones are the nearest. They give them back: four again, each once.
    move(2, 150), move(3, 150);
    for (int i = 0; i < 3; ++i) all = drawn(4);
    CHECK(all == "0123");
    for (int i = 0; i < 3; ++i) all = drawn(2);
    std::printf("    two rows: %s\n", all.c_str());
    CHECK(all == "23");
    for (int i = 0; i < 3; ++i) all = drawn(4);
    std::printf("    four rows again: %s\n", all.c_str());
    CHECK(all == "0123");

    // One that cannot be drawn leaves its turn to the next.
    CHECK_EQ(drawn(1).size(), 1u);
    auto* cooked = w.get_object(parts[2], "SkeletalMesh");
    for (const size_t k : {2, 3})
        w.set_object(parts[k], "SkeletalMesh", w.get_object(w.get_object(game.player(), "Mesh1p"), "SkeletalMesh"));
    for (int i = 0; i < 3; ++i) all = drawn(1);
    std::printf("    one row and the two nearest without a mesh: %s\n", all.c_str());
    CHECK(all == "0");
    for (const size_t k : {2, 3}) w.set_object(parts[k], "SkeletalMesh", cooked);

    // One that lies still and is moved by a script while nobody looks shows its new place.
    drawn(4);
    const auto height = [&] {
        for (size_t i = Sp01VitaCharacters::kPlayerWeapon + 1; i < Sp01VitaCharacters::kFirstProp; ++i)
            if (cast.draw_mesh(i) >= 0 && cast.draw_component(i) == parts[0]) return cast.dropped_place(parts[0]).z;
        return 0.f;
    };
    const float before = height();
    w.set_rot(w.local_player()->controller(), "Rotation", {0, view.yaw + 32768, 0});
    game.tick();
    const auto at = w.get_vec(pickups[0], "Location");
    const Vec3 up{at.x, at.y, at.z + 30};
    w.vm().me_state->rigid_bodies.place(w, parts[0], &up, nullptr);
    game.tick();
    game.tick();
    drawn(4);
    CHECK_NEAR(height() - before, 30.f, .1f);
}

namespace {

// She throws the shotgun away in the lobby, from the place and with the view of a recording of the PC. Calls `each` with
// the number of the tick since the throw, the first one 0. The pickup, or null.
template <class Each> Object* throw_in_the_lobby(ShotgunOfficers& game, int pitch, bool empty, Each&& each) {
    auto& w = *game.w;
    if (take_shotgun(game) < 0) return nullptr;
    for (int i = 0; i < 90; ++i) {
        if (i >= 30 && i < 35) game.put({8448, 48150, 4253}, -16384);
        game.tick();
    }
    CHECK_NEAR(w.get_vec(game.player(), "Location").z, 4253.f, .2f);
    if (empty) {
        const int none = 0;
        auto* held = w.get_object(game.player(), "Weapon");
        std::memcpy(held->props + held->cls->find_prop(names().make("AmmoCount"))->offset, &none, sizeof none);
    }
    const auto* pickup = w.linker().find_class("TdGame.TdPickup");
    Object* lying = nullptr;
    for (int i = 0, tick = 0; i < 150; ++i) {
        w.set_rot(w.local_player()->controller(), "Rotation", {pitch, -16384, 0});
        game.tick(i < 3 ? MeTriangle : 0);
        for (auto* o : w.actors()) if (!lying && w.is_live(o) && o->is_a(pickup)) lying = o;
        if (lying && !each(lying, tick++)) break;
    }
    return lying;
}
float apart(Vec3 a, Vec3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

}  // namespace

// Data of the PC: the shotgun, thrown while she stands. Its body has other shapes there, so only the flight is the same.
TEST(me_flight_a_dropped_weapon_falls_as_on_the_pc) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    struct Row { int tick; Vec3 at, speed; };
    const Row flight[] = {{0, {8450.709f, 48143.672f, 4271.439f}, {200, -50, -80}}, {1, {8457.374f, 48142.004f, 4268.107f}, {199.933f, -49.983f, -106.633f}},
                          {5, {8484.012f, 48135.340f, 4245.903f}, {199.667f, -49.917f, -213.078f}}, {10, {8517.259f, 48127.031f, 4198.209f}, {199.334f, -49.834f, -345.934f}}};
    float place = 0, speed = 0;
    int asleep = -1;
    Vec3 at, along;
    CHECK(throw_in_the_lobby(game, 0, false, [&](Object* lying, int tick) {
        const auto* body = w.vm().me_state->rigid_bodies.find(w.get_object(lying, "CollisionComponent"));
        at = w.get_vec(lying, "Location");
        for (const auto& row : flight)
            if (row.tick == tick) place = std::max(place, apart(at, row.at)), speed = std::max(speed, apart(w.get_vec(lying, "Velocity"), row.speed));
        along = quat_rotate(body->rotation, {0, 0, 1});
        if (body->asleep) asleep = tick;
        return !body->asleep;
    }));
    const float turn = std::acos(std::min(1.f, along.x * .78062f - along.y * .62494f)) * 57.29578f;
    std::printf("    flight: %.3f units and %.4f units/s off; rest: %.2f units and %.2f degrees off, asleep in tick %d (28 on the PC)\n",
                double(place), double(speed), double(apart(at, {8550.448f, 48124.043f, 4162.426f})), double(turn), asleep);
    CHECK(place < .25f && speed < .01f);  // she stands .15 higher in ours
    CHECK(apart(at, {8550.448f, 48124.043f, 4162.426f}) < 6 && turn < 6);
    CHECK(asleep > 20 && asleep < 50);
}

// The same throw without rounds, with the view down. Data of the PC: the speed, turned by the pitch of the view, and the state
// FadeOut in the third tick. An actor first ticks in the tick after its spawn in ours, in the same tick on the PC, so every
// count here is one tick late. The weapon falls out of the lower edge of the picture after its eleventh tick, and goes when nobody
// has seen it for more than a tenth of a second. The PC deletes it in the tenth, with its bounds still in the picture; why is not known.
TEST(me_flight_an_empty_weapon_fades_as_on_the_pc) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    int fades = -1, gone = -1, seen = -1;
    CHECK(throw_in_the_lobby(game, 58235 - 65536, true, [&](Object* lying, int tick) {
        if (!w.is_live(lying)) return gone = tick, false;
        if (tick == 0) {
            CHECK(apart(w.get_vec(lying, "Velocity"), {200, 13.3198f, -93.3948f}) < .01f);
            CHECK_NEAR(w.get_float(lying, "LifeSpan"), 1000.f, .001f);  // 999.967 on the PC
        }
        const auto* state = w.script_state(lying);
        if (fades < 0 && state && state->state && state->state->name == names().make("FadeOut")) fades = tick;
        if (w.get_float(lying, "LastRenderTime") == float(w.time())) seen = tick;
        return tick < 60;
    }));
    std::printf("    fades in tick %d (2 on the PC), last seen in tick %d, gone in tick %d (9 on the PC)\n", fades, seen, gone);
    CHECK_EQ(fades, 3);
    CHECK(seen >= 9 && seen <= 12);  // seen for more than a tenth of a second after it began to fade
    CHECK_EQ(gone, seen + 4);        // three ticks are a tenth, not more
}

// TdPickup.SetPickupMesh makes a copy of the mesh of the weapon, `new` with a template. Every flag comes with it, and only
// those that the script then sets are others.
TEST(me_flight_the_mesh_of_a_dropped_weapon_keeps_its_flags) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    for (int i = 0; i < 30; ++i) game.tick();
    auto *kind = w.linker().find_class("TdGame.TdWeapon"), *pickup = w.linker().find_class("TdGame.TdPickup");
    const auto here = w.get_vec(game.player(), "Location");
    std::vector<Class*> weapons;  // without a physics asset the script makes no body and keeps no PickMesh
    for (auto* o : w.linker().objects())
        if (auto* type = dynamic_cast<Class*>(o); type && type->cdo && type != kind && class_is_a(type, kind) &&
                                                  apt::property(apt::property(type->cdo, "Mesh3p").object(), "PhysicsAsset").object()) weapons.push_back(type);
    // What SetPickupMesh sets, by name or through a function, and the mark of a component that is attached.
    const std::set<std::string> script = {"bUpdateSkelWhenNotRendered", "BlockRigidBody", "CollideActors", "BlockActors",
                                          "bHasPhysicsAssetInstance", "bNotifyRigidBodyCollision", "bAttached"};
    size_t tried = 0, limits = 0;
    for (auto* type : weapons) {
        auto* mesh = apt::property(type->cdo, "Mesh3p").object();  // DroppedPickupMesh of a weapon in play
        std::string why;
        auto* lying = w.spawn(pickup, nullptr, Name{}, here, {}, nullptr, &why);
        CHECK(lying != nullptr);
        if (!lying) continue;
        CHECK(w.event_parms(lying, "SetPickupMesh", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props) if (names().str(p->name) == "PickupMesh") std::memcpy(args + p->offset, &mesh, sizeof mesh);
        }));
        auto* copy = w.get_object(lying, "PickMesh");
        std::string others;
        size_t flags = 0, strange = 0;
        if (copy) for (auto* p : copy->cls->all_props) {
            if (p->pk != PropKind::Bool) continue;
            ++flags;
            const bool was = bool_get(p, mesh->props + p->offset), now = bool_get(p, copy->props + p->offset);
            const std::string flag = names().str(p->name);
            strange += was != now && !script.count(flag);
            if (was != now) others += " " + flag + (now ? "+" : "-");
        }
        std::printf("    %s: %zu flags, others:%s\n", names().str(type->name).c_str(), flags, others.c_str());
        CHECK(copy && copy != mesh && copy->archetype == mesh && flags > 60);
        // No distance hides it: the PC leaves a mesh out past its cull distance, and 0 is none.
        for (const char* far : {"CachedCullDistance", "CachedMaxDrawDistance", "LDMaxDrawDistance", "MaxDrawDistance", "CullDistance", "LDCullDistance"})
            if (copy && w.prop_of(copy, far)) {
                ++limits;
                CHECK_EQ(w.get_float(copy, far), 0.f);
            }
        CHECK_EQ(strange, size_t(0));
        ++tried;
        w.destroy(lying);
    }
    std::printf("    %zu weapons, %zu cull distances read\n", tried, limits);
    CHECK(tried > 10 && limits >= tried);
}

// The weapon of a dead officer lies where he fell. She takes it with the same button.
TEST(me_flight_player_takes_the_weapon_of_a_dead_officer) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    for (int i = 0; i < 30; ++i) game.tick();
    game.put({15056, 54880, 928}, 16384);
    for (int i = 0; i < 135; ++i) game.tick();
    game.put({15500, 62250, 1400}, 16384);
    for (int i = 0; i < 45; ++i) game.tick();
    auto* dead = game.bot();
    if (!dead) { CHECK(false); return; }
    // A policeman takes no harm from a blow without an author, and the story keeps this one alive.
    if (auto* mind = w.get_object(dead, "Controller")) w.set_bool(mind, "bGodMode", false);
    auto* bullet = w.linker().find_class("TdGame.TdDmgType_Bullet");
    CHECK(bullet != nullptr);
    CHECK(w.event_parms(dead, "TakeDamage", [&](Function* fn, uint8_t* args) {
        const int damage = 10000;
        const Vec3 at = w.get_vec(dead, "Location");
        auto* by = w.get_object(game.player(), "Controller");
        for (auto* p : fn->own_props) {
            const auto key = names().str(p->name);
            if (key == "Damage" || key == "DamageAmount") std::memcpy(args + p->offset, &damage, sizeof damage);
            if (key == "HitLocation") std::memcpy(args + p->offset, &at, sizeof at);
            if (key == "DamageType") std::memcpy(args + p->offset, &bullet, sizeof bullet);
            if (key == "InstigatedBy") std::memcpy(args + p->offset, &by, sizeof by);
        }
    }));
    const auto *pickup = w.linker().find_class("TdGame.TdPickup"), *officer = w.linker().find_class("TdGame.TdBotPawn");
    CHECK(apt::property(dead, "Health").as<int>(PropKind::Int) <= 0);
    Object* lying = nullptr;
    for (int i = 0; i < 90; ++i) {
        for (auto* o : w.actors()) {
            if (!w.is_live(o)) continue;
            if (o->is_a(pickup)) lying = o;
            else if (o != dead && o->is_a(officer)) w.set_vec(o, "Location", {15056, 54880, 928});
        }
        game.tick();
    }
    CHECK(lying && w.is_live(lying));
    if (!lying) return;
    const auto at = w.get_vec(lying, "Location"), body = w.get_vec(dead, "Location");
    std::printf("    body at %.1f %.1f %.1f, weapon at %.1f %.1f %.1f, body collides %d\n", double(body.x), double(body.y), double(body.z),
                double(at.x), double(at.y), double(at.z), w.is_live(dead) && w.get_bool(dead, "bCollideActors"));
    CHECK(!w.get_object(game.player(), "Weapon"));
    game.put(body, 0);
    for (int i = 0; i < 20; ++i) game.tick();
    const int shells = apt::property(lying, "AmmoCount").as<int>(PropKind::Int);
    int back = -1;
    for (int i = 0; i < 60 && back < 0; ++i) {
        game.tick(i < 3 ? MeTriangle : 0);
        if (w.get_object(game.player(), "Weapon")) back = i;
    }
    std::printf("    weapon picked up at tick %d with %d shells\n", back, shells);
    CHECK(back >= 0);
    if (back >= 0) CHECK_EQ(apt::property(w.get_object(game.player(), "Weapon"), "AmmoCount").as<int>(PropKind::Int), shells);
}

// Avenue opens on Plaza while Faith still holds it. Its level leaves the game,
// and the shotgun must stay in her hands and on the screen.
TEST(me_flight_player_carries_the_shotgun_from_the_avenue_to_plaza) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    auto& cast = game.session.characters();
    auto& streaming = *game.session.story().streaming;
    CHECK(take_shotgun(game) >= 0);
    if (!holds_shotgun(game)) return;
    for (int i = 0; i < 30; ++i) game.tick();
    auto* gun = w.get_object(game.player(), "Weapon");
    auto rounds = [&] { return apt::property(gun, "AmmoCount").as<int>(PropKind::Int); };
    const int before = rounds();
    CHECK_EQ(before, 5);
    const auto capacities = cast.draw_capacities();
    // The start of 01bPlaza_Tunnels, in the slice that both zones share. It is
    // inside volume 2216 of Escape_p, which asks for Plaza.
    game.put({8414, 63276, 525.15f}, 0);
    auto carried = [&](const char* where, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            game.tick();
            const auto* row = game.row(Sp01VitaCharacters::kPlayerWeapon);
            if (row && row->vertices.size() == 3593 && w.get_object(game.player(), "Weapon") == gun) continue;
            std::printf("    %s, tick %d: weapon %s, row %d\n", where, i, holds_shotgun(game) ? "held" : "lost", row != nullptr);
            return false;
        }
        return true;
    };
    for (int i = 0; i < 300 && !game.session.pending_zone_swap(); ++i)
        if (!carried("avenue", 1)) { CHECK(false); return; }
    CHECK(streaming.level_visible("Escape_Plaza") && !streaming.level_loaded("Escape_St1_Spt"));
    CHECK(carried("before the swap", 1));
    CHECK_EQ(game.session.target_zone_index(), 8);
    take_zone_swap(game.session, "Plaza");
    CHECK_EQ(game.session.active_zone_index(), 8);
    CHECK(cast.draw_capacities() == capacities);
    CHECK(carried("plaza", 150));
    CHECK(w.get_object(apt::property(gun, "Mesh").object(), "SkeletalMesh")->path() == kShotgun);
    CHECK_EQ(rounds(), before);
    if (const auto* row = game.row(Sp01VitaCharacters::kPlayerWeapon)) {
        CHECK(!row->textures.empty());
        for (const auto& name : row->textures)
            CHECK(std::filesystem::exists(std::string(stage) + "/characters/" + name + ".vtex"));
    }
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    CHECK(cast.undrawn().empty());
}

// The other zones must not pay for it, and a second visit must find it again.
TEST(me_flight_shotgun_is_in_memory_only_in_its_zone) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    std::string why;
    if (!session.load_characters(why)) throw std::runtime_error(why);
    auto& cast = session.characters();
    const auto rows = cast.draw_capacities();
    auto shotgun = [&] {
        for (size_t i = cast.npc_mesh_count(); i < cast.npcs.size(); ++i)
            if (cast.npcs[i].vertices.size() == 3593) return true;
        return false;
    };
    const struct { const char* point; int zone; size_t weapons; } visits[] = {
        {nullptr, 6, 3}, {"Elev_R1-St1", 7, 4}, {"Plaza", 8, 3}, {"Avenue", 7, 4}, {"After_Office", 4, 3}};
    for (const auto& visit : visits) {
        if (visit.point) {
            if (!session.resume_checkpoint(visit.point, why)) throw std::runtime_error(why);
            take_zone_swap(session, visit.point);
        }
        const size_t lighter = ShotgunOfficers::lighter_weapons(cast);
        std::printf("    E%d weapons=%zu lighter=%zu\n", session.active_zone_index(), ShotgunOfficers::weapons(session), lighter);
        CHECK_EQ(session.active_zone_index(), visit.zone);
        CHECK_EQ(ShotgunOfficers::weapons(session), visit.weapons);
        CHECK_EQ(shotgun(), visit.zone == 7);
        // The rows are sized on the largest weapon, which is another one.
        CHECK(cast.draw_capacities() == rows);
    }
}

// A renderer that streams the levels sends the meshes to the GPU once. The
// shotgun must be among them before its zone, and no row may move after that.
TEST(me_flight_weapons_keep_their_rows_for_one_renderer) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Chase_SolarPanels", "", 0, true);
    auto& session = game.session;
    auto& cast = session.characters();
    auto rows = [&] {
        std::vector<std::tuple<const void*, size_t, size_t>> out;
        for (const auto& mesh : cast.npcs) out.push_back({mesh.indices.data(), mesh.vertices.size(), mesh.indices.size()});
        return out;
    };
    const auto sent = rows();
    const auto capacities = cast.draw_capacities();
    CHECK_EQ(cast.weapon_mesh_count(), 4u);
    ShotgunOfficers::lighter_weapons(cast);
    const struct { const char* point; int zone; } visits[] = {{"Elev_R1-St1", 7}, {"Plaza", 8}, {"Avenue", 7}, {"After_Office", 4}};
    for (const auto& visit : visits) {
        if (!session.resume_checkpoint(visit.point, game.why)) throw std::runtime_error(game.why);
        take_zone_swap(session, visit.point);
        CHECK_EQ(session.active_zone_index(), visit.zone);
        CHECK(rows() == sent);
        CHECK(cast.draw_capacities() == capacities);
        if (std::string_view(visit.point) != "Elev_R1-St1") continue;
        // The mesh was read before its level. The level brings the skeleton.
        game.start("Escape_St1_Spt", 14254);
        const AliceMesh* gun = nullptr;
        for (int i = 0; i < 60 && !gun; ++i) {
            game.tick();
            if (auto* bot = game.bot()) game.near_player(bot);
            for (size_t slot = Sp01VitaCharacters::kPlayerWeapon + 1; slot < Sp01VitaCharacters::kFirstProp; ++slot)
                if (!gun) gun = game.row(slot);
        }
        CHECK(gun && gun->vertices.size() == 3593);
        CHECK(cast.undrawn().empty());
        CHECK(rows() == sent);
    }
}

TEST(me_weapon_mesh_paths_survive_level_changes) {
    amrtest::TempDir dir("me-weapon-paths-XXXXXX");
    const std::string root = dir.path + "/";
    std::ofstream paths(root + "weapon-paths.list");
    auto put = [&](const char* file, const char* path) {
        std::ofstream(root + file).put('x');
        paths << file << '\t' << path << '\n';
    };
    put("weapon-Boat_Deck_Spt-7024.vsk", "wp_berettam93r.sk_berettam93r");
    put("weapon-Boat_PDeck_Spt-5894.vsk", "wp_g36c.sk_g36c");
    put("weapon-TdGame-42526.vsk", "wp_fnscarl.mesh.sk_fnscarl");
    put("weapon-TdGame-42524.vsk", "wp_colt1911.sk_colt1911");
    put("weapon-TdGame-42525.vsk", "wp_fnminimi.sk_fnminimi");
    put("weapon-TdGame-42528.vsk", "wp_neostead.sk_neostead");
    put("weapon-Boat_Deck_Spt-7025.vsk", "wp_m95.sk_m95");
    std::ofstream(root + "weapon-Boat_Deck_Spt-7024.l1.vsk").put('x');
    paths.close();
    const auto files = me_cooked_weapons(dir.path);
    CHECK_EQ(files.size(), 7u);
    Object group{}, nested{}, mesh{};
    mesh.export_index = 3315;  // Boat_Chase_Spt, whose VSK is absent
    nested.outer = &group;
    nested.name = names().make("Mesh");
    auto check = [&](const char* package, const char* name, bool inside, const char* expected) {
        group.name = names().make(package);
        mesh.outer = inside ? &nested : &group;
        mesh.name = names().make(name);
        std::string file;
        for (const auto& entry : files) if (entry.is(&mesh)) {
            CHECK(file.empty());
            file = entry.file();
        }
        CHECK(file == expected);
        const auto* found = me_find_weapon(files, &mesh);
        CHECK(found ? found->file() == expected : !*expected);
    };
    check("WP_BerettaM93R", "SK_BerettaM93R", false, "weapon-Boat_Deck_Spt-7024.vsk");
    check("WP_G36C", "SK_G36C", false, "weapon-Boat_PDeck_Spt-5894.vsk");
    check("WP_FNSCARL", "SK_FNSCARL", true, "weapon-TdGame-42526.vsk");
    check("WP_Colt1911", "SK_Colt1911", false, "weapon-TdGame-42524.vsk");
    check("WP_FNMinimi", "SK_FNMinimi", false, "weapon-TdGame-42525.vsk");
    check("WP_Neostead", "SK_Neostead", false, "weapon-TdGame-42528.vsk");
    check("WP_M95", "SK_M95", false, "weapon-Boat_Deck_Spt-7025.vsk");
    check("WP_G36C", "SK_BerettaM93R", false, "");
    check("WP_BerettaM93R", "SK_BerettaM93R", true, "");
    check("WP_FNSCARL", "SK_FNSCARL", false, "");
    group.name = names().make("WP_BerettaM93R");
    mesh.name = names().make("SK_BerettaM93R");
    auto providers = files;
    providers.push_back({"Boat_Chase_Spt", 3315, "wp_berettam93r.sk_berettam93r"});
    for (int order = 0; order < 2; ++order) {
        const auto* found = me_find_weapon(providers, &mesh);
        CHECK(found && found->package == "Boat_Chase_Spt");
        std::reverse(providers.begin(), providers.end());
    }
    mesh.name.number = 1;
    CHECK(!me_find_weapon(providers, &mesh));
    providers.push_back({"Numbered", 0, "wp_berettam93r.sk_berettam93r_0"});
    CHECK(me_find_weapon(providers, &mesh) == &providers.back());
}

// Every weapon that a level of Flight gives has its mesh in the pack, and there are enough rows for those who hold it.
TEST(me_flight_every_weapon_of_a_pawn_is_in_the_pack) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    const auto dir = std::string(stage) + "/characters";
    const auto cooked = me_cooked_weapons(dir);
    const auto holders = me_weapon_holders(dir);
    size_t given = 0;
    for (int zone = 0; zone < 9; ++zone) {
        const auto from = std::string(stage) + "/E" + std::to_string(zone);
        MeRuntime runtime;
        sp01::boot(runtime, data, from + "/plain", campaign::read_chapter_levels(from + "/zone.levels"), "INT");
        auto& lk = runtime.linker;
        std::map<std::string, int> bots;
        for (size_t i = 0; i < lk.packages().size(); ++i) {
            for (const auto& gun : sp01::given_weapons(lk, i)) {
                ++given;
                std::set<std::string> files;
                for (const bool local : {true, false}) {
                    auto* mesh = sp01::weapon_class_mesh(lk, gun.weapon, local);
                    const auto* found = me_find_weapon(cooked, mesh);
                    if (!mesh || !found)
                        std::printf("    E%d %s: %s is not in the pack\n", zone, gun.from->path().c_str(), gun.name.c_str());
                    CHECK(mesh && found);
                    if (!mesh || !found) continue;
                    files.insert(found->file());
                    // Both real package/export selection and the old indexless format.
                    const auto path = NameTable::lower(mesh->path());
                    const MeWeaponExport exact{mesh->package->name(), mesh->export_index, path};
                    const std::vector<MeWeaponExport> providers{{"A", 0, path}, exact};
                    CHECK(me_find_weapon(providers, mesh) == &providers.back());
                    const std::vector<MeWeaponExport> legacy{{exact.package, exact.index, {}}};
                    CHECK(me_find_weapon(legacy, mesh) == &legacy.front());
                }
                for (const auto& file : files) bots[file] += gun.bots;
            }
        }
        for (const auto& [file, count] : bots) {
            const auto known = holders.find(file);
            std::printf("    E%d %s: %d holders, %d in the list\n", zone, file.c_str(), count, known == holders.end() ? -1 : known->second);
            CHECK(known == holders.end() || known->second >= count);
        }
    }
    CHECK(given > 0);
}

// The gunner of the helicopter holds the largest weapon of the chapter. It has a row of its size, and the
// rows of the other guards keep the size of the rifle.
TEST(me_flight_gunner_holds_the_machine_gun) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "Escape_St1_Spt", 14256);
    const auto& cast = game.session.characters();
    int drawn = 0;
    for (int i = 0; i < 60; ++i) {
        game.tick();
        if (auto* bot = game.bot()) game.near_player(bot);
        const auto capacities = cast.draw_capacities();
        for (size_t slot = Sp01VitaCharacters::kPlayerWeapon + 1; slot < Sp01VitaCharacters::kFirstProp; ++slot) {
            const auto* gun = game.row(slot);
            if (!gun || cast.npcs[size_t(cast.base_mesh(cast.draw_mesh(slot)))].vertices.size() != 10748) continue;
            ++drawn;
            CHECK(capacities[slot] >= gun->vertices.size());
        }
    }
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    const auto capacities = cast.draw_capacities();
    size_t total = 0;
    std::printf("    drawn on %d of 60 ticks, rows", drawn);
    for (size_t slot = Sp01VitaCharacters::kPlayerWeapon; slot < Sp01VitaCharacters::kFirstProp && slot < capacities.size(); ++slot) {
        std::printf(" %zu", capacities[slot]);
        total += capacities[slot];
    }
    std::printf(", %zu bytes in two streams\n", total * 48);
    CHECK(drawn > 45);  // from the tick he is there
    CHECK(cast.undrawn().empty());
    if (capacities.size() > Sp01VitaCharacters::kPlayerWeapon + 1) CHECK_EQ(capacities[Sp01VitaCharacters::kPlayerWeapon + 1], 6425u);
}

// The places of Faith are those of a PC recording of the same helicopter (footbridge, 25 Dec 2026, 103 rounds). She
// never sees the gunner there. The PC then keeps the pose of his birth, and each round starts at the same place beside
// him: 43.3 ahead, 5.5 to the right, 2.3 below. Ours goes on to aim, which moves the start.
TEST(me_flight_gunner_shoots_from_the_place_of_the_pc) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    ShotgunOfficers game(data, stage, "Elev_R1-St1", "", 0);
    auto& w = *game.w;
    const Vec3 pc{43.3f, 5.5f, -2.3f};
    const auto far = [](const Vec3& a, const Vec3& b) {
        return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
    };
    std::map<Object*, int> ammo;
    int rounds = 0, flashes = 0;
    float birth = 1e9f, furthest = 0;
    std::set<std::string> empty;
    size_t nodes = 0;
    // The start of a round in the frame of the gunner: ahead, right, up.
    const auto start = [&](Object* bot) {
        Vec3 from{};
        w.event_parms(bot, "GetWeaponStartTraceLocation", {}, [&](Function* fn, const uint8_t* args) {
            std::memcpy(&from, args + fn->return_prop->offset, sizeof from);
        });
        const auto at = w.get_vec(bot, "Location");
        const auto turn = w.get_rot(bot, "Rotation");
        const float k = 3.14159265f / 32768.f, x = from.x - at.x, y = from.y - at.y, z = from.z - at.z;
        const float sp = std::sin(float(turn.pitch) * k), cp = std::cos(float(turn.pitch) * k), sy = std::sin(float(turn.yaw) * k),
                    cy = std::cos(float(turn.yaw) * k), sr = std::sin(float(turn.roll) * k), cr = std::cos(float(turn.roll) * k);
        return Vec3{x * cp * cy + y * cp * sy + z * sp, x * (sr * sp * cy - cr * sy) + y * (sr * sp * sy + cr * cy) - z * sr * cp,
                    -x * (cr * sp * cy + sr * sy) + y * (cy * sr - cr * sp * sy) + z * cr * cp};
    };
    // His body must hold no empty stand-in of an import that a loaded level carries. Those of the class defaults of a
    // weapon (effects, sounds) are resolved by their readers.
    const auto stand_ins = [&](Object* holder) {
        if (!holder || !holder->cls) return;
        const auto look = [&](const Property* p, Object* o) {
            if (!o || !o->synthesized || o->is_field()) return;
            size_t loaded = 0;
            for (auto* other : w.linker().objects())
                loaded += other && !other->synthesized && other->export_index >= 0 && other->name == o->name && other->path() == o->path();
            if (loaded) empty.insert(names().str(p->name) + " " + o->path());
        };
        for (const auto* p : holder->cls->all_props) {
            if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
                look(p, apt::property(holder, names().str(p->name).c_str()).object());
            } else if (p->pk == PropKind::Array) {
                const auto list = apt::property(holder, names().str(p->name).c_str());
                if (list.array().num == 0 || !prop_inner(const_cast<Property*>(p))) continue;
                const auto inner = prop_inner(const_cast<Property*>(p))->pk;
                if (inner != PropKind::Object && inner != PropKind::Component) continue;
                for (int i = 0; i < list.array().num; ++i) look(p, list.element(i).object());
            }
        }
    };
    const auto step = [&] {
        game.tick();
        for (const auto& pair : w.kismet()->spawned()) {
            auto* bot = pair.pawn;
            auto* gun = w.is_live(bot) ? w.get_object(bot, "Weapon") : nullptr;
            if (!w.is_live(gun) || gun->cls->path() != "TdSharedContent.TdWeapon_Machinegun_FNMinimi") continue;
            const int now = apt::property(gun, "AmmoCount").as<int>(PropKind::Int);
            const auto [known, fresh] = ammo.emplace(bot, now);
            if (fresh) {
                auto* mesh = w.get_object(bot, "Mesh3p");
                if (auto* tree = animtree_runtime(w, mesh)) nodes = tree->nodes().size();
                for (auto* holder : {bot, mesh, w.get_object(bot, "Controller")}) stand_ins(holder);
            }
            if (!w.get_bool(bot, "bHidden")) birth = std::min(birth, far(start(bot), pc));
            const bool shot = now < known->second;
            known->second = now;
            if (!shot) continue;
            ++rounds;
            const auto from = start(bot);
            furthest = std::max(furthest, far(from, pc));
            auto* flash = w.get_object(gun, "MuzzleFlashPSC");
            flashes += flash && w.get_object(flash, "Template");
            if (rounds <= 3) std::printf("    round %d starts %.2f %.2f %.2f from him\n", rounds, double(from.x), double(from.y), double(from.z));
        }
    };
    for (int i = 0; i < 60; ++i) step();
    game.put({14484, 47025, 3295}, 16384);
    for (int i = 0; i < 10; ++i) step();
    game.put({14939.6f, 48763, 2441}, 16384);
    for (int i = 0; i < 88; ++i) step();
    game.put({14930, 51300, 1392}, 16384);
    for (int i = 0; i < 160; ++i) {
        w.set_float(game.player(), "Health", 100.f);
        w.set_vec(game.player(), "Location", {14930, 51300 + 23.65f * float(i), 1381.15f});
        w.set_vec(game.player(), "Velocity", {0, 709, 0});
        step();
    }
    for (const auto& line : empty) std::printf("    empty stand-in: %s\n", line.c_str());
    std::printf("    %d rounds, %d with a flash, tree of %zu nodes, start %.2f from the PC in the first pose, at most %.2f later\n", rounds,
                flashes, nodes, double(birth), double(furthest));
    CHECK(rounds > 5);
    CHECK_EQ(flashes, rounds);
    CHECK_EQ(nodes, 17u);
    CHECK(empty.empty());
    CHECK(birth < .2f);
    CHECK(furthest < 35);
}

namespace {

// One body that the factories of Flight E3 to E8 can create, read from the
// packages alone: most of these actions are never met on the usual route.
struct FactoryBody {
    std::string body, head, weapon;
    std::vector<std::pair<std::string, int>> bones;
    std::set<std::string> from;
};

std::string text_of(Object* object, const char* field) {
    const auto text = apt::property(object, field).as<ScriptArray>(PropKind::Str);
    return text.data && text.num > 1 ? str_get(text) : std::string();
}

std::map<std::string, FactoryBody> flight_factory_bodies(const char* data, const char* stage) {
    std::map<std::string, FactoryBody> out;
    for (int zone = 3; zone < 9; ++zone) {
        const auto dir = std::string(stage) + "/E" + std::to_string(zone);
        MeRuntime runtime;
        sp01::boot(runtime, data, dir + "/plain", campaign::read_chapter_levels(dir + "/zone.levels"), "INT");
        auto& lk = runtime.linker;
        for (auto* op : lk.objects()) {
            if (!op || !op->package || op->export_index < 0 || (op->flags & RF_ClassDefaultObject) ||
                !apt::is_a(op, "SeqAct_ActorFactory")) continue;
            auto* factory = apt::property(op, "Factory").object();
            if (!factory || !apt::is_a(factory, "TdActorFactoryAI")) continue;
            auto* type = td_factory_template(lk, op, factory);
            if (!type) throw std::runtime_error(op->path() + ": no bot template");
            FactoryBody row;
            row.body = text_of(type->cdo, "SkeletalMesh");
            row.head = text_of(type->cdo, "AdditionalSkeletalMesh");
            row.weapon = text_of(type->cdo, "MainWeaponClass");
            auto& kept = out.try_emplace(type->path(), row).first->second;
            kept.from.insert("E" + std::to_string(zone) + " " + op->package->name() + " #" +
                             std::to_string(op->export_index + 1));
            if (!kept.bones.empty()) continue;
            SkelMesh mesh;
            std::string why;
            if (!load_skeletal_bind_pose(lk, lk.find(row.body), &mesh, &why))
                throw std::runtime_error(row.body + ": " + why);
            for (const auto& bone : mesh.bones) kept.bones.push_back({bone.name, bone.parent});
        }
    }
    return out;
}

// Two bodies that only Flight has. The --bots cook writes them.
bool flight_only(const std::string& name) {
    return name == "TdGame.AITemplate_Gunner" || name == "TdGame.AITemplate_PatrolCop_Remington";
}

void check_flight_factory_bodies(bool own) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    const auto bodies = flight_factory_bodies(data, stage);
    CHECK(bodies.size() >= 4);
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    std::string why;
    if (!session.load_characters(why)) throw std::runtime_error(why);
    const auto& cast = session.characters();
    size_t checked = 0;
    for (const auto& [name, row] : bodies) {
        if (flight_only(name) != own) continue;
        ++checked;
        const int rig = cast.bot_rig(NameTable::lower(row.body), NameTable::lower(row.head));
        bool same = rig >= 0 && cast.npcs[size_t(rig)].bones.size() == row.bones.size();
        for (size_t i = 0; same && i < row.bones.size(); ++i) {
            const auto& bone = cast.npcs[size_t(rig)].bones[i];
            same = bone.name == row.bones[i].first && bone.parent == row.bones[i].second;
        }
        std::printf("    %s: %s + %s, %s: %s\n", name.c_str(), row.body.c_str(), row.head.c_str(), row.weapon.c_str(),
                    rig < 0 ? "NO COOKED MESH" : same ? cast.npc_mesh_name(size_t(rig)).c_str() : "ANOTHER SKELETON");
        if (rig >= 0 && !same) {
            const auto& cooked = cast.npcs[size_t(rig)].bones;
            std::printf("      %zu bones, %zu cooked\n", row.bones.size(), cooked.size());
            for (size_t i = 0; i < std::max(cooked.size(), row.bones.size()); ++i) {
                const std::string want = i < row.bones.size() ? row.bones[i].first : "-";
                const std::string have = i < cooked.size() ? cooked[i].name : "-";
                if (want != have) std::printf("      bone %zu: %s, cooked %s\n", i, want.c_str(), have.c_str());
            }
        }
        for (const auto& from : row.from) std::printf("      %s\n", from.c_str());
        CHECK(rig >= 0);
        CHECK(same);
    }
    CHECK(checked > 0);
}

}  // namespace

TEST(me_flight_factory_bots_have_a_cooked_body) { check_flight_factory_bodies(false); }

TEST(me_flight_gunner_and_shotgun_bots_have_a_cooked_body) { check_flight_factory_bodies(true); }

// The tick in which a vault reaches its goal still flies on with the speed she has (APawn::physFlying). Without it she
// stands still there and is 25 units behind for the rest of the run. The end of the vault is the place that MovementTrace
// (011F9760) gives, one unit above the contact. The places are those of the PC with the
// same stick at 30 ticks a second.
TEST(me_flight_a_vault_ends_with_a_last_step) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    game.ticks(30);
    game.put({7810.2f, 37994.9f, 3900.15f}, 2376);
    game.w.set_vec(game.pawn(), "Velocity", {634, 150, 0});
    auto check = [&](const char* when, int move, Vec3 pc) {
        const auto at = game.w.get_vec(game.pawn(), "Location");
        std::printf("    %s: state %d, off by %.2f %.2f %.2f\n", when, game.move(), double(at.x - pc.x), double(at.y - pc.y),
                    double(at.z - pc.z));
        CHECK_EQ(game.move(), move);
        CHECK_NEAR(at.x, pc.x, .2f);
        CHECK_NEAR(at.y, pc.y, .2f);
        CHECK_NEAR(at.z, pc.z, .5f);
    };
    game.ticks(13, 0, true);
    game.ticks(3, MeL1, true);
    check("over the panel", 9, {8149.84f, 38073.64f, 3946.75f});
    game.ticks(18, 0, true);
    check("last tick of the vault", 9, {8525.96f, 38160.84f, 3898.62f});
    game.ticks(1, 0, true);
    check("first tick after it", 1, {8550.60f, 38166.55f, 3882.16f});
}

// A jump to the side from a hang is a clip that carries her. The PC moves her by the step her mesh took one tick before
// (00EFC460): the first tick stands still, and she keeps the speed of the last step when the clip ends. Places of the PC
// at 60 ticks a second, c011844_left_1.
TEST(me_flight_a_clip_carries_her_one_tick_later) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    FlightLift game{session};
    auto ticks = [&](int count, uint32_t buttons = 0, bool left = false) {
        for (int i = 0; i < count; ++i) {
            PadSample pad{};
            pad.dt = 1.f / 60;
            pad.buttons = buttons;
            if (left) pad.lx = 0;
            if (!session.tick_pad(pad)) throw std::runtime_error("game stopped");
        }
    };
    game.ticks(30);
    ticks(4, MeL2);
    game.put({15544.5f, -5408.7f, 11864.2f}, 16384);
    game.w.set_float(game.pawn(), "EnterFallingHeight", 11864.2f);
    ticks(90);
    struct Row { int tick, move; float y, z; };
    constexpr Row pc[] = {{0, 10, -5408.998f, 11844.200f}, {1, 10, -5408.461f, 11847.100f}, {2, 10, -5407.924f, 11849.999f},
        {3, 10, -5407.412f, 11852.882f}, {56, 10, -5378.031f, 12011.731f}, {72, 10, -5362.812f, 12032.607f},
        {91, 10, -5342.269f, 12030.737f}, {92, 1, -5341.156f, 12030.737f}, {93, 1, -5340.191f, 12029.150f},
        {97, 1, -5337.457f, 12029.150f}};
    int now = -1;
    for (const auto& at : pc) {
        for (; now < at.tick; ++now) ticks(1, now + 1 < 6 ? MeL1 : 0, now + 1 < 60);
        const auto p = game.w.get_vec(game.pawn(), "Location");
        std::printf("    tick %d: state %d, off by %.3f %.3f\n", at.tick, game.move(), double(p.y - at.y), double(p.z - at.z));
        CHECK_EQ(game.move(), at.move);
        CHECK_NEAR(p.y, at.y, .1f);
        CHECK_NEAR(p.z, at.z, .1f);
    }
}

// A hit turns her view for 23 ticks, to the side it comes from (0x01264410 and 0x012b0d60).
TEST(me_flight_a_hit_turns_her_view) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(60);
    auto* manager = w.get_object(w.get_object(game.pc, "myHUD"), "EffectManager");
    CHECK(manager && w.get_object(manager, "ThePlayerPawn") == game.pawn());
    auto hit = [&](Vec3 dir, uint8_t kind) {
        w.event_parms(manager, "DisplayHit", [&](Function* fn, uint8_t* args) {
            std::memcpy(args + fn->find_prop(names().make("HitDir"))->offset, &dir, sizeof dir);
            const int damage = 15;
            std::memcpy(args + fn->find_prop(names().make("Damage"))->offset, &damage, sizeof damage);
            args[fn->find_prop(names().make("DamageType"))->offset] = kind;
        });
    };
    // Pitch, yaw and roll that the bone of the camera adds to the one of the eye, in degrees.
    auto turn = [&] {
        auto* tree = animtree_runtime(w, w.get_object(game.pawn(), "Mesh1p"));
        Quat e{}, c{};
        CHECK(tree && tree->bone_transform(names().make("EyeJoint"), 2, nullptr, &e));
        CHECK(tree->bone_transform(names().make("CameraJoint"), 2, nullptr, &c));
        const Quat q = quat_normalize(quat_mul({-e.x, -e.y, -e.z, e.w}, c));
        return std::asin(std::clamp(2.f * (q.y * q.z - q.w * q.x), -1.f, 1.f)) * 57.29578f;
    };
    auto clip = [&]() -> std::string {
        auto* node = w.get_object(game.pawn(), "CustomCameraNode");
        auto* tree = animtree_runtime_for_object(w, node);
        auto* seq = w.get_bool(node, "bIsPlayingCustomAnim") ? tree->custom_sequence(node) : nullptr;
        return seq ? names().str(w.get_name(seq, "AnimSeqName")) : "";
    };
    auto facing = [&](float ahead, float right, float up) {
        float x[3], y[3], z[3];
        const auto r = w.get_rot(game.pawn(), "Rotation");
        rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
        return Vec3{ahead * x[0] + right * y[0] + up * z[0], ahead * x[1] + right * y[1] + up * z[1],
                    ahead * x[2] + right * y[2] + up * z[2]};
    };
    struct Case { const char* clip; Vec3 dir; uint8_t kind; };
    const Case cases[] = {
        {"gethitfront", {1, 0, 0}, 0}, {"gethitright", {0, 1, 0}, 0}, {"gethitback", {-1, .2f, 0}, 0},
        {"gethitleft", {0, -1, 0}, 0}, {"gethittaser", {1, 0, 0}, 1}, {"gethitback", {-1, 0, 0}, 3},
        {"gethitfront", {.9f, 0, -.3f}, 4}, {"gethitright", {.3f, .05f, -.9f}, 4},
    };
    const float rest = turn();
    CHECK(std::fabs(rest) < .2f);
    for (const auto& c : cases) {
        CHECK(clip().empty());
        hit(facing(c.dir.x, c.dir.y, c.dir.z), c.kind);
        const std::string now = clip();
        std::printf("    kind %d, %s:", int(c.kind), now.c_str());
        CHECK(names().make(now.c_str()) == names().make(c.clip));
        float most = 0;
        for (int i = 0; i < 28; ++i) {
            game.ticks(1);
            const float roll = turn();
            if (i < 25) std::printf(" %.2f", double(roll));
            if (std::fabs(roll) > std::fabs(most)) most = roll;
        }
        std::printf("\n");
        CHECK(std::fabs(most) > 1.f);
        CHECK_NEAR(turn(), rest, .01f);
    }
    // The other kinds are for the screen alone, and a second bullet within 0.2 s does not start another clip.
    for (uint8_t kind : {2, 5, 6, 7}) {
        hit(facing(1, 0, 0), kind);
        CHECK(clip().empty());
    }
    hit(facing(1, 0, 0), 0);
    game.ticks(5);
    hit(facing(-1, 0, 0), 0);
    CHECK(names().make(clip().c_str()) == names().make("gethitfront"));
    // The manager takes each tick from 0.2 (0x01265490), and a hit asks for exactly zero (0x01264410). Six ticks of 1/30
    // leave 7e-9 in a float, so the seventh is the first that lets a bullet through.
    game.ticks(1);
    hit(facing(-1, 0, 0), 0);
    CHECK(names().make(clip().c_str()) == names().make("gethitfront"));
    game.ticks(1);
    hit(facing(-1, 0, 0), 0);
    CHECK(names().make(clip().c_str()) == names().make("gethitback"));
}

// Starts a factory by hand and closes its Spawn input. The level starts the same factory a little later by
// itself. A start of an action that runs makes no second wave, but it runs the action once more in that tick,
// in the queue of the PC too (00e11ae0): the next man would come a tick early. The recordings have one start.
static void start_factory_once(World& w, Object* op) {
    CHECK(w.kismet()->activate_input(op, 0));
    const auto off = apt::property(op, "InputLinks").element(0).field("bDisabled");
    if (!off.property || !off.data) throw std::runtime_error("no Spawn input on " + op->path());
    bool_set(off.property, const_cast<uint8_t*>(off.data), true);
}

// The first wave of the Plaza: where and when each policeman appears. GOG
// 41238 at a fixed 1/30 s, recorded frame by frame from 01bPlaza_Tunnels.
// A bot is created hidden and stands still for eleven ticks of setup. Only
// then does it join the game and start the delay of the next one. A new map
// starts at the first spawn point, a respawn at the second: the script reset
// of the factory writes 0 in LastSpawnIdx, and the authored value is -1.
TEST(me_flight_plaza_first_wave_spawns_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    const std::string root = "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.";
    struct Squad {
        const char* factory;
        Vec3 points[3];
    };
    const Squad squads[] = {
        {"SeqAct_TdActorFactory_4", {{4884.82f, 63343.12f, 925}, {4475, 63451, 925}, {4872, 63588, 925}}},
        {"SeqAct_TdActorFactory_5", {{13518.49f, 64142.86f, 525}, {13634.35f, 64550.48f, 525},
                                     {13763.57f, 64150.88f, 525}}},
    };
    auto number = [](Object* o, const char* key) { return apt::property(o, key).as<int32_t>(PropKind::Int); };
    for (int life = 0; life < 2; ++life) {
        game.ticks(5);
        for (const auto& squad : squads) {
            Object* op = nullptr;
            for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
                     w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
                if (o->path() == root + squad.factory) op = o;
            if (!op) throw std::runtime_error(squad.factory);
            CHECK_EQ(number(op, "LastSpawnIdx"), life - 1);
            // After the death the level starts its first wave again by itself.
            // A Spawn has no effect until those men have died.
            if (life && w.get_bool(op, "bActive")) {
                for (auto* bot : game.policemen())
                    if (w.get_object(w.get_object(bot, "Controller"), "Team") == w.get_object(op, "Team"))
                        CHECK(w.event(bot, "Suicide"));
                game.ticks(2);
                CHECK(!w.get_bool(op, "bActive"));
            }
            std::set<Object*> known;
            for (auto* bot : game.policemen()) known.insert(bot);
            Object* bot = nullptr;
            int created = 0, first = 0, wave = 0;
            start_factory_once(w, op);
            for (int tick = 0; tick < 100 && wave < 3; ++tick) {
                game.ticks(1);
                for (auto* a : game.policemen()) {
                    if (!known.insert(a).second) continue;
                    CHECK(!bot);
                    bot = a;
                    created = tick;
                    if (!wave) first = tick;
                }
                if (!bot) continue;
                const auto at = w.get_vec(bot, "Location");
                const auto& want = squad.points[(wave + life) % 3];
                const bool ready = number(op, "SpawnedCount") > wave;
                if (tick == created) {
                    std::printf("    life %d %s bot %d tick %d at %.2f %.2f %.2f\n", life, squad.factory, wave,
                                tick - first, double(at.x), double(at.y), double(at.z));
                    CHECK_EQ(tick - first, 28 * wave);
                }
                if (!ready || tick == created) {
                    CHECK_NEAR(at.x, want.x, .02f);
                    CHECK_NEAR(at.y, want.y, .02f);
                    CHECK_NEAR(at.z, want.z, .02f);
                }
                CHECK_EQ(w.get_bool(bot, "bHidden"), !ready);
                if (!ready) continue;
                CHECK_EQ(tick - created, 11);
                CHECK_EQ(number(op, "LastSpawnIdx"), (wave + life) % 3);
                CHECK_EQ(number(bot, "SetupTemplateCount"), 5);
                bot = nullptr;
                ++wave;
            }
            CHECK_EQ(wave, 3);
        }
        if (!life) game.die();
    }
    check_no_script_gap(w);
}

// PointSelection 1: the PC (0x0125b7d9) shuffles the places before each creation, then takes the first one. When SpawnActor
// refuses it, the loop of 0x01258690 (0x012587c8, 0x012588c6) goes on to the next place of the same order in the same tick.
TEST(me_flight_factory_that_chooses_by_chance_shuffles_its_places) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    int created = 0, chosen = 0, passed_over = 0;
    for (const char* name : {"SeqAct_TdActorFactory_4", "SeqAct_TdActorFactory_5"}) {
        Object* op = nullptr;
        for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
                 w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
            if (o->path() == std::string("Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.") + name) op = o;
        if (!op) throw std::runtime_error(name);
        const auto places = [&] {
            std::vector<Object*> out;
            const auto list = apt::property(op, "SpawnPoints");
            for (int i = 0; i < list.array().num; ++i) out.push_back(list.element(i).object());
            return out;
        };
        // The places that the level links, read when the action starts. Their order is the one of chance.
        std::set<Object*> linked, used;
        int orders = 0;
        std::vector<Object*> before;
        w.set_byte(op, "PointSelection", 1);
        std::set<Object*> known;
        for (auto* bot : game.policemen()) known.insert(bot);
        start_factory_once(w, op);
        for (int tick = 0; tick < 100; ++tick) {
            game.ticks(1);
            for (auto* bot : game.policemen()) {
                if (!known.insert(bot).second) continue;
                ++created;
                auto now = places();
                const std::set<Object*> all(now.begin(), now.end());
                CHECK(now.size() == 3 && all.size() == 3);
                if (linked.empty()) linked = all;
                CHECK(all == linked);
                orders += now != before;
                before = now;
                const auto at = w.get_vec(bot, "Location");
                size_t place = 0;
                const auto apart = [&](Object* a, Object* b) {
                    const auto from = w.get_vec(a, "Location"), to = w.get_vec(b, "Location");
                    return std::hypot(to.x - from.x, to.y - from.y);
                };
                while (place < now.size() && apart(bot, now[place]) > .02f) ++place;
                CHECK(place < now.size());
                if (place == now.size()) continue;
                // Each place before his in the order is taken: a man there would stand in another.
                const auto size = [&](Object* man) {
                    auto* cylinder = w.get_object(man, "CylinderComponent");
                    return std::pair{w.get_float(cylinder, "CollisionRadius"), w.get_float(cylinder, "CollisionHeight")};
                };
                for (size_t earlier = 0; earlier < place; ++earlier) {
                    bool taken = false;
                    for (auto* other : game.policemen()) {
                        if (other == bot) continue;
                        const auto [r, h] = size(bot);
                        const auto [other_r, other_h] = size(other);
                        taken |= apart(other, now[earlier]) < r + other_r && std::abs(w.get_vec(other, "Location").z - at.z) < h + other_h;
                    }
                    CHECK(taken);
                    ++passed_over;
                }
                std::printf("    %s bot %d at %s, number %zu of the order\n", name, created, names().str(now[place]->name).c_str(), place + 1);
                used.insert(now[place]);
            }
        }
        CHECK(orders > 1);
        CHECK(!used.empty());
        chosen += int(used.size());
    }
    CHECK_EQ(created, 6);
    CHECK(chosen > 2);  // more than one place for one of the two actions
    std::printf("    %d taken places passed over\n", passed_over);
}

// Several factories fire in one tick. ai_arrival makes their men one per tick,
// and each of them appears at the place and in the tick of the PC.
namespace {
struct ArrivalWave {
    struct Man {
        Object* pawn;
        std::string place, type;
        int made, seen;
    };
    FlightLift& game;
    World& w = game.w;
    std::vector<Object*> ops;
    std::vector<Man> men;
    std::set<Object*> known;

    // Of every class, not only the assault policemen.
    static std::vector<Object*> bots(World& w) {
        std::vector<Object*> out;
        for (auto* a : w.actors())
            if (w.is_live(a) && a->is_a(w.linker().find_class("TdGame.TdBotPawn"))) out.push_back(a);
        return out;
    }
    ArrivalWave(FlightLift& lift, size_t count) : game(lift) {
        for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
                 w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true)) {
            int points = 0;
            const auto links = apt::property(o, "VariableLinks");
            for (int i = 0; i < links.array().num; ++i)
                if (str_get(links.element(i).field("LinkDesc").as<ScriptArray>(PropKind::Str)) == "Spawn Point")
                    points += links.element(i).field("LinkedVariables").array().num;
            if (ops.size() < count && !w.get_bool(o, "bActive") && w.get_bool(o, "bEnabled") && points &&
                apt::property(o, "Factory").object() &&
                apt::property(o, "SpawnedCount").as<int32_t>(PropKind::Int) == 0) ops.push_back(o);
        }
        for (auto* bot : bots(w)) known.insert(bot);
    }
    void start() {
        for (auto* op : ops) CHECK(w.kismet()->activate_input(op, 0));
    }
    void ticks(int count) {
        for (int i = 0; i < count; ++i) {
            game.ticks(1);
            for (auto* a : bots(w)) {
                if (!known.insert(a).second) continue;
                const auto at = w.get_vec(a, "Location");
                char place[80];
                std::snprintf(place, sizeof place, "%.2f %.2f %.2f %d", double(at.x), double(at.y), double(at.z),
                              w.get_rot(a, "Rotation").yaw);
                men.push_back({a, place, a->cls->path(), game.now, 0});
            }
            for (auto& man : men)
                if (!man.seen && w.is_live(man.pawn) && !w.get_bool(man.pawn, "bHidden")) man.seen = game.now;
        }
    }
    int hidden() const {
        int n = 0;
        for (auto* a : bots(w)) n += w.get_bool(a, "bHidden");
        return n;
    }
};
// The value of a field with all that is in it. An object counts as its class.
void field_text(std::string& out, const Property* p, const uint8_t* data) {
    char text[64];
    if (p->pk == PropKind::Bool) std::snprintf(text, sizeof text, "%d ", int(bool_get(p, data)));
    else if (p->pk == PropKind::Byte) std::snprintf(text, sizeof text, "%d ", int(*data));
    else if (p->pk == PropKind::Int) {
        int32_t value;
        std::memcpy(&value, data, sizeof value);
        std::snprintf(text, sizeof text, "%d ", value);
    } else if (p->pk == PropKind::Float) {
        float value;
        std::memcpy(&value, data, sizeof value);
        std::snprintf(text, sizeof text, "%.9g ", double(value));
    } else if (p->pk == PropKind::Name) {
        Name value;
        std::memcpy(&value, data, sizeof value);
        out += names().str(value) + " ";
        return;
    } else if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
        Object* value;
        std::memcpy(&value, data, sizeof value);
        out += (!value ? "none" : value->cls ? names().str(value->cls->name) : "class") + " ";
        return;
    } else if (p->pk == PropKind::Struct) {
        for (const auto* q : static_cast<const Struct*>(p->ref)->all_props)
            for (int i = 0; i < q->array_dim; ++i) field_text(out, q, data + q->offset + i * q->elem_size);
        return;
    } else if (p->pk == PropKind::Array) {
        const auto* list = reinterpret_cast<const ScriptArray*>(data);
        const auto* inner = static_cast<const Property*>(p->ref);
        out += std::to_string(list->num) + ": ";
        for (int i = 0; inner && i < list->num; ++i)
            field_text(out, inner, static_cast<const uint8_t*>(list->data) + i * prop_element_stride(inner));
        return;
    } else return;
    out += text;
}
// Every field of a man, his controller and his weapon.
std::map<std::string, std::string> arrival_state(World& w, Object* pawn) {
    std::map<std::string, std::string> out;
    auto* controller = w.get_object(pawn, "Controller");
    const std::pair<const char*, Object*> parts[] = {
        {"pawn", pawn}, {"controller", controller}, {"weapon", w.get_object(pawn, "Weapon")},
        {"mesh", w.get_object(pawn, "Mesh")}, {"inventory", w.get_object(pawn, "InvManager")}};
    for (const auto& [name, o] : parts) {
        out[std::string(name) + " class"] = o ? o->cls->path() : "none";
        if (!o) continue;
        for (const auto* p : o->cls->all_props) {
            auto& all = out[std::string(name) + "." + names().str(p->name)];
            for (int i = 0; i < p->array_dim; ++i) field_text(all, p, o->props + p->offset + i * p->elem_size);
            // BeginAdvance and StartTestingCombatTransitions draw these rates: a + a * FRand(). One outside of that stays.
            for (const auto& [timer, low] : {std::pair<std::string, float>{"TestAdvanceMovement ", .1f},
                                             {"TestCombatTransitions ", .1f}, {"TestLastKnownLocationVisible ", .2f}}) {
                size_t at = all.find(timer);
                if (at == std::string::npos) continue;
                at += timer.size();
                const float rate = std::strtof(all.c_str() + at, nullptr);
                if (rate >= low && rate <= 2 * low) all.replace(at, all.find(' ', at) - at, "random");
            }
        }
    }
    if (auto* mesh = w.get_object(pawn, "Mesh")) {
        auto* tree = w.get_object(mesh, "Animations");
        std::string all = tree ? test_support::tree_text(tree) : "none";
        const std::string own = names().str(pawn->name);  // the number of a name counts the actors made before
        for (size_t at; (at = all.find(own)) != std::string::npos;) all.replace(at, own.size(), "PAWN");
        out["tree"] = all;
    }
    return out;
}
struct ArrivalSetting {
    AiArrival before = ai_arrival;
    explicit ArrivalSetting(AiArrival value) { ai_arrival = value; }
    ~ArrivalSetting() { ai_arrival = before; }
};
}  // namespace

TEST(me_flight_men_of_one_tick_are_made_apart_and_appear_together) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    // What a man has from the tick he was made in and from the random numbers,
    // which come in another order.
    const auto apart = [](const std::string& key) {
        for (const char* end : {".CreationTime", ".SpawnTime", ".noise1time", ".NetUpdateTime", ".MeleePredictionTime",
                                ".SightCounter", ".ActualFireIntervalNoise", "GoodFiringPosition", ".PathfindingGoalPos", ".RouteCache", ".RouteDist",
                                ".fCurrentRouteDistance", ".DirectionOfMovement"}) {
            const std::string tail = end;
            if (key.size() >= tail.size() && key.compare(key.size() - tail.size(), tail.size(), tail) == 0) return true;
        }
        return false;
    };
    // Her outer body leans with random numbers too, and moves what the men aim at.
    struct OldBody {
        int before = old_poses;
        OldBody() { old_poses |= 2; }
        ~OldBody() { old_poses = before; }
    } const old_body;
    // One man, a few, then more than the queue takes: the fifth comes with the
    // fourth. Not every factory of the map makes a man in this state.
    for (const size_t count : {size_t(1), size_t(4), size_t(8)}) {
        std::vector<int> turns;
        std::map<std::string, std::array<int, 2>> pc;
        std::map<std::string, std::map<std::string, std::string>> state;
        int differ = 0;
        int most = 0;
        for (const auto way : {AiArrival::Together, AiArrival::OnePerTick, AiArrival::Stages}) {
            const ArrivalSetting setting(way);
            Sp01VitaSession session;
            flight_at(session, data, stage, "01bPlaza_Tunnels");
            FlightLift game{session};
            game.ticks(5);
            ArrivalWave wave(game, count);
            CHECK_EQ(wave.ops.size(), count);
            const int start = game.now;
            // Who looks for the player in each tick, and the guards that the
            // manager counts: a man from the tick in which the PC makes him.
            auto* managers = game.w.linker().find_class("TdGame.TdAIManager");
            Object* manager = nullptr;
            for (auto* a : game.w.actors()) if (a && a->is_a(managers)) manager = a;
            CHECK(manager);
            std::vector<int> here;
            wave.start();
            for (int tick = 0; tick < 12; ++tick) {
                wave.ticks(1);
                const auto* p = game.w.prop_of(manager, "UpdateVisibilityIndex");
                int32_t turn = -1;
                std::memcpy(&turn, manager->props + p->offset, sizeof turn);
                here.push_back(turn);
                // Its scripts share the path searches by the number of guards.
                for (const char* list : {"AIControllers", "PathfindingData"})
                    here.push_back(reinterpret_cast<const ScriptArray*>(
                        manager->props + game.w.prop_of(manager, list)->offset)->num);
            }
            if (way == AiArrival::Together) turns = here;
            if (here != turns) {
                std::printf("    way %d, %zu factories, turns and guards on the PC and here:", int(way), count);
                for (size_t i = 0; i < here.size(); ++i) std::printf(" %d/%d", turns[i], here[i]);
                std::printf("\n");
            }
            CHECK(here == turns);
            if (way == AiArrival::Together) most = int(wave.men.size());
            CHECK(most >= (count == 1 ? 1 : count == 4 ? 4 : 6));
            CHECK_EQ(int(wave.men.size()), most);
            std::map<int, int> per_tick;
            for (const auto& man : wave.men) {
                ++per_tick[man.made];
                std::printf("    way %d, %zu factories: %s at %s made %d seen %d\n", int(way), count, man.type.c_str(),
                            man.place.c_str(), man.made - start, man.seen - start);
                if (way == AiArrival::Together) pc[man.place] = {man.made - start, man.seen - start};
                else CHECK(pc.count(man.place) && pc[man.place][1] == man.seen - start);
                CHECK(man.seen);
                const auto now = arrival_state(game.w, man.pawn);
                auto& then = state[man.place];
                if (way == AiArrival::Together) then = now;
                for (const auto& [key, value] : now)
                    if (then[key] != value && !apart(key)) {
                        ++differ;
                        size_t at = 0;
                        while (at < value.size() && at < then[key].size() && value[at] == then[key][at]) ++at;
                        at = at > 60 ? value.rfind(' ', at - 40) + 1 : 0;
                        std::printf("    way %d %s: PC %s, here %s\n", int(way), key.c_str(), then[key].substr(at, 120).c_str(),
                                    value.substr(at, 120).c_str());
                    }
            }
            if (way != AiArrival::Stages) CHECK_EQ(int(per_tick.size()), way == AiArrival::Together ? 1 : std::min(most, 4));
            for (const auto& [tick, made] : per_tick)
                if (way == AiArrival::OnePerTick) CHECK_EQ(made, tick - start == 4 ? most - 3 : 1);
                else if (way == AiArrival::Stages) CHECK(made <= (most <= 5 ? 1 : 2));
        }
        CHECK_EQ(differ, 0);
    }
}

// The two lists of the manager agree on who has which place, also when an
// earlier guard is still to come.
TEST(me_flight_a_late_guard_takes_his_place_in_both_lists) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    const ArrivalSetting setting(AiArrival::Together);
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    ArrivalWave wave(game, 4);
    wave.start();
    wave.ticks(12);
    CHECK(wave.men.size() >= 2);
    size_t index = 0;
    auto* manager = w.next_actor_of_class(w.linker().find_class("TdGame.TdAIManager"), &index);
    auto* guard = w.get_object(wave.men.back().pawn, "Controller");
    CHECK(manager && guard);
    const auto places = [&](const char* list) {
        std::vector<int> out;  // 0: empty, 1: another guard, 2: this one
        const auto rows = apt::property(manager, list);
        for (int i = 0; i < rows.array().num; ++i) {
            auto* o = std::string(list) == "AIControllers" ? rows.element(i).object() : rows.element(i).field("C").object();
            out.push_back(!o ? 0 : o == guard ? 2 : 1);
        }
        return out;
    };
    const int others = apt::property(manager, "AIControllers").array().num - 1;
    CHECK(w.call_with_object(manager, names().make("RemoveBot"), guard, "RemoveBot"));
    for (const int before : {0, 1, 2}) {
        me_keep_guard_places(w, 3);
        CHECK(w.call_with_object(manager, names().make("Add"), guard, "Add"));
        me_take_guard_place(w, guard, before);
        std::vector<int> wanted(size_t(others), 1);
        for (int i = 0; i < 3; ++i) wanted.push_back(i == before ? 2 : 0);
        CHECK(places("AIControllers") == wanted);
        CHECK(places("PathfindingData") == wanted);
        CHECK(w.call_with_object(manager, names().make("RemoveBot"), guard, "RemoveBot"));
        me_keep_guard_places(w, 0);
        CHECK_EQ(int(places("AIControllers").size()), others);
        CHECK_EQ(int(places("PathfindingData").size()), others);
    }
}

TEST(ai_arrival_plan_keeps_the_order_and_the_worst_tick_low) {
    const ArrivalSetting setting(AiArrival::Stages);
    const int worst[] = {100, 100, 100, 140, 200, 200, 240, 270};
    for (int men = 1; men <= 8; ++men) {
        ArrivalQueue queue;
        const char keys[8] = {};
        int load[20] = {}, last = 0;
        // Their factories ask one after the other in the first tick.
        for (int i = 0; i < men; ++i) {
            auto& man = queue.man_of(reinterpret_cast<const Object*>(&keys[i]), 100);
            if (i == 0) man.part = Arrival::Enter;  // the first is made at once
        }
        for (const auto& man : queue.men()) {
            CHECK(man.make >= 100 && man.make <= man.build && man.build <= man.enter);
            CHECK(man.enter > 100 && man.enter >= last && man.enter <= 100 + ArrivalQueue::kHidden - 3);
            last = man.enter;
            load[man.make - 100] += 46, load[man.build - 100] += 35;
            load[man.enter - 100] += 100, load[man.enter - 99] += 35, load[man.enter - 98] += 95;
        }
        CHECK(*std::max_element(load, load + 20) <= worst[men - 1]);
        std::printf("    %d men, worst tick %d\n", men, *std::max_element(load, load + 20));
    }
}

// What can end a wave, at each tick of its arrival. Nobody stays hidden, and
// nobody comes afterwards who would not come on the PC.
TEST(me_flight_arrival_in_parts_ends_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    for (const char* event : {"death", "respawn beside the level", "level leaves", "disabled", "checkpoint", "collection"}) {
        std::vector<std::string> pc;
        size_t men = 0;
        for (const auto way : {AiArrival::Together, AiArrival::OnePerTick, AiArrival::Stages}) {
            const ArrivalSetting setting(way);
            Sp01VitaSession session;
            flight_at(session, data, stage, "01bPlaza_Tunnels");
            FlightLift game{session};
            auto& w = game.w;
            game.ticks(5);
            // Pawns of the level that no list of the world knows.
            const auto unlisted = [&] {
                int n = 0;
                session.runtime().vm->for_each_created([&](Object& o) {
                    n += o.outer == w.world_info()->outer && o.is_a(w.linker().find_class("TdGame.TdBotPawn")) &&
                         w.is_live(&o);
                });
                return n - int(ArrivalWave::bots(w).size());
            };
            // Without its men a squad asks for the next in tick 30, and he hides for eleven ticks. The look
            // comes 20 ticks after the end of the first ones.
            const int last = std::string(event) == "respawn beside the level" ? 9 : 12;
            for (int at = 1; at <= last; ++at) {
                ArrivalWave wave(game, 4);
                CHECK_EQ(wave.ops.size(), 4);
                wave.start();
                wave.ticks(at);
                const std::string what = event;
                std::set<Object*> levels;
                if (what == "death") {
                    CHECK(session.story().reload_last_checkpoint());
                } else if (what == "level leaves") {
                    for (auto* op : wave.ops) {
                        auto* level = op->outer;
                        while (level && level->cls->name != names().make("Level")) level = level->outer;
                        CHECK(level);
                        levels.insert(level);
                    }
                    for (auto* level : levels) w.kismet()->clean_up_level(level);
                    // At once, not in the next tick of its actions.
                    CHECK_EQ(unlisted(), 0);
                    CHECK_EQ(wave.hidden(), 0);
                } else if (what == "respawn beside the level") {
                    // The level is not loaded again and keeps its factories.
                    for (auto* a : ArrivalWave::bots(w)) w.destroy(a);
                    w.kismet()->end_arrivals();
                    CHECK_EQ(unlisted(), 0);
                } else if (what == "checkpoint") {
                    // A checkpoint of this game holds no actor: the men go on
                    // in parts. One that does sees complete men only.
                    const auto parts = [&] {
                        std::vector<int> all;
                        for (const auto& man : w.kismet()->arrivals()) all.push_back(man.part);
                        return all;
                    };
                    const auto before = parts();
                    w.kismet()->checkpoint_comes();
                    CHECK(parts() == before);
                    w.kismet()->finish_arrivals();
                    for (const auto& man : w.kismet()->arrivals()) CHECK(way != AiArrival::Stages || man.part == Arrival::Setup);
                    if (way == AiArrival::Together) men = ArrivalWave::bots(w).size();
                    CHECK_EQ(way == AiArrival::OnePerTick ? men : ArrivalWave::bots(w).size(), men);
                } else if (what == "disabled") {
                    for (auto* op : wave.ops) CHECK(w.kismet()->activate_input(op, 2));
                }
                if (what == "collection") {
                    const int before = unlisted();
                    (void)w.collect_dead_actors();
                    CHECK_EQ(unlisted(), before);
                }
                // Without an end the squads make their next men in tick 29.
                game.ticks(what == "checkpoint" || what == "collection" ? 26 - at : 20);
                int seen = 0;
                for (auto* a : ArrivalWave::bots(w)) seen += !w.get_bool(a, "bHidden");
                const std::string line = what + " after " + std::to_string(at) + ": seen " + std::to_string(seen) +
                                         ", unlisted " + std::to_string(unlisted());
                if (way == AiArrival::Together) pc.push_back(line);
                else {
                    if (pc[size_t(at - 1)] != line) std::printf("    PC %s, here %s\n", pc[size_t(at - 1)].c_str(), line.c_str());
                    CHECK(pc[size_t(at - 1)] == line);
                }
                if (what != "disabled" && wave.hidden())
                    std::printf("    way %d %s after %d: %d hidden\n", int(way), event, at, wave.hidden());
                if (what != "disabled") CHECK_EQ(wave.hidden(), 0);
                for (auto* level : levels) w.kismet()->level_shown(level);
                // The next round starts without men.
                CHECK(session.story().reload_last_checkpoint());
                game.ticks(2);
            }
            // The scene ends with men who are not complete.
            ArrivalWave wave(game, 4);
            wave.start();
            wave.ticks(4);
        }
    }
}

// The trees of a squad, of the player and of the weapons, copied by the lists of
// their templates and by the walk. A death loads the script levels again.
TEST(me_flight_template_lists_copy_each_tree_as_the_walk) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    struct Restore {
        bool before = template_list_slow;
        ~Restore() { template_list_slow = before; }
    } restore;
    template_list_slow = false;
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    uint64_t revision = 0;
    for (int life = 0; life < 2; ++life) {
        game.ticks(90);
        CHECK(!game.policemen().empty());
        CHECK(w.linker().binding_revision() != revision);
        revision = w.linker().binding_revision();
        std::set<Object*> trees;
        size_t players = 0, policemen = 0, weapons = 0;
        const auto add = [&](Object* component, size_t& count) {
            auto* tree = component ? w.get_object(component, "AnimTreeTemplate") : nullptr;
            if (tree && tree->cls && trees.insert(tree).second) ++count;
        };
        for (auto* a : w.actors()) {
            if (!w.is_live(a)) continue;
            const bool bot = a->is_a(w.linker().find_class("TdGame.TdBotPawn"));
            const bool weapon = a->is_a(w.linker().find_class("Engine.Weapon"));
            if (a == game.pawn()) add(w.get_object(a, "Mesh1p"), players), add(w.get_object(a, "Mesh3p"), players);
            else if (bot) add(w.get_object(a, "Mesh3p"), policemen);
            else if (weapon)
                for (const auto* p : a->cls->all_props) {
                    if (p->pk != PropKind::Object && p->pk != PropKind::Component) continue;
                    Object* o;
                    std::memcpy(&o, a->props + p->offset, sizeof o);
                    if (o && o->outer == a && o->is_a(w.linker().find_class("Engine.SkeletalMeshComponent"))) add(o, weapons);
                }
        }
        CHECK(players == 2 && policemen == 1 && weapons >= 1);
        for (auto* tree : trees) {
            std::string text[4];
            for (int i = 0; i < 4; ++i) {
                template_list_slow = i == 0;
                auto* made = w.new_subobject(tree->cls, game.pawn(), tree);
                w.instance_template_children(made, tree);
                text[i] = test_support::tree_text(made);
            }
            const uint64_t used = w.template_copies()->used();
            CHECK(used >= 2);
            CHECK(text[1] == text[0] && text[2] == text[0] && text[3] == text[0]);
        }
        CHECK_EQ(w.template_copies()->refused(), 0);
        std::printf("    life %d: %zu trees, %zu lists, %zu bytes, %llu copies by a list\n", life, trees.size(),
                    w.template_copies()->lists(), w.template_copies()->bytes(),
                    static_cast<unsigned long long>(w.template_copies()->used()));
        if (!life) game.die();
    }
}

// The copy of a tree leaves the aim poses in the template, as UAnimNodeAimOffset::PostAnimNodeInstance (0x00cfe210)
// does: about 600 KB for each policeman. The first copy takes the walk, the later ones the list.
TEST(me_flight_policemen_read_the_aim_poses_of_their_template) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    struct Restore {
        bool copies = aim_copies, slow = template_list_slow;
        ~Restore() { aim_copies = copies, template_list_slow = slow; }
    } restore;
    aim_copies = false;
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(90);
    const auto men = game.policemen();
    CHECK(!men.empty());
    const auto poses = [](Object* node, size_t* bytes = nullptr) {
        const auto profiles = apt::property(node, "Profiles");
        for (int i = 0; bytes && i < profiles.array().num; ++i) {
            const auto parts = profiles.element(i).field("AimComponents");
            *bytes += size_t(parts.array().num) * size_t(prop_element_stride(prop_inner(parts.property)));
        }
        return profiles.array().num;
    };
    size_t nodes = 0, bytes = 0;
    for (auto* man : men) {
        auto* runtime = animtree_runtime(w, w.get_object(man, "Mesh"));
        CHECK(runtime != nullptr);
        if (!runtime) continue;
        for (auto* node : runtime->nodes()) {
            if (!apt::is_a(node, "AnimNodeAimOffset")) continue;
            ++nodes;
            CHECK(!node->package);  // the reference to the template leads no node of it into this tree
            CHECK_EQ(poses(node), 0);
            CHECK(node->archetype && w.get_object(node, "TemplateNode") == node->archetype);
            CHECK(poses(node->archetype, &bytes) > 0);
        }
    }
    CHECK(nodes >= men.size());
    std::printf("    %zu policemen, %zu aim nodes, %zu bytes that they do not copy\n", men.size(), nodes, bytes);
    CHECK(bytes > men.size() * 300000);
    // The switch gives each copy its own poses again, by the walk and by the list.
    auto* tree = w.get_object(w.get_object(men.front(), "Mesh"), "AnimTreeTemplate");
    for (const bool copies : {true, false})
        for (const bool slow : {true, false, false, false}) {
            aim_copies = copies;
            template_list_slow = slow;
            auto* made = w.new_subobject(tree->cls, game.pawn(), tree);
            w.instance_template_children(made, tree);
            size_t held = 0, seen = 0;
            std::set<Object*> known{made};
            std::vector<Object*> open{made};
            while (!open.empty()) {
                auto* node = open.back();
                open.pop_back();
                if (apt::is_a(node, "AnimNodeAimOffset")) {
                    ++seen;
                    CHECK_EQ(poses(node), copies ? poses(node->archetype) : 0);
                    CHECK(w.get_object(node, "TemplateNode") == (copies ? nullptr : node->archetype));
                    poses(node, &held);
                }
                if (!apt::is_a(node, "AnimNodeBlendBase")) continue;
                const auto children = apt::property(node, "Children");
                for (int i = 0; i < children.array().num; ++i)
                    if (auto* child = children.element(i).field("Anim").object(); child && known.insert(child).second)
                        open.push_back(child);
            }
            CHECK(seen > 0 && (held > 300000) == copies);
        }
    check_no_script_gap(w);
}

// AT_Helicopter lies in the package of a level, AT_Cop does not. A helicopter can outlive the level of its tree, so its
// copy holds its own poses and names no template, and a tree made again from that copy has them too. A copy that reads
// a template reads one that no level can take along.
TEST(me_flight_tree_of_a_level_keeps_its_own_aim_poses) {
    at_flight_lift([&](FlightLift& lift) {
        auto& w = lift.w;
        auto* aim = w.linker().find_class("Engine.AnimNodeAimOffset");
        const auto profiles = [](Object* node) { return apt::property(node, "Profiles"); };
        const auto text = [&](Object* node) {
            test_support::TreeText t;
            t.open.push_back(node);
            const auto list = profiles(node);
            t.value(list.property, list.data);
            return t.out;
        };
        const auto copy = [&](Object* model) {
            auto* made = w.new_subobject(model->cls, lift.pawn(), model);
            w.instance_template_children(made, model);
            return made;
        };
        const auto nodes = [&](Object* tree) {
            std::vector<Object*> out;
            w.vm().visit_created([&](const Object& o) {
                if (o.outer == tree && o.is_a(aim) && o.archetype) out.push_back(const_cast<Object*>(&o));
            });
            return out;
        };
        size_t own = 0, shared = 0;
        const auto check = [&](Object* node, Object* model) {  // `model` lies in the package
            if (profiles(model).array().num == 0) return;
            auto* source = w.get_object(node, "TemplateNode");
            if (model->lifetime & kMayLeave) {
                ++own;
                CHECK(!source && text(node) == text(model));
            } else {
                ++shared;
                CHECK(source == model && profiles(node).array().num == 0);
                CHECK(source->package && !(source->lifetime & (kMayLeave | kMayDie)));
            }
        };
        const std::vector<Object*> loaded(w.linker().objects().begin(), w.linker().objects().end());
        for (auto* model : loaded) {
            if (!model || !model->props || !model->cls || model->cls->name != names().make("AnimTree") || !model->package) continue;
            auto* made = copy(model);
            for (auto* node : nodes(made)) check(node, node->archetype);
            for (auto* node : nodes(copy(made))) check(node, node->archetype->archetype);  // made again
        }
        std::printf("    %zu nodes with their own poses, %zu that read the template\n", own, shared);
        CHECK(own > 0 && shared > 0);
    });
}

// A policeman of the Plaza keeps the distance of his weapon, as in the PC
// recording: 3000 units, 400 more while he advances.
TEST(me_flight_plaza_policemen_keep_the_distance_of_their_weapon) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    std::set<float> seen;
    for (int tick = 0; tick < 150; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen()) {
            auto* ai = w.get_object(bot, "Controller");
            if (!ai || !w.get_object(bot, "MyWeapon") || !w.get_object(ai, "Enemy")) continue;
            const float kept = w.get_float(ai, "fPreferredCombatDistance");
            if (kept > 0) seen.insert(kept);
        }
    }
    for (float kept : seen) std::printf("    keeps %.0f\n", double(kept));
    CHECK(seen.count(3000.f) && seen.count(3400.f));
    check_no_script_gap(w);
}

// The two halves of the Plaza are two streamed parts. A path from one to the
// other is cooked with an empty end and the identifier of its node.
TEST(me_flight_plaza_paths_join_the_streamed_parts) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    using Id = std::array<uint32_t, 4>;
    auto id_of = [](const apt::Value& v) {
        Id id{};
        const char* part[] = {"A", "B", "C", "D"};
        for (int i = 0; i < 4; ++i) id[i] = uint32_t(v.field(part[i]).as<int32_t>(PropKind::Int));
        return id;
    };
    struct Count { int joined = 0, open = 0, wrong = 0; };
    auto count = [&] {
        std::map<Id, Object*> nodes;
        std::vector<Object*> list;
        for (auto* n = w.get_object(w.world_info(), "NavigationPointList"); n; n = w.get_object(n, "nextNavigationPoint")) {
            list.push_back(n);
            const auto id = id_of(apt::property(n, "NavGuid"));
            if (id != Id{}) nodes[id] = n;
        }
        Count c;
        for (auto* n : list) {
            auto paths = apt::property(n, "PathList");
            for (int i = 0; i < paths.array().num; ++i) {
                auto end = apt::property(paths.element(i).object(), "End");
                const auto id = id_of(end.field("Guid"));
                if (id == Id{}) continue;
                auto* to = end.field("Nav").object();
                const auto known = nodes.find(id);
                if (to) ++c.joined;
                else if (known != nodes.end()) ++c.open;
                if (to && (known == nodes.end() || known->second != to)) ++c.wrong;
            }
        }
        return c;
    };
    auto node = [&](const char* path) {
        for (auto* a : w.actors()) if (a && w.is_live(a) && a->path() == path) return a;
        throw std::runtime_error(path);
    };
    auto leads_to = [&](Object* from, Object* to) {
        auto paths = apt::property(from, "PathList");
        for (int i = 0; i < paths.array().num; ++i)
            if (apt::property(paths.element(i).object(), "End").field("Nav").object() == to) return true;
        return false;
    };
    auto* west = node("Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.PathNode_245");
    auto* east = node("Escape_Plaza_Spt.TheWorld.PersistentLevel.PathNode_243");
    const auto start = count();
    std::printf("    %d paths join two parts, %d open\n", start.joined, start.open);
    CHECK(start.joined > 0);
    CHECK_EQ(start.open, 0);
    CHECK_EQ(start.wrong, 0);
    CHECK(leads_to(west, east) && leads_to(east, west));

    // A policeman on his way when the other half goes: his route ends, and
    // the paths open again until it is back.
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    game.ticks(30);
    const auto squad = game.policemen();
    CHECK(!squad.empty());
    if (squad.empty()) return;
    auto* bot = squad.front();
    auto* ai = w.get_object(bot, "Controller");
    auto& route = *reinterpret_cast<ScriptArray*>(ai->props + w.prop_of(ai, "RouteCache")->offset);
    array_resize(route, 2, sizeof(Object*));
    static_cast<Object**>(route.data)[0] = west;
    static_cast<Object**>(route.data)[1] = east;
    w.set_object(ai, "MoveTarget", east);
    ObjectSet gone;
    std::vector<Object*> actors;
    for (auto* a : w.actors()) if (a && a->outer == east->outer) { gone.insert(a); actors.push_back(a); }
    me_unlink_navigation(w, gone);
    CHECK_EQ(apt::property(ai, "RouteCache").array().num, 0);
    CHECK(!w.get_object(ai, "MoveTarget"));
    CHECK(!leads_to(west, east));
    CHECK_EQ(count().wrong, 0);
    me_link_navigation(w, east->outer, actors);
    CHECK(leads_to(west, east) && leads_to(east, west));
    CHECK_EQ(count().joined, start.joined);
    CHECK_EQ(count().open, 0);
}

// The end of the solar roofs, played by hand on the PC three times: the player passes the lift hall by its side room while
// its three policemen run back to the door he came in by. He does the same steps here, the frames last as long, and the
// random timers of the policemen fire at the ticks of the PC. So each policeman has to be where he was on the PC, at each
// tick. The limits are what is left of the difference (docs/engine/rule-guard-controller.md).
struct LiftPlay {
    const char* name;
    const LiftStep* way; size_t steps;
    const LiftThrow* throws; size_t thrown;
    const LiftMan (*men)[3]; size_t ticks;
    struct Limit { float until, away[3], speed; } limits[2];  // seconds, units, units/s on average
    int put = 0;  // the step after which the third one is put where the PC has him
};

void lift_play(const LiftPlay& play) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    const auto time = [&](size_t i) { return play.way[i].time / 1e5f; };
    const auto walk = [&](float seconds) {
        size_t i = 0;
        while (i + 1 < play.steps && time(i + 1) <= seconds) ++i;
        const auto &a = play.way[i], &b = play.way[std::min(i + 1, play.steps - 1)];
        const float k = b.time > a.time ? std::clamp((seconds - time(i)) / (time(i + 1) - time(i)), 0.f, 1.f) : 0.f;
        game.put({(a.x + k*(b.x - a.x)) / 100.f, (a.y + k*(b.y - a.y)) / 100.f, (a.z + k*(b.z - a.z)) / 100.f}, uint16_t(a.yaw));
        auto* p = game.pawn();
        w.set_vec(p, "Velocity", {a.vx / 10.f, a.vy / 10.f, a.vz / 10.f});
        w.set_byte(p, "Physics", uint8_t(a.physics));
        w.set_byte(p, "MovementState", uint8_t(a.move));
    };
    std::vector<Object*> squad;
    for (int tick = 0; tick < 90 && squad.empty(); ++tick) {
        walk(std::min(-1.5f + tick/30.f, 0.f));
        game.ticks(1);
        for (auto* bot : game.policemen())
            if (const auto at = w.get_vec(bot, "Location"); at.y > 48300.f && at.y < 48700.f) squad.push_back(bot);
    }
    CHECK_EQ(squad.size(), 3u);
    if (squad.size() != 3) return;

    // The timer of his orders in a fight and the one of his advance, both thrown between 0.1 and 0.2 s.
    const Name orders = names().make("TestCombatTransitions"), advance = names().make("TestAdvanceMovement");
    struct Timers {
        std::vector<int> fires;
        std::map<int, float> rates;
        int first = 0, next = 0;
        float order_rate = 0.f, set = 0.f;
    } timers[3];
    for (size_t i = 0; i < play.thrown; ++i) {
        const auto& t = play.throws[i];
        if (t.kind == 0) timers[t.who].first = t.step;
        else if (t.kind == 1) timers[t.who].fires.push_back(t.step);
        else timers[t.who].rates[t.step] = t.rate / 1000.f;
    }
    size_t start = 0;
    while (start + 1 < play.steps && play.way[start].time < 0) ++start;
    const auto throw_dice = [&](int i, Object* ai, Timers& t) {
        if (t.order_rate == 0.f && i > 30) t.order_rate = w.timer_rate(ai, orders, ai);
        if (t.order_rate != 0.f && i <= t.first + 1)
            w.set_timer(ai, i < t.first ? 9.f : i == t.first ? .001f : t.order_rate, true, orders, ai);
        const float now = w.timer_rate(ai, advance, ai);
        const auto set = [&](float rate) { w.set_timer(ai, t.set = rate, true, advance, ai); };
        if (now != 0.f && now != t.set) {  // a new throw
            const auto next = std::find_if(t.fires.begin(), t.fires.end(), [&](int at) { return at >= i; });
            t.next = next != t.fires.end() && time(start + size_t(*next)) - time(start + size_t(i)) < .23f ? *next : 0;
            t.set = now;
            if (t.next) {
                set(9.f);
                t.fires.erase(t.fires.begin(), next + 1);
            }
        }
        if (t.next && i == t.next) set(.001f);
        else if (t.next && i == t.next + 1) {
            const auto rate = t.rates.find(t.next);
            t.next = 0;
            set(rate == t.rates.end() ? .15f : rate->second);
        }
    };

    size_t limit = 0;
    float away[3]{}, speed[3]{};
    int count = 0;
    for (int i = 1; size_t(i) <= play.ticks && start + size_t(i) < play.steps; ++i) {
        const float now = time(start + size_t(i));
        const bool last = size_t(i) == play.ticks;
        if (now > play.limits[limit].until || last) {
            const auto& l = play.limits[limit];
            std::printf("    %s until %.2f s:", play.name, double(l.until));
            for (int n = 0; n < 3; ++n) {
                std::printf("  %.2f units, %.1f units/s", double(away[n]), double(speed[n] / std::max(count, 1)));
                CHECK(away[n] <= l.away[n]);
                CHECK(count > 0 && speed[n] / std::max(count, 1) <= l.speed);
                away[n] = speed[n] = 0.f;
            }
            std::printf("\n");
            count = 0;
            if (last || ++limit == std::size(play.limits) || play.limits[limit].until == 0.f) break;
        }
        game.step = now - time(start + size_t(i) - 1);
        walk(now);
        for (int n = 0; n < 3; ++n) throw_dice(i, w.get_object(squad[n], "Controller"), timers[n]);
        game.ticks(1);
        ++count;
        for (int n = 0; n < 3; ++n) {
            const auto& man = play.men[i - 1][n];
            const auto at = w.get_vec(squad[n], "Location"), v = w.get_vec(squad[n], "Velocity");
            away[n] = std::max(away[n], std::hypot(at.x - man.x / 100.f, at.y - man.y / 100.f));
            speed[n] += std::fabs(std::hypot(v.x, v.y) - man.speed / 10.f);
            if (n == 2 && i == play.put) w.set_vec(squad[n], "Location", {man.x / 100.f, man.y / 100.f, at.z});
        }
    }
}

#define LIFT_PLAY(id) #id, lift_way_##id, std::size(lift_way_##id), lift_throws_##id, std::size(lift_throws_##id), \
                      lift_men_##id, std::size(lift_men_##id)
TEST(me_flight_lift_policemen_run_as_on_the_pc_first_play) {
    // The second and the third one push each other from step 144 on, and .02 of a unit between ours and the PC grows to 1.6.
    // At step 179 they touch again, where less than that decides whether the third one steps aside or slides: he starts that
    // touch from the place of the PC.
    lift_play({LIFT_PLAY(t0157), {{6.3f, {1.f, 1.5f, 2.f}, 1.f}, {0.f, {}, 0.f}}, 175});
}
TEST(me_flight_lift_policemen_run_as_on_the_pc_second_play) {
    // The third one leaves his last place some ticks later than on the PC, at 4.6 s.
    lift_play({LIFT_PLAY(t0317), {{4.6f, {1.f, 4.f, 4.f}, 4.f}, {6.3f, {1.f, 4.f, 40.f}, 40.f}}});
}
TEST(me_flight_lift_policemen_run_as_on_the_pc_third_play) {
    lift_play({LIFT_PLAY(human), {{3.6f, {1.f, 3.5f, 3.5f}, 3.f}, {8.4f, {7.f, 20.f, 14.f}, 6.f}}});
}
#undef LIFT_PLAY

// The player runs straight at the lift. A burst starts wide of him and closes in
// on him: on the PC (ten recordings, 30 Hz) the first bullet hurts 123 to 148
// ticks after the policemen appear, the second one 3 to 6 ticks later but once, 17
// points each, and he is dead after 154 to 274. A blow takes 25.
TEST(me_flight_lift_policemen_shoot_the_player_down) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    game.put({8442, 43690, 3350}, 16384);  // past the door he barges
    game.ticks(30);
    auto health = [&] { return apt::property(game.pawn(), "Health").as<int32_t>(PropKind::Int); };
    bool seen = false;
    for (int i = 0; i < 120 && !seen; ++i) {
        game.ticks(1, 0, true);
        for (auto* bot : game.policemen())
            if (const auto at = w.get_vec(bot, "Location"); at.y > 48300.f && at.y < 48700.f) seen = true;
    }
    const auto start = w.get_vec(game.pawn(), "Location");
    std::printf("    seen %d, player at %.0f %.0f %.0f\n", int(seen), double(start.x), double(start.y), double(start.z));
    CHECK(seen);
    std::vector<int> bullets;
    int before = health(), dead = 0;
    for (int i = 1; i <= 300 && !dead; ++i) {
        game.ticks(1, 0, true);
        const int now = health(), lost = before - now;
        if (lost > 0) {
            std::printf("    +%d: %d points, player at %.0f\n", i, lost, double(w.get_vec(game.pawn(), "Location").y));
            if (lost % 25) bullets.push_back(i);
        }
        if (now <= 0) dead = i;
        before = now;
    }
    CHECK(bullets.size() >= 3);
    if (bullets.size() < 3) return;
    CHECK(bullets[0] >= 98 && bullets[0] <= 173);  // the PC, 25 ticks wider on each side
    CHECK(bullets[1] - bullets[0] <= 6);
    CHECK(dead >= 129 && dead <= 299);
    check_no_script_gap(w);
}

// PC 00C10830: a spawned pawn knows its volume before anything else happens to
// it. Possess reads there whether the policeman has to keep moving.
TEST(me_flight_lift_spawned_policeman_knows_his_volume_at_once) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    game.put({8442, 43690, 3350}, 16384);
    game.ticks(30);
    Object* bot = nullptr;
    for (int i = 0; i < 120 && !bot; ++i) {
        game.ticks(1, 0, true);
        for (auto* one : game.policemen())
            if (const auto at = w.get_vec(one, "Location"); at.y > 48300.f && at.y < 48700.f) bot = one;
    }
    CHECK(bot != nullptr);
    if (!bot) return;
    game.ticks(2);
    auto* volume = w.get_object(bot, "PhysicsVolume");
    CHECK(volume != nullptr);
    std::string why;
    auto* fresh = w.spawn(bot->cls, nullptr, Name{}, w.get_vec(bot, "Location"), Rot3{}, nullptr, &why, nullptr, nullptr, true);  // inside the bot
    if (!fresh) throw std::runtime_error("no pawn: " + why);
    CHECK(w.get_object(fresh, "PhysicsVolume") == volume);
    std::printf("    %s\n", volume ? volume->path().c_str() : "-");
}

// What a line finds on things of the level, by the name of their mesh. The names on the right were read from the packages by
// another program: the body of the mesh when the line meets a body that has one, else its first element that has one.
struct MaterialPlace { const char *mesh, *physical; };
// The things of the loaded levels that wear one mesh.
std::vector<Object*> placed_meshes(World& w, const std::string& mesh) {
    std::vector<Object*> out;
    for (auto* actor : w.actors()) {
        if (!w.is_live(actor) || !w.prop_of(actor, "StaticMeshComponent")) continue;
        auto* component = w.get_object(actor, "StaticMeshComponent");
        if (auto* asset = component ? w.get_object(component, "StaticMesh") : nullptr; asset && asset->name == names().make(mesh.c_str())) out.push_back(component);
    }
    return out;
}

// Where a ray of a move meets one component first: a net of 60 units, from above, then from the four sides.
struct Meeting {
    SweepHit hit;
    std::string physical;
};
std::vector<Meeting> meetings(World& w, Object* pawn, Object* component, bool sides = true) {
    std::vector<Meeting> out;
    const Vec3 at = w.get_vec(component->outer, "Location");
    for (const Vec3 way : {Vec3{0, 0, -1}, Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}}) {
        if (way.z == 0 && (!sides || !out.empty())) break;
        for (int i = -10; i <= 10; ++i)
            for (int j = -10; j <= 10; ++j) {
                const float a = i * 60.f + 7, b = j * 60.f + 7;
                const Vec3 on = way.z != 0 ? Vec3{at.x + a, at.y + b, at.z} : way.x != 0 ? Vec3{at.x, at.y + a, at.z + b} : Vec3{at.x + a, at.y, at.z + b};
                for (const float far : {200.f, 900.f}) {
                    Meeting m;
                    if (!me_trace::movement_hit(w, pawn, {on.x - way.x * far, on.y - way.y * far, on.z - way.z * far},
                                                {on.x + way.x * 900, on.y + way.y * 900, on.z + way.z * 900}, {}, 0x2cce, m.hit, true, true) ||
                        m.hit.component != component) continue;
                    component_hit_physical_material(w, m.hit);
                    auto* physical = me_trace_physical_material(w, m.hit);
                    m.physical = physical ? names().str(physical->name) : "None";
                    out.push_back(m);
                    break;
                }
            }
    }
    return out;
}

void check_material_places(World& w, Object* pawn, std::initializer_list<MaterialPlace> places) {
    for (const auto& place : places) {
        std::map<std::string, int> got;
        const auto things = placed_meshes(w, place.mesh);
        for (size_t n = 0; n < std::min(things.size(), size_t(4)); ++n)
            for (const auto& m : meetings(w, pawn, things[n])) ++got[m.physical];
        std::printf("    %s, %zu there:", place.mesh, things.size());
        for (const auto& [name, count] : got) std::printf(" %s %d", name.c_str(), count);
        std::printf("\n");
        CHECK(got.size() == 1 && got.begin()->first == place.physical);
    }
}

TEST(me_materials_of_named_things_as_in_the_package) {
    const char *data = std::getenv("ME_SP01_DATA"), *flight = std::getenv("ME_FLIGHT_STAGE"), *edge = std::getenv("ME_SP01_STAGE");
    if (!data || !flight || !edge) {
        std::printf("SKIP: needs ME_SP01_DATA, ME_SP01_STAGE and ME_FLIGHT_STAGE\n");
        return;
    }
    {
        const auto levels = sp01::read_levels(std::string(edge) + "/zone0.levels");
        MeRuntime runtime;
        sp01::boot(runtime, data, std::string(edge) + "/plain", levels, "FRA");
        sp01::Session story(runtime);
        story.prepare(levels, edge);
        const auto game = story.start();
        std::string why;
        if (!game.pawn || !story.advance_to_playable_start(why)) throw std::runtime_error("the roofs did not start: " + why);
        auto& w = story.scene.world;
        check_material_places(w, w.get_object(game.player_controller, "Pawn"),
                              {{"S_RooftopStructure_04", "PM_Metal_PropLarge"}, {"S_CatWalkSystem_05_Plateau384", "PM_Metal_PropLarge"},
                               {"S_LoadingPallet_01a", "PM_Wood_PropLargeSolid"}});
    }
    Sp01VitaSession session;
    flight_at(session, data, flight, "01bPlaza_Tunnels");
    FlightLift game{session};
    check_material_places(game.w, game.pawn(), {{"S_H112_WallOpen_L12U", "PM_Concrete"}, {"S_FlowerBed_H136_End", "PM_Concrete"},
                                                 {"S_SP01_PlazaGlass_01", "PM_Glass"}});
}

// Three rules of the game ask the material under her. Each is tried where chapter 1 has it, with the values of the PC program:
// 0x011f9970 and 0x011f9fc0 for the soft landing, 0x00f00a10 for the slide, 0x00ef6ff0 for what a trace of the scripts names.
struct MaterialRule {
    Sp01VitaSession session;
    std::optional<FlightLift> game;
    explicit MaterialRule(const char* point) {
        flight_at(session, std::getenv("ME_SP01_DATA"), std::getenv("ME_FLIGHT_STAGE"), point);
        game.emplace(FlightLift{session});
        game->ticks(60);
    }
    static bool ready() {
        if (std::getenv("ME_SP01_DATA") && std::getenv("ME_FLIGHT_STAGE")) return true;
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return false;
    }
    // The moves of the next ticks, each named once.
    std::vector<int> moves(int count, const std::function<void(int)>& each = {}) {
        std::vector<int> out;
        for (int i = 0; i < count; ++i) {
            game->ticks(1);
            if (out.empty() || out.back() != game->move()) out.push_back(game->move());
            if (each) each(i);
        }
        return out;
    }
    int health() { return apt::property(game->pawn(), "Health").as<int32_t>(PropKind::Int); }
};

// The construction tent of the first roof after the office is of soft plastic. Without that she dies here.
TEST(me_soft_landing_on_the_tent_of_the_chase) {
    if (!MaterialRule::ready()) return;
    MaterialRule rule("Chase_SoftLanding");
    auto& game = *rule.game;
    auto& w = game.w;
    auto* pawn = game.pawn();
    game.put({11100, 28100, 5600}, 0);
    float speed = 0, first = 0;
    bool soft = false;
    const auto moves = rule.moves(100, [&](int) {
        if (!first && game.move() == 78) first = speed;  // the rule reads the speed at the start of the tick
        speed = w.get_vec(game.pawn(), "Velocity").z;
        auto* base = w.get_object(game.pawn(), "Base");
        if (base) soft = names().str(w.get_object(w.get_object(base, "StaticMeshComponent"), "StaticMesh")->name) == "ConstructionTent_01a";
    });
    const float limit = w.get_float(apt::property(pawn, "Moves").element(2).object(), "SoftLandingZSpeedThreshold");
    std::printf("    limit %.1f, left the fall at %.1f, health %d, moves", limit, first, rule.health());
    for (int m : moves) std::printf(" %d", m);
    std::printf("\n");
    CHECK((moves == std::vector<int>{2, 78, 20, 1}));
    CHECK(first < limit && first > limit - 60);  // at the first tick that is fast enough
    CHECK(soft);
    CHECK(game.pawn() == pawn);
    CHECK_EQ(rule.health(), 100);
}

// No floor of chapters 0 and 1 makes her slip. The glass of the slanted office tower wears PM_Glass_BulletproofSlide, but a box
// meets the hulls of that mesh, and their body names nothing: she stands on it. So the slide is tried on a sloped skylight of
// the first roofs that wears the material as the override of its component, which the PC asks next. Move 38 also wants a floor
// steeper than .9 (TdMove_RumpSlide.MinSlideFloorZ): on the flat top of the tower the flag alone does nothing.
TEST(me_slide_wants_the_material_and_the_slope) {
    if (!MaterialRule::ready()) return;
    MaterialRule rule("after_intro_flight");
    auto& game = *rule.game;
    auto& w = game.w;
    auto* glass = w.linker().find("TDPhysicalMaterials.Glass.Bulletproof.PM_Glass_BulletproofSlide");
    CHECK(glass != nullptr);
    if (!glass) return;
    struct Case { const char* actor; Vec3 at; bool named, slips, slides; Vec3 normal; };
    for (const Case& c : {Case{"Escape_bac.TheWorld.PersistentLevel.StaticMeshActor_19", {9100, 2600, 12150}, false, false, false, {}},
                          Case{"Escape_bac.TheWorld.PersistentLevel.StaticMeshActor_19", {9100, 2600, 12150}, true, true, false, {-.061f, .002f, .998f}},
                          Case{"Escape_Intro.TheWorld.PersistentLevel.StaticMeshActor_667", {16340, -3200, 12160}, false, false, false, {}},
                          Case{"Escape_Intro.TheWorld.PersistentLevel.StaticMeshActor_667", {16340, -3200, 12160}, true, true, true, {.501f, 0, .865f}}}) {
        auto* component = w.get_object(game.named(c.actor), "StaticMeshComponent");
        w.set_object(component, "PhysMaterialOverride", c.named ? glass : nullptr);
        game.put(c.at, 0);
        bool slips = false;
        Vec3 normal{};
        const auto moves = rule.moves(40, [&](int) {
            if (slips || !w.get_bool(game.pawn(), "bUncontrolledSlide")) return;
            slips = true;
            normal = w.get_vec(game.pawn(), "UncontrolledSlideNormal");
        });
        std::printf("    %s named %d: slips %d, normal %.3f %.3f %.3f, moves", c.actor, c.named, slips, normal.x, normal.y, normal.z);
        for (int m : moves) std::printf(" %d", m);
        std::printf("\n");
        w.set_object(component, "PhysMaterialOverride", nullptr);
        CHECK_EQ(slips, c.slips);
        CHECK_EQ(std::count(moves.begin(), moves.end(), 38) > 0, c.slides);
        CHECK_NEAR(normal.x, c.normal.x, .002f);
        CHECK_NEAR(normal.z, c.normal.z, .002f);
    }
}

// She kicks through a pane of the office in the air (TdMove_AirBarge.StartBargin). The clip for glass is chosen by the material
// that Actor.Trace names, and the pane is no StaticMeshActor: only the triangle that the line meets can say it.
TEST(me_air_barge_knows_the_glass_of_the_office) {
    if (!MaterialRule::ready()) return;
    MaterialRule rule("Office_AfterCS");
    auto& game = *rule.game;
    auto& w = game.w;
    auto* pawn = game.pawn();
    auto* pane = game.named("Escape_Off_Spt.TheWorld.PersistentLevel.InterpActor_136");
    const Vec3 at = w.get_vec(pane, "Location");
    game.put({at.x + 64, at.y + 160, at.z + 110}, -16384);
    w.set_byte(pawn, "Physics", 2);
    w.set_vec(pawn, "Velocity", {0, -700, 0});
    auto* barge = apt::property(pawn, "Moves").element(85).object();
    CHECK(barge && barge->cls->name == names().make("TdMove_AirBarge"));
    if (!barge) return;
    w.event_parms(pawn, "SetMove", [](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = 85;
        const auto* check = fn->find_prop(names().make("bCheckCanDo"));
        bool_set(check, args + check->offset, true);
    });
    const auto list = apt::property(barge, "BargeActorList");
    const int found = list.as<ScriptArray>(PropKind::Array).num;
    auto* physical = found ? list.element(0).field("HitPhysMaterial").object() : nullptr;
    std::printf("    move %d, %d found, %s, clip for glass %d\n", game.move(), found, physical ? physical->path().c_str() : "None",
                w.get_bool(barge, "bUseAirBargeAnim"));
    CHECK_EQ(game.move(), 85);
    CHECK(found > 0 && list.element(0).field("BargeActor").object() == pane);
    CHECK(physical && names().str(physical->name) == "PM_Glass");
    CHECK(w.get_bool(barge, "bUseAirBargeAnim"));
}

// A policeman does not leave at full speed: a clip carries him for its first
// second (move 43) and brings him to a stop (move 41). Ticks and places of the
// first two policemen of the Plaza on the PC, seed 1, 30 Hz.
TEST(me_flight_plaza_policemen_start_and_stop_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    start_factory_once(w, op);
    struct Change { int tick, move; Vec3 at; };
    std::vector<Object*> squad;
    std::vector<std::vector<Change>> seen;
    for (int tick = 0; tick < 220; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen())
            if (std::find(squad.begin(), squad.end(), bot) == squad.end()) { squad.push_back(bot); seen.emplace_back(); }
        for (size_t n = 0; n < squad.size(); ++n) {
            const int move = w.get_byte(squad[n], "MovementState");
            if (seen[n].empty() || seen[n].back().move != move)
                seen[n].push_back({tick, move, w.get_vec(squad[n], "Location")});
        }
    }
    for (size_t n = 0; n < seen.size(); ++n) {
        std::printf("    %zu:", n);
        for (const auto& c : seen[n]) std::printf(" %d m%d (%.2f %.2f)", c.tick, c.move, double(c.at.x), double(c.at.y));
        std::printf("\n");
    }
    struct Seen { size_t bot, change; int tick, move; float x, y, near; int late; };
    static const Seen pc[] = {
        {0, 1, 12, 43, 4884.82f, 63343.12f, .1f, 0}, {0, 2, 43, 1, 5018.56f, 63348.56f, .1f, 0},
        {1, 1, 40, 43, 4475.00f, 63451.00f, .1f, 0}, {1, 2, 71, 1, 4575.59f, 63539.30f, .1f, 0},
        {2, 1, 68, 43, 4872.00f, 63588.00f, .1f, 0}, {2, 2, 99, 1, 5005.71f, 63581.98f, .1f, 0},
        // The stop begins when the clip can end on the goal. Nobody draws him
        // here nor in the recording: he stands one tick, then the clip carries
        // him. His way and his stop are the same in ten recordings of ten seeds.
        {0, 3, 95, 41, 5884.91f, 63360.66f, .1f, 0}, {0, 4, 126, 1, 6009.85f, 63356.91f, .3f, 0},
        // The second one meets the third on the stairs and passes beside him
        // without losing a tick (01239730). He reaches that contact on the right spot only when the clip carries him
        // from the place that his body had before he turned (012ba830). The place is that of five seeds with her at the
        // checkpoint, 158 ticks after the first man came.
        {1, 4, 186, 1, 6003.36f, 63549.17f, .1f, 0}};
    for (const auto& c : pc) {
        const bool there = c.bot < seen.size() && c.change < seen[c.bot].size();
        CHECK(there);
        if (!there) continue;
        const auto& got = seen[c.bot][c.change];
        CHECK_EQ(got.move, c.move);
        CHECK(std::abs(got.tick - c.tick) <= c.late);
        CHECK_NEAR(got.at.x, c.x, c.near);
        CHECK_NEAR(got.at.y, c.y, c.near);
    }
    // The third one must stop at the top of the stairs. The clip would end
    // over the drop, so he freezes where he is (TdMove_BotStop.WillFallDown).
    if (squad.size() > 2) {
        CHECK_EQ(seen[2].size(), 3u);
        const auto at = w.get_vec(squad[2], "Location");
        CHECK_NEAR(at.x, 5735.07f, .1f);
        CHECK_NEAR(at.y, 63527.63f, .1f);
        CHECK_EQ(int(w.get_byte(squad[2], "MovementState")), 1);
    }
    check_no_script_gap(w);
}

// The blow of a policeman throws the player (move 35). They fall for a tick with
// the speed they had, then a clip carries them: forward when it comes from
// behind, backward and for .8 s when it comes from the front. Two blows of the
// PC recordings of the Plaza, 30 Hz.
TEST(me_flight_plaza_blow_throws_the_player) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    struct Place { int tick; float x, y; };
    struct Blow { Vec3 at, speed; int yaw; Vec3 bot; int bot_yaw; Place path[5]; int ticks; };
    static const Blow pc[] = {
        {{11341.77f, 66371.66f, 349.15f}, {-18.f, -23.f, 0.f}, 27193, {11318.f, 66236.f, 349.15f}, 14647,
         {{1, 11341.15f, 66370.90f}, {4, 11304.75f, 66392.45f}, {8, 11252.43f, 66423.41f}, {11, 11193.75f, 66458.16f}, {14, 11166.67f, 66513.77f}}, 29},
        {{11333.02f, 66376.05f, 349.15f}, {304.f, -247.f, 0.f}, -21946, {11321.f, 66249.f, 349.15f}, 17318,
         {{1, 11343.17f, 66367.82f}, {4, 11378.02f, 66426.84f}, {11, 11433.40f, 66520.61f}, {23, 11498.16f, 66630.28f}, {24, 11501.33f, 66635.65f}}, 23}};
    for (const auto& blow : pc) {
        Sp01VitaSession session;
        flight_at(session, data, stage, "01bPlaza_Tunnels");
        FlightLift game{session};
        auto& w = game.w;
        game.ticks(5);
        Object* op = nullptr;
        for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
                 w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
            if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
        if (!op) throw std::runtime_error("first squad");
        CHECK(w.kismet()->activate_input(op, 0));
        game.ticks(20);
        const auto squad = game.policemen();
        if (squad.empty()) throw std::runtime_error("no policeman");
        auto* bot = squad.front();
        const auto home = w.get_vec(bot, "Location");
        const auto move = w.get_byte(bot, "MovementState");
        game.put(blow.at, blow.yaw);
        game.ticks(5);
        game.put(blow.at, blow.yaw);
        w.set_vec(game.pawn(), "Velocity", blow.speed);
        // He strikes from his melee move, which decides how far the player goes.
        w.set_vec(bot, "Location", blow.bot);
        w.set_rot(bot, "Rotation", {0, blow.bot_yaw, 0});
        w.set_byte(bot, "MovementState", 84);
        w.set_object(w.get_object(bot, "myController"), "Enemy", game.pawn());
        CHECK(w.event(apt::property(bot, "Moves").element(84).object(), "TriggerHitPlayer"));
        CHECK_EQ(game.move(), 35);
        w.set_byte(bot, "MovementState", move);
        w.set_vec(bot, "Location", home);
        int stumbles = 0;
        for (int i = 1; i <= blow.ticks + 4; ++i) {
            game.ticks(1);
            const auto at = w.get_vec(game.pawn(), "Location");
            if (game.move() == 35) ++stumbles;
            std::printf("    +%d: move %d physics %d at %.2f %.2f %.2f\n", i, game.move(),
                        int(w.get_byte(game.pawn(), "Physics")), double(at.x), double(at.y), double(at.z));
            for (const auto& place : blow.path)
                if (place.tick == i) {
                    CHECK_NEAR(at.x, place.x, .2f);
                    CHECK_NEAR(at.y, place.y, .2f);
                }
        }
        CHECK_EQ(stumbles, blow.ticks);
        check_no_script_gap(w);
    }
}

// A clip that comes back plays from its start, and a stride cycle from the
// phase the move gives (TdAnimNodeSequence.OnBecomeRelevant). Read on the
// first squad of the Plaza, who start, run, stop and turn.
TEST(me_flight_policemen_clips_restart_when_they_come_back) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    std::map<Object*, bool> before;
    int plain = 0, stride = 0, late = 0, out_of_phase = 0;
    std::map<Object*, float> given;
    for (int tick = 0; tick < 220; ++tick) {
        for (auto* bot : game.policemen()) given[bot] = w.get_float(bot, "OverrideSynchPosOffset");
        game.ticks(1);
        for (auto* bot : game.policemen()) {
            auto* tree = animtree_runtime(w, w.get_object(bot, "Mesh"));
            if (!tree) continue;
            for (auto* node : animtree_nodes(*tree)) {
                if (!node || !node->props || !apt::is_a(node, "TdAnimNodeSequence")) continue;
                const bool now = w.get_bool(node, "bRelevant");
                const auto old = before.find(node);
                const bool back = now && old != before.end() && !old->second;
                before[node] = now;
                auto* clip = w.get_object(node, "AnimSeq");
                if (!back || !clip || !w.get_bool(node, "bResetOnBecomeRelevant")) continue;
                const float length = w.get_float(clip, "SequenceLength"), rate = w.get_float(node, "Rate");
                const float at = w.get_float(node, "CurrentTime");
                if (!w.get_bool(node, "bSynchronize") || w.get_name(node, "SynchGroupName") == Name{}) {
                    if (rate <= 0.f) continue;
                    ++plain;
                    // At most the tick in which it came back has been played.
                    late += at > w.get_float(node, "NormalizedStartPosition") * length + 2.f / 30.f * std::max(rate, 1.f) + .001f;
                } else if (const float phase = w.get_float(bot, "OverrideSynchPosOffset"); phase != -1.f) {
                    // In the tick of the order itself, a stride can come back before the move has given the phase.
                    if (given[bot] != phase) continue;
                    ++stride;
                    const float gap = std::remainder(at - phase * length, length);
                    out_of_phase += std::fabs(gap) > 2.f / 30.f * std::max(rate, 1.f) + .001f;
                }
            }
        }
    }
    std::printf("    %d clips and %d strides came back: %d not from the start, %d out of phase\n", plain, stride, late, out_of_phase);
    CHECK(plain > 10);
    CHECK(stride > 2);
    CHECK_EQ(late, 0);
    CHECK_EQ(out_of_phase, 0);
    check_no_script_gap(w);
}

// While a clip turns the legs of a policeman away from his body, his hips stand
// where the legs are (01233B30, 00D053D0). Without it they jump at both ends of
// the clip that starts or stops a run.
TEST(me_flight_plaza_policemen_hips_follow_their_legs) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    int turned = 0, wrong = 0, left_on = 0;
    float widest = 0;
    std::map<Object*, bool> was;
    for (int tick = 0; tick < 220; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen()) {
            const bool on = w.get_bool(bot, "bUseLegRotationHack2");
            const auto yaw = w.get_rot(bot, "Rotation").yaw;
            const int leg = int16_t(apt::property(bot, "LegRotation").as<int32_t>(PropKind::Int) - yaw);
            if (!w.get_bool(bot, "bUseLegRotation")) CHECK_EQ(leg, 0);
            // A move that began or ended after his tick reaches the clip on the next one.
            if (std::exchange(was[bot], on) != on) continue;
            auto slot = apt::property(w.get_object(bot, "CustomFullBodyNode3p"), "Children");
            for (int i = 1; i < slot.array().num; ++i) {
                auto* clip = slot.element(i).field("Anim").object();
                if (!clip || i != apt::property(w.get_object(bot, "CustomFullBodyNode3p"), "CustomChildIndex").as<int32_t>(PropKind::Int)) continue;
                if (!on) {
                    left_on += w.get_bool(clip, "bUseLegRotationHack2");
                    continue;
                }
                ++turned;
                const auto m = apt::property(clip, "AdjustForLegRotationSpaceHack").as<Mat4>(PropKind::Struct);
                const float angle = float(leg) * (3.14159265f / 32768.f);
                wrong += !w.get_bool(clip, "bUseLegRotationHack2") || std::fabs(m.m[2] - std::sin(angle)) > .001f ||
                         std::fabs(m.m[0] - std::cos(angle)) > .001f;
                widest = std::max(widest, std::fabs(angle));
            }
        }
    }
    std::printf("    %d ticks with turned legs, up to %.2f rad, %d wrong, %d left on\n", turned, double(widest), wrong, left_on);
    CHECK(turned > 60);
    CHECK(widest > .1f);
    CHECK_EQ(wrong, 0);
    CHECK_EQ(left_on, 0);
    check_no_script_gap(w);
}

// The AI manager sets how fast a policeman turns (01248110, 01247D50): 60000 a
// second from his template, where his class says 45000. In the PC recordings of
// chapter 1 they turn by 1936 from one row to the next, 32.26 ms apart.
// A wall run, a springboard or a vault next to one of them slows him down.
TEST(me_flight_policemen_turn_at_the_speed_of_their_template) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.corridor();
    const auto squad = game.policemen();
    CHECK(!squad.empty());
    if (squad.empty()) return;
    w.set_bool(game.pc, "bGodMode", true);  // or they shoot her down, and the checkpoint takes them away
    const auto rate = [&](Object* pawn) { return w.get_rot(w.get_object(pawn, "myController"), "RotationRate").yaw; };
    for (auto* bot : squad) CHECK_EQ(rate(bot), 60000);

    // His turns while she runs around him: 60000/30 in a tick, 45000/30 before.
    int full = 0, slow = 0;
    // He leans into the turn, as in all the 694 ticks with a lean of two recordings of the PC.
    // OldYaw is his yaw at the time of the lean; he can turn again later in the tick.
    int leans = 0, outward = 0;
    auto lean_yaw = [&](Object* bot) {
        int32_t yaw = 0;
        std::memcpy(&yaw, bot->props + w.prop_of(bot, "OldYaw")->offset, sizeof yaw);
        return yaw;
    };
    game.enter();
    std::map<Object*, int> before, leaned;
    // In the first 4 s they mostly turn in the run (move 44, up to 3121 a tick) or strike her, so 10 s are measured.
    for (int tick = 0; tick < 300; ++tick) {
        for (auto* bot : squad) {
            before[bot] = w.is_live(bot) ? w.get_rot(bot, "Rotation").yaw : 0;
            leaned[bot] = w.is_live(bot) ? lean_yaw(bot) : 0;
        }
        // Who looks at her keeps his body to her while he walks (01238bdc), so she has to change sides for a turn.
        if (tick >= 100 && tick % 40 == 20)
            for (auto* bot : squad)
                if (w.is_live(bot)) {
                    const auto at = w.get_vec(bot, "Location");
                    const auto her = w.get_vec(game.pawn(), "Location");
                    game.put({2 * at.x - her.x, 2 * at.y - her.y, her.z}, 0);
                    break;
                }
        game.ticks(1);
        for (auto* bot : squad)
            if (w.is_live(bot)) {
                const int turn = std::abs(int(int16_t(w.get_rot(bot, "Rotation").yaw - before[bot])));
                full += turn == 2000;
                slow += turn == 1500;
                const int left = int16_t(leaned[bot] - lean_yaw(bot));
                const float lean = w.get_float(bot, "CurveSteepness");
                leans += left && lean != 0.f;
                outward += left && lean != 0.f && (left > 0) != (lean > 0.f);
            }
    }
    std::printf("    %d turns of 2000 in 1/30 s, %d of 1500\n", full, slow);
    CHECK(full > 25);
    CHECK(slow < 3);  // the end of a turn can have any length
    std::printf("    %d ticks with a lean, %d to the outside\n", leans, outward);
    CHECK(leans > 10);
    CHECK_EQ(outward, 0);

    auto* manager = w.get_object(w.get_object(squad.front(), "myController"), "AIManager");
    auto* player = game.pawn();
    const float dt = 1.f / 30;
    const auto tick_with = [&](int move) {
        const auto was = w.get_byte(player, "MovementState");
        w.set_byte(player, "MovementState", uint8_t(move));
        me_tick_ai_manager(w, manager, dt);
        w.set_byte(player, "MovementState", was);
    };
    const auto at = w.get_vec(squad.front(), "Location");
    w.set_vec(player, "Location", {at.x + 399, at.y, at.z + 900});
    for (int move : {4, 5, 7, 8}) {
        tick_with(move);
        CHECK_EQ(rate(squad.front()), 6000);
        w.set_vec(player, "Location", {at.x + 401, at.y, at.z});
        tick_with(move);
        CHECK_EQ(rate(squad.front()), 60000);
        w.set_vec(player, "Location", {at.x + 399, at.y, at.z + 900});
        tick_with(1);
        CHECK_EQ(rate(squad.front()), 0);
        for (int i = 0; i < 75; ++i) tick_with(2);
        CHECK(std::abs(rate(squad.front()) - 30000) <= 30);
        for (int i = 0; i < 76; ++i) tick_with(6);
        CHECK_EQ(rate(squad.front()), 60000);
    }
}

// The clips that bring two policemen out of the lift of the Office also turn them
// (00D03200, 00D235C0). The angles are those of eight recordings of the PC.
TEST(me_flight_policemen_turn_with_the_clip_that_brings_them_out) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    struct Exit { const char* clip; int before, after; int first = 0, last = 0, ticks = 0; };
    Exit exits[] = {{"exitelevator_second", 39124, 31625}, {"exitelevator_first", 32768, 24591}};
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    FlightLift game{session};
    auto& w = game.w;
    for (int tick = 0; tick < 150; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen()) {
            auto* mesh = w.get_object(bot, "Mesh");
            auto* tree = animtree_runtime(w, mesh);
            if (!tree || w.get_byte(mesh, "RootMotionRotationMode") != 1) continue;
            for (auto* node : tree->nodes()) {
                if (tree->node_weight(node) <= .99f || !apt::is_a(node, "AnimNodeSequence")) continue;
                for (auto& out : exits) {
                    if (w.get_name(node, "AnimSeqName") != names().make(out.clip)) continue;
                    const int yaw = uint16_t(w.get_rot(bot, "Rotation").yaw);
                    if (!out.ticks++) out.first = yaw;
                    out.last = yaw;
                    // He keeps the heading: his controller has it too.
                    auto* ai = w.get_object(bot, "Controller");
                    CHECK(ai && uint16_t(w.get_rot(ai, "Rotation").yaw) == yaw);
                }
            }
        }
    }
    for (const auto& out : exits) {
        std::printf("    %s: %d ticks, %d to %d, PC %d to %d\n", out.clip, out.ticks, out.first, out.last, out.before,
                    out.after);
        CHECK(out.ticks > 60);
        CHECK_NEAR(float(out.first), float(out.before), 100.f);
        CHECK_NEAR(float(out.last), float(out.after), 100.f);  // half a degree
    }
}

// Only Celeste stands with her fists up (0120E500). An armed policeman who
// waits plays "Stand" on the PC, his rifle in front of him.
TEST(me_flight_policemen_do_not_stand_like_boxers) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    int standing = 0, boxing = 0;
    // One squad stands for 3 to 107 rows, the others go on: as many squads as it takes to see enough of them.
    for (uint32_t seed = 1; seed <= 8 && standing <= 60; ++seed) {
        core_natives_seed(seed);
        Sp01VitaSession session;
        flight_at(session, data, stage, "Chase_SolarPanels");
        FlightLift game{session};
        auto& w = game.w;
        game.corridor();
        w.set_bool(game.pc, "bGodMode", true);  // or they shoot her down
        game.enter();
        const auto squad = game.policemen();
        // On the PC they stop for 0.2 s only in the first 5 s, and stand at the end of the way.
        for (int tick = 0; tick < 300; ++tick) {
            game.ticks(1);
            for (auto* bot : squad) {
                auto* tree = w.is_live(bot) ? animtree_runtime(w, w.get_object(bot, "Mesh")) : nullptr;
                if (!tree) continue;
                for (auto* node : tree->nodes()) {
                    if (!apt::is_a(node, "AnimNodeSequence") || tree->node_weight(node) < .5f) continue;
                    const auto clip = w.get_name(node, "AnimSeqName");
                    standing += clip == names().make("Stand");
                    boxing += clip == names().make("StandMeleeIdle");
                }
            }
        }
        std::printf("    seed %u: standing %d, boxing %d\n", seed, standing, boxing);
    }
    CHECK(standing > 60);
    CHECK_EQ(boxing, 0);
}

// His tree is made on the body of another character. The masks follow when he gets his own.
TEST(me_flight_policemen_mix_their_chest_in_the_space_of_the_body) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    game.corridor();
    game.enter();
    game.ticks(1);
    const auto squad = game.policemen();
    CHECK(!squad.empty());
    for (auto* bot : squad) {
        auto* tree = animtree_runtime(game.w, game.w.get_object(bot, "Mesh"));
        CHECK(tree);
        // Two for the chest and one for the weapon. The face keeps the other way.
        if (tree) CHECK_EQ(tree->masks_in_body_space(), 3u);
    }
}

// What a clip of a scene calls while the clock of the scene goes on (GOG 00E50E20, 00D04500, 00D02990).
TEST(me_scene_clip_calls_its_events) {
    MeClipEvents events;
    events.length = 2.f;
    for (float time : {0.f, .5f, 1.f, 1.95f}) events.list.push_back({time, nullptr});
    MeSceneClip clip;
    clip.start = 1.f;
    const auto play = [&](float from, float to, float step) {
        std::string out;
        std::vector<int> passed;
        for (int i = 0; from + step * float(i) < to - 1e-4f; ++i)
            clip.between(events, from + step * float(i), from + step * float(i + 1), passed);
        for (int event : passed) out += char('0' + event);
        return out;
    };
    CHECK(play(1.f, 6.f, .25f) == "0123");   // each of them once, and the end of the clip lasts
    CHECK(play(1.f, 1.5f, .25f) == "0");     // one at the end of the step waits for the next step
    clip.rate = 2.f;
    CHECK(play(1.f, 1.5f, .25f) == "01");
    clip.rate = 1.f, clip.first = .75f, clip.trim = .5f;
    CHECK(play(1.f, 6.f, .25f) == "2");
    clip.first = clip.trim = 0.f, clip.looping = true;
    CHECK(play(1.f, 2.9f, .1f) == "012");
    CHECK(play(1.f, 4.5f, .3f) == "01230012");  // the end is a hair beyond the clip and meets its first event
    clip.looping = false, clip.reverse = true;
    CHECK(play(1.f, 6.f, .25f).empty());
}

// The opening scene of the Flight. Its clip has 13 steps, 11 breaths and rustles and one sound. On the PC the rig of the level
// and the player both play it, so 26, 22 and 2 of them are called.
TEST(me_flight_opening_scene_is_heard) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    struct Heard : EngineEvents {
        std::map<std::string, int> count;
        void event(const char* marker, Object* object) override {
            if (std::string(marker) == "scene_clip_event") ++count[object ? names().str(object->cls->name) : "none"];
        }
    } heard;
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.chapter = "SP01b", opt.language = "FRA", opt.root = data, opt.stage = stage;
    std::string why;
    struct Listen {
        explicit Listen(EngineEvents* to) { engine_events = to; }
        ~Listen() { engine_events = nullptr; }
    } listen(&heard);
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    FlightLift game{session};
    const auto* audio = audio_instance(game.w.vm());
    const auto before = audio ? audio->stats().requests : 0;
    game.ticks(30 * 20);
    std::printf("    steps %d, body %d, sounds %d; asked of the mixer %lld\n", heard.count["AnimNotify_Footstep"],
                heard.count["TdAnimNotify_CharacterSound"], heard.count["AnimNotify_Sound"], (long long)((audio ? audio->stats().requests : 0) - before));
    CHECK_EQ(heard.count["AnimNotify_Footstep"], 26);
    CHECK_EQ(heard.count["TdAnimNotify_CharacterSound"], 22);
    CHECK_EQ(heard.count["AnimNotify_Sound"], 2);
}

// 01214B80. The save of the Chase puts her body on the spot with her legs left behind. She steps once before the player can
// do anything: on the PC her legs rest at 26608.
TEST(me_flight_chase_starts_with_a_step_of_her_legs) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase");
    FlightLift game{session};
    const auto legs = [&] { return apt::property(game.pawn(), "LegRotation").as<int32_t>(PropKind::Int); };
    std::printf("    body %d, legs %d", game.w.get_rot(game.pawn(), "Rotation").yaw, legs());
    for (int i = 0; i < 12; ++i) {
        game.ticks(10);
        std::printf(" %d", legs());
    }
    std::printf("\n");
    CHECK_EQ(legs(), 26608);
}

// A clip made for all the weapons takes the grip of the weapon in hand (0121BBF0, 012104E0): on the stored keys, which hold
// the opposite of the turn of a bone, it adds what the pose of this weapon has over the pose of the shared set. The formula is
// read from the machine code. No PC value: the recordings with bones only have the FNSCARL, whose pose is the shared one.
TEST(me_flight_shared_clips_take_the_grip_of_the_weapon) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    for (const char* name : {"TdWeapon_Shotgun_Remington870", "TdWeapon_Machinegun_FNMinimi"}) {
        Sp01VitaSession session;
        flight_at(session, data, stage, "Office_AfterCS");
        FlightLift game{session};
        auto& w = game.w;
        game.ticks(66);
        auto* gun = w.linker().find_class("TdSharedContent." + std::string(name));
        w.event_parms(game.pawn(), "CreateInventory", [gun](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && names().str(p->name) == "NewInvClass")
                    std::memcpy(parms + p->offset, &gun, sizeof gun);
        });
        for (int tick = 0; tick < 70; ++tick) {
            game.ticks(1);
        }
        auto* held = w.get_object(game.pawn(), "Weapon");
        CHECK(held && held->cls == gun);
        auto* tree = animtree_runtime(w, w.get_object(game.pawn(), "Mesh3p"));
        Object *ready = nullptr, *offset = nullptr;
        for (auto* node : tree->nodes()) {
            if (w.prop_of(node, "WeaponPoseProfiles")) offset = node;
            if (apt::is_a(node, "AnimNodeSequence") && w.get_name(node, "AnimSeqName") == names().make("standready") &&
                tree->node_weight(node) > .999f) ready = node;
        }
        CHECK(ready && offset);
        if (!ready || !offset) return;
        auto* clip = w.get_object(ready, "AnimSeq");
        CHECK(w.get_bool(clip->outer, "bIsCommonAnimSet"));
        const auto profile = apt::property(offset, "WeaponPoseProfiles")
                                 .element(apt::property(offset, "ActivePoseProfileIndex").as<int32_t>(PropKind::Int));
        const auto pose_in = [&](const char* set) -> Object* {
            const auto clips = apt::property(profile.field(set).object(), "Sequences");
            for (int i = 0; i < clips.array().num; ++i)
                if (auto* q = clips.element(i).object();
                    q && w.get_name(q, "SequenceName") == profile.field("AnimationPoseName").as<Name>(PropKind::Name)) return q;
            return nullptr;
        };
        Object *shared = pose_in("AnimationSet"), *own = pose_in("WeaponAnimationSet");
        CHECK(shared && own && shared != own);
        if (!shared || !own) return;
        const auto& bones = tree->mesh()->bones;
        // The key of the file: the opposite of the turn of the bone.
        const auto key = [&](Object* q, const std::string& bone, float time) {
            std::string why;
            const auto* sequence = animtree_cached_sequence(w.linker(), q, why);
            if (!sequence) throw std::runtime_error(why);
            const auto tracks = apt::property(q->outer, "TrackBoneNames");
            for (int i = 0; i < tracks.array().num; ++i)
                if (names().str(tracks.element(i).as<Name>(PropKind::Name)) == bone) {
                    Vec3 at{};
                    Quat turn{0, 0, 0, 1};
                    sample_track(sequence->tracks[size_t(i)], time, sequence->length, true, &at, &turn, sequence->basis(1));
                    return Quat{-turn.x, -turn.y, -turn.z, turn.w};
                }
            throw std::runtime_error("no track " + bone);
        };
        const auto opposite = [](Quat q) { return Quat{-q.x, -q.y, -q.z, q.w}; };
        const auto degrees = [](Quat a, Quat b) {
            return 114.59156f * std::acos(std::min(1.f, std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w)));
        };
        std::vector<BoneXform> pose;
        CHECK(tree->component_bones(&pose));
        float moved = 0.f;
        // Not the wrists: other nodes turn them too.
        for (const char* bone : {"RightWeapon", "RightHandIndex1", "RightHandThumb1", "LeftHandIndex1", "LeftHandThumb1"}) {
            const size_t b = size_t(std::find_if(bones.begin(), bones.end(), [&](const auto& x) { return x.name == bone; }) - bones.begin());
            CHECK(b < bones.size());
            const Quat got = quat_mul(opposite(pose[size_t(bones[b].parent)].rot), pose[b].rot);
            const Quat played = key(clip, bone, w.get_float(ready, "CurrentTime"));
            const Quat want = opposite(quat_mul(quat_mul(key(own, bone, 0.f), opposite(key(shared, bone, 0.f))), played));
            std::printf("    %s %s: %.2f degrees off, the shared clip alone %.2f\n", name, bone, double(degrees(got, want)),
                        double(degrees(got, opposite(played))));
            CHECK(degrees(got, want) < .5f);
            moved = std::max(moved, degrees(want, opposite(played)));
        }
        CHECK(moved > 10.f);  // the two weapons are not held as the FNSCARL
    }
}

// 012133D0, 01213540, 01210020. Faith stands with a rifle and looks away: her legs step after her. In the recording of the
// PC the clip of the step comes in and goes out over 0.2 s, a sixth of its weight in each tick.
TEST(me_flight_armed_step_fades_in_and_out) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(66);
    auto* gun = w.linker().find_class("TdSharedContent.TdWeapon_AssaultRifle_FNSCARL");
    w.event_parms(game.pawn(), "CreateInventory", [gun](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && names().str(p->name) == "NewInvClass")
                std::memcpy(parms + p->offset, &gun, sizeof gun);
    });
    game.ticks(60);
    auto look = w.get_rot(game.pc, "Rotation");
    look.yaw -= 16384;
    std::vector<float> weights;
    for (int tick = 0; tick < 50; ++tick) {
        w.set_rot(game.pc, "Rotation", look);
        game.ticks(1);
        auto* tree = animtree_runtime(w, w.get_object(game.pawn(), "Mesh3p"));
        float weight = 0.f;
        for (auto* node : tree->nodes())
            if (apt::is_a(node, "AnimNodeSequence") && names().str(w.get_name(node, "AnimSeqName")) == "StandTurn90Left")
                weight = std::max(weight, tree->node_weight(node));
        weights.push_back(weight);
    }
    std::printf("    step");
    for (float v : weights) std::printf(" %.3f", double(v));
    std::printf("\n");
    const auto in = std::find_if(weights.begin(), weights.end(), [](float v) { return v > 0.f; });
    const auto out = std::find_if(in, weights.end(), [](float v) { return v > .999f; });
    const auto down = std::find_if(out, weights.end(), [](float v) { return v < .999f; });
    CHECK(weights.end() - in > 6 && weights.end() - down > 6);
    if (weights.end() - in <= 6 || weights.end() - down <= 6) return;
    for (int i = 0; i < 6; ++i) {
        CHECK(std::fabs(in[i] - float(i + 1) / 6.f) < .002f);
        CHECK(std::fabs(down[i] - float(5 - i) / 6.f) < .002f);
    }
}

// 012B4F10. A recording of the PC: Faith runs at a wall. Before it stand a BlockingVolume that is not for her and a mesh
// that stops no move. Her hands come up when they can reach the wall.
TEST(me_flight_hands_pass_a_volume_and_find_the_wall) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase");
    FlightLift game{session};
    game.ticks(10);
    auto& w = game.w;
    auto* pawn = game.pawn();
    // Place and speed of four ticks of the PC, and what it found in the next one.
    const struct { float y, speed; int state; } pc[] = {
        {3626.471f, 470.977f, 0}, {3658.536f, 484.307f, 0}, {3691.49f, 497.637f, 0}, {3708.3f, 504.302f, 1}};
    // 012BD8D3: hands on a wall end the zoom of a weapon that has one.
    auto* controller = w.get_object(pawn, "Controller");
    auto* rifle = session.runtime().vm->new_object(w.linker().find_class("TdGame.TdWeapon"), nullptr, names().make("Rifle"));
    CHECK(rifle && controller);
    if (!rifle || !controller) return;
    auto* own = w.get_object(pawn, "MyWeapon");
    w.set_object(pawn, "MyWeapon", rifle);
    const float normal = w.get_float(controller, "DefaultFOV");
    for (const bool zooms : {false, true}) for (const auto& row : pc) {
        w.set_bool(rifle, "bCanZoom", zooms);
        w.set_float(controller, "DesiredFOV", 20.f);
        w.set_vec(pawn, "Location", {842.f, row.y, 12509.f});
        w.set_vec(pawn, "Velocity", {0.f, row.speed, 0.f});
        w.set_rot(pawn, "Rotation", {0, 16384, 0});
        w.set_byte(pawn, "AgainstWallState", 0);
        CHECK(w.call_with_object(pawn, names().make("UpdateAgainstWall"), nullptr, "UpdateAgainstWall"));
        const auto left = w.get_vec(pawn, "AgainstWallLeftHand"), right = w.get_vec(pawn, "AgainstWallRightHand");
        std::printf("    y %.0f: state %d, hands %.1f %.1f\n", double(row.y), w.get_byte(pawn, "AgainstWallState"),
                    double(left.y), double(right.y));
        CHECK_EQ(int(w.get_byte(pawn, "AgainstWallState")), row.state);
        CHECK_EQ(w.get_float(controller, "DesiredFOV"), row.state && zooms ? normal : 20.f);
        if (!row.state) continue;
        CHECK_NEAR(left.x, 856.f, .1f);
        CHECK_NEAR(right.x, 828.f, .1f);
        CHECK_NEAR(left.y, 3837.f, .01f);
        CHECK_NEAR(right.y, 3837.f, .01f);
        CHECK_NEAR(left.z, 12577.f, .1f);
    }
    w.set_object(pawn, "MyWeapon", own);
    CHECK(normal > 20.f && w.event_errors().empty());
    // The hands are 28 apart, and up to 15 further out each as her view goes down. Looking up moves nothing.
    const struct { int pitch; float half; } looks[] = {{0, 14.f}, {-5461, 21.5f}, {-10923, 26.99f}, {8192, 14.f}};
    for (const auto& look : looks) {
        w.set_rot(game.pc, "Rotation", {look.pitch, 16384, 0});
        CHECK(w.call_with_object(pawn, names().make("UpdateAgainstWall"), nullptr, "UpdateAgainstWall"));
        const auto left = w.get_vec(pawn, "AgainstWallLeftHand"), right = w.get_vec(pawn, "AgainstWallRightHand");
        std::printf("    pitch %d: hands %.2f %.2f\n", look.pitch, double(left.x), double(right.x));
        CHECK_NEAR(left.x, 842.f + look.half, .1f);
        CHECK_NEAR(right.x, 842.f - look.half, .1f);
        CHECK_NEAR(left.y, 3837.f, .01f);
        CHECK_NEAR(right.z, 12577.f, .1f);
    }
}

// A blink of the PC, tick by tick at 30 images a second (01226E10, 01226630): the upper and the lower lid of a man in the Office.
TEST(me_lids_blink_as_on_the_pc) {
    Lids lids;
    lids.rise[0] = -.4f, lids.rise[1] = -.2f, lids.closed[0] = .82f, lids.closed[1] = -.1f;
    const struct { float shut, upper, lower; } pc[] = {
        {0.f, -.16f, -.08f}, {2.f / 3.f, .493f, -.12f}, {1.f, .7f, -.18f}, {1.f, .7f, -.18f}, {1.f / 3.f, .213f, -.08f}, {0.f, -.16f, -.08f}};
    for (const auto& row : pc) {
        lids.blink(row.shut);
        CHECK_NEAR(lids.place(false, .4f), row.upper, .001f);
        CHECK_NEAR(lids.place(true, .4f), row.lower, .001f);
    }
}

// The eyes of a policeman are on her, and his head follows by 0.6 of the angle from his chest (012275B0). Both numbers come
// from the PC: 380 poses of three men in the Office, 0.02 degree for the eyes and 2 units of 65536 for the head. Those men
// stand still: one who walks or turns has left the pose of this tick behind when it is measured.
TEST(me_flight_policemen_look_at_her) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    std::vector<float> eyes, heads;
    int men = 0, asked = 0;
    for (uint32_t seed = 1; seed <= 3; ++seed) {
        core_natives_seed(seed);
        Sp01VitaSession session;
        flight_at(session, data, stage, "Chase_SolarPanels");
        FlightLift game{session};
        auto& w = game.w;
        game.corridor();
        w.set_bool(game.pc, "bGodMode", true);  // or they shoot her down
        game.enter();
        std::map<Object*, std::pair<Vec3, int>> before;
        std::map<Object*, Vec3> turned;
        for (int tick = 0; tick < 240; ++tick) {
            // They are seen: nothing is drawn here, and a man out of sight keeps his last pose.
            for (auto* bot : game.policemen()) w.set_float(bot, "LastRenderTime", w.get_float(w.world_info(), "TimeSeconds"));
            game.ticks(1);
            for (auto* bot : game.policemen()) {
                const auto at = w.get_vec(bot, "Location");
                const int facing = w.get_rot(bot, "Rotation").yaw;
                const auto [was, fresh] = before.try_emplace(bot, at, facing);
                const bool still = !fresh && std::hypot(at.x - was->second.first.x, at.y - was->second.first.y) < .2f &&
                                   std::abs(int16_t(facing - was->second.second)) < 10;
                was->second = {at, facing};
                auto* ai = w.get_object(bot, "Controller");
                auto* focus = ai ? w.get_object(ai, "HeadFocus") : nullptr;
                auto* control = focus ? w.get_object(focus, "HeadControl") : nullptr;
                auto* yaw = control ? w.get_object(control, "HeadOffsetYawControl") : nullptr;
                auto* sight = control ? w.get_object(control, "EyeControl") : nullptr;
                ++men;
                if (!yaw || !sight || !w.get_bool(focus, "bIsActivated")) continue;
                ++asked;
                if (!still || w.get_float(yaw, "ControlStrength") < 1.f || w.get_float(sight, "ControlStrength") < 1.f) continue;
                auto* tree = animtree_runtime(w, w.get_object(bot, "Mesh"));
                const auto target = w.get_vec(focus, "PointOfInterest");
                Quat chest{}, head{}, eye{};
                Vec3 from{};
                if (!tree || !tree->bone_transform(names().make("Spine1"), 0, nullptr, &chest) ||
                    !tree->bone_transform(names().make("Head"), 0, nullptr, &head) ||
                    !tree->bone_transform(names().make("L_eyeJoint"), 0, &from, &eye)) continue;
                const auto axis = [](const Quat& q) { return quat_rotate(q, Vec3{0, 0, 1}); };
                const auto side = [](Vec3 v) { return std::atan2(v.y, v.x) * 57.29578f; };
                const Vec3 to{target.x - from.x, target.y - from.y, target.z - from.z}, looks = axis(eye);
                const Vec3 off{to.y * looks.z - to.z * looks.y, to.z * looks.x - to.x * looks.z, to.x * looks.y - to.y * looks.x};
                // One who strikes her moves his head between the pose and the measure: he is judged when it is at rest.
                const Vec3 faces = axis(head);
                const auto [last, first] = turned.try_emplace(bot, faces);
                const Vec3 was_facing = last->second;
                const bool rests = !first && faces.x * was_facing.x + faces.y * was_facing.y + faces.z * was_facing.z > std::cos(.5f / 57.29578f);
                last->second = faces;
                if (!rests) continue;
                eyes.push_back(std::atan2(std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z),
                                          to.x * looks.x + to.y * looks.y + to.z * looks.z) * 57.29578f);
                const float offset = std::remainder(side({target.x - at.x, target.y - at.y, 0}) - side(axis(chest)), 360.f);
                heads.push_back(std::fabs(std::remainder(side(axis(head)) - side(axis(chest)) - .6f * offset, 360.f)));
            }
        }
    }
    std::sort(eyes.begin(), eyes.end());
    std::sort(heads.begin(), heads.end());
    std::printf("    %d men, %d asked, %zu poses\n", men, asked, eyes.size());
    CHECK(eyes.size() > 100);
    if (eyes.size() <= 100) return;
    const auto part = [](const std::vector<float>& v, float share) { return v[size_t(share * float(v.size() - 1))]; };
    std::printf("    eyes to her %.2f / %.2f degrees, head from .6 %.2f / %.2f (half, nine tenths)\n", double(part(eyes, .5f)), double(part(eyes, .9f)), double(part(heads, .5f)), double(part(heads, .9f)));
    CHECK(part(eyes, .5f) < .5f);
    CHECK(part(heads, .5f) < .5f);
}

// How far the springs of an animation tree bend their bones, in degrees.
float spring_bend(World& w, Object* tree) {
    int most = 0;
    const auto lists = apt::property(tree, "SkelControlLists");
    for (int i = 0; i < lists.array().num; ++i)
        for (auto* c = lists.element(i).field("ControlHead").object(); c; c = w.get_object(c, "NextControl")) {
            if (!apt::is_a(c, "TdSkelControlLazySpring") || w.get_float(c, "ControlStrength") <= 0.f) continue;
            const auto turn = w.get_rot(c, "BoneRotation");
            for (int angle : {turn.pitch, turn.yaw, turn.roll}) most = std::max(most, std::abs(int(int16_t(angle))));
        }
    return float(most) * 360.f / 65536.f;
}

// A policeman turns his chest, and with it his rifle, to where he aims (01212E30,
// 00CFA8B0, 012329D0). The angles of the rifle come from the PC, his aim imposed
// there as it is here. Whether he shoots in this time is random, and the recoil
// lifts the rifle by up to 8 degrees: it is compared with that of the PC.
TEST(me_flight_policemen_aim_with_their_chest) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    const struct { float aim, rifle; } pc[] = {{0.f, -.3f}, {-50.f, -44.4f}, {-30.f, -26.4f}, {-15.f, -13.2f},
                                               {15.f, 11.2f}, {30.f, 23.f}, {50.f, 39.f}};
    // The recoil of the PC at each 1/30 s of "standfire", from the second: medians of 20 shots.
    const float recoil[] = {5.9f, 3.7f, 2.8f, 3.7f, 5.1f, 7.6f, 7.2f, 5.9f, 7.6f, 7.7f, 6.4f, 4.9f, 3.3f, 2.f,
                            .8f, 0.f, -.7f, -1.2f, -1.5f, -1.6f, -1.6f, -1.6f, -1.4f, -1.2f, -.8f, -.4f, 0.f};
    int seen[std::size(pc)] = {}, shots = 0, swinging = 0, two_shots = 0;
    float worst[2] = {};  // at rest, in the recoil
    for (uint32_t seed = 1; seed <= 6; ++seed) {
        core_natives_seed(seed);
        Sp01VitaSession session;
        flight_at(session, data, stage, "Chase_SolarPanels");
        FlightLift game{session};
        auto& w = game.w;
        game.corridor();
        w.set_bool(game.pc, "bGodMode", true);  // or they shoot her down
        game.enter();
        for (int tick = 0; tick < 280; ++tick) {
            const size_t at = size_t(tick) % std::size(pc);
            for (auto* bot : game.policemen()) {
                auto* ai = w.get_object(bot, "Controller");
                if (!ai) continue;
                auto aim = w.get_rot(ai, "AimingRotation");
                aim.pitch = int(pc[at].aim * 65536.f / 360.f);
                w.set_rot(ai, "AimingRotation", aim);
            }
            game.ticks(1);
            for (auto* bot : game.policemen()) {
                auto* tree = animtree_runtime(w, w.get_object(bot, "Mesh"));
                auto* ai = w.get_object(bot, "Controller");
                if (!tree || !ai) continue;
                Object* fire = nullptr;
                bool stands = false, aims = false, chest = false;
                int shots_on = 0;
                for (auto* node : tree->nodes()) {
                    const float weight = tree->node_weight(node);
                    if (weight <= 0.f) continue;
                    if (apt::is_a(node, "AnimNodeSequence")) {
                        const auto clip = w.get_name(node, "AnimSeqName");
                        stands |= weight > .999f && clip == names().make("Stand");
                        if (clip == names().make("standfire")) fire = node, ++shots_on;
                    } else if (apt::is_a(node, "AnimNodeAimOffset")) {
                        aims |= weight > .999f && w.get_name(node, "NodeName") == names().make("IdleAimOffset");
                    }
                }
                // Not one who is hit, or whose body has just turned away from his aim.
                if (!stands || !aims ||
                    std::abs(int16_t(w.get_rot(ai, "AimingRotation").yaw - w.get_rot(bot, "Rotation").yaw)) > 8192)
                    continue;
                // Nor one whose chest still swings: after a fast turn on the spot the spring of the chest lifts the rifle by up
                // to 16 degrees for five ticks, and by .3 with the spring off. The men of the PC stood still. The PC has the
                // same spring: UTdSkelControlLazySpring::TickSkelControl (01223210), "a policeman" in the function bench.
                if (spring_bend(w, w.get_object(w.get_object(bot, "Mesh"), "Animations")) > 1.f) {
                    ++swinging;
                    continue;
                }
                // A body turned away from the aim lowers the rifle: 1.8 degrees at 15 on the PC, 4.0 at 30.
                const float aside = std::abs(int16_t(w.get_rot(ai, "AimingRotation").yaw - w.get_rot(bot, "Rotation").yaw)) * 360.f / 65536.f;
                float expected = pc[at].rifle - (aside < 15.f ? aside * 1.8f / 15.f : 1.8f + (aside - 15.f) * 2.2f / 15.f);
                if (fire) {
                    // A shot that began in a walk plays on his arms alone (Custom_Weapon). Those of the PC are of men who
                    // stand: their whole upper body plays it. This leaves out 4 rows of 162 over the six seeds.
                    for (auto* node : tree->nodes()) {
                        if (!apt::is_a(node, "AnimNodeSlot") || w.get_name(node, "NodeName") != names().make("Custom_UpperBody")) continue;
                        const auto children = apt::property(node, "Children");
                        for (int i = 0; i < children.array().num; ++i) chest |= children.element(i).field("Anim").object() == fire;
                    }
                    if (!chest) continue;
                    // Not while the clip blends in or out: the PC lists it on every third tick only.
                    const float when = w.get_float(fire, "CurrentTime") * 30.f - 2.f;
                    if (tree->node_weight(fire) < .999f || when < 0.f || when > float(std::size(recoil) - 1)) continue;
                    // His first shot after a walk, while the last one of the walk still holds his arms: 4 rows of 680.
                    if (shots_on > 1) {
                        ++two_shots;
                        continue;
                    }
                    const size_t before = std::min(size_t(when), std::size(recoil) - 2);
                    expected += recoil[before] + (recoil[before + 1] - recoil[before]) * (when - float(before));
                }
                Quat turn{};
                if (!tree->bone_transform(names().make("RightWeapon"), 0, nullptr, &turn)) continue;
                const auto barrel = quat_rotate(turn, Vec3{0, 0, 1});
                const float rifle = std::atan2(barrel.z, std::hypot(barrel.x, barrel.y)) * 57.29578f;
                worst[fire != nullptr] = std::max(worst[fire != nullptr], std::fabs(rifle - expected));
                ++(fire ? shots : seen[at]);
            }
        }
    }
    std::printf("    %d to %d rows per angle, worst %.1f degrees from the PC; %d rows in the recoil, worst %.1f; %d rows of a swinging chest, %d with two shots at once\n",
                *std::min_element(std::begin(seen), std::end(seen)), *std::max_element(std::begin(seen), std::end(seen)),
                double(worst[0]), shots, double(worst[1]), swinging, two_shots);
    CHECK(*std::min_element(std::begin(seen), std::end(seen)) > 60);
    CHECK(shots > 60);
    CHECK(swinging < 60);
    CHECK(two_shots < 10);
    CHECK(worst[0] < 3.5f);  // the breathing of the clip moves it by 2 to 4 on the PC
    CHECK(worst[1] < 4.5f);
}

// Who throws a grenade when the player walks into an area (01247C20, 0124A0A0).
// The two areas of this chapter have no place to throw from, so the manager
// drops them on its first tick. The test puts one back and makes it usable.
TEST(me_flight_policeman_answers_a_grenade_area) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "After_Office");
    FlightLift game{session};
    auto& w = game.w;
    auto* area = game.named("Escape_Off-R1_Spt.TheWorld.PersistentLevel.TdGrenadeTargetArea_0");
    auto* manager = w.get_object(w.get_object(w.world_info(), "Game"), "AIManager");
    if (!manager) throw std::runtime_error("no AI manager");
    CHECK_EQ(apt::property(manager, "GrenadeTargetAreas").array().num, 2);
    for (int tick = 0; tick < 1800 && !apt::property(manager, "AIControllers").array().num; ++tick) game.ticks(1);
    game.ticks(30);
    CHECK_EQ(apt::property(manager, "GrenadeTargetAreas").array().num, 0);
    const auto put_back = [&] {
        w.event_parms(manager, "AddGrenadeArea", [&](Function* fn, uint8_t* parms) {
            std::memcpy(parms + fn->find_prop(names().make("TargetArea"))->offset, &area, sizeof area);
        });
    };
    put_back();
    w.set_bool(area, "bForceAIThrow", false);
    const auto waiting = [&] {
        const auto areas = apt::property(manager, "GrenadeTargetAreas");
        for (int i = 0; i < areas.array().num; ++i)
            if (areas.element(i).object() == area) return true;
        return false;
    };
    const auto tick = [&] { me_tick_ai_manager(w, manager, 1.f / 30); };
    const auto here = w.get_vec(game.pawn(), "Location");
    w.set_vec(area, "Location", {here.x + 139, here.y, here.z + 79});
    CHECK(waiting());
    tick();  // not a trigger
    CHECK(waiting());
    w.set_bool(area, "bUsedAsTrigger", true);
    w.set_vec(area, "Location", {here.x + 141, here.y, here.z});
    tick();  // outside its radius of 140
    CHECK(waiting());
    w.set_vec(area, "Location", {here.x + 139, here.y, here.z + 81});
    tick();  // above its height of 80
    CHECK(waiting());
    w.set_vec(area, "Location", {here.x + 139, here.y, here.z + 79});
    tick();  // no place to throw from
    CHECK(!waiting());
    CHECK(!w.get_object(manager, "GrenadeThrowingBot"));

    // With a place to throw from (the other area, put at his feet), the first
    // policeman of the list throws.
    put_back();
    auto* bot = w.get_object(apt::property(manager, "AIControllers").element(0).object(), "myPawn");
    auto* place = game.named("Escape_Off-R1_Spt.TheWorld.PersistentLevel.TdGrenadeTargetArea_1");
    w.set_vec(place, "Location", w.get_vec(bot, "Location"));
    auto& nodes = *reinterpret_cast<ScriptArray*>(area->props + w.prop_of(area, "GrenadeNodes")->offset);
    array_resize(nodes, 1, sizeof(Object*));
    std::memcpy(nodes.data, &place, sizeof place);
    w.set_bool(area, "bForceAIThrow", true);
    tick();
    auto* thrower = w.get_object(manager, "GrenadeThrowingBot");
    CHECK(thrower == w.get_object(bot, "myController"));
    CHECK(waiting());
    bool thrown = false;
    for (int i = 0; i < 300 && w.get_object(manager, "GrenadeThrowingBot"); ++i) {
        w.set_bool(area, "bForceAIThrow", false);
        game.ticks(1);
        for (auto* actor : w.actors()) thrown |= w.is_live(actor) && apt::is_a(actor, "TdProj_Grenade");
    }
    CHECK(thrown);
    CHECK(!w.get_object(manager, "GrenadeThrowingBot"));
    check_no_script_gap(w);
}

// What a level collides with does not depend on the zone it is cooked for.
TEST(me_flight_collision_is_the_same_in_every_zone) {
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    auto bytes = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    std::map<std::string, std::filesystem::path> first;
    size_t files = 0;
    for (int zone = 0; zone < 9; ++zone) {
        const auto dir = std::filesystem::path(stage) / ("E" + std::to_string(zone)) / "collision";
        if (!std::filesystem::exists(dir)) continue;
        for (const auto& file : std::filesystem::directory_iterator(dir)) {
            if (file.path().extension() != ".alc") continue;
            ++files;
            const auto [other, added] = first.emplace(file.path().filename().string(), file.path());
            if (added || bytes(other->second) == bytes(file.path())) continue;
            std::printf("    %s differs from %s\n", file.path().c_str(), other->second.c_str());
            CHECK(false);
        }
    }
    std::printf("    %zu files, %zu levels\n", files, first.size());
    CHECK(files > first.size());
}

namespace {

// The buttons of the console, through the same steps as a frame of scene_app:
// menu keys first, then the pad of the game, and no tick while the menu is open.
struct ConsolePad {
    struct Reading {
        uint64_t timeStamp = 0;
        uint32_t buttons = 0;
        uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
    };
    FlightLift& lift;
    MePad<Reading> pad;
    uint64_t clock = 0;
    int restarts = 0;

    bool menu_open() const { return lift.session.hud()->state().menu != MeHudMenu::None; }
    void frames(int count, uint32_t buttons, bool forward = false) {
        for (int i = 0; i < count; ++i) {
            Reading now;
            now.timeStamp = ++clock;
            now.buttons = buttons;
            if (forward) now.ly = 0;
            Reading out;
            CHECK(pad.input.poll(out, [&](Reading* history, int) { *history = now; return 1; }));
            const bool was_paused = menu_open();
            pad.menu(was_paused, [&](MeHudKey key) {
                restarts += lift.session.press_hud(key) == MeHudAction::LastCheckpoint;
            });
            const bool paused = menu_open();
            const auto sample = pad.gameplay(1.f / 30, paused, was_paused, nullptr);
            if (!paused) CHECK(lift.session.tick_pad(sample));
        }
    }
    void tap(uint32_t key, uint32_t held) {
        frames(3, held | key);
        frames(3, held);
    }
    void restart(uint32_t held) {
        const int before = restarts;
        tap(me_key::start, me_key::r);  // R is still down when the menu opens
        CHECK(menu_open());
        tap(me_key::down, held);
        frames(3, held | me_key::cross);
        CHECK(!menu_open());
        CHECK_EQ(restarts, before + 1);
        // Half a second to white and the respawn time of 0.1 s come first, as on the PC.
        auto* old = lift.pawn();
        for (int i = 0; i < 24 && (!lift.pawn() || lift.pawn() == old); ++i) frames(1, held);
    }
};

// A restart runs PlayerInput.ResetInput. The PC then releases every key it
// holds for the player, and a key that is still down counts again only after
// its next press.
void restart_low(bool slide, bool death, bool still_held) {
    at_flight_lift([&](FlightLift& lift) {
        ConsolePad pad{lift};
        const uint32_t held = still_held ? uint32_t(me_key::r) : 0u;
        const auto show = [&](const char* when) {
            std::printf("    %s: move %d duck %d z %.1f\n", when, lift.move(), lift.w.get_byte(lift.pc, "bDuck"),
                        lift.w.get_vec(lift.pawn(), "Location").z);
        };
        const auto standing = [&] { return lift.move() == 1 && lift.w.get_byte(lift.pc, "bDuck") == 0; };
        lift.put({7660, 38000, 3900}, 16384);
        pad.frames(slide ? 45 : 20, 0, slide);
        pad.frames(12, me_key::r, slide);
        auto* before = lift.pawn();
        show("before");
        CHECK_EQ(lift.move(), slide ? 16 : 15);
        CHECK_EQ(lift.w.get_byte(lift.pc, "bDuck"), 1);
        if (death) {
            CHECK(lift.w.event(before, "Suicide"));
            pad.frames(200, held);
        } else {
            pad.restart(held);
        }
        CHECK(lift.pawn() != before);
        pad.frames(30, held);
        show("after");
        CHECK(standing());
        pad.frames(30, 0);
        show("released");
        CHECK(standing());
        pad.frames(12, me_key::r);
        show("pressed again");
        CHECK_EQ(lift.move(), 15);
        pad.frames(30, 0);
        show("released again");
        CHECK(standing());
    });
}

// What a player or a script can see of the world, one line per object. Two
// sessions that did the same thing give the same lines.
std::vector<std::string> world_lines(World& w) {
    std::vector<std::string> out;
    char line[512];
    std::snprintf(line, sizeof line, "world frame %d time %.6f", w.frame(), w.time());
    out.push_back(line);
    auto* pc = w.local_player()->controller();
    std::snprintf(line, sizeof line, "controls locked move %d look %d buttons %d", int(w.get_byte(pc, "bIgnoreMoveInput")),
                  int(w.get_byte(pc, "bIgnoreLookInput")), int(w.get_byte(pc, "bIgnoreButtonInput")));
    out.push_back(line);
    const auto vec = [&](Object* a, const char* name) {
        const Vec3 v = w.prop_of(a, name) ? w.get_vec(a, name) : Vec3{};
        std::snprintf(line, sizeof line, " %.4f,%.4f,%.4f", double(v.x), double(v.y), double(v.z));
        return std::string(line);
    };
    for (auto* a : w.actors()) {
        if (!w.is_live(a)) continue;
        const Rot3 r = w.get_rot(a, "Rotation");
        std::snprintf(line, sizeof line, " %d,%d,%d physics %d", r.pitch, r.yaw, r.roll, int(w.get_byte(a, "Physics")));
        const std::string turn = line;
        out.push_back(a->path() + vec(a, "Location") + vec(a, "Velocity") + turn +
                      (a->state && a->state->node ? " state " + a->state->node->path() : ""));
    }
    for (auto* e : w.kismet()->events())
        if (e && e->props)
            out.push_back(e->path() + " count " + std::to_string(
                apt::property(e, "TriggerCount").as<int32_t>(PropKind::Int)));
    std::sort(out.begin(), out.end());
    return out;
}

size_t differences(const std::vector<std::string>& a, const std::vector<std::string>& b, int show) {
    std::vector<std::string> only;
    std::set_symmetric_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(only));
    for (size_t i = 0; i < only.size() && int(i) < show; ++i) std::printf("    differs: %s\n", only[i].c_str());
    return only.size();
}

// The four places of Flight where script waits for the levels ahead:
// SeqAct_TdBlockWhileLoading in Escape_p, each behind one trigger.
struct BlockPlace {
    const char* what;
    const char* action;
    const char* event;
    const char* from;  // the checkpoint before it
    int next;          // the zone that should have arrived there
};
const BlockPlace kBlockPlaces[] = {
    {"drop before Chase", "SeqAct_TdBlockWhileLoading_2", "SeqEvent_TdTouch_2", "Office_AfterCS", 4},
    {"corridor before the second lift", "SeqAct_TdBlockWhileLoading_4", "SeqEvent_TdTouch_4", "Chase", 6},
    {"top of the second lift", "SeqAct_TdBlockWhileLoading_0", "SeqEvent_TdTouch_7", "Chase_SolarPanels", 7},
    {"entrance of Plaza", "SeqAct_TdBlockWhileLoading_1", "SeqEvent_TdTouch_3", "Avenue", 8},
};

// Put the player on the trigger while the levels of the next zone arrive.
struct BlockedPlayer {
    FlightLift lift;
    World& w = lift.w;
    Streaming& stream = *lift.session.story().streaming;
    std::vector<std::string> asked;
    int locks = 0;  // of the buttons, before the trigger

    BlockedPlayer(Sp01VitaSession& session, const BlockPlace& place, int before) : lift{session} {
        stream.set_slice_units(512);
        lift.ticks(30);
        const auto& zone = campaign::chapter_for_id("SP01b")->zones.at(place.next);
        for (const auto& level : zone)
            if (stream.has_level(level) && !stream.state().wants_loaded(level)) {
                CHECK(stream.request(level, true));
                asked.push_back(level);
            }
        CHECK(!asked.empty());
        lift.ticks(before);
        const std::string root = "Escape_p.TheWorld.PersistentLevel.Main_Sequence.";
        Object* trigger = nullptr;
        for (auto* e : w.kismet()->events())
            if (e && e->path() == root + place.event) trigger = w.get_object(e, "Originator");
        CHECK(trigger != nullptr);
        const Vec3 at = w.get_vec(trigger, "Location");
        lift.put({at.x, at.y, at.z}, 16384);
        locks = buttons_locked();
        w.kismet()->notify_touch(trigger, lift.pawn(), true);
    }
    int buttons_locked() const { return w.get_byte(lift.pc, "bIgnoreButtonInput"); }
    size_t missing() const {
        return size_t(std::count_if(asked.begin(), asked.end(), [&](const auto& l) { return !stream.level_visible(l); }));
    }
};

}  // namespace

// The player reaches the next zone before its levels. The PC blocks there
// (0x00ecde90): no game time passes until they are all in. We must give the
// same, but in slices, and give the controls back.
TEST(me_flight_block_while_loading_holds_the_world_in_slices) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        amrtest::skip("set ME_SP01_DATA and ME_FLIGHT_STAGE");
        return;
    }
    for (const auto& place : kBlockPlaces) {
        Sp01VitaSession session;
        flight_at(session, data, stage, place.from);
        BlockedPlayer p(session, place, 5);
        const size_t before = p.missing();
        CHECK(before > 0);
        p.lift.ticks(1);  // the trigger fires in this tick
        const int frame = p.w.frame();
        const double time = p.w.time();
        const Vec3 at = p.w.get_vec(p.lift.pawn(), "Location");
        CHECK(p.missing());
        CHECK_EQ(p.buttons_locked(), p.locks + 1);
        int held = 0;
        size_t worst = 0, last = p.missing();
        CHECK(audio_instance() && audio_instance()->ready());
        const auto heard = [] {
            audio_instance()->flush_output();
            return audio_instance()->stats().voice_frames;
        };
        const auto sound = heard();
        CHECK(sound > 0u);
        while (p.missing() && held < 3000) {
            p.lift.ticks(1, 0, true);
            ++held;
            const size_t now = p.missing();
            worst = std::max(worst, last - now);
            last = now;
            CHECK_EQ(p.w.frame(), frame);
            CHECK_EQ(p.w.time(), time);
            const Vec3 still = p.w.get_vec(p.lift.pawn(), "Location");
            CHECK(still.x == at.x && still.y == at.y && still.z == at.z);
        }
        std::printf("    %s: %zu levels missing, world held for %d ticks, most levels in one tick %zu\n",
                    place.what, before, held, worst);
        CHECK_EQ(p.missing(), 0u);
        CHECK_EQ(worst, 1u);
        // The sounds of the place play on, at least one of them in each held tick.
        CHECK(heard() - sound >= uint64_t(held - 1) * 48000 / 60);
        p.lift.ticks(1);
        CHECK_EQ(p.w.frame(), frame + 1);
        CHECK_EQ(p.buttons_locked(), p.locks);
        p.lift.ticks(60);
        CHECK_EQ(p.w.frame(), frame + 61);
        check_no_script_gap(p.w);
    }
}

namespace {

// The same place, once with the levels in slices and once with the whole
// flush between two world ticks, as the PC does it. Script and the player
// must not see a difference, then or later.
void block_equals_one_flush(const BlockPlace& place) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        amrtest::skip("set ME_SP01_DATA and ME_FLIGHT_STAGE");
        return;
    }
    const auto run = [&](bool slices) {
        core_natives_seed(20081111);
        Sp01VitaSession session;
        flight_at(session, data, stage, place.from);
        BlockedPlayer p(session, place, 5);
        p.lift.ticks(1);
        CHECK(p.missing());
        if (!slices) {
            p.stream.flush_checkpoint();
            CHECK_EQ(p.missing(), 0u);
        }
        std::vector<std::vector<std::string>> out;
        int seen = p.w.frame();
        for (int i = 0; i < 3000 && out.size() < 150; ++i) {
            p.lift.ticks(1, 0, out.size() > 20);
            if (p.w.frame() == seen) continue;
            seen = p.w.frame();
            out.push_back(world_lines(p.w));
        }
        CHECK_EQ(out.size(), 150u);
        return out;
    };
    const auto sliced = run(true), whole = run(false);
    size_t different = 0, first = 0, lines = 0;
    for (size_t i = 0; i < sliced.size(); ++i) {
        lines += whole[i].size();
        const auto n = differences(sliced[i], whole[i], different ? 0 : 8);
        if (n && !different) first = i + 1;
        different += n;
    }
    std::printf("    %s: %zu ticks, %zu lines compared, %zu differ, first at tick %zu\n", place.what, sliced.size(),
                lines, different, first);
    CHECK_EQ(different, 0u);
}

}  // namespace

TEST(me_restart_from_the_menu_in_a_slide_stands_up) { restart_low(true, false, false); }
TEST(me_restart_from_the_menu_while_crouched_stands_up) { restart_low(false, false, false); }
TEST(me_restart_with_the_crouch_button_still_held) { restart_low(true, false, true); }
TEST(me_death_in_a_slide_stands_up) { restart_low(true, true, false); }
TEST(me_death_with_the_crouch_button_still_held) { restart_low(true, true, true); }

TEST(me_flight_block_equals_one_flush_before_chase) { block_equals_one_flush(kBlockPlaces[0]); }
TEST(me_flight_block_equals_one_flush_before_the_lift) { block_equals_one_flush(kBlockPlaces[1]); }
TEST(me_flight_block_equals_one_flush_above_the_lift) { block_equals_one_flush(kBlockPlaces[2]); }
TEST(me_flight_block_equals_one_flush_at_plaza) { block_equals_one_flush(kBlockPlaces[3]); }


// The tick that takes a prepared level over leaves its paths to the next ones,
// and they are all in soon after.
TEST(me_flight_arriving_level_enters_its_paths_later) {
    at_flight_lift([](FlightLift& lift) {
        auto& stream = *lift.session.story().streaming;
        auto& lk = lift.w.linker();
        stream.set_slice_units(512);
        std::vector<std::string> asked;
        for (const auto& l : stream.state().levels())
            if (!l.loaded && l.package.rfind("Escape_St1", 0) == 0) asked.push_back(l.package);
        CHECK(asked.size() > 3);
        for (const auto& name : asked) CHECK(stream.request(name, true));
        const auto there = [&](const auto& name) { return stream.level_loaded(name); };
        size_t most = 0;
        for (int i = 0; i < 6000 && !std::all_of(asked.begin(), asked.end(), there); ++i) {
            lift.ticks(1);
            const auto left = lk.unsettled_paths();
            if (left > most) {
                most = left;
                // A level is found by its path at once.
                for (const auto& name : asked)
                    if (there(name)) CHECK(lk.find(name + ".TheWorld.PersistentLevel", "Level") != nullptr);
            }
        }
        CHECK(std::all_of(asked.begin(), asked.end(), there));
        lift.ticks(60);
        std::printf("    %zu levels, at most %zu paths left for later ticks\n", asked.size(), most);
        CHECK(most > 1000);
        CHECK_EQ(lk.unsettled_paths(), size_t(0));
    });
}

// The same on a console whose frames have 5 ms left and that needs 10 us for a
// path: no level finds paths of the one before it. The next one comes 44 ticks later.
TEST(me_flight_paths_are_in_before_the_next_level) {
    at_flight_lift([](FlightLift& lift) {
        auto& stream = *lift.session.story().streaming;
        stream.set_slice_units(8192);  // as the game
        auto model = std::make_shared<StreamModel>();
        model->record_us["settle"] = 10;
        for (const auto& l : stream.state().levels()) model->reader[l.package] = {1, 1};
        std::vector<std::string> asked;
        for (const auto& l : stream.state().levels())
            if (!l.loaded && l.package.rfind("Escape_St1", 0) == 0) asked.push_back(l.package);
        CHECK(asked.size() > 3);
        for (const auto& name : asked) CHECK(stream.request(name, true));
        const auto there = [&](const auto& name) { return stream.level_loaded(name); };
        size_t most = 0;
        double longest = 0;
        for (int i = 0; i < 6000 && !std::all_of(asked.begin(), asked.end(), there); ++i) {
            stream.simulate(model);
            const double before = model->now_us;
            stream.set_tick_end(uint64_t(before + 5000));
            lift.ticks(1);
            most = std::max(most, lift.w.linker().unsettled_paths());
            longest = std::max(longest, model->now_us - before);
        }
        CHECK(std::all_of(asked.begin(), asked.end(), there));
        std::printf("    %zu levels, %zu paths after the largest, at most %zu late, longest tick %.1f ms\n",
                    asked.size(), most, stream.most_late_paths(), longest / 1000);
        CHECK(most > 10000);
        CHECK_EQ(stream.most_late_paths(), size_t(0));
        CHECK(longest < 6000);
    });
}

// A death while the next zone arrives. The reload of the script levels must
// not finish that arrival in one tick.
TEST(me_flight_death_keeps_an_exchange_in_slices) {
    at_flight_lift([](FlightLift& lift) {
        auto& stream = *lift.session.story().streaming;
        stream.set_slice_units(512);
        std::vector<std::string> asked, reloaded;
        for (const auto& l : stream.state().levels())
            if (!l.loaded && l.package.rfind("Escape_St1", 0) == 0) asked.push_back(l.package);
        CHECK(asked.size() > 3);
        for (const auto& name : asked) CHECK(stream.request(name, true));
        lift.ticks(5);
        CHECK(!stream.arrivals_idle());
        const auto count = [&] {
            return size_t(std::count_if(asked.begin(), asked.end(), [&](const auto& n) { return stream.level_loaded(n); }));
        };
        const auto script_object = [&] {
            return lift.named("Escape_R1-St1_Spt.TheWorld.PersistentLevel.InterpActor_2")->id;
        };
        const auto old = script_object();
        auto* victim = lift.pawn();
        CHECK(lift.w.event(victim, "Suicide"));
        size_t worst = 0, last = count();
        int back = -1;
        for (int i = 0; i < 200; ++i) {
            lift.ticks(1);
            const auto now = count();
            worst = std::max(worst, now - last);
            last = now;
            if (back < 0 && lift.pawn() && lift.pawn() != victim && lift.w.is_live(lift.pawn())) back = i;
        }
        std::printf("    asked %zu, arrived %zu, most in one tick %zu, new pawn at tick %d\n", asked.size(), last, worst, back);
        CHECK(worst <= 1);
        CHECK(back >= 0);
        CHECK(script_object() != old);  // the script levels were loaded again
        for (int i = 0; i < 6000 && count() < asked.size(); ++i) lift.ticks(1);
        CHECK_EQ(count(), asked.size());
    });
}

// The PC respawns with every wanted level in place. We only wait for the
// levels of the checkpoint: the player must have the floor to stand on.
TEST(me_flight_respawn_waits_for_the_levels_of_its_checkpoint) {
    at_flight_lift([](FlightLift& lift) {
        auto& stream = *lift.session.story().streaming;
        stream.set_slice_units(512);
        const std::vector<std::string> floor{"Escape_R1", "Escape_R1_Art"};
        for (const auto& name : floor) CHECK(stream.release_request(name));
        for (int i = 0; i < 200 && (stream.level_loaded(floor[0]) || stream.level_loaded(floor[1])); ++i) {
            lift.w.set_vec(lift.pawn(), "Velocity", {});
            lift.ticks(1);
        }
        for (const auto& name : floor) CHECK(!stream.level_loaded(name));
        // Far enough in the death that the levels cannot arrive before its end.
        auto* victim = lift.pawn();
        CHECK(lift.w.event(victim, "Suicide"));
        lift.ticks(60);
        for (const auto& name : floor) CHECK(stream.request(name, true));
        size_t worst = 0, last = 0;
        int back = -1;
        for (int i = 0; i < 3000 && back < 0; ++i) {
            lift.ticks(1);
            size_t now = 0;
            for (const auto& name : floor) now += stream.level_loaded(name);
            worst = std::max(worst, now - std::min(now, last));
            last = now;
            if (lift.pawn() && lift.pawn() != victim && lift.w.is_live(lift.pawn())) back = i;
        }
        std::printf("    new pawn after %d ticks, floor %zu of %zu, most in one tick %zu\n", back, last, floor.size(), worst);
        CHECK(back >= 0);
        for (const auto& name : floor) CHECK(stream.level_visible(name));
        CHECK(worst <= 1);
        const float z = lift.w.get_vec(lift.pawn(), "Location").z;
        lift.ticks(90);
        CHECK_NEAR(lift.w.get_vec(lift.pawn(), "Location").z, z, 60.f);
    });
}

// Script asked a level to leave and the player restarts before it is hidden.
// It must still leave: on the PC the restart comes after its hide.
TEST(me_flight_restart_does_not_bring_back_a_departing_script_level) {
    for (const bool death : {false, true}) at_flight_lift([&](FlightLift& lift) {
        auto& story = lift.session.story();
        auto& stream = *story.streaming;
        stream.set_slice_units(512);
        std::vector<std::string> out;
        for (const auto& l : stream.state().levels())
            if (l.visible && l.kismet_load && !l.volume_load && l.package.rfind("Escape_R1_", 0) == 0) out.push_back(l.package);
        const auto script = [](const std::string& name) {
            return name.find("_Spt") != name.npos || name.find("_LW") != name.npos;
        };
        CHECK(std::count_if(out.begin(), out.end(), script) == 2);
        if (death) {
            CHECK(lift.w.event(lift.pawn(), "Suicide"));
            lift.ticks(80);  // the respawn comes about ten ticks later
        }
        for (const auto& name : out) CHECK(stream.release_request(name));
        lift.ticks(1);
        CHECK(std::any_of(out.begin(), out.end(), [&](const auto& n) { return script(n) && stream.level_visible(n); }));
        if (!death) CHECK(story.reload_last_checkpoint());
        lift.ticks(200);
        for (const auto& name : out) {
            std::printf("    %s, %s: loaded %d, wanted %d\n", death ? "death" : "pause menu", name.c_str(),
                        int(stream.level_loaded(name)), int(stream.state().wants_loaded(name)));
            CHECK(!stream.level_loaded(name) && !stream.state().wants_loaded(name));
        }
        CHECK(stream.level_visible("Escape_R1-St1_Spt"));  // still wanted, loaded again
    });
}

// The next zone is read ahead, before script asks for it. A death or a restart
// drops that private work and starts it again. The levels that script released
// at the same moment still leave.
void interrupt_preparation(bool death, bool ready) {
    for (const bool code : {false, true}) at_flight_lift([&](FlightLift& lift) {
        auto& story = lift.session.story();
        auto& stream = *story.streaming;
        stream.set_slice_units(512);
        std::map<std::string, std::string> files;
        for (const auto& zone : std::filesystem::directory_iterator(std::getenv("ME_FLIGHT_STAGE")))
            if (std::filesystem::is_directory(zone.path() / "plain"))
                for (const auto& file : std::filesystem::directory_iterator(zone.path() / "plain"))
                    if (file.path().extension() == ".upk") files.emplace(file.path().stem().string(), file.path().string());
        stream.set_package_files(files);
        const std::string trigger = "Escape_R1-St1_Spt", target = code ? "Escape_St1_Spt" : "Escape_St1_Art";
        const std::vector<std::string> leaving{"Escape_R1_Spt", "Escape_R1_LW"};
        const auto wait = [&](auto done) {
            for (int i = 0; i < 4000 && !done(); ++i) {
                // A policeman who kills the player starts the preparation again.
                lift.w.set_bool(lift.pc, "bGodMode", true);
                lift.ticks(1);
            }
            CHECK(done());
        };
        const auto absent = [&] {
            CHECK(!stream.level_loaded(target) && !stream.state().find(target)->pending);
            CHECK(!stream.state().wants_loaded(target) && !story.scene.collision.level(target));
        };
        CHECK(!stream.level_loaded(target) && stream.level_visible(trigger));
        CHECK(stream.prepare_after(trigger, target, code));
        wait([&] { return ready ? stream.prepared() : stream.preparing(); });
        if (!ready) lift.ticks(20);
        auto* victim = lift.pawn();
        if (death) {
            CHECK(lift.w.event(victim, "Suicide"));
            lift.ticks(80);  // the respawn comes about ten ticks later
        }
        CHECK(stream.preparing());
        CHECK_EQ(stream.prepared(), ready);
        for (const auto& name : leaving) {
            CHECK(stream.level_visible(name));
            CHECK(stream.release_request(name));
        }
        lift.ticks(1);
        if (!death) CHECK(story.reload_last_checkpoint());
        CHECK(stream.arrivals_idle());
        absent();
        lift.ticks(200);
        CHECK(lift.pawn() && lift.pawn() != victim && lift.w.is_live(lift.pawn()));
        for (const auto& name : leaving) CHECK(!stream.level_loaded(name) && !stream.state().wants_loaded(name));
        absent();
        // The restart drops a preparation and starts it again. The levels that
        // leave do not touch it, finished or not.
        wait([&] { return stream.prepared(); });
        size_t begun = 0, dropped = 0;
        for (const auto& line : stream.activation_report()) {
            begun += line.find("stream ahead ") == 0 && line.find(" begin") != std::string::npos;
            dropped += line.find("stream ahead ") == 0 && line.find(" discard=") != std::string::npos;
        }
        CHECK_EQ(begun, 2u);
        CHECK_EQ(dropped, 1u);
        absent();
        CHECK(stream.request(target, true));
        wait([&] { return stream.level_visible(target); });
        CHECK(!stream.preparing() && !stream.aborted() && !stream.stats().failed);
        CHECK(code || story.scene.collision.level(target) != nullptr);
        for (const auto& p : lift.w.linker().packages())
            if (p->name() == target) CHECK_EQ(p->late_bodies(), 0u);  // keep_bodies foresaw all that the arrival reads
    });
}
// A hint stays in the list to the end of the chapter, and its trigger can stay as long. A level that only the checkpoints
// behind the player have is not prepared again, neither after a start further on nor after a death.
TEST(me_flight_a_level_behind_the_player_is_not_prepared_again) {
    at_flight_lift([&](FlightLift& lift) {
        auto& stream = *lift.session.story().streaming;
        stream.set_slice_units(512);
        std::map<std::string, std::string> files;
        for (const auto& zone : std::filesystem::directory_iterator(std::getenv("ME_FLIGHT_STAGE")))
            if (std::filesystem::is_directory(zone.path() / "plain"))
                for (const auto& file : std::filesystem::directory_iterator(zone.path() / "plain"))
                    if (file.path().extension() == ".upk") files.emplace(file.path().stem().string(), file.path().string());
        stream.set_package_files(files);
        CHECK(!stream.level_loaded("Escape_Off_Art") && !stream.level_loaded("Escape_St1_Art"));
        CHECK(stream.prepare_after("Escape_R1-St1_Spt", "Escape_Off_Art"));
        CHECK(stream.prepare_after("Escape_R1-St1_Spt", "Escape_St1_Art"));
        const auto play = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) {
                lift.w.set_bool(lift.pc, "bGodMode", true);
                lift.ticks(1);
            }
        };
        const auto begun = [&](const char* level) {
            const auto lines = stream.activation_report();
            return std::count_if(lines.begin(), lines.end(), [&](const auto& line) {
                return line.find("stream ahead ") == 0 && line.find(std::string(level) + " begin") != line.npos;
            });
        };
        play(400);
        CHECK_EQ(begun("Escape_Off_Art"), 0);
        CHECK_EQ(begun("Escape_St1_Art"), 1);
        CHECK(lift.w.event(lift.pawn(), "Suicide"));
        lift.ticks(100);
        play(400);
        CHECK_EQ(begun("Escape_Off_Art"), 0);
        CHECK_EQ(begun("Escape_St1_Art"), 2);
    });
}
// reads_after_show: the package of a level ahead is not read in the tick that shows its trigger, nor in the next.
TEST(me_flight_package_ahead_can_wait_after_a_show) {
    struct Restore { bool was = reads_after_show; ~Restore() { reads_after_show = was; } } restore;
    for (const bool wait : {false, true}) at_flight_lift([&](FlightLift& lift) {
        reads_after_show = wait;
        auto& stream = *lift.session.story().streaming;
        stream.set_slice_units(512);
        std::map<std::string, std::string> files;
        for (const auto& zone : std::filesystem::directory_iterator(std::getenv("ME_FLIGHT_STAGE")))
            if (std::filesystem::is_directory(zone.path() / "plain"))
                for (const auto& file : std::filesystem::directory_iterator(zone.path() / "plain"))
                    if (file.path().extension() == ".upk") files.emplace(file.path().stem().string(), file.path().string());
        stream.set_package_files(files);
        CHECK(stream.prepare_after("Escape_R1-St1_Spt", "Escape_St1_Spt"));
        int ticks = 0;
        while (!stream.preparing() && ticks < 50) { lift.ticks(1); ++ticks; }
        CHECK_EQ(ticks, wait ? 1 + kReadsAfterShow : 1);
        for (int i = 0; i < 4000 && !stream.prepared(); ++i) {
            lift.w.set_bool(lift.pc, "bGodMode", true);  // a policeman who kills the player starts it again
            lift.ticks(1);
        }
        CHECK(stream.prepared());
        size_t marks = 0;
        for (const auto& line : stream.activation_report())
            marks += line.find("stream reader ") == 0 && line.find(" bodies thread=amr_package begin_us=") != std::string::npos;
        CHECK_EQ(marks, 1u);
    });
}
TEST(me_flight_death_before_the_preparation_is_ready) { interrupt_preparation(true, false); }
TEST(me_flight_death_after_the_preparation_is_ready) { interrupt_preparation(true, true); }
TEST(me_flight_restart_before_the_preparation_is_ready) { interrupt_preparation(false, false); }
TEST(me_flight_restart_after_the_preparation_is_ready) { interrupt_preparation(false, true); }

// PC recording 2026-12-22_202832_Start, tick 15243.
TEST(me_flight_jump_clears_the_wall_trim) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SoftLanding");
    for (int i = 0; i < 60; ++i) idle_tick(session, i);
    LedgeStage player{session};
    auto& w = player.w;
    auto* pawn = player.pawn;
    // Run onto the wall so the script sets its own contact and jump state.
    player.put({7473.96924f, 34388.918f, 3389.1499f}, 14681);
    w.set_vec(pawn, "Velocity", {60.11718f, 717.4218f, 0.f});
    w.set_rot(player.pc, "Rotation", {0, 79711, 0});
    CHECK(w.event(pawn, "UpdateVelocityVariables"));
    player.tick(7, MeL1, 128, 1);
    player.tick(2, 0, 128, 1);
    CHECK_EQ(player.state(), 5);

    // Supply the recorded contact at tick 15242 and press jump at 15243.
    w.set_vec(pawn, "Location", {7489.9751f, 34617.8086f, 3518.6814f});
    w.set_vec(pawn, "Velocity", {0.f, 721.3667f, 247.72667f});
    w.set_rot(pawn, "Rotation", {0, 15838, 0});
    w.set_rot(player.pc, "Rotation", {0, 153074, 0});
    PadSample pad{};
    pad.dt = .0161294006f;
    pad.buttons = MeL1;
    pad.ly = 1;
    CHECK(session.tick_pad(pad));
    CHECK_EQ(player.state(), 12);
    const auto at = player.place(), v = w.get_vec(pawn, "Velocity");
    std::printf("    wall jump %.3f %.3f %.3f velocity %.3f %.3f %.3f\n", at.x, at.y, at.z, v.x, v.y, v.z);
    CHECK_NEAR(at.x, 7484.731f, .1f);
    CHECK_NEAR(at.y, 34624.074f, .1f);
    CHECK_NEAR(at.z, 3528.907f, .1f);
    CHECK_NEAR(v.z, 621.063f, .1f);
}

// PC recording 2026-12-22_202832_Start, tick 8777. The support probe missed
// the edge. Landed searches again with 110% of the tucked cylinder.
TEST(me_flight_roof_edge_landing) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    for (int i = 0; i < 60; ++i) idle_tick(session, i);
    LedgeStage player{session};
    Vec3 spot{4118.486f, 1533.054f, 13213.748f};
    player.put(spot, -17651);
    CHECK(actor_find_spot(player.w, player.pawn, {33.f, 33.f, 67.1f}, spot));
    std::printf("    roof edge %.3f %.3f %.3f\n", spot.x, spot.y, spot.z);
    CHECK(std::fabs(spot.x - 4118.477f) < .2f);
    CHECK(std::fabs(spot.y - 1533.182f) < .2f);
    CHECK(std::fabs(spot.z - 13222.1f) < .2f);

    // Reproduce the fall from tick 8776 as well as the isolated placement.
    auto& w = player.w;
    auto* pawn = player.pawn;
    CHECK(w.event_parms(pawn, "SetMove", [](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = 61; // Coil
    }));
    player.put({4119.1704f, 1559.3862f, 13243.4346f}, -17651);
    w.set_byte(pawn, "Physics", 2);
    CHECK_NEAR(w.get_float(w.get_object(pawn, "CollisionComponent"), "CollisionHeight"), 61.f, .01f);
    w.set_vec(pawn, "Velocity", {-17.5446f, -666.0976f, -716.6563f});
    w.set_vec(pawn, "Acceleration", {-.5f, 52.f, 0.f});
    // GOG 0x00eff81d and 0x00eff853 use the same CRT stream as street spawning and damping.
    const auto before_recovery = core_natives_crt_state();
    tick_pawn(w, pawn, .0441585f);
    const auto after_x = 214013u * before_recovery + 2531011u;
    CHECK_EQ(core_natives_crt_state(), 214013u * after_x + 2531011u);
    const auto recovered = player.place();
    std::printf("    recovered %.3f %.3f %.3f\n", recovered.x, recovered.y, recovered.z);
    CHECK_NEAR(recovered.x, 4118.477f, .3f);
    CHECK_NEAR(recovered.y, 1533.182f, .3f);
    CHECK_NEAR(recovered.z, 13222.1f, .2f);
    // Recovery adds two random horizontal impulses. Start the next
    // physics tick with the recorded result, independent of the test RNG.
    w.set_vec(pawn, "Velocity", {17.07691f, -687.6697f, -751.9882f});
    CHECK(w.event(pawn, "UpdateVelocityVariables"));
    w.set_float(pawn, "GroundSpeed", 720.f);
    w.set_rot(player.pc, "Rotation", {0, -19278, 0});
    tick_pawn(w, pawn, .0441564f);
    std::printf("    landed %.3f %.3f %.3f m%d\n", player.place().x, player.place().y, player.place().z, player.state());
    CHECK_EQ(w.get_byte(pawn, "Physics"), 1);
    CHECK_EQ(player.state(), 1);
    CHECK_NEAR(w.get_float(w.get_object(pawn, "CollisionComponent"), "CollisionHeight"), 90.f, .01f);
    // The PC records the centre after expanding at 13242.756, then
    // maintains a walking gap of 2.15 above that height.
    CHECK_NEAR(w.get_float(pawn, "EnterFallingHeight"), 13242.756f, .05f);
    tick_pawn(w, pawn, .0441564f);
    std::printf("    walking %.3f %.3f %.3f\n", player.place().x, player.place().y, player.place().z);
    CHECK_EQ(w.get_byte(pawn, "Physics"), 1);
    CHECK_NEAR(player.place().z, 13244.9f, .3f);
}

// The roll of the PC moves her by her walk: she keeps her speed at its end and slides on for 24 units. At "Cops" that
// brings her into the volume that makes the four policemen perfect shots, 14 units past the end of the roll.
TEST(me_sp01_a_roll_keeps_its_speed_when_it_ends) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        std::puts("    SKIP: ME_SP01_DATA and ME_SP01_STAGE unset");
        return;
    }
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("Cops", why))
        throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
    PadSample idle;
    idle.dt = 1.f / 30;
    bool rolled = false, passed = false;
    float worst = 0.f;
    for (int i = 0; i < 90; ++i) {
        const Vec3 from = w.get_vec(pawn, "Location");
        const bool rolling = w.get_byte(pawn, "MovementState") == 91;
        CHECK(session.tick_pad(idle));
        const Vec3 at = w.get_vec(pawn, "Location"), v = w.get_vec(pawn, "Velocity");
        if (rolling && w.get_byte(pawn, "MovementState") == 91) {
            rolled = true;
            worst = std::max(worst, std::hypot(v.x - (at.x - from.x) * 30.f, v.y - (at.y - from.y) * 30.f));
        }
        if (passed || !rolled || std::fabs(at.x + 7930.416f) > .5f) continue;
        passed = true;  // the first tick of the slide, PC
        CHECK_NEAR(v.x, -180.923f, 1.f);
        CHECK_NEAR(v.y, -31.8896f, 1.f);
    }
    CHECK(rolled);
    CHECK(passed);
    CHECK_NEAR(worst, 0.f, .1f);
    const Vec3 end = w.get_vec(pawn, "Location");
    CHECK_NEAR(end.x, -7948.12f, .5f);  // PC
    CHECK_NEAR(end.y, -4530.47f, .5f);
    int men = 0, perfect = 0;
    for (auto* bot : w.actors()) {
        if (!bot || !w.is_live(bot) || !apt::is_a(bot, "TdAI_PatrolCop") || w.get_object(bot, "Enemy") != pawn) continue;
        ++men;
        perfect += w.get_object(bot, "AimBot") == w.get_object(bot, "PerfectAimBot");
    }
    std::printf("    Cops: she stops at %.1f %.1f, %d of %d policemen aim perfectly\n", double(end.x), double(end.y), perfect,
                men);
    CHECK_EQ(men, 4);
    CHECK_EQ(perfect, 4);
}

// A policeman strikes her from 75 units. PC, straight in front (pc-melee-blow.tsv, 30 Hz): 40 health, 20 ticks after his
// move becomes 17. When she steps aside during the blow, his turn of 360 degrees a second and his hit angle of 75
// degrees decide; that blow has no PC recording. DefaultAIMeleeAttacks.ini writes both after loading, so the case stays
// green with ME_TEST_SWITCH=structs_lose_inherited.
TEST(me_edge_a_policemans_blow_hits_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return amrtest::skip("set ME_SP01_DATA and ME_SP01_STAGE");
#ifdef AMR_TEST_SWITCHES
    if (const char* fault = std::getenv("ME_TEST_SWITCH")) CHECK(test_switch::set(fault));
#endif
    struct Blow { int after = -1, health = 0; };
    const auto strike = [&](float step_aside) {
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.root = data;
        options.stage = stage;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
            !session.resume_checkpoint("Cops", why)) throw std::runtime_error(why);
        FlightLift game{session};
        auto& w = game.w;
        game.ticks(90);
        Object* cop = nullptr;
        for (auto* o : w.actors()) {
            if (!o || !w.is_live(o) || o->cls->name != names().make("TdBotPawn_PatrolCop")) continue;
            if (!cop) cop = o;
            else w.event(o, "Suicide");
        }
        if (!cop) throw std::runtime_error("no policeman");
        // A policeman of a chase pushes her instead (move 84). The one of the recording strikes.
        w.set_bool(cop, "bChaseAI", false);
        const auto health = [&]() -> int32_t& {
            return *reinterpret_cast<int32_t*>(game.pawn()->props + apt::find_property(game.pawn()->cls, "Health")->offset);
        };
        health() = 100;
        const auto his = w.get_vec(cop, "Location");
        const int yaw = w.get_rot(cop, "Rotation").yaw;
        const auto beside = [&](float degrees) {
            const double way = (yaw / 32768. + degrees / 180.) * 3.14159265358979;
            game.put({float(his.x + 75 * std::cos(way)), float(his.y + 75 * std::sin(way)), his.z}, yaw + 32768 + int(degrees * 182.04f));
        };
        beside(0.f);
        int since = -1;
        for (int tick = 0; tick < 90; ++tick) {
            game.ticks(1);
            const bool strikes = w.get_byte(cop, "MovementState") == 17;
            if (since < 0) {
                if (strikes) {
                    since = 0, health() = 100;
                    auto* move = apt::property(cop, "Moves").element(17).object();
                    std::printf("    his blow:");
                    for (const char* f : {"HitAngle", "HitRange", "AttackSpeed", "RotationSpeed", "HitDetectionStartTime", "PredictionTime"})
                        std::printf(" %s %.2f", f, double(apt::property(move, "AttackProperties").field(f).as<float>(PropKind::Float)));
                    std::printf("\n");
                }
                continue;
            }
            ++since;
            if (health() < 100) return Blow{since, 100 - health()};
            if (!strikes) return Blow{};
            if (since == 10 && step_aside) beside(step_aside);
        }
        return Blow{};
    };
    const auto say = [](const char* what, Blow b) { std::printf("    %s: %d health after %d ticks\n", what, b.health, b.after); };
    const Blow front = strike(0.f), aside = strike(30.f);
    say("in front", front);
    say("she steps 30 degrees aside", aside);
    CHECK_EQ(front.health, 40);
    CHECK_EQ(front.after, 20);
    CHECK_EQ(aside.health, 40);
}

// What a living policeman takes from his gun when he aims: shots of a burst and pause after it, near, mid and far. Values
// of the running PC game (pc-live.tsv). DefaultWeapons.ini writes them after loading, so the case stays green with
// ME_TEST_SWITCH=structs_lose_inherited.
TEST(me_policemen_pause_between_bursts_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *edge = std::getenv("ME_SP01_STAGE"), *flight = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !edge || !flight) return amrtest::skip("set ME_SP01_DATA, ME_SP01_STAGE and ME_FLIGHT_STAGE");
#ifdef AMR_TEST_SWITCHES
    if (const char* fault = std::getenv("ME_TEST_SWITCH")) CHECK(test_switch::set(fault));
#endif
    struct Burst { int least, most; float shortest, longest; };
    const auto check = [](World& w, Object* bot, const char* gun, const Burst (&pc)[3]) {
        auto* weapon = w.get_object(bot, "MyWeapon");
        CHECK(weapon && names().str(weapon->cls->name) == gun);
        std::printf("    %s, %s:\n", bot->path().c_str(), weapon ? names().str(weapon->cls->name).c_str() : "no gun");
        const auto number = [&](const char* name) { return apt::property(bot, name).as<int32_t>(PropKind::Int); };
        bool seen[3]{};
        for (float distance = 200; distance < 12000; distance += 200) {
            w.set_byte(bot, "FiringMood", 1);
            w.event_parms(bot, "SetAIFiringState", [&](Function* fn, uint8_t* args) {
                for (Property* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm)) continue;
                    if (p->pk == PropKind::Byte) args[p->offset] = 0;
                    const float squared = distance * distance;
                    if (p->pk == PropKind::Float) std::memcpy(args + p->offset, &squared, 4);
                }
            });
            const int range = w.get_byte(bot, "FiringRange");
            if (range > 2 || seen[range]) continue;
            seen[range] = true;
            const Burst now{number("CurrentBurstMin"), number("CurrentBurstMax"), w.get_float(bot, "BurstDelayMin"), w.get_float(bot, "BurstDelayMax")};
            const auto& want = pc[range];
            std::printf("      %s: %d-%d shots, pause %.2f-%.2f s (PC %d-%d, %.2f-%.2f)\n", range == 0 ? "near" : range == 1 ? "mid" : "far", now.least,
                        now.most, double(now.shortest), double(now.longest), want.least, want.most, double(want.shortest), double(want.longest));
            CHECK_EQ(now.least, want.least);
            CHECK_EQ(now.most, want.most);
            CHECK_NEAR(now.shortest, want.shortest, 1e-4f);
            CHECK_NEAR(now.longest, want.longest, 1e-4f);
        }
        CHECK(seen[0] && seen[1] && seen[2]);
    };
    {
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.root = data;
        options.stage = edge;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
            !session.resume_checkpoint("Cops", why)) throw std::runtime_error(why);
        FlightLift game{session};
        game.ticks(60);
        Object* cop = nullptr;
        for (auto* o : game.w.actors())
            if (!cop && o && game.w.is_live(o) && o->cls->name == names().make("TdBotPawn_PatrolCop")) cop = o;
        if (!cop) throw std::runtime_error("no policeman");
        check(game.w, cop, "TdWeapon_Pistol_Colt1911", {{1, 1, .3f, .5f}, {1, 1, .5f, 1.f}, {1, 1, 1.f, 1.5f}});
    }
    Sp01VitaSession session;
    flight_at(session, data, flight, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") CHECK(w.kismet()->activate_input(o, 0));
    game.ticks(30);
    Object* scar = nullptr;
    for (auto* bot : game.policemen())
        if (auto* gun = w.get_object(bot, "MyWeapon"); !scar && gun && gun->cls->name == names().make("TdWeapon_AssaultRifle_FNSCARL")) scar = bot;
    if (!scar) throw std::runtime_error("no FNSCARL");
    check(w, scar, "TdWeapon_AssaultRifle_FNSCARL", {{6, 9, .3f, .8f}, {3, 6, .5f, 1.f}, {2, 4, 1.f, 2.f}});
}

// The PC opens the map again to resume a checkpoint, so its clock starts at zero. A reload after a death goes on in the
// same world. At "Cops" she falls 7.8 m at once: the game lets her roll without a button in the first 1.2 s of a world.
TEST(me_sp01_a_resumed_checkpoint_starts_the_clock_at_zero) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) {
        std::puts("    SKIP: ME_SP01_DATA and ME_SP01_STAGE unset");
        return;
    }
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    PadSample idle;
    idle.dt = 1.f / 30;
    const auto seconds = [&] { return w.get_float(w.world_info(), "TimeSeconds"); };
    CHECK_EQ(seconds(), 0.f);
    for (int i = 0; i < 9; ++i) CHECK(session.tick_pad(idle));
    CHECK_NEAR(seconds(), .3f, 1e-4f);

    if (!session.resume_checkpoint("Cops", why)) throw std::runtime_error(why);
    CHECK_EQ(seconds(), 0.f);
    CHECK_EQ(w.time(), 0.);
    auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
    const Vec3 from = w.get_vec(pawn, "Location");
    for (int i = 0; i < 75; ++i) CHECK(session.tick_pad(idle));
    const Vec3 to = w.get_vec(pawn, "Location");
    const float forward = std::hypot(to.x - from.x, to.y - from.y);
    const int health = apt::property(pawn, "Health").as<int>(PropKind::Int);
    std::printf("    Cops after 2.5 s: down %.0f, forward %.0f, health %d\n", double(from.z - to.z), double(forward),
                health);
    CHECK(from.z - to.z > 700.f);
    CHECK_EQ(health, 100);
    CHECK(forward > 250.f);  // PC 325

    const float before = seconds();
    CHECK(session.story().reload_last_checkpoint());
    CHECK_EQ(seconds(), before);
    CHECK(session.tick_pad(idle));
    CHECK(seconds() > before);
}

// The first policeman of the Plaza goes to cover, fires from it and leaves it when she comes. The numbers are those of the
// PC game with the same keys (recordings cover1 to cover3 of 24 Dec 2026): CoverLink_4, slot 0, taken from 1247 away; still
// there while she stays 1150 away; he leaves with her 620 away.
TEST(me_a_policeman_of_the_plaza_takes_cover_and_leaves_it) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Plaza");
    FlightLift game{session};
    auto& w = game.w;
    w.set_bool(game.pc, "bGodMode", true);
    int links = 0;
    for (auto* link = w.get_object(w.world_info(), "CoverList"); link; link = w.get_object(link, "NextCoverLink")) ++links;
    CHECK_EQ(links, 63);

    game.ticks(20);
    auto* gun = w.linker().find_class("TdSharedContent.TdWeapon_Pistol_Colt1911");
    CHECK(gun);
    w.event_parms(game.pawn(), "CreateInventory", [gun](Function* fn, uint8_t* parms) {
        if (auto* p = fn->find_prop(names().make("NewInvClass"))) std::memcpy(parms + p->offset, &gun, sizeof gun);
    });

    struct Row { int tick; std::string state, link; int slot; float away; };
    std::map<Object*, std::vector<Row>> seen;
    const auto watch = [&] {
        const auto her = w.get_vec(game.pawn(), "Location");
        for (auto* a : w.actors()) {
            if (!w.is_live(a) || !apt::is_a(a, "TdBotPawn")) continue;
            auto* bot = w.get_object(a, "Controller");
            auto* cover = bot ? w.get_object(bot, "CurrentCover") : nullptr;
            if (!cover) continue;
            auto* link = w.get_object(cover, "Link");
            auto* state = const_cast<Vm&>(w.vm()).state_of(bot).state;
            const auto at = w.get_vec(a, "Location");
            Row row{game.now, state ? names().str(state->name) : "", link ? names().str(link->name) : "",
                    apt::property(cover, "SlotIdx").as<int32_t>(PropKind::Int), std::hypot(at.x - her.x, at.y - her.y)};
            auto& rows = seen[a];
            if (!rows.empty() && rows.back().state == row.state && rows.back().link == row.link && rows.back().slot == row.slot) continue;
            std::printf("    %4d %s %-24s %s/%d at %.0f %.0f, %.0f away\n", row.tick, names().str(a->name).c_str(),
                        row.state.c_str(), row.link.c_str(), row.slot, double(at.x), double(at.y), double(row.away));
            rows.push_back(row);
        }
    };
    const auto play = [&](int count, bool forward) {
        for (int i = 0; i < count; ++i) {
            game.ticks(1, 0, forward);
            watch();
        }
    };
    play(30, false);
    play(270, true);
    const auto stopped = w.get_vec(game.pawn(), "Location");
    std::printf("    she stands at %.0f %.0f %.0f\n", double(stopped.x), double(stopped.y), double(stopped.z));
    play(100, false);

    // Who fires from a cover now?
    Object* cop = nullptr;
    for (auto& [a, rows] : seen)
        if (rows.back().state == "SubAction_FireFromCover") cop = a;
    CHECK(cop);
    if (!cop) return;
    CHECK(seen[cop].back().link == "CoverLink_4");
    CHECK_EQ(seen[cop].back().slot, 0);

    // She runs at him.
    const size_t before = seen[cop].size();
    const auto place = me_cover_slot_location(w, w.get_object(w.get_object(w.get_object(cop, "Controller"), "CurrentCover"), "Link"), 0);
    int bad = -1, left = -1;
    for (int i = 0; i < 110; ++i) {
        const auto to = w.get_vec(cop, "Location"), from = w.get_vec(game.pawn(), "Location");
        const Rot3 view{0, int(std::atan2(to.y - from.y, to.x - from.x)*32768.f/3.14159265f), 0};
        w.set_rot(game.pc, "Rotation", view);
        play(1, true);
        if (left >= 0) continue;
        if (seen[cop].size() > before) left = i;
        const auto her = w.get_vec(game.pawn(), "Location"), v = w.get_vec(game.pawn(), "Velocity");
        if (bad < 0 && std::hypot(place.x - her.x, place.y - her.y) < std::max(500.f, 1.5f*std::hypot(v.x, v.y))) bad = i;
    }
    CHECK(seen[cop].size() > before);
    const auto& after = seen[cop];
    // The place is good while she is farther than 1.5 s of her run (0x012d8a30). He asks every 0.3 s (ClaimCover of the script),
    // so where she is when he leaves depends on the moment he took it: 748 away at the first tick possible, 580 at the last,
    // 620 in the recording.
    std::printf("    the place is bad at tick %d of her run, he leaves at %d\n", bad, left);
    CHECK(bad >= 0 && left >= bad && left - bad <= 10);
    if (after.size() > before) CHECK(after[before].away > 500.f && after[before].away < 800.f);
    CHECK(after.back().state.find("Cover") == std::string::npos);

    std::printf("    searches %llu, slots %llu, notes %llu in %d ticks\n", (unsigned long long)me_cover_count.searches,
                (unsigned long long)me_cover_count.slots, (unsigned long long)me_cover_count.qualities, game.now);
    for (const auto& e : w.event_errors()) std::printf("    event-error %dx %s\n", e.second, e.first.c_str());
    for (const auto& m : w.vm().missing_natives()) std::printf("    missing-native %s\n", m.c_str());
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());

    // The Plaza leaves: so do its places.
    std::string why;
    if (!session.resume_checkpoint("Start", why)) throw std::runtime_error(why);
    CHECK(!w.get_object(w.world_info(), "CoverList"));
}

// Exercise the real TriggerVO -> native tick -> Speak chain with an isolated
// possessed pawn. Use the short non-radio emotes with no friend requirement.
TEST(me_flight_voice_queue_reaches_mixer) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    auto& w = session.story().scene.world;
    // No game time passes while the levels of the start arrive.
    for (int i = 0; i < 6000 && w.time() < 1; ++i) idle_tick(session, i);
    CHECK(w.time() >= 1);
    Object* manager = w.get_object(w.get_object(w.world_info(), "Game"), "VoiceOverManager");
    Object* speaker = w.get_object(w.local_player()->controller(), "Pawn");
    if (!speaker || !manager) throw std::runtime_error("missing voice manager or speaker");
    w.set_bool(manager, "bMuted", false);
    const auto queue = apt::property(manager, "ChatterQueue");
    const auto history = apt::property(manager, "DebugHistory");
    const auto submit = [&](uint8_t id) {
        CHECK(w.event_parms(manager, "TriggerVO", [&](Function* fn, uint8_t* args) {
            put_object(args + fn->find_prop(names().make("Bot"))->offset, speaker);
            args[fn->find_prop(names().make("VO"))->offset] = id;
            put_int(args + fn->find_prop(names().make("answer"))->offset, 33);  // VO_None
        }));
    };
    Voices voices(session);
    CHECK_EQ(queue.array().num, 0);
    CHECK_EQ(history.array().num, 0);
    // Same priority: the later one stands first in the queue and wins. The other waits
    // for the end of that line, longer than the 0.1 s it lives.
    submit(10);
    submit(11);
    CHECK_EQ(queue.array().num, 2);
    idle_tick(session, 0);
    CHECK_EQ(queue.array().num, 1);
    CHECK_EQ(history.array().num, 1);
    CHECK_EQ(w.get_byte(manager, "LastVo"), 11);
    CHECK(w.get_object(manager, "LastSpeaker") == speaker);
    CHECK(w.get_float(manager, "NextTriggerDelay") > 0);
    CHECK(voices.has("A_VO_AI_Success_"));
    for (int i = 1; i <= 4; ++i) idle_tick(session, i);
    CHECK_EQ(queue.array().num, 0);
    CHECK_EQ(history.array().num, 1);
    check_no_script_gap(w);
}

// Where her body ends a climb above the ledge of Office_AfterCS, a volume that stops only policemen overlaps her.
// The PC finds a floor under her there: normal (0, 0, 1). The volume's side would read as a steep slope and
// leave her first braking tick 0.4 of its friction.
TEST(me_flight_a_volume_for_policemen_is_no_base_for_faith) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    FlightLift game{session};
    auto& w = game.w;
    game.put({4097.3f, 2077.1365f, 13246.2383f}, 16384);
    game.ticks(4);
    game.put({4097.3f, 2077.1365f, 13246.2383f}, 16384);
    auto* pawn = game.pawn();
    actor_set_physics(w, pawn, 4);  // flying, as in the climb
    actor_set_physics(w, pawn, 1);  // walking
    const auto floor = w.get_vec(pawn, "Floor");
    auto* base = w.get_object(pawn, "Base");
    std::printf("    floor %.3f %.3f %.3f on %s\n", double(floor.x), double(floor.y), double(floor.z), base ? base->path().c_str() : "nothing");
    CHECK(floor.z > .99f);
    CHECK(!base || !base->is_a(w.linker().find_class("TdGame.TdAIPawnBlockingVolume")));
}

// The weapon class loads at startup, where its effects are names without a package. The levels bring the templates.
TEST(me_flight_weapon_effects_find_their_templates) {
    const char *data, *stage;
    if (!flight_data(data, stage)) return;
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(66);
    auto* gun = w.linker().find_class("TdSharedContent.TdWeapon_Machinegun_FNMinimi");
    CHECK(gun != nullptr);
    w.event_parms(game.pawn(), "CreateInventory", [gun](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && names().str(p->name) == "NewInvClass")
                std::memcpy(parms + p->offset, &gun, sizeof gun);
    });
    game.ticks(70);
    size_t shell_slots = 0, shells = 0, flash_slots = 0;
    uint64_t rays = w.particle_life()->collision_rays(), most = 0;
    for (int i = 0; i < 150; ++i) {
        w.set_float(game.pawn(), "Health", 100.f);
        game.ticks(1, MeSquare, false);
        auto* held = w.get_object(game.pawn(), "Weapon");
        auto* shell = w.get_object(w.get_object(held, "ShellEjectEmitter"), "ParticleSystemComponent");
        auto* flash = w.get_object(held, "MuzzleFlashPSC");
        shell_slots = std::max(shell_slots, w.particle_life()->instance_slots(shell));
        shells = std::max(shells, w.particle_life()->live_particles(shell));
        flash_slots = std::max(flash_slots, w.particle_life()->instance_slots(flash));
        const auto now = w.particle_life()->collision_rays();
        most = std::max(most, now - rays);
        rays = now;
    }
    // A shell lives 2 s: at this rate of fire about 17 of them are there at once, and each asks one ray in a tick.
    std::printf("shells: at most %zu alive and %llu rays in a tick, %llu landings heard\n", shells, (unsigned long long)most,
                (unsigned long long)w.particle_life()->collision_sounds());
    CHECK(most > 5 && most <= shells);
    CHECK(w.particle_life()->collision_sounds() > 5);
    CHECK_EQ(shell_slots, size_t(1));
    CHECK_EQ(flash_slots, size_t(16));
    CHECK(shells > 0);
}

// TdMOVE_Disarm.StartMiss plays SnatchFail with root motion: she steps forward with the grab at nothing.
TEST(me_flight_a_missed_disarm_carries_her_forward) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    FlightLift game{session};
    game.ticks(60);
    auto& w = game.w;
    auto* pawn = game.pawn();
    auto* move = apt::property(pawn, "Moves").element(18).object();
    CHECK(move != nullptr);
    if (!move) return;
    w.set_bool(move, "bForceMiss", true);
    w.event_parms(pawn, "SetMove", [](Function* fn, uint8_t* args) {
        for (Property* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && names().str(p->name) == "NewMove") args[p->offset] = 18;
    });
    const auto from = w.get_vec(pawn, "Location");
    const float yaw = w.get_rot(pawn, "Rotation").yaw * (3.14159265f / 32768.f);
    int missed = 0;
    float forward = 0, side = 0, up = 0;
    for (; missed < 90 && game.move() == 18; ++missed) {
        const auto at = w.get_vec(pawn, "Location");
        forward = (at.x - from.x) * std::cos(yaw) + (at.y - from.y) * std::sin(yaw);
        side = (at.y - from.y) * std::cos(yaw) - (at.x - from.x) * std::sin(yaw);
        up = at.z - from.z;
        if (missed % 5 == 0) std::printf("    tick %d: %.2f forward, %.2f right, %.2f up\n", missed, double(forward), double(side), double(up));
        game.ticks(1);
    }
    std::printf("    %d ticks: %.2f forward, %.2f right, %.2f up, then state %d\n", missed, double(forward), double(side), double(up), game.move());
    // The PC with the same call (recording of 24 Dec 2026, 30 Hz): 45.54 forward and nothing else, 23 ticks in the move.
    CHECK_NEAR(forward, 45.54f, .02f);
    CHECK_NEAR(side, 0.f, .02f);
    CHECK_NEAR(up, 0.f, .02f);
    CHECK(missed >= 22 && missed <= 24);
    CHECK_EQ(game.move(), 1);
}

// A blast that reaches a prop runs the script of the prop to its end. The prop has no body yet and stays.
TEST(me_flight_a_blast_reaches_a_prop) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    auto& w = session.story().scene.world;
    idle_tick(session, 0);
    std::vector<Object*> props;
    for (auto* a : w.actors())
        if (w.is_live(a) && apt::is_a(a, "KActor")) props.push_back(a);
    auto* type = w.linker().find_class("Engine.DamageType");
    CHECK(!props.empty() && type != nullptr);
    if (props.empty() || !type) return;
    const float was = w.get_float(type->cdo, "RadialDamageImpulse");
    w.set_float(type->cdo, "RadialDamageImpulse", 100);
    int asked = 0;
    for (auto* prop : props) {
        const Vec3 at = w.get_vec(prop, "Location");
        w.set_bool(prop, "bDamageAppliesImpulse", true);
        asked += w.event_parms(prop, "TakeRadiusDamage", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props) {
                const auto name = names().str(p->name);
                const float number = name == "BaseDamage" ? 50.f : name == "DamageRadius" ? 500.f : 1000.f;
                if (name == "BaseDamage" || name == "DamageRadius" || name == "Momentum") std::memcpy(args + p->offset, &number, 4);
                if (name == "DamageType") std::memcpy(args + p->offset, &type, sizeof type);
                if (name == "HurtOrigin") std::memcpy(args + p->offset, &at, sizeof at);
            }
        });
    }
    w.set_float(type->cdo, "RadialDamageImpulse", was);
    std::printf("    %zu props, %d ran the script\n", props.size(), asked);
    CHECK(asked == int(props.size()));
    check_no_script_gap(w);
}

// The two flashbangs of the story, recorded on the PC at 30 ticks a second: the place of each tick, in the air and after
// the bounce. The start is the place of the hand, computed back from the first two rows.
TEST(me_flight_a_grenade_flies_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    FlightLift game{session};
    auto& w = game.w;
    struct Row { int tick; Vec3 at; };
    struct Throw { Vec3 stand, hand, speed; float near_after_bounce; Row rows[6]; };
    const Throw throws[] = {
        {{2739, 1656, 13470}, {3953.2766f, 1208.9108f, 12856.9199f}, {-383.840735f, -76.9629615f, 0}, .02f, {{1, {3939.132f, 1206.150f, 12857.804f}}, {8, {3849.740f, 1179.052f, 12837.415f}}, {16, {3759.260f, 1154.709f, 12742.939f}}, {17, {3747.910f, 1153.121f, 12739.965f}}, {18, {3738.081f, 1150.815f, 12745.667f}}, {21, {3706.758f, 1142.888f, 12755.167f}}}},
        // The floor of the second one held the ball a little less than ours does.
        {{2386, 1508, 13500}, {3652.2546f, 2569.8648f, 13322.0654f}, {-57.2966f, -368.7088f, 0}, 1.f, {{1, {3648.992f, 2557.381f, 13322.949f}}, {8, {3635.673f, 2462.318f, 13302.560f}}, {16, {3631.916f, 2360.493f, 13208.083f}}, {17, {3630.964f, 2350.316f, 13201.862f}}, {18, {3630.221f, 2341.237f, 13205.498f}}, {21, {3627.986f, 2314.289f, 13211.234f}}}}};
    // The story opens these two doors before the throws.
    for (const char* door : {"InterpActor_6", "InterpActor_12"})
        w.set_bool(game.named(std::string("Escape_Off-R1_Spt.TheWorld.PersistentLevel.") + door), "bCollideActors", false);
    auto* kind = w.linker().find_class("TdGame.TdProj_FlashbangGrenade");
    CHECK(kind != nullptr);
    for (const auto& one : throws) {
        game.put(one.stand, 0);
        game.ticks(30);
        std::string why;
        const float speed = std::sqrt(one.speed.x * one.speed.x + one.speed.y * one.speed.y);
        auto* grenade = w.spawn(kind, nullptr, Name{}, one.hand, {16384, 16384, 0}, nullptr, &why, game.pawn());
        CHECK(grenade != nullptr);
        if (!grenade) { std::printf("    %s\n", why.c_str()); return; }
        w.set_float(grenade, "Speed", speed);
        w.set_float(grenade, "TimeToExplode", .75f);
        const Vec3 way{one.speed.x / speed, one.speed.y / speed, 0};
        CHECK(w.event_parms(grenade, "Init", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props) if (names().str(p->name) == "Direction") std::memcpy(args + p->offset, &way, sizeof way);
        }));
        w.vm().me_state->rigid_bodies.step(w, 1.f / 30);  // the scene of the tick that throws it
        int now = 1;
        for (const auto& row : one.rows) {
            for (; now < row.tick; ++now) game.ticks(1);
            const auto at = w.is_live(grenade) ? w.get_vec(grenade, "Location") : Vec3{};
            const float off = std::sqrt((at.x - row.at.x) * (at.x - row.at.x) + (at.y - row.at.y) * (at.y - row.at.y) + (at.z - row.at.z) * (at.z - row.at.z));
            std::printf("    tick %d: %.3f %.3f %.3f, %.3f off\n", now, double(at.x), double(at.y), double(at.z), double(off));
            CHECK(off < (now < 17 ? .02f : one.near_after_bounce));
        }
        int blast = now;
        for (; blast < 60 && w.is_live(grenade) && w.get_byte(grenade, "Physics") == 10; ++blast) game.ticks(1);
        std::printf("    it goes off in tick %d\n", blast - 1);
        // The timer runs 23 ticks, as on the PC. There the tick of the throw is the first of them, here it moves the scene alone.
        CHECK(blast == 24);
    }
}

// A flashbang hurts whom it can see. The PC finds its victims without a sight test (CollidingActors, 321), then the
// script asks the controller of each: CanSeeByPoints, else LineOfSightTo. Behind a wall both say no.
TEST(me_flight_a_flash_does_not_pass_a_wall) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office_AfterCS");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(30);
    auto* pawn = game.pawn();
        auto* kind = w.linker().find_class("TdGame.TdProj_FlashbangGrenade");
    const Vec3 her = w.get_vec(pawn, "Location");
    // Around her at the height of her eyes: the nearest place she sees, and one just behind a wall.
    const Vec3 eyes{her.x, her.y, her.z + w.get_float(pawn, "BaseEyeHeight")};
    std::optional<Vec3> open, hidden;
    float yaw_open = 0, yaw_hidden = 0;
    for (int k = 0; k < 32; ++k) {
        const float a = float(k) * 6.2831853f / 32;
        const Vec3 way{std::cos(a), std::sin(a), 0};
        SweepHit hit{};
        const bool wall = me_trace::world_ray(pawn, eyes, {eyes.x + 300 * way.x, eyes.y + 300 * way.y, eyes.z}, 0x2086, hit);
        const float far = wall ? std::hypot(hit.location.x - eyes.x, hit.location.y - eyes.y) : 1e9f;
        if (!wall && !open) { open = Vec3{eyes.x + 200 * way.x, eyes.y + 200 * way.y, eyes.z}; yaw_open = a; }
        if (wall && far < 200 && !hidden) { hidden = Vec3{eyes.x + (far + 80) * way.x, eyes.y + (far + 80) * way.y, eyes.z}; yaw_hidden = a; }
    }
    CHECK(open && hidden);
    if (!open || !hidden) return;
    const auto* last = w.prop_of(pawn, "LastDamageTaken");
    const auto taken = [&] {
        int number = 0;
        std::memcpy(&number, pawn->props + last->offset, 4);
        float real = 0;
        std::memcpy(&real, pawn->props + last->offset, 4);
        return last->pk == PropKind::Float ? real : float(number);
    };
    const auto stun = [&](Vec3 at, float yaw) {
        const Rot3 look{0, int(yaw * 10430.378f), 0};
        w.set_rot(game.pc, "Rotation", look);
        w.set_rot(pawn, "Rotation", look);
        std::memset(pawn->props + last->offset, 0, 4);
        std::string why;
        auto* grenade = w.spawn(kind, nullptr, Name{}, at, {}, nullptr, &why, pawn);
        CHECK(grenade != nullptr);
        if (!grenade) return -1.f;
        const float damage = 50, radius = 1000;
        auto* type = w.get_object(grenade, "MyDamageType");
        CHECK(w.event_parms(grenade, "HurtRadius", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props) {
                const auto name = names().str(p->name);
                if (name == "BaseDamage") std::memcpy(args + p->offset, &damage, 4);
                if (name == "InDamageRadius") std::memcpy(args + p->offset, &radius, 4);
                if (name == "DamageType") std::memcpy(args + p->offset, &type, sizeof type);
                if (name == "HurtOrigin") std::memcpy(args + p->offset, &at, sizeof at);
            }
        }));
        return taken();
    };
    const float seen = stun(*open, yaw_open), away = stun(*open, yaw_open + 3.14159f), walled = stun(*hidden, yaw_hidden);
    std::printf("    damage: %.2f in view, %.2f with her back to it, %.2f behind a wall\n", double(seen), double(away), double(walled));
    CHECK(seen > 0);
    CHECK(away > 0 && away < seen);
    CHECK(walled == 0);
    check_no_script_gap(w);
}

namespace {
// A move whose clip carries her: where it takes her, in the frame she starts it in.
struct Carried {
    FlightLift& game;
    Vec3 from{};
    float yaw = 0;
    float forward = 0, right = 0, up = 0;
    int ticks = 0;

    explicit Carried(FlightLift& g) : game(g) { start(); }
    void start() {
        from = game.w.get_vec(game.pawn(), "Location");
        std::printf("    from %.4f %.4f %.4f\n", double(from.x), double(from.y), double(from.z));
        yaw = game.w.get_rot(game.pawn(), "Rotation").yaw * (3.14159265f / 32768.f);
        ticks = 0;
    }
    void look(Object* pawn) {
        const auto at = game.w.get_vec(pawn, "Location");
        forward = (at.x - from.x) * std::cos(yaw) + (at.y - from.y) * std::sin(yaw);
        right = (at.y - from.y) * std::cos(yaw) - (at.x - from.x) * std::sin(yaw);
        up = at.z - from.z;
    }
    void print(const char* what, Object* pawn) const {
        auto& w = game.w;
        auto* mesh = w.get_object(pawn, "Mesh");
        const auto v = w.get_vec(mesh, "RootMotionVelocity");
        std::string clip;
        for (const char* key : {"CustomCannedNode1p", "CustomFullBodyNode1p", "CustomFullBodyDirNode1p"})
            if (auto* slot = w.get_object(pawn, key))
                if (auto* tree = animtree_runtime_for_object(w, slot)) clip += " " + names().str(tree->played_animation(slot));
        std::printf("    %s %3d: %7.2f forward %7.2f right %7.2f up, turned %6d, move %d, physics %d, root mode %d speed %.0f %.0f %.0f,%s\n", what,
                    ticks, double(forward), double(right), double(up),
                    int(int16_t(w.get_rot(pawn, "Rotation").yaw - int(yaw * 32768.f / 3.14159265f))), w.get_byte(pawn, "MovementState"),
                    w.get_byte(pawn, "Physics"), w.get_byte(mesh, "RootMotionMode"), double(v.x), double(v.y), double(v.z), clip.c_str());
    }
};
void set_move(World& w, Object* pawn, uint8_t move) {
    w.event_parms(pawn, "SetMove", [move](Function* fn, uint8_t* args) {
        for (Property* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && names().str(p->name) == "NewMove") args[p->offset] = move;
    });
}
}  // namespace

// TdMove_MeleeAirAbove.PlayCannedAnim: the kick on the head of a policeman below her takes her over him to the ground.
TEST(me_flight_the_kick_from_above_carries_her_down) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE"); return; }
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.root = data;
    opt.stage = stage;
    opt.language = "FRA";
    std::string why;
    SceneData zone;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("Rooftop_Action", why) ||
        !load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &zone, &why) ||
        !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(zone.bindings), why) || !session.load_characters(why))
        throw std::runtime_error(why);
    FlightLift game{session};
    game.ticks(20);
    auto& w = game.w;
    w.set_bool(game.pc, "bGodMode", true);
    for (auto* o : w.linker().objects())
        if (o && o->export_index + 1 == 8162 && o->package && o->package->name() == "Edge_Pt2_Spt")
            CHECK(w.kismet()->activate_input(o, 0));
    game.ticks(30);
    Object* cop = nullptr;
    for (const auto& pair : w.kismet()->spawned())
        if (w.is_live(pair.pawn) && apt::is_a(pair.pawn, "TdBotPawn"))
            if (const auto at = w.get_vec(pair.pawn, "Location"); std::hypot(at.x + 8947.f, at.y + 2016.f) < 60) cop = pair.pawn;
    // The policeman of the recording stands beside the stairs. She is right over him.
    if (cop) {
        w.set_vec(cop, "Location", {-8947.0166f, -2016.0844f, 7261.f});
        w.set_rot(cop, "Rotation", {0, 32407, 0});
    }
    CHECK(cop != nullptr);
    if (!cop) return;
    game.put({-8947.0166f, -2016.0844f, 7451.f}, -384);  // 190 over him
    auto* pawn = game.pawn();
    auto* move = apt::property(pawn, "Moves").element(82).object();
    CHECK(move != nullptr);
    if (!move) return;
    w.set_object(move, "TargetPawn", cop);
    set_move(w, pawn, 82);
    // The PC with the same calls over PatrolCop_4 of Rooftop_Action (recording of 24 Dec 2026, 30 Hz): where the clip has
    // taken her after each of its ticks, forward, right and up.
    const Vec3 pc[]{
        {-1.38f, -0.00f, 0.00f}, {-4.11f, -0.00f, 0.00f}, {-6.19f, -0.01f, 0.00f}, {-5.63f, 0.01f, -0.71f}, {-0.42f, 0.21f, -7.33f}, {9.64f, 0.58f, -20.16f},
        {22.86f, 1.06f, -37.03f}, {38.22f, 1.09f, -56.63f}, {54.78f, 1.13f, -77.73f}, {71.59f, 1.16f, -99.08f}, {87.69f, 1.19f, -119.46f}, {102.14f, 1.22f, -137.63f},
        {114.65f, 1.24f, -154.20f}, {125.54f, 1.26f, -169.38f}, {134.80f, 1.28f, -179.94f}, {142.33f, 1.29f, -180.15f}, {144.77f, 0.58f, -180.62f}, {143.32f, -0.43f, -180.63f},
        {142.62f, -0.82f, -180.63f}, {142.56f, -0.92f, -180.63f}, {142.54f, -0.94f, -180.63f}, {142.55f, -0.92f, -180.63f}, {142.59f, -0.87f, -180.63f}, {142.63f, -0.81f, -180.63f},
        {142.67f, -0.75f, -180.63f}, {142.70f, -0.72f, -180.63f}, {142.66f, -0.71f, -180.63f}, {142.53f, -0.71f, -180.63f}, {142.29f, -0.71f, -180.63f}, {141.97f, -0.71f, -180.63f},
        {141.57f, -0.71f, -180.63f}, {141.11f, -0.71f, -180.63f}, {140.62f, -0.71f, -180.63f}, {140.10f, -0.72f, -180.63f}, {139.57f, -0.72f, -180.63f}, {139.05f, -0.72f, -180.63f},
        {138.55f, -0.72f, -180.63f}, {138.10f, -0.72f, -180.63f}, {137.70f, -0.72f, -180.63f}, {137.37f, -0.72f, -180.63f}, {137.13f, -0.72f, -180.63f}, {136.99f, -0.72f, -180.63f},
        {136.98f, -0.72f, -180.63f}, {137.10f, -0.72f, -180.63f}, {137.37f, -0.72f, -180.63f}, {137.81f, -0.72f, -180.63f}, {138.44f, -0.72f, -180.63f}, {139.27f, -0.72f, -180.63f},
        {140.31f, -0.72f, -180.63f}, {141.59f, -0.71f, -180.63f}, {143.26f, -0.71f, -180.63f}, {145.88f, -0.71f, -180.63f}, {149.73f, -0.70f, -180.63f}, {154.58f, -0.69f, -180.63f},
        {160.23f, -0.68f, -180.63f}, {165.56f, -0.54f, -179.73f}, {165.71f, 0.44f, -179.73f}, {165.89f, 1.52f, -179.73f}, {166.11f, 2.68f, -179.73f}, {166.35f, 3.87f, -179.73f},
        {166.59f, 4.94f, -179.73f}, {166.59f, 4.94f, -179.73f}, {166.59f, 4.94f, -179.73f}, {166.59f, 4.94f, -179.73f}, {166.59f, 4.94f, -179.73f}, {166.59f, 4.94f, -179.73f}};
    // Her yaw in the same recording. The clip turns her while it carries her (0x00d23c5d), then she keeps the last one.
    const int pc_yaw[]{-365, -364, -364, -364, -364, -364, -364, -364, -364, -364, -364, -364, -364, -364, -364, -512, -722, -804, -823, -829, -825, -815, -802, -790, -783, -781};
    game.ticks(3);
    Carried way(game);
    int played = 0;
    for (; way.ticks < 120 && (way.ticks < 3 || game.move() == 82); ++way.ticks) {
        game.ticks(1);
        auto* slot = w.get_object(pawn, "CustomFullBodyNode1p");
        if (!played && animtree_runtime_for_object(w, slot)->played_animation(slot) != names().make("MarioMove")) continue;
        if (!played++) {  // the clip moves her from the next tick on
            way.from = w.get_vec(pawn, "Location");
            continue;
        }
        way.look(pawn);
        way.print("kick", pawn);
        if (played > 51) continue;  // the next policeman stops her
        const auto& at = pc[played - 2];
        CHECK_NEAR(way.forward, at.x, .2f);
        CHECK_NEAR(way.right, at.y, .2f);
        CHECK_NEAR(way.up, at.z, .2f);
        const int turned = pc_yaw[std::min(size_t(played - 2), std::size(pc_yaw) - 1)];
        CHECK_NEAR(int16_t(w.get_rot(pawn, "Rotation").yaw), turned, 1);
        CHECK_NEAR(int16_t(w.get_rot(w.get_object(pawn, "Controller"), "Rotation").yaw), turned, 1);
    }
    std::printf("    %d ticks with the clip\n", played);
    CHECK(played >= 64 && played <= 70);
}

// TdMove_AirBarge.PlayLanded: she runs out of the landing.
TEST(me_flight_the_landing_of_an_air_barge_carries_her) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    FlightLift game{session};
    game.ticks(60);
    auto& w = game.w;
    auto* pawn = game.pawn();
    game.put({17578.5059f, -7849.5947f, 12072.f}, 31844);  // the start of the recording
    set_move(w, pawn, 85);
    game.ticks(6);
    w.event(apt::property(pawn, "Moves").element(85).object(), "PlayLanded");
    // The PC with the same calls on the same floor (recording of 24 Dec 2026, 30 Hz): how far forward after each tick.
    const float pc[]{0.00f, 10.37f, 23.21f, 34.46f, 49.15f, 62.15f, 71.61f, 79.51f, 86.67f, 93.28f, 99.53f, 105.60f, 111.57f, 117.34f, 122.86f, 128.29f, 133.78f};
    Carried way(game);
    for (; way.ticks < 90 && (way.ticks < 3 || game.move() == 85); ++way.ticks) {
        game.ticks(1);
        way.look(pawn);
        way.print("land", pawn);
        if (way.ticks < int(std::size(pc))) CHECK_NEAR(way.forward, pc[way.ticks], .1f);
        CHECK_NEAR(way.right, 0.f, .1f);
    }
    CHECK_NEAR(way.forward, 133.78f, .1f);
    CHECK(way.ticks >= 16 && way.ticks <= 18);
}

namespace {
void death_carries_her(bool crouched) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    FlightLift game{session};
    game.ticks(60);
    ConsolePad pad{game};
    auto& w = game.w;
    auto* pawn = game.pawn();
    if (crouched) {
        pad.frames(20, me_key::r);
        CHECK_EQ(game.move(), 15);
    }
    Carried way(game);
    way.print("start", pawn);
    lethal_damage(w, pawn, "TdGame.TdDmgType_Bullet");
    // Where she is `tick` ticks after the first one in which she flies: the PC with the same call, on the same floor
    // (recordings of 24 Dec 2026, 30 Hz). All of it is to her right, the height does not change.
    const std::map<int, float> pc = crouched ? std::map<int, float>{{1, .84f}, {5, 3.65f}, {10, 6.78f}, {15, 10.90f}, {65, 88.88f}}
                                             : std::map<int, float>{{1, .60f}, {5, 2.76f}, {10, 5.47f}, {15, 9.10f}, {25, 18.69f},
                                                                    {35, 42.48f}, {45, 64.60f}, {55, 64.73f}, {65, 62.52f}};
    int flies = -1;
    for (; way.ticks < 200; ++way.ticks) {
        pad.frames(1, crouched ? uint32_t(me_key::r) : 0u);
        if (game.pawn() != pawn || !w.is_live(pawn)) break;
        way.look(pawn);
        way.print("death", pawn);
        if (flies < 0 && w.get_byte(pawn, "Physics") == 4) flies = way.ticks;
        if (const auto at = pc.find(way.ticks - flies); flies >= 0 && at != pc.end()) CHECK_NEAR(way.right, at->second, .1f);
    }
    std::printf("    she flies from tick %d, a new pawn at tick %d\n", flies, way.ticks);
    CHECK_NEAR(way.forward, 0.f, .1f);
    CHECK_NEAR(way.right, crouched ? 88.88f : 62.52f, .1f);
    CHECK_NEAR(way.up, 0.f, .1f);
    CHECK(flies >= 14 && flies <= 16);
    CHECK_EQ(way.ticks, 91);
}
}  // namespace
// TdPlayerPawn.PlayDeathAnim: `die` and `diecrouch` move her as she falls.
TEST(me_flight_a_death_on_her_feet_carries_her) { death_carries_her(false); }
TEST(me_flight_a_death_crouched_carries_her) { death_carries_her(true); }

// The clip of a death goes 65 to her right. Something solid there stops her: here the loose door of the office.
TEST(me_flight_a_death_beside_something_solid_stays_on_her_side) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    FlightLift game{session};
    auto& w = game.w;
    auto* pawn = game.pawn();
    game.ticks(240);  // the lift of the checkpoint carries her until it arrives
    game.put({5349, 1624, 12815}, -3072);
    game.ticks(25);
    game.ticks(90, 0, true);
    game.put(w.get_vec(pawn, "Location"), -3072 - 16384);  // the door is to her right now
    game.ticks(20);
    Carried way(game);
    lethal_damage(w, pawn, "TdGame.TdDmgType_Bullet");
    float most = 0;
    int flies = 0;
    for (; way.ticks < 200; ++way.ticks) {
        game.ticks(1);
        if (game.pawn() != pawn || !w.is_live(pawn)) break;
        way.look(pawn);
        way.print("beside", pawn);
        flies += w.get_byte(pawn, "Physics") == 4;
        most = std::max(most, way.right);
    }
    CHECK(flies > 50);
    CHECK(most < 1.f);
    CHECK_EQ(way.ticks, 91);
}

// Escape_Off.KActor_4, a door that lies in the office. A walk does not move it on the PC (recordings of 24 Dec
// 2026): it stops her. A barge opens the gate of its script, which is another matter.
TEST(me_flight_the_loose_door_of_the_office_stops_a_walk) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    FlightLift game{session};
    auto& w = game.w;
    auto* door = game.named("Escape_Off.TheWorld.PersistentLevel.KActor_4");
    const auto place = w.get_vec(door, "Location");
    const auto turn = w.get_rot(door, "Rotation");
    CHECK(!w.get_bool(door, "bHidden"));
    const auto walk = [&](Vec3 from, int yaw, Vec3 stop) {
        game.put(from, yaw);
        game.ticks(25);
        game.ticks(90, 0, true);
        const auto at = w.get_vec(game.pawn(), "Location");
        std::printf("    stops at %.2f %.2f %.2f, PC %.2f %.2f\n", double(at.x), double(at.y), double(at.z), double(stop.x), double(stop.y));
        CHECK_NEAR(at.x, stop.x, 2.f);
        CHECK_NEAR(at.y, stop.y, 2.f);
    };
    walk({5349, 1624, 12815}, -3072, {5465.50f, 1588.65f, 0});
    walk({5590, 1550, 12815}, 29674, {5554.18f, 1561.73f, 0});
    const auto after = w.get_vec(door, "Location");
    CHECK(after.x == place.x && after.y == place.y && after.z == place.z && w.get_rot(door, "Rotation").yaw == turn.yaw);
}

// The opening film carries her past a trigger, and pigeons fly off there. The PC moves her with MoveActor (0x00d1dad7), which
// begins and ends her touches (0x00c12edb, 0x00c12ee8). Without it they sat still, and the end of chapter 6 never came.
// PC, every 6th frame of the film at 30 Hz: her place and the way of the pigeons, who are hidden at its end.
TEST(me_edge_the_opening_film_scares_the_pigeons_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE");
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why)) throw std::runtime_error(why);
    FlightLift game{session};
    auto& w = game.w;
    Object *birds = nullptr, *trigger = nullptr;
    for (auto* o : w.actors()) {
        if (!o) continue;
        if (o->path() == "Edge_Pt1_Spt.TheWorld.PersistentLevel.SkeletalMeshActor_7") birds = o;
        if (o->path() == "Edge_Pt1_Spt.TheWorld.PersistentLevel.Trigger_12") trigger = o;
    }
    if (!birds || !trigger) throw std::runtime_error("no pigeons");
    struct { int frame; float her_y, x, y; bool hidden; } const pc[] = {
        {1084, -6483.5f, 26308.f, -5672.f, false},   {1090, -6348.6f, 26307.f, -5670.6f, false},  {1096, -6212.3f, 26291.9f, -5650.6f, false},
        {1102, -6074.8f, 26260.3f, -5608.4f, false}, {1132, 0, 25908.2f, -5138.9f, false},  {1180, 0, 25061.f, -4009.4f, false},
        {1228, 0, 24580.2f, -3368.3f, false},        {1234, 0, 24580.f, -3368.f, true},
    };
    int began = -1, ended = -1;
    for (const auto& at : pc) {
        while (game.now < at.frame + 1) {  // the recording counts from 0
            game.ticks(1);
            const auto list = apt::property(game.pawn(), "Touching");
            bool touches = false;
            for (int k = 0; k < list.array().num; ++k) touches |= list.element(k).object() == trigger;
            if (touches && began < 0) began = game.now;
            if (!touches && began >= 0 && ended < 0) ended = game.now;
        }
        const auto her = w.get_vec(game.pawn(), "Location"), place = w.get_vec(birds, "Location");
        std::printf("    frame %d: she %.1f, the pigeons %.1f %.1f%s\n", at.frame, double(her.y), double(place.x), double(place.y), w.get_bool(birds, "bHidden") ? ", hidden" : "");
        if (at.her_y != 0) CHECK_NEAR(her.y, at.her_y, .2f);
        CHECK_NEAR(place.x, at.x, .2f);
        CHECK_NEAR(place.y, at.y, .2f);
        CHECK_EQ(w.get_bool(birds, "bHidden"), at.hidden);
    }
    std::printf("    touched at %d, left at %d\n", began, ended);
    CHECK(began > 0 && ended > began);
}

// The door takes its collision along. Its body falls beside its place, and she walks through the place where it stood and
// is stopped where it lies. The level had kept the solid door at the old place: an invisible wall.
TEST(me_flight_the_loose_door_of_the_office_leaves_no_wall_behind) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    const LooseNewWay way;
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    FlightLift game{session};
    auto& w = game.w;
    auto* door = game.named("Escape_Off.TheWorld.PersistentLevel.KActor_4");
    auto* part = w.get_object(door, "StaticMeshComponent");
    const Vec3 stood = w.get_vec(door, "Location");
    game.ticks(240);  // the lift of the checkpoint carries her until it arrives
    const auto walk = [&](const char* what) {
        game.put({5349, 1624, 12815}, -3072);
        game.ticks(25);
        game.ticks(90, 0, true);
        const Vec3 at = w.get_vec(game.pawn(), "Location"), lies = w.get_vec(door, "Location");
        std::printf("    %s: she is at %.1f %.1f, the door at %.1f %.1f %.1f, collides %d\n", what, double(at.x), double(at.y),
                    double(lies.x), double(lies.y), double(lies.z), w.get_bool(door, "bCollideActors"));
        return at;
    };
    // The line of her walk through the middle of the leaf, asked of the door alone: a volume that stops policemen stands in the
    // same doorway. The place of the door is its hinge, so the line is kept in the axes of the door and turns with it.
    const auto axes = [&](float m[3][3]) {
        const Rot3 turn = w.get_rot(door, "Rotation");
        matrix_axes(turn.pitch, turn.yaw, turn.roll, m[0], m[1], m[2]);
    };
    float line[2][3];
    {
        float m[3][3];
        axes(m);
        const float ends[2][3] = {{5450, 1588, 12815}, {5570, 1562, 12815}};
        for (int e = 0; e < 2; ++e)
            for (int i = 0; i < 3; ++i)
                line[e][i] = (ends[e][0] - stood.x) * m[i][0] + (ends[e][1] - stood.y) * m[i][1] + (ends[e][2] - stood.z) * m[i][2];
    }
    const auto wall = [&](Vec3 at) {
        float m[3][3];
        axes(m);
        Vec3 ends[2];
        for (int e = 0; e < 2; ++e)
            ends[e] = {at.x + line[e][0] * m[0][0] + line[e][1] * m[1][0] + line[e][2] * m[2][0],
                       at.y + line[e][0] * m[0][1] + line[e][1] * m[1][1] + line[e][2] * m[2][1],
                       at.z + line[e][0] * m[0][2] + line[e][1] * m[1][2] + line[e][2] * m[2][2]};
        SweepHit hit;
        LineTraceQuery query;
        query.context = door;
        query.accept = [](const void* wanted, Object* actor, Object*, CollisionSource) { return actor == wanted; };
        return collision_world()->line_trace(ends[0], ends[1], {2, 2, 2}, &hit, nullptr, -2.f, false, SweepContact::Any, &query) && hit.actor == door;
    };
    CHECK(walk("it stands").x < 5470);
    CHECK(wall(stood));
    const Vec3 aside{stood.x, stood.y, stood.z + 600};
    const auto put_door = [&](Vec3 to) {
        CHECK(w.event_parms(part, "SetRBPosition", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props) if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Struct) std::memcpy(args + p->offset, &to, sizeof to);
        }));
    };
    put_door(aside);
    CHECK_NEAR(w.get_vec(door, "Location").z, aside.z, .01f);
    CHECK(w.get_bool(door, "bCollideActors"));
    CHECK(!wall(stood));
    CHECK(wall(aside));
    CHECK(walk("it is away").x > 5600);
    put_door(stood);
    CHECK(wall(stood));
    CHECK(!wall(aside));
    CHECK(walk("it is back").x < 5470);
    // And with the body itself, which writes the place in each tick.
    CHECK(w.event_parms(part, "AddImpulse", [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props) if ((p->prop_flags & CPF_Parm) && p->name == names().make("Impulse")) {
            const Vec3 up{0, 0, 2000};
            std::memcpy(args + p->offset, &up, sizeof up);
        }
    }));
    // Its first blow against the level takes its collision away (the level hears it), and then nothing stops there.
    float top = 0;
    int solid = 0, gone = 0;
    for (int i = 0; i < 12; ++i) {
        game.ticks(1);
        const Vec3 now = w.get_vec(door, "Location");
        top = std::max(top, now.z - stood.z);
        const bool collides = w.get_bool(door, "bCollideActors");
        ++(collides ? solid : gone);
        CHECK_EQ(wall(now), collides);
    }
    std::printf("    a blow lifts it %.1f, solid for %d ticks, then not for %d\n", double(top), solid, gone);
    CHECK(top > 20 && solid > 3 && gone > 0);
}

// The same door under a blow and a burst. The PC (24 Dec 2026, loose-door-pc/lane-a, dkick and dburst): it stays at
// 5496 1511.99976 12720.001, and still stands 160 ticks later. Her barge has its own case.
TEST(me_flight_the_loose_door_of_the_office_stays_under_a_blow_and_bullets) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Office");
    FlightLift game{session};
    auto& w = game.w;
    auto* door = game.named("Escape_Off.TheWorld.PersistentLevel.KActor_4");
    const int turned = w.get_rot(door, "Rotation").yaw;
    CHECK(std::abs(turned - 13312) <= 1);
    const auto stays = [&](const char* after) {
        const Vec3 at = w.get_vec(door, "Location");
        std::printf("    after %s: door %.4f %.5f %.3f, hidden %d\n", after, double(at.x), double(at.y), double(at.z), w.get_bool(door, "bHidden"));
        CHECK_NEAR(at.x, 5496.f, .001f);
        CHECK_NEAR(at.y, 1511.99976f, .001f);
        CHECK_NEAR(at.z, 12720.001f, .002f);
        CHECK_EQ(w.get_rot(door, "Rotation").yaw, turned);
        CHECK(!w.get_bool(door, "bHidden"));
    };
    game.ticks(240);  // the lift of the checkpoint carries her until it arrives
    game.put({5400, 1609, 12815}, -3072);  // the place of the recording
    game.ticks(20);
    int struck = 0;
    for (int i = 0; i < 200; ++i) {
        game.ticks(1, i < 3 ? MeSquare : 0);
        struck += game.move() == 17;
    }
    CHECK(struck > 0);
    stays("a blow");
    lethal_damage(w, door, "TdGame.TdDmgType_Bullet");
    game.ticks(160);
    stays("a burst");
    check_no_script_gap(w);
}

// Her barge on the same door, against the PC (25 Dec 2026, loose-door-pc, dtouch and dblow): run and press, then a press
// from a stand against it. The first movement is that of the PC, the foot slides farther before it rests.
TEST(me_flight_a_barge_moves_the_loose_door_of_the_office) {
    const LooseNewWay way;
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    for (const bool runs : {true, false}) {
        Sp01VitaSession session;
        flight_at(session, data, stage, "Office");
        FlightLift game{session};
        auto& w = game.w;
        auto* door = game.named("Escape_Off.TheWorld.PersistentLevel.KActor_4");
        const Vec3 stood = w.get_vec(door, "Location");
        game.ticks(200);  // the lift of the checkpoint carries her until it arrives
        game.put({5252.9f, 1652.8f, 12815}, -3072);
        game.ticks(20);
        if (runs) {
            game.ticks(12, 0, true);
        } else {
            game.ticks(60, 0, true);
            game.ticks(20);
        }
        int moved = 0, rests = 0, knocks = 0;
        auto* audio = audio_instance(*session.runtime().vm);
        auto* knock = w.get_object(me_prop_material(w, door), "ImpactSound");
        CHECK(audio && knock);
        for (int i = 1; i <= 120; ++i) {
            for (const auto* part : {"ImpactSoundComponent", "ImpactSoundComponent2"}) {
                auto* sound = w.get_object(door, part);
                CHECK(sound && w.get_object(sound, "SoundCue") == knock);
                knocks += audio && sound && audio->component_is_playing(sound);
            }
            game.ticks(1, i <= 3 ? MeSquare : 0, runs && i <= 30);
            const Vec3 at = w.get_vec(door, "Location"), speed = w.get_vec(door, "Velocity"), spin = w.get_vec(door, "AngularVelocity");
            if (!moved && (at.x != stood.x || at.y != stood.y)) {
                moved = i;
                std::printf("    moves in tick %d: speed %.0f %.0f %.0f, spin %.2f; PC 182 -25 16, spin -2.79\n", i, double(speed.x), double(speed.y), double(speed.z), double(spin.z));
                CHECK_NEAR(speed.x, 182.f, 40.f);
                CHECK_NEAR(speed.y, -25.f, 10.f);
                CHECK_NEAR(spin.z, -2.79f, .2f);
                CHECK(w.get_bool(door, "bCollideActors"));
            } else if (moved && i == moved + 1) {
                CHECK(!w.get_bool(door, "bCollideActors"));  // the level hears the contact and lets her pass
            }
            if (moved && !rests && speed.x == 0 && speed.y == 0 && speed.z == 0) rests = i;
        }
        const Vec3 at = w.get_vec(door, "Location"), her = w.get_vec(game.pawn(), "Location");
        const Rot3 turn = w.get_rot(door, "Rotation");
        std::printf("    rests in tick %d at %.1f %.1f %.1f, turned %d %d %d; PC 5496.1 1520.0 12724.3, turned -403 9815 -1333; she is at %.1f %.1f\n", rests,
                    double(at.x), double(at.y), double(at.z), turn.pitch, turn.yaw, turn.roll, double(her.x), double(her.y));
        CHECK_EQ(moved, runs ? 7 : 10);
        CHECK(rests > moved && rests < moved + 40);  // 17 on the PC
        CHECK_NEAR(at.x, 5496.05f, 25.f);
        CHECK_NEAR(at.y, 1520.05f, 25.f);
        CHECK_NEAR(at.z, 12724.31f, 10.f);
        CHECK(std::abs(turn.yaw - 9815) < 1500);     // 8 degrees
        CHECK(std::abs(turn.roll + 1333) < 1200);    // it leans and does not fall
        CHECK(!w.get_bool(door, "bHidden"));
        if (runs) CHECK(her.x > 5800.f);
        CHECK(knocks > 0);
        CHECK(w.get_float(door, "LastImpactTime") > 0);
        CHECK(w.get_object(door, "ImpactEffectComponent") != nullptr);
        game.ticks(60);
        std::printf("    three seconds later: live %d hidden %d\n", w.is_live(door), w.is_live(door) && w.get_bool(door, "bHidden"));
        check_no_script_gap(w);
    }
}

// The rat of the intro: she touches its trigger, it runs, dies on the wires, and two blasts of the level throw its body.
TEST(me_flight_two_blasts_throw_the_dead_rat) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(240);  // the opening lock of the checkpoint
    auto* rat = game.named("Escape_Intro_Spt.TheWorld.PersistentLevel.KAsset_0");
    const Vec3 lay = w.get_vec(rat, "Location");
    game.put({14739, -2865, 11476}, 16384);
    float top = lay.z;
    int thrown = 0, still = 0, drawn = 0;
    Vec3 at = lay;
    auto& cast = session.characters();
    std::string why;
    CHECK(session.load_characters(why));
    for (int i = 1; i <= 600 && still < 60; ++i) {
        game.ticks(1);
        CHECK(session.capture_characters(why));
        for (size_t row = Sp01VitaCharacters::kFirstProp; row < Sp01VitaCharacters::kMaxDraws; ++row)
            drawn += cast.prop_component(row) == w.get_object(rat, "SkeletalMeshComponent");
        const Vec3 now = w.get_vec(rat, "Location");
        const bool moves = now.x != at.x || now.y != at.y || now.z != at.z;
        if (moves && !thrown) {
            thrown = i;
            CHECK(!w.get_bool(rat, "bHidden"));
        }
        if (thrown) {
            still = moves ? 0 : still + 1;
            if (moves && (i - thrown) % 5 == 0) std::printf("    tick %d: %.1f %.1f %.1f\n", i - thrown, double(now.x), double(now.y), double(now.z));
        }
        top = std::max(top, now.z);
        at = now;
    }
    std::printf("    lay at %.1f %.1f %.1f, thrown in tick %d, top +%.1f, rests at %.1f %.1f %.1f\n", double(lay.x), double(lay.y), double(lay.z), thrown,
                double(top - lay.z), double(at.x), double(at.y), double(at.z));
    CHECK(thrown > 0);
    std::printf("    drawn on %d ticks\n", drawn);
    CHECK(drawn > 60);
    for (const auto& line : cast.undrawn()) CHECK(line.find("SK_Rat") == std::string::npos);
    CHECK(still == 60);          // the body comes to rest
    CHECK(top > lay.z + 5.f);
    CHECK(std::fabs(at.z - lay.z) < 200.f);
    // The packages are closed. A mesh that nobody kept, asked for by the blast, stopped the game at the next change of zone.
    for (const auto& why : take_native_export_errors()) {
        std::printf("    %s\n", why.c_str());
        CHECK(false);
    }
    check_no_script_gap(w);
}

// A sound in a clip without a bone starts at the mesh. The level has closed its package, and nobody kept the mesh of the rat:
// asking for it is the error that stops the game at the next change of zone.
TEST(me_flight_a_sound_without_a_bone_asks_no_closed_package) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    FlightLift game{session};
    auto& w = game.w;
    auto& vm = *session.runtime().vm;
    auto* audio = audio_instance(vm);
    auto* rat = game.named("Escape_Intro_Spt.TheWorld.PersistentLevel.KAsset_0");
    auto* component = w.get_object(rat, "SkeletalMeshComponent");
    auto* mesh = w.get_object(component, "SkeletalMesh");
    auto* cue = audio ? audio->find_cue("TdGame.A_Material_Footstep.Metal_Ladder._02_Female_FootStepWalk") : nullptr;
    auto* notify = vm.new_object(w.linker().find_class("Engine.AnimNotify_Sound"), nullptr, names().make("TestSoundWithoutBone"));
    CHECK(mesh && cue && notify);
    if (!mesh || !cue || !notify) return;
    CHECK(mesh->package && mesh->package->released() && !mesh->package->retained_native_export_bytes(size_t(mesh->export_index)));
    w.set_object(notify, "SoundCue", cue);
    w.set_bool(notify, "bFollowActor", false);  // a sound that follows its actor needs no place of its own
    CHECK(take_native_export_errors().empty());
    const auto before = audio->stats().requests;
    CHECK(audio_anim_notify(w, rat, component, notify, nullptr, 0));
    CHECK_EQ(audio->stats().requests, before + 1);
    for (const auto& why : take_native_export_errors()) {
        std::printf("    %s\n", why.c_str());
        CHECK(false);
    }
}
