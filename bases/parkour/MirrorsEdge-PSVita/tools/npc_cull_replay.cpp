// Host replay of the checkpoint route's camera path over the level's skeletal
// actors (docs/NPC.md): the per-frame culling histogram, the per-frame skin
// cost before/after, and the byte/conservativeness checks behind REPORT-BR.md.
// Host only; the game data stays outside the repository.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/collision.h"
#include "core/detmath.h"
#include "core/game.h"
#include "core/movement.h"
#include "core/package.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/world.h"
#include "vita/alice_file.h"
#include "vita/camera.h"
#include "vita/npc_cull.h"
#include "vita/npc_file.h"
#include "vita/skin_workers.h"

using namespace amr;
using namespace amr::vita;

namespace {

class ProbeHost : public ScenarioHost {
public:
    bool verbose = false;
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    HeapSample heap() override { return {}; }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        return Package::load_file(path, stream ? Package::Mode::kStream : Package::default_mode(),
                                  error);
    }
    bool file_exists(const std::string& path) override {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fclose(f);
        return true;
    }
    void log(const std::string& line) override {
        if (verbose) std::printf("%s\n", line.c_str());
    }
    void error(const std::string& text) override { std::fprintf(stderr, "%s\n", text.c_str()); }
};

struct Instance {
    Object* actor = nullptr;
    std::string path;
    std::string level;
    int mesh = -1, anim = -1;
    float phase = 0.0f, rate = 1.0f;
};

struct Timing {
    std::vector<double> values;
    void add(double v) { values.push_back(v); }
    double median() const {
        if (values.empty()) return 0.0;
        std::vector<double> sorted = values;
        std::sort(sorted.begin(), sorted.end());
        return sorted[sorted.size() / 2];
    }
};

double micros() {
    return std::chrono::duration<double, std::micro>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <dir> [--ticks N] [--start checkpoint|playerstart] "
                             "[--route NAME] [--npc DIR] [--verbose]\n", argv[0]);
        return 2;
    }
    detmath::configure_fp();
    const std::string packages = argv[1];
    int ticks = 900;
    std::string start = "checkpoint";
    std::string route = "chapter1_progress";
    std::string npc_dir = "../amr-data/vita-npc";
    bool verbose = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) ticks = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--start") && i + 1 < argc) start = argv[++i];
        else if (!std::strcmp(argv[i], "--route") && i + 1 < argc) route = argv[++i];
        else if (!std::strcmp(argv[i], "--npc") && i + 1 < argc) npc_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--verbose")) verbose = true;
        else { std::fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }

    // The converted actors, loaded the way the Vita app loads them.
    std::vector<NpcEntry> entries;
    std::string error;
    int skipped = 0;
    if (!read_npc_manifest(npc_dir + "/npc.manifest", &entries, &error, &skipped)) {
        std::fprintf(stderr, "npc manifest: %s\n", error.c_str());
        return 2;
    }
    std::vector<AliceMesh> meshes;
    std::vector<AliceAnim> anims;
    std::vector<Instance> instances;
    std::map<std::string, int> mesh_index, anim_index;
    size_t total_vertices = 0;
    for (const NpcEntry& entry : entries) {
        int m = -1;
        auto mit = mesh_index.find(entry.mesh_file);
        if (mit == mesh_index.end()) {
            AliceMesh mesh;
            if (!load_alice_mesh(npc_dir + "/" + entry.mesh_file, &mesh, &error)) {
                std::fprintf(stderr, "%s: %s\n", entry.mesh_file.c_str(), error.c_str());
                return 2;
            }
            m = int(meshes.size());
            total_vertices += mesh.vertices.size();
            meshes.push_back(std::move(mesh));
            mesh_index.emplace(entry.mesh_file, m);
        } else {
            m = mit->second;
        }
        int a = -1;
        if (!entry.anim_file.empty()) {
            auto ait = anim_index.find(entry.anim_file);
            if (ait == anim_index.end()) {
                AliceAnim anim;
                if (!load_alice_anim(npc_dir + "/" + entry.anim_file, &anim, &error)) {
                    std::fprintf(stderr, "%s: %s\n", entry.anim_file.c_str(), error.c_str());
                    return 2;
                }
                a = int(anims.size());
                anims.push_back(std::move(anim));
                anim_index.emplace(entry.anim_file, a);
            } else {
                a = ait->second;
            }
        }
        Instance inst;
        inst.path = entry.actor_path;
        inst.level = npc_level_of(entry.actor_path);
        inst.mesh = m;
        inst.anim = a;
        inst.phase = entry.phase;
        inst.rate = entry.rate;
        instances.push_back(std::move(inst));
    }
    if (meshes.empty()) {
        std::fprintf(stderr, "npc manifest has no meshes\n");
        return 2;
    }
    std::vector<NpcSphere> bounds;
    float radius_min = 1e30f, radius_max = 0.0f;
    for (const AliceMesh& mesh : meshes) {
        const NpcSphere sphere = npc_bind_sphere(mesh, kNpcCullMargin, kNpcCullPad);
        radius_min = std::min(radius_min, sphere.radius);
        radius_max = std::max(radius_max, sphere.radius);
        bounds.push_back(sphere);
    }
    std::printf("npc cull replay: %u rows, %u meshes, %u clips, %u vertices, "
                "cull spheres %.2f..%.2f uu, skipped %d\n",
                unsigned(entries.size()), unsigned(meshes.size()), unsigned(anims.size()),
                unsigned(total_vertices), double(radius_min), double(radius_max), skipped);

    std::vector<BoneXform> bind_pose(meshes.front().bones.size());
    for (size_t i = 0; i < bind_pose.size(); ++i) bind_pose[i] = meshes.front().bones[i].ref;

    ProbeHost host;
    host.verbose = verbose;
    Camera camera;
    bool camera_ready = false;
    int bound_rows = 0;
    std::vector<int> kept_frames(instances.size(), 0), culled_frames(instances.size(), 0);
    int kept_hist[16] = {}, culled_hist[16] = {};
    int frames_with_actors = 0, frames_skinned = 0;
    int byte_checks = 0, byte_failures = 0;
    int cull_checks = 0, cull_failures = 0;
    double max_ratio = 0.0, vertices_before = 0.0, vertices_after = 0.0;
    Timing serial_all, serial_kept, parallel_kept, parallel_all;

    SkinWorkers workers(3);
    std::vector<BoneXform> pose;
    std::vector<Mat4> palette;

    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.start = start;
    opt.route = route;
    opt.ticks = ticks;
    opt.dt = 1.0f / 30.0f;
    opt.stream_packages = false;
    opt.release_packages = false;
    opt.continue_on_package_error = false;

    opt.frames.end = [&](const ScenarioFrame& frame, double) {
        World& world = *frame.world;
        Object* pawn = frame.game ? frame.game->pawn : nullptr;
        if (pawn) {
            // The game loop's follow camera (game_app.cpp / pose_replay.cpp).
            const float eye = [&] {
                const float e = world.get_float(pawn, "BaseEyeHeight");
                return e > 0.0f ? e : 64.0f;
            }();
            const Vec3 loc = world.get_vec(pawn, "Location");
            const Rot3 prot = world.get_rot(pawn, "Rotation");
            const Vec3 pivot{loc.x, loc.y, loc.z + eye};
            const float yaw = ue_rotator_to_radians(prot.yaw);
            int min_pitch = int(world.get_float(pawn, "ViewPitchMin"));
            int max_pitch = int(world.get_float(pawn, "ViewPitchMax"));
            if (max_pitch <= min_pitch) { min_pitch = -5488; max_pitch = 10977; }
            int pitch_rot = 0;
            if (frame.game->player_controller)
                pitch_rot = world.get_rot(frame.game->player_controller, "Rotation").pitch;
            if (pitch_rot < min_pitch) pitch_rot = min_pitch;
            if (pitch_rot > max_pitch) pitch_rot = max_pitch;
            const float pitch = ue_rotator_to_radians(pitch_rot);
            const Vec3 want = camera_offset_position(pivot, yaw, pitch, 160.0f, 48.0f, 16.0f);
            Vec3 got = want;
            SweepHit hit;
            if (CollisionWorld* cw = movement_collision_for(pivot)) {
                if (cw->line_trace(pivot, want, Vec3{0, 0, 0}, &hit)) {
                    float t = hit.time - 0.03f;
                    if (t < 0.0f) t = 0.0f;
                    got = Vec3{pivot.x + (want.x - pivot.x) * t, pivot.y + (want.y - pivot.y) * t,
                               pivot.z + (want.z - pivot.z) * t};
                }
            }
            float closest = 20.0f;
            if (frame.game->player_camera) {
                const float c = world.get_float(frame.game->player_camera, "ClosestCameraThreshold");
                if (c > 1.0f) closest = c;
            }
            const Vec3 delta{got.x - pivot.x, got.y - pivot.y, got.z - pivot.z};
            const float dist = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
            if (dist > 1e-3f && dist < closest) {
                const float s = closest / dist;
                got = Vec3{pivot.x + delta.x * s, pivot.y + delta.y * s, pivot.z + delta.z * s};
            }
            camera.x = got.x; camera.y = got.y; camera.z = got.z;
            camera.yaw = yaw; camera.pitch = pitch;
            camera.fov_y = camera_vertical_fov(70.0f, 960.0f / 544.0f);
            camera.znear = 16.0f; camera.zfar = 20000.0f;
            camera_ready = true;
        }
        if (!camera_ready || instances.empty()) return true;

        // Lazy path binding, as game_app.cpp does every 30 frames.
        if (bound_rows < int(instances.size()) && frame.frame % 30 == 0) {
            std::map<std::string, Object*> by_path;
            for (Object* candidate : world.actors())
                if (candidate) by_path[candidate->path()] = candidate;
            bound_rows = 0;
            for (Instance& inst : instances) {
                if (!inst.actor) {
                    auto it = by_path.find(inst.path);
                    if (it != by_path.end()) inst.actor = it->second;
                }
                if (inst.actor) ++bound_rows;
            }
        }
        const Streaming* stream = streaming_instance();
        const StreamingState* streaming = stream ? &stream->state() : nullptr;
        const Frustum frustum = frustum_from_camera(camera, 960.0f / 544.0f);

        // The game's per-frame selection: bound, streaming-visible, not hidden,
        // then the frustum test. `all_jobs` is the same frame without culling.
        std::vector<NpcSkinJob> jobs, all_jobs;
        std::vector<int> culled, kept;
        std::vector<Mat4> worlds(instances.size());
        std::vector<NpcSphere> spheres(instances.size());
        size_t visible_vertices = 0, kept_vertices = 0;
        for (size_t i = 0; i < instances.size(); ++i) {
            const Instance& inst = instances[i];
            if (!inst.actor || inst.mesh < 0) continue;
            if (streaming && !inst.level.empty() && !streaming->is_visible(inst.level)) continue;
            if (world.get_bool(inst.actor, "bHidden") || world.get_bool(inst.actor, "bHiddenGame"))
                continue;
            float scale = world.get_float(inst.actor, "DrawScale");
            if (!(scale > 0.0f)) scale = 1.0f;
            const Vec3 loc = world.get_vec(inst.actor, "Location");
            const Rot3 rot = world.get_rot(inst.actor, "Rotation");
            worlds[i] = alice_actor_matrix_scaled(loc, rot.yaw, scale);
            spheres[i] = npc_world_sphere(bounds[size_t(inst.mesh)], worlds[i]);
            NpcSkinJob job;
            job.mesh = &meshes[size_t(inst.mesh)];
            job.world = worlds[i];
            job.bind = &bind_pose;
            if (inst.anim >= 0) {
                const AliceAnim& anim = anims[size_t(inst.anim)];
                float t = float(world.time()) * inst.rate;
                if (anim.duration > 1e-4f) t += inst.phase * anim.duration;
                job.clip = &anim;
                job.time = t;
            }
            all_jobs.push_back(job);
            visible_vertices += job.mesh->vertices.size();
            if (!sphere_in_frustum(frustum, spheres[i].center, spheres[i].radius)) {
                culled.push_back(int(i));
                continue;
            }
            kept.push_back(int(i));
            kept_vertices += job.mesh->vertices.size();
            jobs.push_back(job);
        }
        if (all_jobs.empty()) return true;
        ++frames_with_actors;
        if (jobs.size() < 16) ++kept_hist[jobs.size()];
        if (culled.size() < 16) ++culled_hist[culled.size()];
        for (int i : kept) ++kept_frames[size_t(i)];
        for (int i : culled) ++culled_frames[size_t(i)];

        // Output buffers: the serial reference and the lane result, in one
        // block each so the byte comparison is a plain memcmp.
        std::vector<AliceDrawVertex> lane_out(kept_vertices ? kept_vertices : 1);
        std::vector<AliceDrawVertex> serial_out(kept_vertices ? kept_vertices : 1);
        std::vector<AliceDrawVertex> all_out(visible_vertices ? visible_vertices : 1);
        size_t offset = 0;
        for (NpcSkinJob& job : jobs) {
            job.dst = lane_out.data() + offset;
            offset += job.mesh->vertices.size();
        }
        // Serial reference for the same frame (today's per-instance loop).
        const double t_serial = micros();
        offset = 0;
        for (const NpcSkinJob& job : jobs) {
            const std::vector<BoneXform>* src = job.bind;
            if (job.clip) {
                alice_pose(*job.mesh, *job.clip, job.time, true, false, &pose);
                src = &pose;
            }
            alice_skin_palette(*job.mesh, *src, job.world, &palette);
            alice_skin_vertices_range(*job.mesh, palette, serial_out.data() + offset, 0,
                                      job.mesh->vertices.size());
            offset += job.mesh->vertices.size();
        }
        serial_kept.add(micros() - t_serial);
        const double t_lanes = micros();
        workers.skin_npcs(jobs);
        parallel_kept.add(micros() - t_lanes);
        // Today's path: no culling, every visible instance, one thread.
        const double t_all = micros();
        offset = 0;
        for (const NpcSkinJob& job : all_jobs) {
            const std::vector<BoneXform>* src = job.bind;
            if (job.clip) {
                alice_pose(*job.mesh, *job.clip, job.time, true, false, &pose);
                src = &pose;
            }
            alice_skin_palette(*job.mesh, *src, job.world, &palette);
            alice_skin_vertices_range(*job.mesh, palette, all_out.data() + offset, 0,
                                      job.mesh->vertices.size());
            offset += job.mesh->vertices.size();
        }
        serial_all.add(micros() - t_all);
        // The lanes over the same eight instances, to show the scaling where
        // the work is large enough that the wake cost does not dominate.
        offset = 0;
        for (NpcSkinJob& job : all_jobs) {
            job.dst = all_out.data() + offset;
            offset += job.mesh->vertices.size();
        }
        const double t_lanes_all = micros();
        workers.skin_npcs(all_jobs);
        parallel_all.add(micros() - t_lanes_all);
        vertices_before += double(visible_vertices);
        vertices_after += double(kept_vertices);
        ++frames_skinned;

        ++byte_checks;
        if (kept_vertices &&
            std::memcmp(serial_out.data(), lane_out.data(),
                        kept_vertices * sizeof(AliceDrawVertex)) != 0)
            ++byte_failures;

        // Conservativeness, every 15th frame: every animated vertex of every
        // drawn actor is inside its cull sphere, and every vertex of a culled
        // actor is outside the frustum (so no pixel could have read it).
        if (frame.frame % 15 == 0) {
            std::vector<AliceDrawVertex> check(1);
            for (size_t i = 0; i < instances.size(); ++i) {
                const Instance& inst = instances[i];
                if (!inst.actor || inst.mesh < 0) continue;
                if (streaming && !inst.level.empty() && !streaming->is_visible(inst.level)) continue;
                if (world.get_bool(inst.actor, "bHidden") || world.get_bool(inst.actor, "bHiddenGame"))
                    continue;
                const AliceMesh& mesh = meshes[size_t(inst.mesh)];
                check.resize(mesh.vertices.size());
                const std::vector<BoneXform>* src = &bind_pose;
                if (inst.anim >= 0) {
                    const AliceAnim& anim = anims[size_t(inst.anim)];
                    float t = float(world.time()) * inst.rate;
                    if (anim.duration > 1e-4f) t += inst.phase * anim.duration;
                    alice_pose(mesh, anim, t, true, false, &pose);
                    src = &pose;
                }
                alice_skin_palette(mesh, *src, worlds[i], &palette);
                alice_skin_vertices_range(mesh, palette, check.data(), 0, mesh.vertices.size());
                bool culled_here = std::find(culled.begin(), culled.end(), int(i)) != culled.end();
                const NpcSphere& sphere = spheres[i];
                for (const AliceDrawVertex& d : check) {
                    const Vec3 p{d.x, d.y, d.z};
                    const float dx = p.x - sphere.center.x, dy = p.y - sphere.center.y,
                                dz = p.z - sphere.center.z;
                    const float ratio = std::sqrt(dx * dx + dy * dy + dz * dz) / sphere.radius;
                    if (ratio > max_ratio) max_ratio = double(ratio);
                    if (!culled_here) continue;
                    bool inside = true;
                    for (int pl = 0; pl < 6; ++pl) {
                        const float* n = frustum.plane[pl];
                        if (n[0] * p.x + n[1] * p.y + n[2] * p.z + n[3] < 0.0f) {
                            inside = false;
                            break;
                        }
                    }
                    ++cull_checks;
                    if (inside) ++cull_failures;
                }
            }
        }
        return true;
    };

    ScenarioStats stats;
    const int rc = run_scenario(host, opt, &stats);

    std::printf("npc cull replay: %d ticks, %d frames with actors, %d frames skinned, rc %d\n",
                stats.ticks_done, frames_with_actors, frames_skinned, rc);
    std::printf("per-frame kept instances histogram:");
    for (int k = 0; k < 16; ++k)
        if (kept_hist[k]) std::printf(" %d:%d", k, kept_hist[k]);
    std::printf("\nper-frame culled instances histogram:");
    for (int k = 0; k < 16; ++k)
        if (culled_hist[k]) std::printf(" %d:%d", k, culled_hist[k]);
    std::printf("\nper-instance kept/culled frames:");
    for (size_t i = 0; i < instances.size(); ++i)
        std::printf(" %s:%d/%d", npc_object_name(instances[i].path).c_str(), kept_frames[i],
                    culled_frames[i]);
    std::printf("\n");
    std::printf("vertices skinned/frame: before %.0f, after %.0f (%.1f%%)\n",
                frames_skinned ? vertices_before / frames_skinned : 0.0,
                frames_skinned ? vertices_after / frames_skinned : 0.0,
                vertices_before > 0.0 ? 100.0 * vertices_after / vertices_before : 0.0);
    std::printf("skin us/frame (host, %u lanes, median): 8 instances serial %.1f, "
                "8 instances parallel %.1f, kept serial %.1f, kept parallel %.1f\n",
                workers.participants(), serial_all.median(), parallel_all.median(),
                serial_kept.median(), parallel_kept.median());
    std::printf("byte identity %d/%d frames; cull conservativeness: %d vertex checks, %d "
                "inside-frustum failures, max |vertex - sphere centre|/radius %.3f\n",
                byte_checks - byte_failures, byte_checks, cull_checks, cull_failures, max_ratio);
    return rc == 0 && byte_failures == 0 && cull_failures == 0 && max_ratio <= 1.0 ? 0 : 1;
}
