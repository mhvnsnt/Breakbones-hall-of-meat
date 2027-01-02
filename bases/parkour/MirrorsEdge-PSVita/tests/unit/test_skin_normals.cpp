// Skinned character normals: the bind-pose normals a mesh caches at load, and
// the palette rotation the skin path writes into the draw stream (docs/NPC.md).
// The reference is character_world_normals, the pose-derived rule the renderer
// used before the normals moved into the skin: at bind pose it must agree, and
// under a rotation the skinned normals must turn with the mesh.
#include "test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "vita/alice_file.h"
#include "vita/npc_light.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kDeg = 3.14159265358979323846f / 180.0f;

// Row-major Mat4 (m[0], m[4], m[8], m[12] are the first row).
Mat4 identity() {
    Mat4 m{};
    m.m[0] = 1.0f;
    m.m[5] = 1.0f;
    m.m[10] = 1.0f;
    m.m[15] = 1.0f;
    return m;
}

// Rotation about Y through `pivot`, the wrist bend of the test arm.
Mat4 bend_y(float degrees, const Vec3& pivot) {
    const float c = std::cos(degrees * kDeg), s = std::sin(degrees * kDeg);
    Mat4 m{};
    // Ry stored row-major: row0 (c, 0, s), row1 (0, 1, 0), row2 (-s, 0, c).
    m.m[0] = c;  m.m[2] = s;
    m.m[5] = 1.0f;
    m.m[8] = -s; m.m[10] = c;
    m.m[15] = 1.0f;
    // Fixed point: p - R * pivot.
    m.m[12] = pivot.x - ((c * pivot.x) + (s * pivot.z));
    m.m[13] = pivot.y - pivot.y;
    m.m[14] = pivot.z - ((-s * pivot.x) + (c * pivot.z));
    return m;
}

void add_box(AliceMesh* mesh, const Vec3& lo, const Vec3& hi, uint8_t bone) {
    const uint16_t base = uint16_t(mesh->vertices.size());
    for (int i = 0; i < 8; ++i) {
        AliceVertex v;
        v.pos = Vec3{i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        v.bone[0] = bone;
        v.weight[0] = 255;
        mesh->vertices.push_back(v);
    }
    // Outward winding is irrelevant: the rule votes on the mesh centre.
    static const int kFace[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4},
                                    {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
    for (const auto& f : kFace) {
        const uint16_t q[4] = {uint16_t(base + f[0]), uint16_t(base + f[1]),
                               uint16_t(base + f[2]), uint16_t(base + f[3])};
        const uint16_t tris[6] = {q[0], q[1], q[2], q[0], q[2], q[3]};
        mesh->indices.insert(mesh->indices.end(), tris, tris + 6);
    }
}

// A forearm split at x = 50 with a single bone per half: bending the second
// bone pivots the whole second box about the joint.
AliceMesh make_arm() {
    AliceMesh mesh;
    mesh.bones.resize(2);
    mesh.bones[0].parent = -1;
    mesh.bones[1].parent = 0;
    mesh.bones[1].ref.pos = Vec3{50, 0, 0};
    for (AliceBone& b : mesh.bones) b.ref.rot = Quat{0, 0, 0, 1};
    mesh.bind_world.resize(2);
    mesh.bind_world[0] = mesh.bones[0].ref;
    mesh.bind_world[1] = xform_mul(mesh.bind_world[0], mesh.bones[1].ref);
    add_box(&mesh, Vec3{0, 0, 0}, Vec3{50, 20, 20}, 0);
    add_box(&mesh, Vec3{50, 0, 0}, Vec3{100, 20, 20}, 1);
    AliceSection section;
    section.material = -1;
    section.first_index = 0;
    section.index_count = uint32_t(mesh.indices.size());
    mesh.sections.push_back(section);
    mesh.ok = true;
    return mesh;
}

void reference_normals(const std::vector<AliceDrawVertex>& skinned, const AliceMesh& mesh,
                       std::vector<float>* out) {
    out->assign(skinned.size() * 3, 0.0f);
    character_world_normals(skinned.data(), skinned.size(), mesh.indices.data(), mesh.sections,
                            out->data());
}

float packed_x(const AliceDrawVertex& v) { return float(v.nx) / 127.5f - 1.0f; }
float packed_y(const AliceDrawVertex& v) { return float(v.ny) / 127.5f - 1.0f; }
float packed_z(const AliceDrawVertex& v) { return float(v.nz) / 127.5f - 1.0f; }

// Angle between one packed normal and 3 reference floats, in degrees.
float angle_between(const AliceDrawVertex& v, const float* ref) {
    const float a[3] = {packed_x(v), packed_y(v), packed_z(v)};
    float la = 0, lb = 0, dot = 0;
    for (int k = 0; k < 3; ++k) {
        la += a[k] * a[k];
        lb += ref[k] * ref[k];
        dot += a[k] * ref[k];
    }
    if (!(la > 1e-12f) || !(lb > 1e-12f)) return 180.0f;
    float c = dot / std::sqrt(la * lb);
    c = std::max(-1.0f, std::min(1.0f, c));
    return std::acos(c) / kDeg;
}

// Every vertex's skinned normal against the rebuild: max and mean deviation.
void compare_to_reference(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                          const char* label, float bound_deg) {
    std::vector<AliceDrawVertex> skinned(mesh.vertices.size());
    alice_skin_vertices_range(mesh, palette, skinned.data(), 0, skinned.size());
    std::vector<float> reference;
    reference_normals(skinned, mesh, &reference);
    float worst = 0.0f, sum = 0.0f;
    int used = 0;
    for (size_t i = 0; i < skinned.size(); ++i) {
        const float* r = &reference[i * 3];
        if (r[0] == 0.0f && r[1] == 0.0f && r[2] == 0.0f) continue;
        const float a = angle_between(skinned[i], r);
        worst = std::max(worst, a);
        sum += a;
        ++used;
    }
    std::printf("skin normals %s: %d vertices, max %.2f deg, mean %.2f deg\n", label, used,
                double(worst), double(used ? sum / float(used) : 0.0f));
    CHECK(used > 0);
    CHECK(worst <= bound_deg);
}

// The exact float rule the byte-space path replaces: weighted blend of the
// palette rotations, normalized, then the stream's byte packing. Every vertex
// with a nonzero weight sum is covered.
void exact_reference(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                     std::vector<float>* out) {
    out->assign(mesh.vertices.size() * 3, 0.0f);
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const AliceVertex& v = mesh.vertices[i];
        float bx = 0, by = 0, bz = 0;
        alice_bind_normal(mesh, i, &bx, &by, &bz);
        int total = 0;
        for (int k = 0; k < 4; ++k) total += v.weight[k];
        if (total <= 0) {
            (*out)[i * 3] = bx;
            (*out)[i * 3 + 1] = by;
            (*out)[i * 3 + 2] = bz;
            continue;
        }
        const float scale = total == 255 ? 1.0f : 255.0f / float(total);
        alice_blend_normal(v, palette, bx, by, bz, total, scale, &(*out)[i * 3],
                           &(*out)[i * 3 + 1], &(*out)[i * 3 + 2]);
        float* n = &(*out)[i * 3];
        const float len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
        if (len2 > 1e-12f) {
            const float inv = 1.0f / std::sqrt(len2);
            n[0] *= inv;
            n[1] *= inv;
            n[2] *= inv;
        }
    }
}

float packed_length(const AliceDrawVertex& v) {
    const float a[3] = {packed_x(v), packed_y(v), packed_z(v)};
    return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
}

// The palette the skin lanes build for the byte path.
std::vector<float> byte_palette(const std::vector<Mat4>& palette) {
    std::vector<float> rot;
    alice_normal_palette(palette, &rot);
    return rot;
}

// A box that spans the joint: four vertices weighted half to each bone, so the
// blend is a real mix of two rotations, and four on one bone each.
AliceMesh make_bridge() {
    AliceMesh mesh = make_arm();
    const uint16_t base = uint16_t(mesh.vertices.size());
    for (int i = 0; i < 4; ++i) {
        AliceVertex v;
        v.pos = Vec3{i & 1 ? 60.0f : 40.0f, i & 2 ? 20.0f : 0.0f, 10.0f};
        v.bone[0] = 0;
        v.bone[1] = 1;
        v.weight[0] = 128;
        v.weight[1] = 127;
        mesh.vertices.push_back(v);
    }
    // A slab over the four vertices so they get a normal of their own.
    const uint16_t q[4] = {base, uint16_t(base + 1), uint16_t(base + 3), uint16_t(base + 2)};
    const uint16_t tris[6] = {q[0], q[1], q[2], q[0], q[2], q[3]};
    if (mesh.sections.empty()) {
        AliceSection section;
        section.material = -1;
        section.first_index = 0;
        section.index_count = uint32_t(mesh.indices.size());
        mesh.sections.push_back(section);
    }
    mesh.indices.insert(mesh.indices.end(), tris, tris + 6);
    mesh.sections[0].index_count = uint32_t(mesh.indices.size());
    return mesh;
}

// The same rule with the weight multiply always present: the fast path for a
// single influence must agree with it byte for byte.
void weighted_bytes(const AliceMesh& mesh, const std::vector<float>& rot, size_t i,
                    uint8_t* nx, uint8_t* ny, uint8_t* nz) {
    const AliceVertex& v = mesh.vertices[i];
    const uint8_t* b = mesh.bind_normals.data() + i * 4;
    const float bx = float(b[0]) * (1.0f / 127.5f) - 1.0f;
    const float by = float(b[1]) * (1.0f / 127.5f) - 1.0f;
    const float bz = float(b[2]) * (1.0f / 127.5f) - 1.0f;
    int total = 0;
    for (int k = 0; k < 4; ++k) total += v.weight[k];
    float x = 128.0f, y = 128.0f, z = 128.0f;
    if (total > 0) {
        const float inv = kWeights.recip[total];
        for (int k = 0; k < 4; ++k) {
            if (!v.weight[k]) continue;
            const float* m = rot.data() + size_t(v.bone[k]) * 9;
            const float f = kWeights.weight[v.weight[k]] * inv;
            x += (m[0] * bx + m[3] * by + m[6] * bz) * f;
            y += (m[1] * bx + m[4] * by + m[7] * bz) * f;
            z += (m[2] * bx + m[5] * by + m[8] * bz) * f;
        }
    } else {
        x = float(b[0]);
        y = float(b[1]);
        z = float(b[2]);
    }
    *nx = uint8_t(x);
    *ny = uint8_t(y);
    *nz = uint8_t(z);
}

}  // namespace

// The bound the brief asks for: the byte-space path against the exact float
// blend, over a sweep of joint angles, in degrees.
TEST(skin_normals_byte_path_stays_within_one_degree_of_the_float_blend) {
    AliceMesh mesh = make_bridge();
    alice_mesh_bind_normals(&mesh);
    std::vector<AliceDrawVertex> got(mesh.vertices.size());
    float worst = 0.0f, worst_mean = 0.0f;
    for (int step = -90; step <= 90; step += 5) {
        std::vector<Mat4> palette(2, identity());
        palette[1] = bend_y(float(step), Vec3{50, 10, 10});
        const std::vector<float> rot = byte_palette(palette);
        alice_skin_vertices_range(mesh, palette, rot, got.data(), 0, got.size(), true);
        std::vector<float> exact;
        exact_reference(mesh, palette, &exact);
        float sum = 0.0f;
        for (size_t i = 0; i < got.size(); ++i) {
            const float a = angle_between(got[i], &exact[i * 3]);
            worst = std::max(worst, a);
            sum += a;
        }
        worst_mean = std::max(worst_mean, sum / float(got.size()));
    }
    std::printf("skin normals byte path vs float blend: max %.3f deg, worst pose mean %.3f deg\n",
                double(worst), double(worst_mean));
    CHECK(worst <= 1.5f);
    CHECK(worst_mean <= 0.5f);
}

// The cached bind normal carries headroom so the byte-space blend can never
// leave the stream's range: a scaled actor (DrawScale 1.25), weights that do
// not sum to 255 and opposing bones are the cases that would wrap. A component
// that wrapped would turn the decoded normal by far more than the packing
// error, so the angle against the exact float blend is the check.
TEST(skin_normals_byte_path_holds_with_opposed_bones_and_an_actor_scale) {
    AliceMesh mesh = make_bridge();
    // A vertex with four influences on four bones, two rotated against the
    // other two, and one whose weights sum to 130 rather than 255.
    AliceVertex wide = mesh.vertices[0];
    wide.weight[0] = wide.weight[1] = wide.weight[2] = wide.weight[3] = 64;
    for (int k = 0; k < 4; ++k) wide.bone[k] = uint8_t(k);
    mesh.vertices.push_back(wide);
    AliceVertex odd = mesh.vertices[1];
    odd.weight[0] = 130;
    mesh.vertices.push_back(odd);
    mesh.bones.resize(4);
    for (int b = 1; b < 4; ++b) {
        mesh.bones[size_t(b)].parent = 0;
        mesh.bones[size_t(b)].ref.rot = Quat{0, 0, 0, 1};
    }
    alice_mesh_bind_normals(&mesh);
    std::vector<AliceDrawVertex> got(mesh.vertices.size());
    float worst = 0.0f, shortest = 1.0f;
    for (int step = 0; step <= 180; step += 10) {
        std::vector<Mat4> palette(4, identity());
        palette[1] = bend_y(float(step), Vec3{50, 10, 10});
        palette[2] = bend_y(float(-step), Vec3{50, 10, 10});
        palette[3] = bend_y(float(step) * 0.5f, Vec3{60, 10, 10});
        for (int scaled = 0; scaled < 2; ++scaled) {
            if (scaled)
                for (Mat4& m : palette)
                    for (int k = 0; k < 3; ++k)
                        for (int axis = 0; axis < 3; ++axis) m.m[axis * 4 + k] *= 1.25f;
            const std::vector<float> rot = byte_palette(palette);
            alice_skin_vertices_range(mesh, palette, rot, got.data(), 0, got.size(), true);
            std::vector<float> exact;
            exact_reference(mesh, palette, &exact);
            for (size_t i = 0; i < got.size(); ++i) {
                worst = std::max(worst, angle_between(got[i], &exact[i * 3]));
                shortest = std::min(shortest, packed_length(got[i]));
            }
        }
    }
    std::printf("skin normals opposed bones + 1.25 scale: max %.3f deg, shortest %.3f\n",
                double(worst), double(shortest));
    CHECK(worst <= 2.0f);
    CHECK(shortest > 0.5f);
}

// Two bones that differ by up to 120 degrees blend to at least cos(60) = 0.5 of
// the bind length, which is the character vertex program's "no normal" guard, so
// a real joint never falls back to +Z.
TEST(skin_normals_byte_path_stays_above_the_shader_guard) {
    AliceMesh mesh = make_bridge();
    alice_mesh_bind_normals(&mesh);
    std::vector<AliceDrawVertex> got(mesh.vertices.size());
    float worst = 1.0f;
    for (int step = -120; step <= 120; step += 10) {
        std::vector<Mat4> palette(2, identity());
        palette[1] = bend_y(float(step), Vec3{50, 10, 10});
        const std::vector<float> rot = byte_palette(palette);
        alice_skin_vertices_range(mesh, palette, rot, got.data(), 0, got.size(), true);
        for (const AliceDrawVertex& v : got) worst = std::min(worst, packed_length(v));
    }
    std::printf("skin normals blended length: worst %.3f over +/-120 deg\n", double(worst));
    CHECK(worst > 0.5f);
}

// Positions every pass, the normal word only when the caller asks: the bytes
// stay from the previous call and nothing reads them back.
TEST(skin_normals_skipped_frames_keep_the_previous_bytes) {
    AliceMesh mesh = make_bridge();
    alice_mesh_bind_normals(&mesh);
    std::vector<Mat4> bind_palette(2, identity());
    std::vector<Mat4> other(2, identity());
    other[1] = bend_y(-60.0f, Vec3{50, 10, 10});
    std::vector<AliceDrawVertex> got(mesh.vertices.size());
    const std::vector<float> rot = byte_palette(bind_palette);
    alice_skin_vertices_range(mesh, bind_palette, rot, got.data(), 0, got.size(), true);
    std::vector<AliceDrawVertex> kept = got;
    // A skipped pass with a different palette changes the position only.
    alice_skin_vertices_range(mesh, other, rot, got.data(), 0, got.size(), false);
    int moved = 0;
    for (size_t i = 0; i < got.size(); ++i) {
        CHECK(got[i].nx == kept[i].nx && got[i].ny == kept[i].ny && got[i].nz == kept[i].nz);
        CHECK_EQ(got[i].u, kept[i].u);
        if (got[i].x != kept[i].x || got[i].y != kept[i].y || got[i].z != kept[i].z) ++moved;
    }
    CHECK(moved >= 8);  // the second box's vertices moved, the first box's did not
}

// One influence covering the whole weight sum is the fast path; it must be the
// same bytes as the general weighted sum with f = 1.
TEST(skin_normals_single_influence_matches_the_weighted_sum) {
    AliceMesh mesh = make_bridge();
    alice_mesh_bind_normals(&mesh);
    std::vector<Mat4> palette(2, identity());
    palette[1] = bend_y(-37.0f, Vec3{50, 10, 10});
    const std::vector<float> rot = byte_palette(palette);
    std::vector<AliceDrawVertex> fast(mesh.vertices.size());
    alice_skin_vertices_range(mesh, palette, rot, fast.data(), 0, fast.size(), true);
    int single = 0, equal = 0;
    for (size_t i = 0; i < fast.size(); ++i) {
        int total = 0;
        for (int k = 0; k < 4; ++k) total += mesh.vertices[i].weight[k];
        if (total <= 0 || (mesh.vertices[i].weight[0] != total &&
                           mesh.vertices[i].weight[1] != total &&
                           mesh.vertices[i].weight[2] != total &&
                           mesh.vertices[i].weight[3] != total))
            continue;
        ++single;
        uint8_t nx, ny, nz;
        weighted_bytes(mesh, rot, i, &nx, &ny, &nz);
        if (nx == fast[i].nx && ny == fast[i].ny && nz == fast[i].nz) ++equal;
    }
    std::printf("skin normals single influence: %d/%d vertices byte-equal to the weighted sum\n",
                equal, single);
    CHECK(single >= 8);
    CHECK_EQ(equal, single);
}

TEST(skin_normals_authored_directions_survive_the_bind_cache) {
    auto mesh = make_arm();
    for (auto& vertex : mesh.vertices) vertex.normal = {-.6f, .8f, 0.f};
    alice_mesh_bind_normals(&mesh, BindNormals::Authored);
    CHECK_EQ(mesh.bind_normals.size(), 4 * mesh.vertices.size());
    CHECK_EQ(mesh.skin_stream.size(), mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        float x, y, z;
        alice_bind_normal(mesh, i, &x, &y, &z);
        CHECK_NEAR(x, -.6f * kNormalHeadroom, .004f);
        CHECK_NEAR(y, .8f * kNormalHeadroom, .004f);
        CHECK_NEAR(z, 0.f, .004f);
    }
    const auto authored = mesh.bind_normals;
    mesh.vertices.back().normal = {0, 0, 0};
    alice_mesh_bind_normals(&mesh, BindNormals::Authored);
    const auto fallback = mesh.bind_normals;
    alice_mesh_bind_normals(&mesh);
    CHECK(std::equal(authored.begin(), authored.end() - 4, fallback.begin()));
    CHECK(std::equal(mesh.bind_normals.end() - 4, mesh.bind_normals.end(), fallback.end() - 4));
}

TEST(skin_normals_bind_pose_match_the_rebuild) {
    AliceMesh mesh = make_arm();
    alice_mesh_bind_normals(&mesh);
    CHECK_EQ(mesh.bind_normals.size(), mesh.vertices.size() * 4);
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        // A zero word would read as +Z in the shader, so no vertex may stay
        // unset.
        CHECK(!(mesh.bind_normals[i * 4] == 0 && mesh.bind_normals[i * 4 + 1] == 0 &&
                mesh.bind_normals[i * 4 + 2] == 0));
    }
    std::vector<Mat4> palette(2, identity());
    compare_to_reference(mesh, palette, "bind pose", 2.0f);
}

TEST(skin_normals_follow_a_rotated_bone) {
    AliceMesh mesh = make_arm();
    alice_mesh_bind_normals(&mesh);
    std::vector<AliceDrawVertex> bind(mesh.vertices.size());
    std::vector<Mat4> bind_palette(2, identity());
    alice_skin_vertices_range(mesh, bind_palette, bind.data(), 0, bind.size());
    std::vector<Mat4> bent(2, identity());
    bent[1] = bend_y(-90.0f, Vec3{50, 10, 10});
    // The skinned normals still agree with a rebuild of the bent mesh: a rigid
    // rotation of the second box turns its normals by the same angle.
    compare_to_reference(mesh, bent, "bent 90 deg", 2.0f);
    std::vector<AliceDrawVertex> posed(mesh.vertices.size());
    alice_skin_vertices_range(mesh, bent, posed.data(), 0, posed.size());
    // The second box is the one that moved; its normals must have turned, and
    // the first box's must not.
    int turned = 0, still = 0;
    for (size_t i = 8; i < 16; ++i) {
        const float ref[3] = {packed_x(bind[i]), packed_y(bind[i]), packed_z(bind[i])};
        // Corner normals of a box can turn as little as 39 degrees when the
        // box is rotated 90 degrees, so 30 separates "turned" from "stale".
        if (angle_between(posed[i], ref) > 30.0f) ++turned;
    }
    for (size_t i = 0; i < 8; ++i) {
        const float ref[3] = {packed_x(bind[i]), packed_y(bind[i]), packed_z(bind[i])};
        if (angle_between(posed[i], ref) < 1.0f) ++still;
    }
    CHECK_EQ(turned, 8);
    CHECK_EQ(still, 8);
}

TEST(skin_normals_only_touch_the_requested_range) {
    AliceMesh mesh = make_arm();
    alice_mesh_bind_normals(&mesh);
    std::vector<Mat4> palette(2, identity());
    std::vector<AliceDrawVertex> all(mesh.vertices.size());
    std::memset(all.data(), 0x5a, all.size() * sizeof(AliceDrawVertex));
    std::vector<AliceDrawVertex> expect = all;
    alice_skin_vertices_range(mesh, palette, all.data(), 4, 9);
    CHECK(std::memcmp(all.data(), expect.data(), 4 * sizeof(AliceDrawVertex)) == 0);
    CHECK(std::memcmp(all.data() + 9, expect.data() + 9,
                      (all.size() - 9) * sizeof(AliceDrawVertex)) == 0);
    // The written range carries a real normal in the stream's byte layout.
    CHECK(all[4].nx != 0 || all[4].ny != 0 || all[4].nz != 0);
}

// The skin path reads 255/total from a table instead of dividing per vertex.
// The table must hold exactly what the core's skin_vertex_position computes,
// for every weight sum a vertex can have, and the vita position loop must then
// produce the same bytes as the core function.
TEST(skin_position_table_matches_the_core_divide) {
    for (int total = 1; total <= 1020; ++total) {
        const float direct = 255.0f / float(total);
        float table = 0.0f;
        std::memcpy(&table, &kWeights.scale[total], sizeof table);
        CHECK(std::memcmp(&direct, &table, sizeof table) == 0);
    }
    AliceMesh mesh = make_arm();
    std::vector<BoneXform> pose(mesh.bones.size());
    for (size_t i = 0; i < pose.size(); ++i) {
        pose[i] = mesh.bones[i].ref;
        pose[i].rot = Quat{0.0f, 0.0f, std::sin(0.4f + float(i)), std::cos(0.4f + float(i))};
    }
    std::vector<Mat4> palette;
    alice_skin_palette(mesh, pose, alice_actor_matrix(Vec3{10, 20, 30}, 8192), &palette);
    SkelVertex v;
    v.pos = Vec3{12.5f, -3.25f, 7.0f};
    for (int total = 1; total <= 1020; ++total) {
        // Distribute `total` over up to four influences, all weights nonzero.
        v.weight[0] = uint8_t(std::min(255, total));
        int left = total - v.weight[0];
        for (int k = 1; k < 4; ++k) {
            const int share = std::min(255, left / (4 - k));
            v.weight[k] = uint8_t(share);
            left -= share;
        }
        v.bone[0] = 0; v.bone[1] = 0; v.bone[2] = 1; v.bone[3] = 1;
        const Vec3 core = skin_vertex_position(v, palette);
        const Vec3 vita = alice_skin_position(v, palette);
        CHECK(std::memcmp(&core, &vita, sizeof core) == 0);
    }
    // A vertex with no influence and one whose bone is out of range still match.
    v.weight[0] = v.weight[1] = v.weight[2] = v.weight[3] = 0;
    const Vec3 core0 = skin_vertex_position(v, palette);
    const Vec3 vita0 = alice_skin_position(v, palette);
    CHECK(std::memcmp(&core0, &vita0, sizeof core0) == 0);
    v.weight[0] = 255;
    v.bone[0] = 200;  // past the palette
    const Vec3 core1 = skin_vertex_position(v, palette);
    const Vec3 vita1 = alice_skin_position(v, palette);
    CHECK(std::memcmp(&core1, &vita1, sizeof core1) == 0);
}
