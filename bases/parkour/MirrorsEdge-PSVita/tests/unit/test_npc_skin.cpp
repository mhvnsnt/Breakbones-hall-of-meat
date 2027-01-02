// View-frustum culling for the level's skeletal actors (vita/npc_cull.h) and
// the parallel NPC pose/skin dispatch (vita/skin_workers.h). Host-only, no
// game data: the mesh, clips and cameras are synthetic.
#include "test.h"
#include "../../tools/me_skin_rows.h"

#include <cmath>
#include <cstring>
#include <vector>

#include "core/skelmesh.h"
#include "core/ue_math.h"
#include "vita/alice_file.h"
#include "vita/camera.h"
#include "vita/npc_cull.h"
#include "vita/skin_workers.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kAspect = 960.0f / 544.0f;

Camera looking_forward() {
    Camera camera;
    camera.x = 0.0f; camera.y = 0.0f; camera.z = 0.0f;
    camera.yaw = 0.0f; camera.pitch = 0.0f;
    camera.fov_y = 60.0f * kPi / 180.0f;
    camera.znear = 16.0f;
    camera.zfar = 20000.0f;
    return camera;
}

// Distance from a point to a frustum plane, positive inside.
float plane_distance(const Frustum& f, int index, const Vec3& p) {
    const float* n = f.plane[index];
    return n[0] * p.x + n[1] * p.y + n[2] * p.z + n[3];
}

void make_box_mesh(AliceMesh* mesh) {
    mesh->bones.resize(1);
    mesh->bones[0].parent = -1;
    mesh->bones[0].ref = BoneXform{};
    mesh->bones[0].inv_bind = Mat4{};
    const Vec3 corners[8] = {{-20, -10, 0}, {20, -10, 0}, {20, 10, 0}, {-20, 10, 0},
                             {-20, -10, 40}, {20, -10, 40}, {20, 10, 40}, {-20, 10, 40}};
    for (const Vec3& c : corners) {
        AliceVertex v;
        v.pos = c;
        v.bone[0] = 0;
        v.weight[0] = 255;
        mesh->vertices.push_back(v);
    }
    mesh->ok = true;
}

// Three-bone mesh with mixed weights and one three-key clip per bone.
void make_skinned_mesh(AliceMesh* mesh, AliceAnim* anim) {
    mesh->bones.resize(3);
    for (int i = 0; i < 3; ++i) {
        mesh->bones[i].parent = int16_t(i - 1);
        mesh->bones[i].ref.pos = Vec3{0.0f, float(i) * 10.0f, 0.0f};
        const float a = 0.1f * float(i + 1);
        mesh->bones[i].ref.rot = Quat{0.0f, 0.0f, std::sin(a), std::cos(a)};
        mesh->bones[i].inv_bind = Mat4{};
    }
    for (size_t i = 0; i < 61; ++i) {
        AliceVertex v;
        v.pos = Vec3{float(i) * 0.7f, float(i % 5) * 3.0f, float(i % 7) * 2.0f};
        v.u = uint16_t(0x3800 + i);
        v.v = uint16_t(0x3c00 + i);
        for (int k = 0; k < 4; ++k) {
            v.bone[k] = uint8_t((i + size_t(k)) % 3);
            v.weight[k] = uint8_t(k == 0 ? 200 : (k == 1 ? 30 : (k == 2 ? 25 : 0)));
        }
        mesh->vertices.push_back(v);
    }
    mesh->ok = true;
    anim->name = "synthetic";
    anim->duration = 1.0f;
    anim->ok = true;
    for (int b = 0; b < 3; ++b) {
        AliceTrack track;
        track.bone = uint16_t(b);
        for (int k = 0; k < 3; ++k) {
            track.pos.push_back(Vec3{float(k), float(b) + float(k) * 0.5f, float(k) * 0.25f});
            const float a = 0.2f * float(k + 1) + 0.1f * float(b);
            track.rot.push_back(Quat{0.0f, 0.0f, std::sin(a), std::cos(a)});
        }
        anim->tracks.push_back(track);
    }
}

}  // namespace

TEST(npc_skin_worker_consumes_component_pose_without_reapplying_parents) {
    AliceMesh mesh;
    AliceAnim anim;
    make_skinned_mesh(&mesh, &anim);
    std::vector<BoneXform> component(mesh.bones.size());
    std::vector<Mat4> expected_palette(mesh.bones.size());
    const Mat4 world = mat4_from_xform({{}, {100, 200, 300}});
    for (size_t i = 0; i < component.size(); ++i) {
        component[i].pos = {float(i) * 11.f, 3, -7};
        expected_palette[i] = mat4_mul(world, mat4_from_xform(component[i]));
    }
    std::vector<AliceDrawVertex> actual(mesh.vertices.size()), expected;
    NpcSkinJob job;
    job.mesh = &mesh;
    job.world = world;
    job.dst = actual.data();
    job.component_pose = &component;
    SkinWorkers(2).skin_npcs({job});
    alice_skin_vertices(mesh, expected_palette, &expected);
    CHECK_EQ(std::memcmp(actual.data(), expected.data(), expected.size() * sizeof(AliceDrawVertex)), 0);
}

TEST(npc_sphere_contains_bind_vertices) {
    AliceMesh mesh;
    make_box_mesh(&mesh);
    const NpcSphere sphere = npc_bind_sphere(mesh, 0.25f, 6.0f);
    // Centre of the box (z from 0 to 40) and a radius past every corner.
    CHECK_NEAR(sphere.center.x, 0.0, 1e-4);
    CHECK_NEAR(sphere.center.y, 0.0, 1e-4);
    CHECK_NEAR(sphere.center.z, 20.0, 1e-4);
    CHECK(sphere.radius > std::sqrt(20.0f * 20.0f + 10.0f * 10.0f + 20.0f * 20.0f));
    for (const AliceVertex& v : mesh.vertices) {
        const Vec3 d{v.pos.x - sphere.center.x, v.pos.y - sphere.center.y,
                     v.pos.z - sphere.center.z};
        CHECK(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) <= sphere.radius);
    }
}

// Whatever the time, the turn and the scale, each bone sphere of the pose lies in the sphere of the clip.
TEST(npc_clip_sphere_holds_every_pose) {
    uint32_t seed = 7;
    const auto random = [&](float lo, float hi) {
        seed = seed * 1664525u + 1013904223u;
        return lo + (hi - lo) * float(seed >> 8) / float(1u << 24);
    };
    const auto turn = [&] {
        return quat_normalize({random(-1, 1), random(-1, 1), random(-1, 1), random(-1, 1)});
    };
    const auto place = [&](float size) { return Vec3{random(-size, size), random(-size, size), random(-size, size)}; };
    size_t poses = 0;
    float fullest = 0;
    for (int body = 0; body < 40; ++body) {
        AliceMesh mesh;
        AliceAnim anim;
        mesh.bones.resize(size_t(random(1, 24)));
        for (size_t i = 0; i < mesh.bones.size(); ++i) {
            auto& bone = mesh.bones[i];
            bone.parent = i ? int16_t(random(0, float(i))) : int16_t(-1);
            bone.ref = {turn(), place(20)};
            bone.inv_bind = mat4_from_xform({turn(), place(60)});
            if (i && random(0, 1) < .2f) continue;  // a bone without a track keeps its bind pose
            AliceTrack track;
            track.bone = uint16_t(i);
            for (size_t k = 0, n = size_t(random(0, 9)); k < n; ++k) track.pos.push_back(place(i ? 15.f : 400.f));
            for (size_t k = 0, n = size_t(random(1, 9)); k < n; ++k) track.rot.push_back(turn());
            anim.tracks.push_back(std::move(track));
        }
        anim.duration = 3;
        anim.pc_keys = body % 2;
        const NpcSphere bind{place(40), random(5, 50)};
        const auto reach = npc_clip_sphere(mesh, anim, bind);
        CHECK(std::isfinite(reach.radius));
        for (int k = 0; k < 60; ++k, ++poses) {
            std::vector<BoneXform> pose;
            std::vector<Mat4> palette;
            Mat4 frame = mat4_from_xform({turn(), place(30000)});
            const float even = random(.3f, 3);
            for (int axis = 0; axis < 3; ++axis) {
                const float scale = k % 2 ? even : random(.3f, 3);
                for (int row = 0; row < 3; ++row) frame.m[4 * axis + row] *= scale;
            }
            alice_pose(mesh, anim, random(0, 20), true, false, &pose);
            alice_skin_palette(mesh, pose, frame, &palette);
            const auto all = npc_world_sphere(reach, frame);
            bool inside = true;
            for (const auto& bone : palette) {
                const auto one = npc_world_sphere(bind, bone);
                const Vec3 d{one.center.x - all.center.x, one.center.y - all.center.y, one.center.z - all.center.z};
                const float far = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) + one.radius;
                inside = inside && far <= all.radius;
                fullest = std::max(fullest, far / all.radius);
            }
            CHECK(inside);
        }
    }
    CHECK(fullest > .8f);  // the sphere is not needlessly large
    CHECK_EQ(poses, 2400u);
    AliceMesh none;
    CHECK(!std::isfinite(npc_clip_sphere(none, {}, {}).radius));
}

TEST(npc_world_sphere_scales_with_draw_scale) {
    const NpcSphere local{Vec3{0, 0, 20}, 10.0f};
    const Mat4 actor = alice_actor_matrix_scaled(Vec3{100, 200, 300}, 0, 2.0f);
    const NpcSphere world = npc_world_sphere(local, actor);
    CHECK_NEAR(world.center.x, 100.0, 1e-3);
    CHECK_NEAR(world.center.y, 200.0, 1e-3);
    CHECK_NEAR(world.center.z, 300.0 + 40.0, 1e-3);  // local +Z at scale 2, yaw 0 (-90 deg label)
    CHECK_NEAR(world.radius, 20.0, 1e-4);
}

TEST(me_camera_roll_projects_ue_axes_and_rotates_the_npc_frustum) {
    Camera c = looking_forward();
    c.x = 317.f;
    c.y = -902.f;
    c.z = 105.f;
    c.pitch = ue_rotator_to_radians(-4096);
    c.yaw = ue_rotator_to_radians(12288);
    for (int roll : {0, 2048, -8192, 16384, -18768, 32768, 65532}) {
        c.roll = ue_rotator_to_radians(roll);
        float m[16], f[3], r[3], u[3];
        camera_view_projection(c, kAspect, m);
        rot_axes(-4096, 12288, roll, f, r, u);
        const auto project = [&](const float* axis, int column) {
            return m[column] * axis[0] + m[4 + column] * axis[1] + m[8 + column] * axis[2];
        };
        CHECK_NEAR(project(f, 3), 1.f, .0001f);
        CHECK_NEAR(project(r, 0), 1.f / (kAspect * std::tan(c.fov_y * .5f)), .0001f);
        CHECK_NEAR(project(u, 1), 1.f / std::tan(c.fov_y * .5f), .0001f);
        CHECK_NEAR(project(r, 1), 0.f, .0001f);
        CHECK_NEAR(project(u, 0), 0.f, .0001f);
        const auto frustum = frustum_from_camera(c, kAspect);
        const auto offset = [&](const float* axis) {
            return Vec3{c.x + 100.f*f[0] + 80.f*axis[0], c.y + 100.f*f[1] + 80.f*axis[1],
                        c.z + 100.f*f[2] + 80.f*axis[2]};
        };
        CHECK(sphere_in_frustum(frustum, offset(r), 1.f));
        CHECK(!sphere_in_frustum(frustum, offset(u), 1.f));
    }
}

TEST(npc_frustum_keeps_the_view_and_drops_what_is_behind) {
    const Frustum f = frustum_from_camera(looking_forward(), kAspect);
    CHECK(sphere_in_frustum(f, Vec3{2000, 0, 0}, 50.0f));      // in front, on axis
    CHECK(!sphere_in_frustum(f, Vec3{-2000, 0, 0}, 50.0f));    // behind the camera
    CHECK(!sphere_in_frustum(f, Vec3{0, 0, 0}, 5.0f));         // inside the near plane
    CHECK(sphere_in_frustum(f, Vec3{0, 0, 0}, 40.0f));         // crosses the near plane
    CHECK(!sphere_in_frustum(f, Vec3{30000, 0, 0}, 50.0f));    // past the far plane
}

// A mirror 1000 ahead that shows the side of the camera, turned by some degrees: a thing is in it exactly when its image
// behind the mirror is in the picture of the camera, and the thing stands on the side that the mirror shows.
TEST(npc_frustum_keeps_what_a_mirror_shows) {
    const Frustum plain = frustum_from_camera(looking_forward(), kAspect);
    const float a = .3f, n[3] = {-std::cos(a), std::sin(a), 0}, d = -1000 * std::cos(a);
    Frustum f = plain;
    f.mirror(n, d);
    CHECK(!sphere_in_frustum(plain, {-2000, 0, 0}, 50.f));
    int seen = 0, only_mirror = 0;
    for (int i = 0; i < 4000; ++i) {
        const Vec3 at{float(i * 7919 % 12000) - 8000, float(i * 104729 % 9000) - 4500, float(i * 7331 % 4000) - 2000};
        const float side = n[0]*at.x + n[1]*at.y + n[2]*at.z - d;
        const Vec3 image{at.x - 2*side*n[0], at.y - 2*side*n[1], at.z - 2*side*n[2]};
        const float radius = float(i % 90);
        const bool main = sphere_in_frustum(plain, at, radius), shown = side >= -radius && sphere_in_frustum(plain, image, radius);
        CHECK(sphere_in_frustum(f, at, radius) == (main || shown));
        NpcPoseBounds pose;
        pose.include({at, radius});
        CHECK(pose.outside(f) == !(main || shown));
        seen += main || shown;
        only_mirror += shown && !main;
    }
    CHECK(seen > 200 && only_mirror > 100);
}

TEST(npc_frustum_keeps_a_sphere_straddling_the_edge) {
    const Frustum f = frustum_from_camera(looking_forward(), kAspect);
    const float radius = 40.0f;
    const float* n = f.plane[3];  // right plane, inward normal
    // Slide 2000 units ahead along the camera right axis until the point sits
    // exactly on the right plane, then step out along its outward normal.
    Vec3 base{2000, 0, 0};
    const float along = -(n[0] * base.x + n[1] * base.y + n[2] * base.z) / n[1];
    base.y += along;
    CHECK_NEAR(plane_distance(f, 3, base), 0.0, 1e-2);
    const Vec3 just_outside{base.x - n[0] * radius * 0.5f, base.y - n[1] * radius * 0.5f,
                            base.z - n[2] * radius * 0.5f};
    CHECK_NEAR(plane_distance(f, 3, just_outside), -radius * 0.5f, 1e-2);
    // Half a radius past the plane: still kept, the sphere crosses the edge.
    CHECK(sphere_in_frustum(f, just_outside, radius));
    const Vec3 clearly_outside{base.x - n[0] * radius * 1.5f, base.y - n[1] * radius * 1.5f,
                               base.z - n[2] * radius * 1.5f};
    CHECK(!sphere_in_frustum(f, clearly_outside, radius));
}

TEST(npc_skin_parallel_matches_serial) {
    AliceMesh mesh;
    AliceAnim anim;
    make_skinned_mesh(&mesh, &anim);
    std::vector<BoneXform> bind(mesh.bones.size());
    for (size_t i = 0; i < bind.size(); ++i) bind[i] = mesh.bones[i].ref;

    // Eight instances: two are the bind pose, the rest sample the clip at
    // different times and actor transforms.
    std::vector<NpcSkinJob> jobs(8);
    std::vector<std::vector<AliceDrawVertex>> serial(8), parallel(8);
    for (size_t i = 0; i < jobs.size(); ++i) {
        jobs[i].mesh = &mesh;
        jobs[i].bind = &bind;
        jobs[i].world = alice_actor_matrix_scaled(Vec3{float(i) * 100.0f, 0, 0},
                                                  int(i) * 4096, 1.0f + 0.05f * float(i));
        if (i >= 2) {
            jobs[i].clip = &anim;
            jobs[i].time = 0.13f * float(i);
        }
        serial[i].resize(mesh.vertices.size());
        parallel[i].assign(mesh.vertices.size(), AliceDrawVertex{});
        jobs[i].dst = parallel[i].data();
    }
    // Serial reference: exactly the loop this replaces.
    std::vector<BoneXform> pose;
    std::vector<Mat4> palette;
    for (size_t i = 0; i < jobs.size(); ++i) {
        const std::vector<BoneXform>* src = jobs[i].bind;
        if (jobs[i].clip) {
            alice_pose(mesh, *jobs[i].clip, jobs[i].time, true, false, &pose);
            src = &pose;
        }
        alice_skin_palette(mesh, *src, jobs[i].world, &palette);
        alice_skin_vertices_range(mesh, palette, serial[i].data(), 0, mesh.vertices.size());
    }
    for (unsigned lanes = 1; lanes <= 3; ++lanes) {
        SkinWorkers workers(lanes);
        CHECK_EQ(workers.participants(), lanes);
        for (auto& v : parallel) v.assign(mesh.vertices.size(), AliceDrawVertex{});
        workers.skin_npcs(jobs);
        for (size_t i = 0; i < jobs.size(); ++i)
            CHECK(std::memcmp(serial[i].data(), parallel[i].data(),
                              serial[i].size() * sizeof(AliceDrawVertex)) == 0);
    }
    // A null dst job is skipped and does not disturb the others.
    jobs[3].dst = nullptr;
    SkinWorkers workers(3);
    workers.skin_npcs(jobs);
    for (size_t i = 0; i < jobs.size(); ++i) {
        if (i == 3) continue;
        CHECK(std::memcmp(serial[i].data(), parallel[i].data(),
                          serial[i].size() * sizeof(AliceDrawVertex)) == 0);
    }
}

// The game loop used to run two dispatches per frame (Alice and her outfits,
// then the level's rows), each with its own wake and barrier, and copied every
// skinned outfit vertex into the renderer's buffer afterwards. One item list now
// covers the whole frame: this checks that the merged dispatch, with the outfits
// writing straight into their destination, produces exactly the two-call result.
TEST(alice_outfits_and_rows_share_one_dispatch) {
    AliceMesh body, outfit;
    AliceAnim anim;
    make_skinned_mesh(&body, &anim);
    make_skinned_mesh(&outfit, &anim);
    // Synthesised bind normals: the skin's normal word is part of the comparison.
    for (AliceMesh* mesh : {&body, &outfit}) {
        mesh->bind_normals.assign(mesh->vertices.size() * 4, 128);
        for (size_t i = 0; i < mesh->vertices.size(); ++i) mesh->bind_normals[i * 4 + 2] = 200;
    }
    body.bind_world.resize(body.bones.size());
    for (size_t i = 0; i < body.bones.size(); ++i)
        body.bind_world[i] = i == 0 ? body.bones[0].ref
                                    : xform_mul(body.bind_world[i - 1], body.bones[i].ref);
    outfit.bind_world = body.bind_world;

    SkelMesh skel;
    skel.bones.resize(body.bones.size());
    for (size_t i = 0; i < skel.bones.size(); ++i) {
        skel.bones[i].parent = body.bones[i].parent;
        skel.bones[i].ref = body.bones[i].ref;
    }
    for (const AliceVertex& v : body.vertices) {
        SkelVertex s;
        s.pos = v.pos;
        s.u = float(v.u);
        s.v = float(v.v);
        for (int k = 0; k < 4; ++k) { s.bone[k] = v.bone[k]; s.weight[k] = v.weight[k]; }
        skel.vertices.push_back(s);
    }
    std::vector<BoneXform> pose(skel.bones.size());
    for (size_t i = 0; i < pose.size(); ++i) {
        pose[i] = skel.bones[i].ref;
        const float a = 0.3f * float(i + 1);
        pose[i].rot = Quat{0.0f, 0.0f, std::sin(a), std::cos(a)};
    }

    std::vector<BoneXform> bind(outfit.bones.size());
    for (size_t i = 0; i < bind.size(); ++i) bind[i] = outfit.bones[i].ref;
    std::vector<NpcSkinJob> jobs(4);
    std::vector<std::vector<AliceDrawVertex>> row_dst(4);
    for (size_t i = 0; i < jobs.size(); ++i) {
        jobs[i].mesh = &outfit;
        jobs[i].bind = &bind;
        jobs[i].world = alice_actor_matrix_scaled(Vec3{float(i) * 90.0f, 10.0f, 0},
                                                  int(i) * 3000, 1.0f);
        if (i & 1) { jobs[i].clip = &anim; jobs[i].time = 0.21f * float(i); }
        row_dst[i].assign(outfit.vertices.size(), AliceDrawVertex{});
        jobs[i].dst = row_dst[i].data();
        jobs[i].write_normals = (i != 1);  // one row keeps its previous normal word
    }
    const Mat4 world = alice_actor_matrix(Vec3{500, 20, 500}, 1234);
    const size_t body_count = skel.vertices.size();
    const size_t outfit_count = outfit.vertices.size();

    // Reference: the two dispatches the game loop ran, then the outfit copy.
    std::vector<AliceDrawVertex> ref_body(body_count), ref_outfit(outfit_count);
    std::vector<std::vector<AliceDrawVertex>> ref_rows(row_dst.size());
    for (bool normals : {true, false}) {
        std::vector<OutfitState> ref_outfits(1);
        ref_outfits[0].mesh = outfit;
        ref_outfits[0].ok = true;
        outfit_attach(body, &ref_outfits[0]);
        std::fill(ref_body.begin(), ref_body.end(), AliceDrawVertex{});
        SkinWorkers one(1);
        one.draw(&skel, pose, body, world, ref_body.data(), body_count, &ref_outfits, normals);
        ref_outfit = ref_outfits[0].vertices;
        one.skin_npcs(jobs);
        ref_rows = row_dst;

        for (unsigned lanes = 1; lanes <= 3; ++lanes) {
            SkinWorkers workers(lanes);
            std::vector<AliceDrawVertex> got_body(body_count), got_outfit(outfit_count);
            std::vector<OutfitState> got_outfits(1);
            got_outfits[0].mesh = outfit;
            got_outfits[0].ok = true;
            outfit_attach(body, &got_outfits[0]);
            // Straight into the destination the renderer hands the game loop.
            got_outfits[0].dst = got_outfit.data();
            got_outfits[0].dst_capacity = outfit_count;
            for (size_t i = 0; i < jobs.size(); ++i)
                std::fill(row_dst[i].begin(), row_dst[i].end(), AliceDrawVertex{});
            workers.draw(&skel, pose, body, world, got_body.data(), body_count, &got_outfits,
                         normals, &jobs);
            CHECK(std::memcmp(got_body.data(), ref_body.data(),
                              body_count * sizeof(AliceDrawVertex)) == 0);
            CHECK(std::memcmp(got_outfit.data(), ref_outfit.data(),
                              outfit_count * sizeof(AliceDrawVertex)) == 0);
            CHECK(got_outfits[0].vertices.empty());  // never took the copy path
            for (size_t i = 0; i < jobs.size(); ++i)
                CHECK(std::memcmp(row_dst[i].data(), ref_rows[i].data(),
                                  row_dst[i].size() * sizeof(AliceDrawVertex)) == 0);
        }
    }
}

TEST(npc_pose_bounds_preserve_tangent_and_invalid_bones) {
    Frustum f{};
    f.plane[0][0] = 1.f;
    NpcPoseBounds bounds;
    CHECK(!bounds.outside(f));
    bounds.include({{-200, 1, 0}, 4.f});
    bounds.include({{-180, 2, 1}, 5.f});
    CHECK(bounds.outside(f));
    f.plane[0][3] = 175.f;
    CHECK(!bounds.outside(f));
    f.plane[0][3] = 0.f;
    bounds.include({{NAN, 1, 0}, 1.f});
    CHECK(!bounds.outside(f));
    for (int sign : {-1, 1}) {
        for (int i = 0; i < 200; ++i) {
            NpcPoseBounds group;
            f.plane[0][0] = sign * 2.f;
            f.plane[0][1] = -1.f;
            f.plane[0][3] = float(i - 100);
            bool visible = false;
            for (int j = 0; j < 20; ++j) {
                const NpcSphere bone{{float(j), float(j % 3), 0.f}, float(j % 5)};
                group.include(bone);
                visible |= sphere_in_frustum(f, bone.center, bone.radius);
            }
            CHECK(!visible || !group.outside(f));
        }
    }
}

namespace {
struct TwoWeapons {
    struct Mesh { std::vector<int> vertices; };
    std::vector<Mesh> npcs{{std::vector<int>(4)}, {std::vector<int>(9)}};
    std::vector<size_t> rows{4, 4};
    int held = 0;
    std::vector<size_t> draw_capacities() const { return rows; }
    int draw_mesh(size_t slot) const { return slot ? held : -1; }
};
}

// The zone after the lobby of chapter 9 has a larger weapon, and the tools wrote it into the row of the zone before.
TEST(skin_rows_of_a_tool_follow_the_weapons_of_the_next_zone) {
    TwoWeapons cast;
    amr::vita::SkinRows rows;
    CHECK(rows.fit(cast));
    CHECK(!rows.fit(cast));
    cast.held = 1;
    bool refused = false;
    try { rows.fit(cast); } catch (const std::runtime_error&) { refused = true; }
    CHECK(refused);  // the row did not grow with the weapon
    cast.rows = {4, 9, 9};
    CHECK(rows.fit(cast));
    CHECK_EQ(rows.size(), 3u);
    CHECK_EQ(rows[1].size(), 9u);
    CHECK(rows.outputs()[1] == rows[1].data());
}

TEST(npc_skin_empty_dispatch_clears_previous_load) {
    AliceMesh mesh;
    AliceAnim anim;
    make_skinned_mesh(&mesh, &anim);
    std::vector<AliceDrawVertex> out(mesh.vertices.size());
    NpcSkinJob row;
    row.mesh = &mesh;
    row.dst = out.data();
    row.world = alice_actor_matrix({}, 0);
    SkinWorkers pool(2);
    pool.skin_npcs({row});
    CHECK_EQ(pool.lane_load(0), mesh.vertices.size());
    pool.skin_npcs({NpcSkinJob{}});
    CHECK_EQ(pool.lane_load(0), 0u);
    CHECK_EQ(pool.lane_load(1), 0u);
}
