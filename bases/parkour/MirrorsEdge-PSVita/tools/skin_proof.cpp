// Real-data byte proof and benchmark against the 41d1664 drawing algorithms.
// All fixtures remain external; missing required data is a hard failure.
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
#include "core/animtree.h"
#include "core/detmath.h"
#include "core/game.h"
#include "core/package.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/world.h"
#include "vita/camera.h"
#include "vita/npc_cull.h"
#include "vita/npc_file.h"
#include "vita/npc_light.h"
#include "vita/skin_workers.h"
using namespace amr;
using namespace amr::vita;
namespace {
uint16_t half_bits(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof x);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = int32_t((x >> 23) & 0xff) - 127;
    uint32_t mant = x & 0x7fffffu;
    if (exp > 15) return uint16_t(sign | 0x7c00u);
    if (exp < -24) return uint16_t(sign);
    if (exp < -14) {
        mant |= 0x800000u;
        const int shift = -14 - exp;
        uint32_t h = mant >> (13 + shift);
        if ((mant >> (12 + shift)) & 1u) ++h;
        return uint16_t(sign | h);
    }
    uint32_t h = (uint32_t(exp + 15) << 10) | (mant >> 13);
    if ((mant >> 12) & 1u) ++h;
    return uint16_t(sign | h);
}

uint8_t reference_pack(float c) {
    float b = c * 127.5f + 127.5f;
    if (b < 0.0f) b = 0.0f;
    if (b > 255.0f) b = 255.0f;
    return uint8_t(b + 0.5f);
}

// Independent float implementation of the skinned normal: same weights and
// scale as the position blend, rotate, normalize, pack.
void reference_normal(const AliceMesh& mesh, const std::vector<Mat4>& palette, size_t i, int total,
                      uint8_t* nx_out, uint8_t* ny_out, uint8_t* nz_out) {
    const uint8_t* b = mesh.bind_normals.data() + i * 4;
    const float bv[3] = {float(b[0]) * (1.0f / 127.5f) - 1.0f,
                         float(b[1]) * (1.0f / 127.5f) - 1.0f,
                         float(b[2]) * (1.0f / 127.5f) - 1.0f};
    const AliceVertex& v = mesh.vertices[i];
    float n[3] = {bv[0], bv[1], bv[2]};
    if (total > 0) {
        n[0] = n[1] = n[2] = 0.0f;
        const float scale = total == 255 ? 1.0f : 255.0f / float(total);
        for (int k = 0; k < 4; ++k) {
            const int w = v.weight[k];
            if (!w || v.bone[k] >= palette.size()) continue;
            const Mat4& m = palette[v.bone[k]];
            const float f = float(w) * scale / 255.0f;
            n[0] += (m.m[0] * bv[0] + m.m[4] * bv[1] + m.m[8] * bv[2]) * f;
            n[1] += (m.m[1] * bv[0] + m.m[5] * bv[1] + m.m[9] * bv[2]) * f;
            n[2] += (m.m[2] * bv[0] + m.m[6] * bv[1] + m.m[10] * bv[2]) * f;
        }
    }
    const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (len > 1e-6f)
        for (int k = 0; k < 3; ++k) n[k] /= len;
    *nx_out = reference_pack(n[0]);
    *ny_out = reference_pack(n[1]);
    *nz_out = reference_pack(n[2]);
}

void reference_alice_skin(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                         std::vector<AliceDrawVertex>* out) {
    out->resize(mesh.vertices.size());
    // Positions are recomputed here; the normal bytes come from the shipped
    // helper so the lane/instance comparisons stay byte-exact.
    std::vector<float> rot;
    if (mesh.bind_normals.size() >= mesh.vertices.size() * 4) alice_normal_palette(palette, &rot);
    const size_t bones = rot.size() / 9;
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const AliceVertex& v = mesh.vertices[i];
        AliceDrawVertex& d = (*out)[i];
        d.u = v.u;
        d.v = v.v;
        int total = 0;
        for (int k = 0; k < 4; ++k) total += v.weight[k];
        if (total <= 0) {
            d.x = v.pos.x;
            d.y = v.pos.y;
            d.z = v.pos.z;
        } else {
            const float scale = total == 255 ? 1.0f : 255.0f / float(total);
            float x = 0, y = 0, z = 0;
            for (int k = 0; k < 4; ++k) {
                const int w = v.weight[k];
                if (!w || v.bone[k] >= palette.size()) continue;
                const Mat4& m = palette[v.bone[k]];
                const float f = float(w) * scale / 255.0f;
                x += (m.m[0] * v.pos.x + m.m[4] * v.pos.y + m.m[8] * v.pos.z + m.m[12]) * f;
                y += (m.m[1] * v.pos.x + m.m[5] * v.pos.y + m.m[9] * v.pos.z + m.m[13]) * f;
                z += (m.m[2] * v.pos.x + m.m[6] * v.pos.y + m.m[10] * v.pos.z + m.m[14]) * f;
            }
            d.x = x;
            d.y = y;
            d.z = z;
        }
        if (!rot.empty())
            alice_skin_normal(v, mesh.bind_normals.data() + i * 4, total, rot.data(), bones, &d.nx,
                              &d.ny, &d.nz);
    }
}

void reference_outfit(const AliceMesh& body, const std::vector<BoneXform>& body_pose,
                 const Mat4& world, OutfitState* outfit) {
    if (!outfit->ok) return;
    outfit->vertices.resize(outfit->mesh.vertices.size());
    if (body_pose.size() != body.bind_world.size()) {
        // No live pose: draw the outfit's bind pose at the actor transform.
        std::vector<Mat4> bind_palette(outfit->mesh.bones.size(), world);
        reference_alice_skin(outfit->mesh, bind_palette, &outfit->vertices);
        return;
    }
    std::vector<Mat4> palette(outfit->mesh.bones.size());
    for (size_t i = 0; i < outfit->mesh.bones.size(); ++i) {
        const int j = outfit->attach[i];
        if (j < 0 || size_t(j) >= body_pose.size()) {
            palette[i] = world;
            continue;
        }
        const Mat4 delta = mat4_mul(mat4_from_xform(body_pose[size_t(j)]),
                                    mat4_rigid_inverse(mat4_from_xform(body.bind_world[size_t(j)])));
        palette[i] = mat4_mul(world, delta);
    }
    reference_alice_skin(outfit->mesh, palette, &outfit->vertices);
}
class Host : public ScenarioHost {
public:
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    bool file_exists(const std::string& path) override {
        FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false; std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream, std::string* e) override {
        return Package::load_file(path, stream ? Package::Mode::kStream : Package::default_mode(), e);
    }
    void log(const std::string& s) override { std::printf("%s\n", s.c_str()); }
    void error(const std::string& s) override { std::fprintf(stderr, "%s\n", s.c_str()); }
};
std::string env(const char* name, const char* fallback) {
    const char* s = std::getenv(name); return s ? s : fallback;
}
void require(bool ok, const char* reason) {
    if (!ok) { std::fprintf(stderr, "skin proof failed: %s\n", reason); std::exit(1); }
}
float packed_angle(const AliceDrawVertex& v, const float* ref) {
    const float a[3] = {float(v.nx) / 127.5f - 1.0f, float(v.ny) / 127.5f - 1.0f,
                        float(v.nz) / 127.5f - 1.0f};
    float la = 0, lb = 0, dot = 0;
    for (int k = 0; k < 3; ++k) {
        la += a[k] * a[k];
        lb += ref[k] * ref[k];
        dot += a[k] * ref[k];
    }
    if (!(la > 1e-12f) || !(lb > 1e-12f)) return 180.0f;
    float c = dot / std::sqrt(la * lb);
    c = std::min(1.0f, std::max(-1.0f, c));
    return std::acos(c) * 57.29577951308232f;
}

// Positions, UVs and the reserved fields must match byte for byte; the packed
// normal is compared with an angle bound, because the proof's reference builds
// the palette from the .vsk bind chain while the worker builds it from the live
// tree's, and those two can differ in the last bit.
int normals_over(const std::vector<AliceDrawVertex>& a, const std::vector<AliceDrawVertex>& b,
                 float bound_deg) {
    int over = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const float p[3] = {float(a[i].nx) / 127.5f - 1.0f, float(a[i].ny) / 127.5f - 1.0f,
                            float(a[i].nz) / 127.5f - 1.0f};
        if (packed_angle(b[i], p) > bound_deg) ++over;
    }
    return over;
}

void equal_body(const std::vector<AliceDrawVertex>& want, const std::vector<AliceDrawVertex>& got) {
    require(want.size() == got.size(), "vertex count");
    for (size_t i = 0; i < want.size(); ++i) {
        require(want[i].x == got[i].x && want[i].y == got[i].y && want[i].z == got[i].z,
                "body position bytes");
        require(want[i].u == got[i].u && want[i].v == got[i].v, "body uv bytes");
        require(want[i].u2 == got[i].u2 && want[i].v2 == got[i].v2, "body second uv bytes");
        require(want[i].reserved == got[i].reserved, "body reserved byte");
    }
    // 1.5 degrees: the byte-space path packs the unnormalized blend and lets
    // the vertex program normalize, which costs at most one quantization step.
    const int over = normals_over(want, got, 1.5f);
    require(over == 0, "body normals within 1.5 degrees of the reference");
}

void equal(const std::vector<AliceDrawVertex>& a, const std::vector<AliceDrawVertex>& b) {
    require(a.size() == b.size(), "vertex count");
    const bool same = std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0;
    if (!same) {
        for (size_t i = 0; i < a.size(); ++i)
            if (std::memcmp(&a[i], &b[i], sizeof a[i]) != 0) {
                std::printf("vertex %zu differs: want %.2f %.2f %.2f uv %u %u n %d %d %d r %d u2 %u %u\n"
                            "                     got  %.2f %.2f %.2f uv %u %u n %d %d %d r %d u2 %u %u\n",
                            i, double(a[i].x), double(a[i].y), double(a[i].z), a[i].u, a[i].v,
                            a[i].nx, a[i].ny, a[i].nz, a[i].reserved, a[i].u2, a[i].v2,
                            double(b[i].x), double(b[i].y), double(b[i].z), b[i].u, b[i].v,
                            b[i].nx, b[i].ny, b[i].nz, b[i].reserved, b[i].u2, b[i].v2);
                break;
            }
    }
    require(same, "vertex bytes");
}
struct Timing { std::vector<double> values; };
template<class F> double time_ms(F&& f, int repeats) {
    const auto t = std::chrono::steady_clock::now();
    for (int i = 0; i < repeats; ++i) f();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / repeats;
}
void print_timing(const char* label, Timing t) {
    std::sort(t.values.begin(), t.values.end());
    std::printf("%s median %.6f ms (min %.6f, max %.6f), %zu samples\n", label,
        t.values[t.values.size()/2], t.values.front(), t.values.back(), t.values.size());
}

Mat4 identity_mat4() {
    Mat4 m{};
    m.m[0] = m.m[5] = m.m[10] = m.m[15] = 1.0f;
    return m;
}

// Real mesh, bind pose: the cached bind normals rotated by an identity palette
// must reproduce the pose-derived rebuild the renderer used to run. A vertex
// whose triangle normals cancel is numerically unstable in either rule, so the
// check bounds the mean and the tail, and prints the worst case.
void check_bind_normals(const AliceMesh& mesh, const char* label) {
    require(!mesh.bind_normals.empty(), "bind normals cached at load");
    require(mesh.bind_normals.size() == mesh.vertices.size() * 4, "bind normal stride");
    std::vector<Mat4> palette(mesh.bones.size(), identity_mat4());
    std::vector<AliceDrawVertex> skinned(mesh.vertices.size());
    alice_skin_vertices_range(mesh, palette, skinned.data(), 0, skinned.size());
    std::vector<float> rebuilt(skinned.size() * 3, 0.0f);
    character_world_normals(skinned.data(), skinned.size(), mesh.indices.data(), mesh.sections,
                            rebuilt.data());
    double worst = 0.0, sum = 0.0;
    size_t used = 0, over = 0;
    for (size_t i = 0; i < skinned.size(); ++i) {
        const float* r = &rebuilt[i * 3];
        // A vertex whose triangle normals cancel has a direction in neither
        // rule (Alice has four); it is not a comparison.
        if (r[0] * r[0] + r[1] * r[1] + r[2] * r[2] <= 1e-8f) continue;
        const float a = packed_angle(skinned[i], r);
        worst = std::max(worst, double(a));
        sum += double(a);
        if (a > 2.0f) ++over;
        ++used;
    }
    const double mean = used ? sum / double(used) : 0.0;
    std::printf("bind normals %-22s %6zu vertices, mean %.3f deg, max %.2f deg, "
                "%zu over 2 deg\n", label, used, mean, worst, over);
    require(used + 8 >= skinned.size(), "almost every vertex has a rebuildable normal");
    require(mean <= 0.6, "bind normals agree with the rebuild on average");
    require(over * 1000 <= used, "at most 0.1% of vertices outside 2 degrees");
}

// A rotated actor turns the skinned normals by the same angle: the real mesh
// must not keep its bind-pose normals.
void check_rotated_pose(const AliceMesh& mesh, const char* label) {
    std::vector<AliceDrawVertex> bind(mesh.vertices.size()), turned(mesh.vertices.size());
    std::vector<Mat4> bind_palette(mesh.bones.size(), identity_mat4());
    alice_skin_vertices_range(mesh, bind_palette, bind.data(), 0, bind.size());
    std::vector<BoneXform> pose(mesh.bones.size());
    for (size_t i = 0; i < pose.size(); ++i) pose[i] = mesh.bones[i].ref;
    std::vector<Mat4> palette;
    alice_skin_palette(mesh, pose, alice_actor_matrix_scaled(Vec3{0, 0, 0}, 0, 1.25f), &palette);
    alice_skin_vertices_range(mesh, palette, turned.data(), 0, turned.size());
    // Yaw 0 is the actor-to-mesh -90 degrees: every normal must turn with it.
    double sum = 0.0;
    size_t moved = 0;
    for (size_t i = 0; i < bind.size(); ++i) {
        const float ref[3] = {float(bind[i].nx) / 127.5f - 1.0f, float(bind[i].ny) / 127.5f - 1.0f,
                              float(bind[i].nz) / 127.5f - 1.0f};
        const float a = packed_angle(turned[i], ref);
        sum += double(a);
        if (a > 5.0f) ++moved;
    }
    std::printf("rotated pose %-21s mean turn %.1f deg, %zu/%zu vertices moved > 5 deg\n", label,
                sum / double(bind.size() ? bind.size() : 1), moved, bind.size());
    require(moved * 10 >= bind.size() * 9, "normals follow the actor rotation");
}
} // namespace

int main(int argc, char** argv) {
    detmath::configure_fp();
    const int repeats = argc > 1 ? std::atoi(argv[1]) : 0;
    Host host;
    AliceMesh body; std::string error;
    // The Chapter1_L1 checkpoint is AType_London: the live AnimTree runs on
    // SK_AliceL, so compare against the London set when it is present.
    const std::string base_dir = env("AMR_ALICE_DIR", "../amr-data/vita-skel");
    std::string dir = env("AMR_ALICE_LONDON_DIR", "");
    if (dir.empty()) {
        const std::string sibling = base_dir + "-london";
        AliceMesh probe; std::string probe_error;
        dir = load_alice_mesh(sibling + "/alice.vsk", &probe, &probe_error) ? sibling : base_dir;
    }
    std::printf("skin proof: body set %s\n", dir.c_str());
    require(load_alice_mesh(dir + "/alice.vsk", &body, &error), error.c_str());
    std::vector<OutfitState> reference;
    for (const char* file : {"alice_skirt.vsk", "alice_bow.vsk", "alice_ribbon.vsk"}) {
        OutfitState o; require(load_alice_mesh(dir + "/" + file, &o.mesh, &error), error.c_str());
        o.ok = true; outfit_attach(body, &o); reference.push_back(std::move(o));
    }
    check_bind_normals(body, "alice.vsk");
    check_rotated_pose(body, "alice.vsk");
    for (const OutfitState& o : reference) {
        check_bind_normals(o.mesh, "<outfit>");
        check_rotated_pose(o.mesh, "<outfit>");
    }
    std::vector<OutfitState> candidates[4] = {reference, reference, reference, reference};
    SkinWorkers one(1), two(2), three(3), build_default;
    SkinWorkers* workers[] = {&one, &two, &three, &build_default};
    require(one.participants() == 1 && two.participants() == 2 && three.participants() == 3,
            "requested workers did not start");
    std::vector<AliceDrawVertex> expected(body.vertices.size()), actual[4];
    for (auto& v : actual) v = expected;
    std::vector<BoneXform> pose;
    std::vector<SkelVertex> old_vertices;
    Timing before, after[4]; int poses = 0;
    ScenarioOptions opt;
    opt.package_dir = env("AMR_PACKAGE_DIR", "../amr-data/packages");
    opt.ticks = 900; opt.route = "chapter1_progress";
    opt.bit_dump = std::getenv("AMR_BITDUMP") != nullptr;
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        World& w = *f.world; auto* pawn = f.game->pawn;
        Object* component = nullptr;
        auto* prop = w.prop_of(pawn, "Mesh");
        if (prop && pawn->props) std::memcpy(&component, pawn->props + prop->offset, sizeof component);
        auto* tree = component ? animtree_runtime(w, component) : nullptr;
        if (!tree || !tree->valid()) std::fprintf(stderr, "frame %d pawn %s component %s\n",
            f.frame, pawn ? pawn->path().c_str() : "None", component ? component->path().c_str() : "None");
        require(tree && tree->valid(), "live AnimTree");
        const Vec3 loc = w.get_vec(pawn, "Location");
        const Mat4 world = alice_actor_matrix(Vec3{loc.x, loc.y, loc.z - 78.0f}, w.get_rot(pawn, "Rotation").yaw);
        auto baseline = [&] {
            require(tree->skinned_vertices(&old_vertices, nullptr, nullptr), "old skin query");
            require(old_vertices.size() == expected.size(), "real mesh count");
            for (size_t i = 0; i < expected.size(); ++i) {
                const auto& v = old_vertices[i]; const Vec3 p = mat4_point(world, v.pos);
                auto& d = expected[i]; d.x = p.x; d.y = p.y; d.z = p.z;
                d.u = half_bits(v.u); d.v = half_bits(v.v);
            }
            std::vector<BoneXform> old_pose;
            require(tree->component_bones(&old_pose), "old outfit query");
            for (auto& o : reference) reference_outfit(body, old_pose, world, &o);
        };
        baseline();
        for (int n = 0; n < 4; ++n) {
            require(tree->render_bones(&pose), "render snapshot");
            // The body's normals: the bind normals rotated by the palette the
            // worker builds (bone delta, then the actor matrix).
            if (pose.size() == body.bind_world.size()) {
                std::vector<Mat4> body_palette(pose.size());
                for (size_t i = 0; i < pose.size(); ++i)
                    body_palette[i] = mat4_mul(
                        world, mat4_mul(mat4_from_xform(pose[i]),
                                        mat4_rigid_inverse(mat4_from_xform(body.bind_world[i]))));
                for (size_t i = 0; i < expected.size(); ++i) {
                    int total = 0;
                    for (int k = 0; k < 4; ++k) total += body.vertices[i].weight[k];
                    reference_normal(body, body_palette, i, total, &expected[i].nx,
                                     &expected[i].ny, &expected[i].nz);
                }
            }
            workers[n]->draw(tree->mesh(), pose, body, world, actual[n].data(), actual[n].size(), &candidates[n]);
            equal_body(expected, actual[n]);
            if (f.frame == 0) {
                auto clipped = actual[n];
                for (auto& v : clipped) { v.x = -123.f; v.nx = 17; v.reserved = 91; v.u2 = 777; }
                const auto untouched = clipped;
                const size_t capacity = clipped.size() / 2;
                workers[n]->draw(tree->mesh(), pose, body, world, clipped.data(), capacity, &candidates[n]);
                for (size_t i = 0; i < clipped.size(); ++i) {
                    auto want = i < capacity ? expected[i] : untouched[i];
                    // The skin now writes this vertex's normal bytes; the unused
                    // second UV and the fourth normal byte stay as allocated.
                    if (i < capacity) { want.reserved = 91; want.u2 = 777; }
                    // The normal is compared by angle: the byte-space path
                    // packs the unnormalized blend (the vertex program
                    // normalizes), so it differs from the float reference by the
                    // quantization, not byte for byte.
                    require(want.x == clipped[i].x && want.y == clipped[i].y &&
                            want.z == clipped[i].z && want.u == clipped[i].u &&
                            want.v == clipped[i].v && want.u2 == clipped[i].u2 &&
                            want.v2 == clipped[i].v2 && want.reserved == clipped[i].reserved,
                            "clipped output/preserved attributes");
                    const float wn[3] = {float(want.nx) / 127.5f - 1.0f,
                                         float(want.ny) / 127.5f - 1.0f,
                                         float(want.nz) / 127.5f - 1.0f};
                    require(packed_angle(clipped[i], wn) <= 1.5f,
                            "clipped output normal within 1.5 degrees");
                }
            }
            for (size_t j = 0; j < reference.size(); ++j) equal(reference[j].vertices, candidates[n][j].vertices);
        }
        ++poses;
        if (repeats > 0 && f.frame % 100 == 0) {
            // Includes the main-thread pose/palette preparation and join; excludes tick/load.
            before.values.push_back(time_ms(baseline, repeats));
            for (int n = 0; n < 4; ++n) after[n].values.push_back(time_ms([&] {
                require(tree->render_bones(&pose), "timed snapshot");
                workers[n]->draw(tree->mesh(), pose, body, world, actual[n].data(), actual[n].size(), &candidates[n]);
            }, repeats));
        }
        return true;
    };
    ScenarioStats stats;
    require(run_scenario(host, opt, &stats) == 0 && stats.ticks_done == 900 && stats.script_error_groups == 0,
            "900-frame scenario");
    // Exercise the outfit bind fallback.
    const Mat4 world = alice_actor_matrix(Vec3{35915,1736,116705}, -32768);
    pose.clear();
    for (auto& o : reference) reference_outfit(body, pose, world, &o);
    for (int n = 0; n < 4; ++n) {
        workers[n]->draw(nullptr, pose, body, world, nullptr, 0, &candidates[n]);
        for (size_t j = 0; j < reference.size(); ++j) equal(reference[j].vertices, candidates[n][j].vertices);
    }
    std::printf("byte identity PASS: %d real AnimTree poses, body %zu vertices, outfits %zu/%zu/%zu; participants 1/2/3/default=%u; bind fallback PASS\n",
        poses, body.vertices.size(), reference[0].vertices.size(), reference[1].vertices.size(),
        reference[2].vertices.size(), build_default.participants());

    // The level's skeletal actors (docs/NPC.md): the parallel pose/skin path
    // must be byte-identical to the serial per-instance loop, and the cull
    // sphere must contain every animated vertex.
    std::string npc_dir = env("AMR_NPC_DIR", "");
    if (npc_dir.empty())
        npc_dir = std::string(env("AMR_PACKAGE_DIR", "../amr-data/packages")) + "/../vita-npc";
    std::vector<NpcEntry> rows;
    int skipped = 0;
    if (!read_npc_manifest(npc_dir + "/npc.manifest", &rows, &error, &skipped)) {
        // The NPC files are optional fixtures for this suite; the game always
        // stages them, other checkouts may not.
        std::printf("npc proof skipped: %s\n", error.c_str());
    } else {
    std::vector<AliceMesh> npc_meshes;
    std::vector<AliceAnim> npc_anims;
    std::map<std::string, int> mesh_index, anim_index;
    std::vector<int> row_mesh(rows.size(), -1), row_anim(rows.size(), -1);
    for (size_t i = 0; i < rows.size(); ++i) {
        const NpcEntry& entry = rows[i];
        auto mit = mesh_index.find(entry.mesh_file);
        if (mit == mesh_index.end()) {
            AliceMesh mesh;
            require(load_alice_mesh(npc_dir + "/" + entry.mesh_file, &mesh, &error), error.c_str());
            mit = mesh_index.emplace(entry.mesh_file, int(npc_meshes.size())).first;
            npc_meshes.push_back(std::move(mesh));
        }
        row_mesh[i] = mit->second;
        if (entry.anim_file.empty()) continue;
        auto ait = anim_index.find(entry.anim_file);
        if (ait == anim_index.end()) {
            AliceAnim anim;
            require(load_alice_anim(npc_dir + "/" + entry.anim_file, &anim, &error), error.c_str());
            ait = anim_index.emplace(entry.anim_file, int(npc_anims.size())).first;
            npc_anims.push_back(std::move(anim));
        }
        row_anim[i] = ait->second;
    }
    require(npc_meshes.size() == 5 && npc_anims.size() == 8 && rows.size() == 8,
            "bedroom NPC set (5 meshes, 8 clips, 8 rows)");
    for (const AliceMesh& mesh : npc_meshes) {
        check_bind_normals(mesh, "<npc mesh>");
        check_rotated_pose(mesh, "<npc mesh>");
    }
    std::vector<BoneXform> npc_bind(npc_meshes.front().bones.size());
    for (size_t i = 0; i < npc_bind.size(); ++i) npc_bind[i] = npc_meshes.front().bones[i].ref;
    std::vector<NpcSphere> spheres;
    for (const AliceMesh& mesh : npc_meshes)
        spheres.push_back(npc_bind_sphere(mesh, kNpcCullMargin, kNpcCullPad));

    // Three clip times per actor: the manifest's phase, plus a third and two
    // thirds of the clip, which is what the world clock walks through.
    struct RowJob { NpcSkinJob job; float phase; float duration; Mat4 world; NpcSphere sphere; };
    std::vector<RowJob> frame_jobs;
    for (size_t i = 0; i < rows.size(); ++i) {
        const AliceMesh& mesh = npc_meshes[size_t(row_mesh[i])];
        const float scale = 1.25f;
        const Mat4 actor = alice_actor_matrix_scaled(
            Vec3{float(33800 + 100 * int(i)), float(1500 + 100 * int(i)), 116704.0f},
            int(i) * 2500, scale);
        const float duration = row_anim[i] >= 0 ? npc_anims[size_t(row_anim[i])].duration : 1.0f;
        RowJob rj;
        rj.phase = rows[i].phase;
        rj.duration = duration;
        rj.world = actor;
        rj.sphere = npc_world_sphere(spheres[size_t(row_mesh[i])], actor);
        frame_jobs.push_back(rj);
    }
    std::vector<double> max_ratio_per_instance(rows.size(), 0.0);
    for (int slice = 0; slice < 3; ++slice) {
        std::vector<std::vector<AliceDrawVertex>> serial(rows.size());
        std::vector<std::vector<AliceDrawVertex>> lane(rows.size());
        std::vector<NpcSkinJob> jobs;
        for (size_t i = 0; i < rows.size(); ++i) {
            RowJob& rj = frame_jobs[i];
            const AliceMesh& mesh = npc_meshes[size_t(row_mesh[i])];
            serial[i].assign(mesh.vertices.size(), AliceDrawVertex{});
            lane[i].assign(mesh.vertices.size(), AliceDrawVertex{});
            NpcSkinJob job = rj.job;
            job.mesh = &mesh;
            job.bind = &npc_bind;
            job.world = rj.world;
            if (row_anim[i] >= 0) {
                job.clip = &npc_anims[size_t(row_anim[i])];
                job.time = rj.phase * rj.duration + float(slice) * rj.duration / 3.0f;
            }
            job.dst = nullptr;
            jobs.push_back(job);
            // Serial reference: exactly the loop game_app.cpp used before.
            std::vector<BoneXform> pose;
            const std::vector<BoneXform>* src = &npc_bind;
            if (job.clip) { alice_pose(mesh, *job.clip, job.time, true, false, &pose); src = &pose; }
            std::vector<Mat4> pal;
            alice_skin_palette(mesh, *src, job.world, &pal);
            alice_skin_vertices_range(mesh, pal, serial[i].data(), 0, mesh.vertices.size());
            // The cull sphere must contain every vertex of the animated pose.
            for (const AliceDrawVertex& d : serial[i]) {
                const Vec3 p{d.x, d.y, d.z};
                const Vec3 c = rj.sphere.center;
                const float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
                const float ratio = std::sqrt(dx * dx + dy * dy + dz * dz) / rj.sphere.radius;
                if (ratio > max_ratio_per_instance[i]) max_ratio_per_instance[i] = double(ratio);
            }
        }
        for (unsigned lanes = 1; lanes <= 3; ++lanes) {
            SkinWorkers npc_workers(lanes);
            std::vector<NpcSkinJob> dispatched = jobs;
            size_t offset = 0;
            for (size_t i = 0; i < dispatched.size(); ++i) {
                dispatched[i].dst = lane[i].data();
                offset += lane[i].size();
            }
            npc_workers.skin_npcs(dispatched);
            for (size_t i = 0; i < rows.size(); ++i) equal(serial[i], lane[i]);
        }
    }
    double max_ratio = 0.0;
    for (double r : max_ratio_per_instance) max_ratio = std::max(max_ratio, r);
    require(max_ratio <= 1.0, "cull sphere contains every animated vertex");
    // Culling: an actor ahead of the camera is kept, one behind it is dropped,
    // and a sphere half past the side plane is still kept.
    const RowJob& probe = frame_jobs[0];
    Camera camera;
    camera.fov_y = 60.0f * 3.14159265358979323846f / 180.0f;
    camera.znear = 16.0f; camera.zfar = 20000.0f;
    const Vec3 centre = probe.sphere.center;
    camera.x = centre.x - 1000.0f; camera.y = centre.y; camera.z = centre.z;
    camera.yaw = 0.0f; camera.pitch = 0.0f;
    Frustum frustum = frustum_from_camera(camera, 960.0f / 544.0f);
    require(sphere_in_frustum(frustum, centre, probe.sphere.radius), "in-view actor kept");
    camera.yaw = 3.14159265358979323846f;
    frustum = frustum_from_camera(camera, 960.0f / 544.0f);
    require(!sphere_in_frustum(frustum, centre, probe.sphere.radius), "behind-camera actor culled");
    camera.yaw = 0.0f;
    frustum = frustum_from_camera(camera, 960.0f / 544.0f);
    const float* right = frustum.plane[3];
    Vec3 on_edge = centre;
    // Slide along Y until the point sits on the right plane, then step out by
    // half the sphere radius: the sphere still straddles the edge.
    const float along = -(right[0] * on_edge.x + right[1] * on_edge.y + right[2] * on_edge.z +
                          right[3]) / right[1];
    on_edge.y += along;
    const Vec3 straddle{on_edge.x - right[0] * probe.sphere.radius * 0.5f,
                        on_edge.y - right[1] * probe.sphere.radius * 0.5f,
                        on_edge.z - right[2] * probe.sphere.radius * 0.5f};
    require(sphere_in_frustum(frustum, straddle, probe.sphere.radius), "straddling actor kept");
    std::printf("npc proof PASS: %zu rows, %zu meshes, %zu clips, %d slices x lanes "
                "1/2/3 byte-identical; cull sphere max vertex/radius %.3f; "
                "in-view kept, behind culled, straddling kept; skipped %d\n",
                rows.size(), npc_meshes.size(), npc_anims.size(), 3, max_ratio, skipped);
    }

    if (repeats > 0) {
        print_timing("old skin", before);
        for (int n = 0; n < 4; ++n) { const std::string name = "new skin " + std::to_string(workers[n]->participants()); print_timing(name.c_str(), after[n]); }
    }
}
