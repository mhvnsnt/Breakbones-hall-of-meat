#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <utility>
#include <vector>

#include "core/anim.h"
#include "core/async_package_loader.h"
#include "core/face_anim.h"
#include "core/animtree.h"
#include "core/me_campaign.h"
#include "core/me_matinee.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/props.h"
#include "core/world.h"
#include "test.h"

using namespace amr;

namespace {
struct Bytes {
    std::vector<uint8_t> data;
    void u16(uint16_t n) {
        data.push_back(uint8_t(n));
        data.push_back(uint8_t(n >> 8));
    }
    void u32(uint32_t n) { u16(uint16_t(n)); u16(uint16_t(n >> 16)); }
    void f32(float v) {
        uint32_t n;
        std::memcpy(&n, &v, 4);
        u32(n);
    }
    void zeros(size_t n) { data.resize(data.size() + n); }
};
}  // namespace

TEST(me_skel_pc_constant_and_fixed48_keys) {
    AnimSequenceSource src;
    src.package_version = 536;
    src.metadata.track_count = 2;
    src.metadata.num_frames = 2;
    src.metadata.length = 1;
    src.metadata.rot_format = kAcfFixed48NoW;
    src.track_offsets = {0, 2, 24, 2, 60, 1, 72, 1};
    Bytes b;
    b.u32(84);  // No native RawAnimData count on PC.
    for (float x : {1.f, 2.f, 3.f, 5.f, 4.f, -1.f}) b.f32(x);
    b.zeros(24);  // Pre-761 bounds, even for Fixed48NoW.
    for (int i = 0; i < 5; ++i) b.u16(32767);
    b.u16(65534);
    b.f32(-6); b.zeros(8);
    b.f32(0.5f); b.zeros(8);  // Single rotations always use Float96NoW.
    src.cooked = b.data;
    AnimSequence clip;
    std::string error;
    CHECK(read_anim_sequence(src, &clip, &error));
    if (!clip.ok) return;
    std::vector<BoneXform> pose;
    CHECK(sample_sequence(clip, 0.25f, false, &pose));
    CHECK_NEAR(pose[0].pos.x, 2, 1e-5);
    CHECK_NEAR(pose[0].pos.z, 2, 1e-5);
    CHECK_NEAR(pose[0].rot.z, 1.f / std::sqrt(10.f), 1e-5);  // nlerp, raw root
    CHECK_NEAR(pose[1].pos.x, -6, 1e-5);
    CHECK_NEAR(pose[1].rot.x, -0.5f, 1e-5);
    CHECK(sample_sequence(clip, 1.f, false, &pose));
    CHECK_NEAR(pose[0].pos.x, 5, 1e-5);
    CHECK_NEAR(pose[0].rot.z, 1, 1e-5);
    CHECK(sample_sequence(clip, .25f, true, &pose));
    CHECK_NEAR(pose[0].pos.x, 3, 1e-5);
    CHECK_NEAR(pose[0].rot.z, .70710678f, 1e-5);
    CHECK(sample_sequence(clip, 1.f, true, &pose));
    CHECK_NEAR(pose[0].pos.x, 1, 1e-5);
    CHECK_NEAR(pose[0].rot.z, 0, 1e-5);
    src.track_offsets[6] = 80;
    CHECK(!read_anim_sequence(src, &clip, &error));
    src.track_offsets[6] = 72;
    src.cooked.pop_back();
    CHECK(!read_anim_sequence(src, &clip, &error));
}

TEST(me_skel_pc_chunk_local_influences) {
    Bytes b;
    b.u32(2);  // two UV sets
    b.zeros(12); b.f32(3); b.f32(4); b.f32(5); b.f32(9);
    b.u32(1); b.u32(0);
    b.zeros(24);
    b.u32(2);
    for (int i = 0; i < 2; ++i) {
        b.zeros(24); b.f32(1); b.zeros(12);
        b.u32(1-i); b.u32(0); b.u32(UINT32_MAX);
    }
    b.u32(2); b.u32(1); b.u32(1);  // depth, LODs, sections
    b.zeros(8); b.u16(1);
    b.u32(2);  // RawIndexBuffer element size
    for (int i = 0; i < 2; ++i) {
        b.u32(3); b.u16(0); b.u16(1); b.u16(2);
    }
    b.u32(2); b.u16(0); b.u16(1);
    b.u32(1); b.data.push_back(1);
    b.u32(1); b.u32(0);
    b.u32(2); b.zeros(2 * 49); b.u32(1); b.zeros(56);
    b.u32(2); b.u16(1); b.u16(0);  // reversed chunk palette
    b.u32(2); b.u32(1); b.u32(2);
    b.u32(0); b.u32(3);
    b.u32(1); b.zeros(16);  // one shadow edge
    b.u32(2); b.data.push_back(0); b.data.push_back(1);
    b.zeros(16);
    b.u32(2); b.u32(0); b.u32(36); b.u32(3);
    for (int i = 0; i < 3; ++i) {
        b.f32(float(i)); b.f32(0); b.f32(2);
        b.u32(0x808080ff); b.u32(0xffff8080);
        b.u32(0x100); b.u32(i == 2 ? 0x7f80 : 255);
        b.u16(0x3800); b.u16(0x3c00);
        b.u16(i == 2 ? 0x4000 : 0); b.u16(0xb800);
    }
    auto read = [&](SkelMesh& mesh) {
        return read_skeletal_mesh(b.data.data(), b.data.size(), 0, nullptr, nullptr,
                                  &mesh, nullptr, SkelPlatform::GogPC);
    };
    SkelMesh mesh;
    CHECK(read(mesh));
    if (!mesh.ok) return;
    CHECK_EQ(mesh.vertices.size(), 3u);
    CHECK_NEAR(mesh.bounds_extent.y, 4, 1e-6);
    CHECK_NEAR(mesh.bounds_radius, 9, 1e-6);
    const auto& v = mesh.vertices.at(2);
    CHECK_NEAR(v.normal.z, 1, 1e-6);
    CHECK_NEAR(v.u, 0.5f, 1e-6);
    CHECK_EQ(mesh.bytes_uvs, 24u);
    CHECK_EQ(mesh.extra_uvs.size(), 3u);
    CHECK_NEAR(mesh.extra_uvs.at(1)[0], 0, 1e-6);
    CHECK_NEAR(mesh.extra_uvs.at(2)[0], 2, 1e-6);
    CHECK_NEAR(mesh.extra_uvs.at(2)[1], -.5f, 1e-6);
    CHECK_EQ(v.bone[0], 1);
    CHECK_EQ(v.bone[1], 0);
    std::vector<Mat4> palette(2);
    palette[1].m[12] = 2;
    CHECK_NEAR(skin_vertex_position(v, palette).x, 2 + 256.f/255.f, 1e-5);
    b.data[b.data.size()-16] = 2;
    CHECK(!read(mesh));
    b.data[b.data.size()-16] = 0;
    b.data.pop_back();
    CHECK(!read(mesh));
}

// The PC package holds the lighter levels of a mesh after the detailed one,
// with the same layout and the same skeleton.
TEST(me_skel_pc_reads_each_level) {
    Bytes b;
    b.u32(1);
    b.zeros(24); b.f32(9);
    b.u32(2); b.zeros(8);  // two materials
    b.zeros(24);
    b.u32(2);
    for (int i = 0; i < 2; ++i) {
        b.zeros(24); b.f32(1); b.zeros(12);
        b.u32(1-i); b.u32(0); b.u32(UINT32_MAX);
    }
    b.u32(2);
    const size_t count_at = b.data.size();
    b.u32(2);
    auto level = [&](uint16_t material, uint32_t triangles, float x) {
        const uint32_t vertices = 3 * triangles;
        b.u32(1); b.u16(material); b.u16(0); b.u32(0); b.u16(uint16_t(triangles));
        b.u32(2); b.u32(vertices);
        for (uint32_t i = 0; i < vertices; ++i) b.u16(uint16_t(i));
        b.u32(0); b.u32(0); b.u32(0);  // shadow indices, active bones, triangle flags
        b.u32(1); b.u32(0);
        b.u32(vertices); b.zeros(vertices * 49); b.u32(0);
        b.u32(1); b.u16(1);
        b.u32(vertices); b.u32(0); b.u32(1);
        b.u32(0); b.u32(vertices);
        b.u32(0); b.u32(0);
        b.u32(0); b.u32(5); b.u32(7); b.u32(0); b.zeros(7);  // raw points
        b.u32(1); b.u32(0); b.u32(32); b.u32(vertices);
        for (uint32_t i = 0; i < vertices; ++i) {
            b.f32(x + float(i)); b.f32(0); b.f32(0);
            b.u32(0x808080ff); b.u32(0xffff8080);
            b.u32(0); b.u32(255);
            b.u16(0); b.u16(0);
        }
    };
    level(1, 4, 100);
    level(0, 2, 200);
    auto read = [&](SkelMesh& mesh, uint32_t wanted) {
        return read_skeletal_mesh(b.data.data(), b.data.size(), 0, nullptr, nullptr,
                                  &mesh, nullptr, SkelPlatform::GogPC, wanted);
    };
    SkelMesh detailed, light, none;
    CHECK(read(detailed, 0));
    CHECK(read(light, 1));
    CHECK(!read(none, 2));
    CHECK_EQ(none.error.find("v536 no such level"), 0u);
    if (!detailed.ok || !light.ok) return;
    CHECK_EQ(detailed.levels, 2u);
    CHECK_EQ(light.levels, 2u);
    CHECK_EQ(detailed.vertices.size(), 12u);
    CHECK_EQ(light.vertices.size(), 6u);
    CHECK_EQ(light.indices.size(), 6u);
    CHECK_NEAR(detailed.vertices[11].pos.x, 111, 1e-6);
    CHECK_NEAR(light.vertices[5].pos.x, 205, 1e-6);
    // Behind the last level: the names of the bones, then the triangles that a shot tests.
    std::vector<BoneTriangles> bones;
    CHECK(!read_bone_triangles(b.data.data(), b.data.size(), 0, &bones, nullptr));
    const size_t levels_end = b.data.size();
    b.u32(2); b.zeros(24);
    b.u32(1);
    b.u32(32); b.u32(1); b.zeros(12); b.f32(1); b.f32(2); b.f32(3); b.u32(1); b.u16(1); b.u16(0);
    b.u32(8); b.u32(1); b.u16(0); b.u16(1); b.u16(2); b.u16(7);
    b.u32(3); b.zeros(24); b.f32(4); b.f32(5); b.f32(6);
    CHECK(read_bone_triangles(b.data.data(), b.data.size(), 0, &bones, nullptr));
    CHECK_EQ(bones.size(), 1u);
    if (bones.size() == 1) {
        CHECK_EQ(bones[0].nodes.size(), 1u);
        CHECK_EQ(bones[0].triangles.at(0).material, 7);
        CHECK_NEAR(bones[0].points.at(2).y, 5, 1e-6);
    }
    CHECK_EQ(light.vertices[0].bone[0], 1);
    CHECK_EQ(light.sections.size(), 1u);
    CHECK_EQ(detailed.sections.at(0).material_index, 1);
    CHECK_EQ(light.sections.at(0).material_index, 0);
    CHECK_EQ(light.bytes_positions, 72u);
    CHECK_EQ(light.bones.size(), detailed.bones.size());
    CHECK_NEAR(light.bounds_radius, 9, 1e-6);
    // A broken light level leaves the detailed one readable.
    b.data.resize(levels_end - 1);
    CHECK(read(detailed, 0));
    CHECK(!read(light, 1));
    b.data[count_at] = 1;
    CHECK(read(detailed, 0));
    CHECK_EQ(detailed.levels, 1u);
    CHECK(!read(light, 1));
}

namespace {
// A one-leaf graph isolates UE3 track-to-bone mapping from game-specific
// blend selectors. Use fresh instances so the test never edits cooked defaults.
void check_tree(World& world, MeRuntime& runtime, Object* mesh, Object* set, bool socket) {
    auto make = [&](const char* type, Object* outer) {
        return runtime.vm->new_object(runtime.linker.find_class(type), outer, names().make("TestNode"));
    };
    auto* component = make("Engine.SkeletalMeshComponent", nullptr);
    auto* root = make("Engine.AnimTree", component);
    auto* leaf = make("Engine.AnimNodeSequence", root);
    world.set_object(component, "SkeletalMesh", mesh);
    world.set_object(component, "AnimTreeTemplate", root);
    auto element = [](Object* o, const char* name) {
        auto* p = o->cls->find_prop(names().make(name));
        auto& array = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
        array_resize(array, 1, prop_element_stride(prop_inner(p)));
        return static_cast<uint8_t*>(array.data);
    };
    std::memcpy(element(component, "AnimSets"), &set, sizeof set);
    auto* child = element(root, "Children");
    auto* type = prop_struct_type(prop_inner(root->cls->find_prop(names().make("Children"))));
    const float weight = 1;
    std::memcpy(child + type->find_prop(names().make("Anim"))->offset, &leaf, sizeof leaf);
    std::memcpy(child + type->find_prop(names().make("Weight"))->offset, &weight, sizeof weight);
    auto* tree = animtree_runtime(world, component);
    CHECK(tree->valid());
    CHECK(tree->set_anim(leaf, names().make("runfwd")));
    CHECK(tree->set_position(leaf, 0.125f, false));
    std::vector<SkelVertex> vertices;
    Vec3 lo{}, hi{};
    CHECK(tree->skinned_vertices(&vertices, &lo, &hi));
    if (vertices.empty()) return;
    CHECK_EQ(vertices.size(), tree->mesh()->vertices.size());
    CHECK(hi.y - lo.y > 30 && hi.y - lo.y < 225);
    float motion = 0;
    for (size_t i = 0; i < vertices.size(); ++i)
        motion = std::max(motion, std::abs(vertices[i].pos.y - tree->mesh()->vertices[i].pos.y));
    CHECK(motion > 1);
    if (socket) {
        BoneXform transform;
        Vec3 scale;
        CHECK(tree->render_socket_transform(names().make("WeaponSocket"), &transform, &scale));
        CHECK(std::isfinite(transform.pos.y));
    }
}

void check_pose(const SkelMesh& mesh, const AnimSet& set) {
    const auto run = std::find_if(set.sequences.begin(), set.sequences.end(), [](const auto& s) {
        return NameTable::lower(s.name) == "runfwd";
    });
    CHECK(run != set.sequences.end());
    if (run == set.sequences.end()) return;
    std::vector<BoneXform> bind;
    skel_bind_world(mesh, &bind);
    std::vector<Vec3> previous;
    for (float t : {0.f, 0.35f}) {
        std::vector<BoneXform> local;
        CHECK(sample_sequence(*run, t * run->length, true, &local));
        std::vector<BoneXform> world;
        std::vector<Mat4> skin;
        for (size_t i = 0; i < mesh.bones.size(); ++i) {
            const auto& bone = mesh.bones[i];
            const auto it = std::find(set.bone_names.begin(), set.bone_names.end(), bone.name);
            CHECK(it != set.bone_names.end());
            if (it == set.bone_names.end()) return;
            const auto& pose = local.at(it - set.bone_names.begin());
            world.push_back(i ? xform_mul(world.at(bone.parent), pose) : pose);
            skin.push_back(mat4_mul(mat4_from_xform(world.back()),
                                    mat4_rigid_inverse(mat4_from_xform(bind[i]))));
            for (float x : skin.back().m) CHECK(std::isfinite(x));
        }
        float lo = 1e6f, hi = -1e6f, motion = 0;
        for (size_t i = 0; i < mesh.vertices.size(); ++i) {
            const auto p = skin_vertex_position(mesh.vertices[i], skin);
            if (!(std::abs(p.x) < 300 && std::abs(p.y) < 300 && std::abs(p.z) < 300)) {
                CHECK(false);
                return;
            }
            lo = std::min(lo, p.y);
            hi = std::max(hi, p.y);
            if (t == 0) previous.push_back(p);
            else motion = std::max(motion, std::abs(p.y - previous[i].y));
        }
        // In the PC mesh frame, up is -Y (before RotOrigin).
        CHECK(hi - lo > 30 && hi - lo < 225);
        if (t != 0) CHECK(motion > 1);
    }
}
}  // namespace

TEST(me_skel_pc_sp00) {
    const char* root = std::getenv("D");
    if (!root || !std::filesystem::exists(std::filesystem::path(root) / "plain/Tutorial_p.upk")) {
        amrtest::skip("set D to the expanded GOG data root");
        return;
    }
    MeRuntime runtime;
    auto log = [](const std::string& s) { std::puts(s.c_str()); };
    const bool booted = runtime.boot(root, "INT", log, MeRuntime::Use::OfflineCook);
    CHECK(booted);
    if (!booted) return;
    auto& lk = runtime.linker;
    std::string error;
    struct Expected {
        const char* name;
        size_t bones, vertices, triangles;
        Object* object = nullptr;
    } meshes[] = {{"SK_UpperBody", 74, 4037, 6876}, {"SK_LowerBody", 74, 3120, 5378},
                  {"SK_Celeste", 102, 8689, 15050}, {"SK_TKY_Crim_Fixer", 108, 12001, 19997}};
    Object *faith = nullptr, *celeste = nullptr;
    size_t count = 0;
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        for (auto* obj : lk.package_exports(i)) {
            if (!obj || !obj->cls || (obj->flags & RF_ClassDefaultObject)) continue;
            if (obj->cls->name == names().make("SkeletalMesh")) {
                for (auto& m : meshes) if (obj->name == names().make(m.name)) m.object = obj;
            }
            if (obj->cls->name == names().make("TdAnimSet")) {
                if (obj->name == names().make("AS_C1P_Unarmed")) faith = obj;
                if (obj->name == names().make("AS_AI_Celeste_Unarmed")) celeste = obj;
            }
            if (obj->cls->name != names().make("AnimSequence")) continue;
            AnimSequence clip;
            if (!load_anim_sequence(obj, &clip, &error)) {
                std::printf("    %s: %s\n", obj->path().c_str(), error.c_str());
                CHECK(clip.ok);
                return;
            }
            ++count;
        }
    }
    CHECK_EQ(count, 1491u);
    AnimSet first_person, ai;
    CHECK(load_anim_set(lk, faith, &first_person, &error));
    CHECK(load_anim_set(lk, celeste, &ai, &error));
    CHECK_EQ(first_person.sequences.size(), 281u);
    CHECK_EQ(ai.sequences.size(), 51u);
    World world(lk, *runtime.vm);
    for (const auto& m : meshes) {
        SkelMesh mesh, bind;
        if (!load_skeletal_mesh(lk, m.object, &mesh, &error)) {
            std::printf("    %s: %s\n", m.name, error.c_str());
            CHECK(mesh.ok);
            continue;
        }
        CHECK(load_skeletal_bind_pose(lk, m.object, &bind, &error));
        CHECK_EQ(bind.bones.size(), mesh.bones.size());
        CHECK(bind.vertices.empty());
        CHECK_EQ(mesh.bones.size(), m.bones);
        CHECK_EQ(mesh.vertices.size(), m.vertices);
        CHECK_EQ(mesh.indices.size(), m.triangles * 3);
        CHECK_EQ(mesh.bones.front().parent, -1);
        CHECK_NEAR(mesh.mesh_origin.y, 94, 1e-5);
        CHECK_EQ(mesh.rot_origin[1], -16384);
        for (size_t i = 1; i < mesh.bones.size(); ++i)
            CHECK(size_t(mesh.bones[i].parent) < i);
        if (m.bones == 74 || m.bones == 102) {
            check_pose(mesh, m.bones == 74 ? first_person : ai);
            check_tree(world, runtime, m.object, m.bones == 74 ? faith : celeste,
                       m.object->name != names().make("SK_LowerBody"));
        }
    }

    // A closed package: the frame and the bones come from the start of the bytes that it kept,
    // without a decode of the mesh, and the whole mesh can still be read after that.
    struct Kept { Object* object; SkelMesh bind; size_t bytes, vertices; };
    std::vector<Kept> kept;
    NativeExportEncoder encoder;
    for (auto* object : lk.objects()) {
        if (!object || !object->cls || object->cls->name != names().make("SkeletalMesh") || !object->package ||
            object->export_index < 0) continue;
        SkelMesh mesh;
        if (!load_skeletal_mesh(lk, object, &mesh, &error)) continue;
        auto* package = const_cast<Package*>(object->package);
        const auto index = size_t(object->export_index);
        CHECK(package->retain_native_export(index, &error, &encoder));
        const size_t vertices = mesh.vertices.size();
        kept.push_back({object, std::move(mesh), package->retained_native_export_bytes(index), vertices});
    }
    CHECK(kept.size() >= std::size(meshes));
    for (const auto& k : kept) {  // also while the package is still open
        SkelMesh bind;
        CHECK(load_skeletal_bind_pose(lk, k.object, &bind, &error));
        CHECK_EQ(k.object->package->retained_native_export_bytes(size_t(k.object->export_index)), k.bytes);
    }
    for (const auto& k : kept) if (!k.object->package->released()) const_cast<Package*>(k.object->package)->release_bytes();
    for (const auto& k : kept) {
        const auto index = size_t(k.object->export_index);
        SkelMesh bind;
        // Matinee and the sockets ask for the bones, then a tree for the whole mesh.
        CHECK(load_skeletal_bind_pose(lk, k.object, &bind, &error));
        CHECK(bind.vertices.empty());
        CHECK_EQ(k.object->package->retained_native_export_bytes(index), k.bytes);
        CHECK_EQ(bind.bones.size(), k.bind.bones.size());
        bool same = bind.bones.size() == k.bind.bones.size() && bind.mesh_origin.x == k.bind.mesh_origin.x &&
                    bind.mesh_origin.y == k.bind.mesh_origin.y && bind.mesh_origin.z == k.bind.mesh_origin.z &&
                    std::equal(bind.rot_origin, bind.rot_origin + 3, k.bind.rot_origin);
        for (size_t i = 0; same && i < bind.bones.size(); ++i) {
            const auto &a = bind.bones[i], &b = k.bind.bones[i];
            same = a.name == b.name && a.parent == b.parent && !std::memcmp(&a.ref, &b.ref, sizeof a.ref);
        }
        CHECK(same);
        Vec3 origin{};
        Rot3 rotation{};
        const auto decoded = animtree_asset_memory(lk).mesh.decoded;
        CHECK(animtree_mesh_import(lk, k.object, &origin, &rotation));
        CHECK(origin.y == k.bind.mesh_origin.y && rotation.yaw == k.bind.rot_origin[1]);
        CHECK_EQ(animtree_asset_memory(lk).mesh.decoded, decoded);
        SkelMesh whole;
        CHECK(load_skeletal_mesh(lk, k.object, &whole, &error));
        CHECK_EQ(whole.vertices.size(), k.vertices);
    }
    std::printf("    skeletons read from closed packages: %zu\n", kept.size());
}

// A tree uses up the bytes that a closed package kept of a mesh. A Matinee that asks for its bones
// after that must get the same skeleton as one that asked before.
TEST(me_matinee_finds_the_bones_after_a_tree) {
    const auto* root = std::getenv("D");
    if (!root || !std::filesystem::exists(std::filesystem::path(root) / "plain/Tutorial_p.upk")) {
        amrtest::skip("set D to the expanded GOG data root");
        return;
    }
    MeRuntime runtime;
    const auto log = [](const std::string& s) { std::puts(s.c_str()); };
    const bool booted = runtime.boot(root, "INT", log, MeRuntime::Use::OfflineCook);
    CHECK(booted);
    if (!booted) return;
    auto& lk = runtime.linker;
    World world(lk, *runtime.vm);
    std::string error;
    struct Placed { Object *component, *mesh; MeMatineeActor before; };
    std::vector<Placed> placed;
    for (auto* component : lk.objects()) {
        if (!component || !component->cls || component->flags & RF_ClassDefaultObject || !component->outer ||
            !component->outer->package || !component->props || !component->outer->props) continue;
        auto* mesh = me_cast_mesh(component);
        if (!mesh || !mesh->package || mesh->export_index < 0) continue;
        Placed p{component, mesh, {}};
        if (p.before.prepare(world, component->outer, component, {}, error) && p.before.component())
            placed.push_back(std::move(p));
    }
    CHECK(!placed.empty());
    NativeExportEncoder encoder;
    for (const auto& p : placed) {
        auto* package = const_cast<Package*>(p.mesh->package);
        if (!package->retained_native_export_bytes(size_t(p.mesh->export_index)))
            CHECK(package->retain_native_export(size_t(p.mesh->export_index), &error, &encoder));
    }
    for (const auto& p : placed) if (!p.mesh->package->released()) const_cast<Package*>(p.mesh->package)->release_bytes();
    for (const auto& p : placed) {
        const bool before = std::exchange(full_skel_mesh, true);
        const auto* whole = animtree_cached_mesh(lk, p.mesh);  // as a tree does
        full_skel_mesh = before;
        CHECK(whole && !whole->vertices.empty());
        CHECK_EQ(p.mesh->package->retained_native_export_bytes(size_t(p.mesh->export_index)), 0u);
        MeMatineeActor after;
        error.clear();
        const bool ready = after.prepare(world, p.component->outer, p.component, {}, error);
        if (!ready) std::printf("    %s: %s\n", p.mesh->path().c_str(), error.c_str());
        CHECK(ready);
        const auto &a = p.before.mesh(), &c = after.mesh();
        CHECK(c.vertices.empty());
        bool same = ready && a.bones.size() == c.bones.size() && a.materials == c.materials &&
                    a.root_motion_bone == c.root_motion_bone &&
                    !std::memcmp(&a.mesh_origin, &c.mesh_origin, sizeof a.mesh_origin) &&
                    std::equal(a.rot_origin, a.rot_origin + 3, c.rot_origin) &&
                    p.before.local_pose().size() == after.local_pose().size();
        for (size_t i = 0; same && i < a.bones.size(); ++i)
            same = a.bones[i].name == c.bones[i].name && a.bones[i].parent == c.bones[i].parent &&
                   !std::memcmp(&a.bones[i].ref, &c.bones[i].ref, sizeof a.bones[i].ref);
        CHECK(same);
    }
    std::printf("    placed skeletons asked for after the tree: %zu\n", placed.size());
}

namespace {
bool same_bone_triangles(const SkelMesh& a, const SkelMesh& b) {
    bool same = a.bone_triangles.size() == b.bone_triangles.size();
    const auto equal = [](const auto& x, const auto& y) {
        return x.size() == y.size() && (x.empty() || !std::memcmp(x.data(), y.data(), x.size() * sizeof x[0]));
    };
    for (size_t i = 0; same && i < a.bone_triangles.size(); ++i)
        same = equal(a.bone_triangles[i].points, b.bone_triangles[i].points) &&
               equal(a.bone_triangles[i].triangles, b.bone_triangles[i].triangles) &&
               a.bone_triangles[i].nodes.size() == b.bone_triangles[i].nodes.size();
    return same;
}

// All that play reads of a mesh.
bool same_skeleton(const SkelMesh& a, const SkelMesh& b) {
    bool same = a.name == b.name && a.bones.size() == b.bones.size() && a.materials == b.materials &&
                a.root_motion_bone == b.root_motion_bone && a.skeletal_depth == b.skeletal_depth &&
                !std::memcmp(&a.mesh_origin, &b.mesh_origin, sizeof a.mesh_origin) &&
                !std::memcmp(&a.bounds_origin, &b.bounds_origin, sizeof a.bounds_origin) &&
                !std::memcmp(&a.bounds_extent, &b.bounds_extent, sizeof a.bounds_extent) &&
                a.bounds_radius == b.bounds_radius && std::equal(a.rot_origin, a.rot_origin + 3, b.rot_origin) &&
                same_bone_triangles(a, b);
    for (size_t i = 0; same && i < a.bones.size(); ++i)
        same = a.bones[i].name == b.bones[i].name && a.bones[i].parent == b.bones[i].parent &&
               !std::memcmp(&a.bones[i].ref, &b.bones[i].ref, sizeof a.bones[i].ref);
    return same;
}

// Every mesh in the memory of `lk`, from closed packages: what a tree gets against the whole mesh.
size_t trees_read_bones_alone(Linker& lk) {
    std::string error;
    struct Kept { Object* object; SkelMesh whole; };
    std::vector<Kept> kept;
    std::vector<Object*> objects;
    for (auto* object : lk.objects()) {
        if (!object || !object->cls || object->cls->name != names().make("SkeletalMesh") || !object->package ||
            object->export_index < 0 || !object->props || (object->flags & RF_ClassDefaultObject)) continue;
        Kept k{object, {}};
        if (!load_skeletal_mesh(lk, object, &k.whole, &error)) continue;
        kept.push_back(std::move(k));
        objects.push_back(object);
    }
    animtree_retain_native_assets(lk, objects, "test", true);
    for (const auto& package : lk.packages()) package->release_bytes();
    for (const auto& k : kept) {
        const auto index = size_t(k.object->export_index);
        const auto* tree = animtree_cached_mesh(lk, k.object);
        CHECK(tree != nullptr);
        if (!tree) continue;
        CHECK(tree->vertices.empty() && tree->indices.empty());
        CHECK_EQ(k.object->package->retained_native_export_bytes(index), 0u);  // more than the decoded mesh
        const bool same = same_skeleton(*tree, k.whole);
        if (!same) std::printf("    another skeleton: %s\n", k.object->path().c_str());
        CHECK(same);
        // The pedestrians ask for the box alone, and a tree has used up the bytes that it is read from.
        animtree_keep_mesh_box(lk, k.object);
        const auto* box = animtree_mesh_box(lk, k.object);
        CHECK(box && !std::memcmp(&box->origin, &k.whole.bounds_origin, sizeof box->origin) &&
              !std::memcmp(&box->extent, &k.whole.bounds_extent, sizeof box->extent));
    }
    CHECK(take_native_export_errors().empty());
    return kept.size();
}
}  // namespace

// The Vita draws its own files, so the triangles of a mesh were decoded for nobody, in the tick that needed the bones.
TEST(me_trees_read_only_the_bones_of_a_mesh) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain || !std::filesystem::exists(std::filesystem::path(plain) / "Escape_p.upk")) {
        amrtest::skip("set ME_SP01_DATA to the staged data and ME_CAMPAIGN_PLAIN to the packages of Flight");
        return;
    }
    size_t meshes = 0;
    for (const auto& zone : campaign::chapter_for_map("Escape_p")->zones) {
        MeRuntime rt;
        sp01::boot(rt, data, plain, zone, "INT");
        World world(rt.linker, *rt.vm);
        meshes += trees_read_bones_alone(rt.linker);
    }
    CHECK(meshes > 0);
    std::printf("    %zu meshes in the zones of Flight\n", meshes);
}

TEST(me_trees_read_the_triangles_of_the_riot_shield) {
    const char* folder = std::getenv("ME_RIOT_PACKAGES");
    if (!folder) {
        amrtest::skip("ME_RIOT_PACKAGES unset");
        return;
    }
    Linker lk;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "WP_RiotShield"}) {
        auto package = Package::load_file(std::string(folder) + "/" + name + ".upk", Package::Mode::kStream, &error);
        if (!package) throw std::runtime_error(name + (": " + error));
        lk.add_package(std::move(package));
    }
    InstanceStats instances;
    lk.link();
    instantiate_all(lk, &instances);
    Vm vm(lk);
    World world(lk, vm);
    CHECK(trees_read_bones_alone(lk) > 0);
    size_t plates = 0;
    for (auto* object : lk.objects())
        if (object && object->cls && object->cls->name == names().make("SkeletalMesh") && object->props &&
            !(object->flags & RF_ClassDefaultObject) && object->export_index >= 0)
            if (const auto* mesh = animtree_cached_mesh(lk, object))
                for (const auto& bone : mesh->bone_triangles) plates += bone.triangles.size() == 1086;
    CHECK_EQ(plates, 2u);
}

// At Waterfall one mesh has almost 16 KiB of properties before its bones.
// Neither binding it nor reading the roof's single face should seek on the game thread.
static void check_figure_reads(const char* plain, const char* stage) {
    Linker lk;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
        auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", Package::Mode::kStream, &error);
        if (!pkg) throw std::runtime_error(error);
        lk.add_package(std::move(pkg));
    }
    const size_t first = lk.packages().size();
    AsyncPackageLoader worker(plain, "");
    for (auto [zone, name] : {std::pair{"E5", "Stormdrain_StdE_Spt"}, std::pair{"E8", "Stormdrain_Roof_spt"}}) {
        AsyncPackageLoader::Result result;
        AsyncPackageLoader::CollisionFiles collision;
        std::string directory = plain;
        if (stage) {
            const auto root = std::string(stage) + "/" + zone;
            directory = root + "/plain";
            collision.main = root + "/collision/" + name + ".alc";
        }
        unsigned units = UINT32_MAX;
        if (!worker.start_bodies(name, directory + "/" + name + ".upk", collision) ||
            !worker.poll_bodies(name, units, result)) throw std::runtime_error("could not transfer level");
        if (!result.package) throw std::runtime_error(result.error);
        if (stage) CHECK(result.collision != nullptr);
        CHECK(result.resident <= AsyncPackageLoader::kBudget);
        lk.add_package(std::move(result.package));
    }
    lk.link();
    InstanceStats instances;
    instantiate_all(lk, &instances);
    const auto* mesh = lk.find_class("Engine.SkeletalMesh");
    MeFaces faces;
    size_t tested = 0;
    for (size_t i = first; i < lk.packages().size(); ++i) {
        const auto& exports = lk.package_exports(i);
        const auto before = io_counters();
        faces.keep(lk, exports);
        CHECK_EQ(io_delta(before).requests, 0u);
        for (auto* o : exports) {
            if (!o || !o->props || !o->is_a(mesh) || (o->flags & RF_ClassDefaultObject)) continue;
            const auto reads = io_counters();
            const auto* skeleton = animtree_kept_mesh(lk, o);
            CHECK_EQ(io_delta(reads).requests, 0u);
            CHECK(skeleton && skeleton->vertices.empty());
            SkelMesh whole;
            if (!load_skeletal_mesh(lk, o, &whole, &error)) throw std::runtime_error(error);
            CHECK(skeleton && same_skeleton(*skeleton, whole));
            ++tested;
        }
    }
    CHECK(tested >= 12);
    CHECK_EQ(faces.kept(), 2u);
}

TEST(me_streamed_figures_and_faces_use_the_worker_reads) {
    const char* plain = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!plain || !std::filesystem::exists(std::filesystem::path(plain) / "Stormdrain_StdE_Spt.upk"))
        return amrtest::skip("requires the chapter 2 packages in ME_MATERIAL_CAMPAIGN_PLAIN");
    check_figure_reads(plain, nullptr);
    if (const char* stage = std::getenv("ME_SP02_STAGE")) check_figure_reads(plain, stage);
}
