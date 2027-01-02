// Host tool: decodes Alice's skeletal mesh and the animations the first-level
// pawn uses, checks them against the cooked counts, exports skinned OBJ/PNG
// previews and writes the Vita-ready skeleton, vertex and animation files.
//
//   amr_skel [--packages DIR] [--preview DIR] [--vita DIR] [--textures DIR]
//            [--tfc DIR] [--ps3] [--views N] [--width N] [--height N] [--no-export]
//            [--mesh Path] [--extra-package FILE.upk] [--pose LABEL=SEQ@FRAC]
//            [--list-sequences] [--no-hair] [--compare-hair] [--preview-vtex DIR]
//
// See docs/SKELETAL.md for the file layouts and the inventory.
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/anim.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/mesh.h"
#include "core/package.h"
#include "core/props.h"
#include "core/skelmesh.h"
#include "core/texture.h"
#include "host/vsk_write.h"

using namespace amr;

namespace {

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};
const char* kPawnComponent = "AliceGame.Default__AlicePawn.AlicePawnSkeletalMeshComponent";

struct Options {
    std::string packages = "../amr-data/packages";
    std::string preview = "../amr-data/skel-preview";
    std::string vita = "../amr-data/vita-skel";
    std::string textures = "../amr-data/vita-textures";
    std::string tfc = "../mac-run/game/AliceGame/CookedXenon";
    bool ps3 = false;
    int views = 2;
    int width = 620;
    int height = 820;
    bool export_files = true;
    std::string mesh_path;
    // "AliceW" (Wonderland) or "AliceL" (London); empty derives it from the
    // mesh name. The set chooses the idle/walk/run clips, the outfit objects
    // and the London hair.
    std::string set_prefix;
    std::string obj_path;      // render one amr_world pose instead of the previews
    std::string render_dir;
    std::string render_name = "world";
    // Extra packages (full .upk paths) linked after the base set. The
    // Wonderland hair archetype lives in the level package (Chapter1_W1_P).
    std::vector<std::string> extra_packages;
    // Extra preview poses "LABEL=SEQUENCE@FRACTION", looked up in every set.
    std::vector<std::string> pose_specs;
    bool list_sequences = false;
    bool no_hair = false;       // skip the hair piece entirely
    bool compare_hair = false;  // also render each view without the hair (same framing)
};

bool file_exists(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::string sanitize(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/' || c == '\\')
            r.push_back('_');
        else
            r.push_back(c);
    }
    return r;
}

Property* find_prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}
bool prop_bool(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}
int32_t prop_int(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return 0;
    if (p->pk == PropKind::Int) {
        int32_t v;
        std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
    if (p->pk == PropKind::Byte) return int32_t(*(o->props + p->offset));
    return 0;
}
float prop_float(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return 0.0f;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
Object* prop_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Component) return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
ScriptArray* prop_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}
Object* array_object(ScriptArray* a, int i) {
    if (!a || i < 0 || i >= a->num || !a->data) return nullptr;
    Object* o = nullptr;
    std::memcpy(&o, static_cast<uint8_t*>(a->data) + size_t(i) * 8, sizeof o);
    return o;
}
bool class_is(Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}
bool class_starts(Object* o, const char* prefix) {
    if (!o || !o->cls) return false;
    std::string n = names().str(o->cls->name);
    return n.compare(0, std::strlen(prefix), prefix) == 0;
}

struct Bounds {
    Vec3 min{1e30f, 1e30f, 1e30f};
    Vec3 max{-1e30f, -1e30f, -1e30f};
    void add(const Vec3& p) {
        min.x = std::min(min.x, p.x);
        min.y = std::min(min.y, p.y);
        min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x);
        max.y = std::max(max.y, p.y);
        max.z = std::max(max.z, p.z);
    }
    Vec3 center() const {
        return Vec3{(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f, (min.z + max.z) * 0.5f};
    }
    Vec3 size() const { return Vec3{max.x - min.x, max.y - min.y, max.z - min.z}; }
};

// --- textures ---------------------------------------------------------------
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

struct MaterialView {
    Object* object = nullptr;
    MaterialInfo info;
    int image = -1;
    bool translucent = false;
    bool masked = false;
};

// --preview-vtex DIR: previews only. When a texture's cache file is missing,
// decode the already converted "<DIR>/<name>.vtex" instead.
std::string g_preview_vtex;

bool load_texture_image(Object* texture, TextureCacheSet& caches, int max_dim, Image* out,
                        std::string* error) {
    TextureData data;
    if (!load_texture(texture, caches, max_dim, &data, error)) {
        if (g_preview_vtex.empty() || !texture) return false;
        std::string verr;
        data = TextureData{};
        if (!read_vita_texture(g_preview_vtex + "/" + names().str(texture->name) + ".vtex", &data,
                               &verr))
            return false;
    }
    if (data.mips.empty()) {
        if (error) *error = "no mip";
        return false;
    }
    std::vector<uint8_t> rgba;
    for (const TextureMip& mip : data.mips) {
        if (!decode_texture_mip(mip, data.format, &rgba, error)) continue;
        out->w = mip.width;
        out->h = mip.height;
        out->rgba = std::move(rgba);
        return true;
    }
    return false;
}

// --- PNG writer (same container as amr_meshes) ------------------------------
uint32_t crc32(const uint8_t* data, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return crc ^ 0xFFFFFFFFu;
}
void put_be32(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x >> 24));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}
void png_chunk(std::vector<uint8_t>* out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, uint32_t(data.size()));
    const size_t start = out->size();
    out->insert(out->end(), type, type + 4);
    out->insert(out->end(), data.begin(), data.end());
    put_be32(out, crc32(out->data() + start, out->size() - start));
}
bool write_png(const std::string& path, const uint8_t* rgba, int width, int height) {
    if (width <= 0 || height <= 0 || !rgba) return false;
    std::vector<uint8_t> raw;
    raw.reserve(size_t(height) * (1 + size_t(width) * 4));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        const uint8_t* row = rgba + size_t(y) * size_t(width) * 4;
        raw.insert(raw.end(), row, row + size_t(width) * 4);
    }
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(uint8_t(n & 0xFF));
        zlib.push_back(uint8_t(n >> 8));
        zlib.push_back(uint8_t((~n) & 0xFF));
        zlib.push_back(uint8_t((~n) >> 8));
        zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    const uint32_t adler = (b << 16) | a;
    zlib.push_back(uint8_t(adler >> 24));
    zlib.push_back(uint8_t(adler >> 16));
    zlib.push_back(uint8_t(adler >> 8));
    zlib.push_back(uint8_t(adler));
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png_chunk(&out, "IHDR", {uint8_t(width >> 24), uint8_t(width >> 16), uint8_t(width >> 8),
                             uint8_t(width), uint8_t(height >> 24), uint8_t(height >> 16),
                             uint8_t(height >> 8), uint8_t(height), 8, 6, 0, 0, 0});
    png_chunk(&out, "IDAT", zlib);
    png_chunk(&out, "IEND", {});
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

// --- poses ------------------------------------------------------------------
struct Pose {
    std::string name;
    std::vector<SkelVertex> vertices;
    Bounds bounds;
};

void skin_mesh(const SkelMesh& mesh, const std::vector<BoneXform>* local, Pose* pose) {
    std::vector<BoneXform> bind;
    skel_bind_world(mesh, &bind);
    std::vector<BoneXform> world;
    if (local) {
        // Compose the local pose down the skeleton. The bind-pose branch uses
        // the already composed ref world transforms.
        world.assign(mesh.bones.size(), BoneXform{});
        for (size_t i = 0; i < mesh.bones.size(); ++i) {
            const BoneXform& l = (*local)[i];
            if (mesh.bones[i].parent >= 0 && size_t(mesh.bones[i].parent) < i)
                world[i] = xform_mul(world[size_t(mesh.bones[i].parent)], l);
            else
                world[i] = l;
        }
    }
    std::vector<Mat4> skin;
    skin.reserve(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const BoneXform& pose_x = local ? world[i] : bind[i];
        skin.push_back(mat4_mul(mat4_from_xform(pose_x), mat4_rigid_inverse(mat4_from_xform(bind[i]))));
    }
    pose->vertices.resize(mesh.vertices.size());
    pose->bounds = Bounds{};
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        SkelVertex& v = pose->vertices[i];
        skin_vertex(mesh.vertices[i], skin, &v.pos, &v.normal);
        v.u = mesh.vertices[i].u;
        v.v = mesh.vertices[i].v;
        pose->bounds.add(v.pos);
    }
}

// Builds per-bone local transforms from an animation; bones without a track
// keep their bind local transform.
bool pose_from_animation(const SkelMesh& mesh, const AnimSet& set, const AnimSequence& sequence,
                         float time, Pose* pose, std::string* error,
                         std::vector<BoneXform>* local_out = nullptr) {
    if (!sequence.ok) {
        if (error) *error = sequence.error;
        return false;
    }
    std::vector<BoneXform> local(mesh.bones.size(), BoneXform{});
    for (size_t i = 0; i < mesh.bones.size(); ++i) local[i] = mesh.bones[i].ref;
    size_t matched = 0;
    for (size_t i = 0; i < set.bone_names.size() && i < sequence.tracks.size(); ++i) {
        // The three Alice sets hold the mesh's 104 names in skeleton order; the
        // fallback lookup by name keeps this correct for other sets.
        int bone = -1;
        if (i < mesh.bones.size() && mesh.bones[i].name == set.bone_names[i]) bone = int(i);
        if (bone < 0) {
            for (size_t b = 0; b < mesh.bones.size(); ++b)
                if (mesh.bones[b].name == set.bone_names[i]) { bone = int(b); break; }
        }
        if (bone < 0) continue;
        const AnimTrack& track = sequence.tracks[i];
        if (track.pos.empty() && track.rot.empty()) continue;
        BoneXform x = local[size_t(bone)];
        sample_track(track, time, sequence.length, false, &x.pos, &x.rot, sequence.basis(size_t(bone)));
        local[size_t(bone)] = x;
        ++matched;
    }
    if (!matched) {
        if (error) *error = "no track matched a mesh bone";
        return false;
    }
    skin_mesh(mesh, &local, pose);
    if (local_out) *local_out = std::move(local);
    return true;
}

// --- software render --------------------------------------------------------
struct Camera {
    Vec3 eye, fwd, right, up;
    float focal = 700.0f;
    int width = 620, height = 820;
    float near = 8.0f;
};

Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
Vec3 vsub(const Vec3& a, const Vec3& b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
Vec3 vmul(const Vec3& a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vcross(const Vec3& a, const Vec3& b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
Vec3 vnorm(const Vec3& a) {
    const float l = std::sqrt(vdot(a, a));
    return l > 1e-9f ? vmul(a, 1.0f / l) : v3(0, 0, 1);
}

Camera make_camera(const Bounds& b, int width, int height, int view) {
    Camera cam;
    cam.width = width;
    cam.height = height;
    cam.focal = float(height) * 0.90f;
    const Vec3 center = b.center();
    const Vec3 size = b.size();
    const float dist = std::max({size.x, size.y, size.z}) * 1.15f + 30.0f;
    Vec3 eye, fwd;
    if (view == 1) {
        eye = vadd(center, v3(0, dist, 0));
        fwd = vnorm(vsub(center, eye));
        cam.up = v3(0, 0, 1);
    } else if (view == 2) {
        eye = vadd(center, v3(dist * 0.75f, dist * 0.75f, dist * 0.18f));
        fwd = vnorm(vsub(center, eye));
        cam.up = v3(0, 0, 1);
    } else if (view == 3) {
        // The bind pose faces +Y, so -Y is its back.
        eye = vadd(center, v3(0, -dist, 0));
        fwd = vnorm(vsub(center, eye));
        cam.up = v3(0, 0, 1);
    } else {
        eye = vadd(center, v3(dist, 0, 0));
        fwd = vnorm(vsub(center, eye));
        cam.up = v3(0, 0, 1);
    }
    cam.eye = eye;
    cam.fwd = fwd;
    cam.right = vnorm(vcross(fwd, cam.up));
    cam.up = vnorm(vcross(cam.right, fwd));
    return cam;
}

// --- London hair ------------------------------------------------------------
// The cooked AliceLHair asset is a guide mesh: 118 scalp vertices and a 397-bone
// strand skeleton whose chains leave the head and end around chest height. The
// Engine.Hair actor tessellates ribbons along those chains at render time
// (TessellationStep 2, StrandWidth 2) with material AliceLHair_Mat_INST; the
// Vita runtime has no hair simulation, so the converter bakes each chain into a
// flat two-sided ribbon at the same stride and keeps the cooked translucent
// material. The scalp triangles are kept as the second section.
SkelMesh build_hair_strands(const SkelMesh& guide, float width, float v_step) {
    SkelMesh out;
    out.name = guide.name;
    out.skeletal_depth = guide.skeletal_depth;
    out.num_uv_sets = 1;
    // The cooked skeleton has 397 strand bones; VSK1 stores a u8 bone index, so
    // keep the scalp root plus one bone per strand chain (the chain root, next
    // to the head). The ribbons still use every cooked chain point for their
    // shape and are weighted to that chain root.
    out.bones.push_back(guide.bones.empty() ? SkelBone{} : guide.bones[0]);
    std::vector<int> chain_bone(guide.bones.size(), -1);
    if (!chain_bone.empty()) chain_bone[0] = 0;
    std::vector<BoneXform> bind;
    skel_bind_world(guide, &bind);
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    auto add_vertex = [&](const Vec3& p, const Vec3& n, float u, float v, int bone) {
        SkelVertex sv;
        sv.pos = p;
        sv.normal = n;
        sv.u = u;
        sv.v = v;
        sv.bone[0] = uint8_t(bone);
        sv.weight[0] = 255;
        out.vertices.push_back(sv);
        lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
    };
    const Vec3 head{0.f, 0.f, 160.f};
    // One chain per child of Root_Hair; each continues through its single child.
    for (size_t b = 0; b < guide.bones.size(); ++b) {
        if (guide.bones[b].parent != 0) continue;
        std::vector<int> chain;
        int at = int(b);
        while (at >= 0 && chain.size() < 64) {
            chain.push_back(at);
            int next = -1;
            for (size_t c = 0; c < guide.bones.size(); ++c)
                if (guide.bones[c].parent == at) { next = int(c); break; }
            at = next;
        }
        if (chain.size() < 2) continue;
        // Up to five skin samples per chain keeps the whole hair mesh within the
        // u8 bone-index limit (49 chains * 5 + root = 246) while letting the
        // strands follow the body along their length.
        const int samples = std::min<int>(5, int(chain.size()));
        std::vector<int> sample_bone(chain.size(), 0);
        for (int s = 0; s < samples; ++s) {
            const size_t at_k = size_t(s) * (chain.size() - 1) / size_t(samples > 1 ? samples - 1 : 1);
            const int hair_bone = int(out.bones.size());
            out.bones.push_back(guide.bones[size_t(chain[at_k])]);
            out.bones[size_t(hair_bone)].parent = 0;
            sample_bone[at_k] = hair_bone;
        }
        for (size_t k = 0; k < chain.size(); ++k) {
            if (sample_bone[k]) continue;
            // Nearest sampled chain point.
            size_t best = 0;
            size_t best_d = size_t(-1);
            for (size_t s = 0; s < chain.size(); ++s) {
                if (!sample_bone[s]) continue;
                const size_t d = s > k ? s - k : k - s;
                if (d < best_d) { best_d = d; best = s; }
            }
            sample_bone[k] = sample_bone[best];
        }
        const uint32_t first = uint32_t(out.vertices.size());
        for (size_t k = 0; k < chain.size(); ++k) {
            const Vec3 p = bind[size_t(chain[k])].pos;
            const Vec3 prev = bind[size_t(chain[k == 0 ? 0 : k - 1])].pos;
            const Vec3 next = bind[size_t(chain[k + 1 < chain.size() ? k + 1 : k])].pos;
            Vec3 tangent = vsub(next, prev);
            if (vdot(tangent, tangent) < 1e-8f) tangent = v3(0, 0, -1);
            Vec3 radial = vsub(p, head);
            if (vdot(radial, radial) < 1e-6f) radial = v3(0, 1, 0);
            Vec3 side = vcross(tangent, radial);
            const float len = std::sqrt(vdot(side, side));
            side = len > 1e-6f ? vmul(side, width * 0.5f / len) : v3(width * 0.5f, 0, 0);
            const Vec3 n = vnorm(radial);
            add_vertex(vadd(p, side), n, 0.0f, float(k) * v_step, sample_bone[k]);
            add_vertex(vsub(p, side), n, 1.0f, float(k) * v_step, sample_bone[k]);
        }
        for (size_t k = 0; k + 1 < chain.size(); ++k) {
            const uint32_t a = first + uint32_t(k) * 2;
            out.indices.push_back(uint16_t(a));
            out.indices.push_back(uint16_t(a + 1));
            out.indices.push_back(uint16_t(a + 2));
            out.indices.push_back(uint16_t(a + 1));
            out.indices.push_back(uint16_t(a + 3));
            out.indices.push_back(uint16_t(a + 2));
        }
    }
    SkelSection strands;
    strands.first_index = 0;
    strands.index_count = uint32_t(out.indices.size());
    strands.material_index = 0;
    out.sections.push_back(strands);
    // The cooked scalp: original vertices/indices, its own UVs, all on bone 0.
    const uint32_t scalp_first = uint32_t(out.indices.size());
    const uint32_t scalp_base = uint32_t(out.vertices.size());
    for (const SkelVertex& sv : guide.vertices) {
        SkelVertex v = sv;
        for (int k = 0; k < 4; ++k) {
            const int mapped = chain_bone[sv.bone[k]];
            v.bone[k] = uint8_t(mapped < 0 ? 0 : mapped);
            if (mapped < 0) v.weight[k] = 0;
        }
        int total = 0;
        for (int k = 0; k < 4; ++k) total += v.weight[k];
        if (total == 0) { v.bone[0] = 0; v.weight[0] = 255; }
        out.vertices.push_back(v);
    }
    for (uint16_t i : guide.indices) out.indices.push_back(uint16_t(i + scalp_base));
    SkelSection scalp;
    scalp.first_index = scalp_first;
    scalp.index_count = uint32_t(guide.indices.size());
    scalp.material_index = 0;
    out.sections.push_back(scalp);
    for (const SkelVertex& sv : guide.vertices) {
        lo.x = std::min(lo.x, sv.pos.x); lo.y = std::min(lo.y, sv.pos.y); lo.z = std::min(lo.z, sv.pos.z);
        hi.x = std::max(hi.x, sv.pos.x); hi.y = std::max(hi.y, sv.pos.y); hi.z = std::max(hi.z, sv.pos.z);
    }
    out.bounds_origin = Vec3{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    out.bounds_extent = Vec3{(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f};
    out.bounds_radius = std::max({out.bounds_extent.x, out.bounds_extent.y, out.bounds_extent.z});
    out.ok = true;
    return out;
}

// A small dark strand texture for the cooked hair material, which has no
// diffuse parameter (its DiffuseColor vector parameter is 0.011). Format 4 is
// A8R8G8B8 in the Vita container; alpha varies across the ribbon width so the
// two-sided translucent hair reads as separate strands.
void make_hair_image(int size, Image* image) {
    image->w = size;
    image->h = size;
    image->rgba.assign(size_t(size) * size_t(size) * 4, 0);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float u = (float(x) + 0.5f) / float(size);
            float edge = std::sin(3.14159265f * u);
            if (edge < 0.0f) edge = 0.0f;
            const int strand = (x * 5) % size;
            const float gap = strand < size / 8 ? 0.25f : 1.0f;
            const uint8_t a = uint8_t(std::max(0.0f, std::min(255.0f, 250.0f * edge * gap)));
            const uint8_t v = uint8_t(22 + ((x * 7 + y * 3) % 11));
            uint8_t* p = &image->rgba[(size_t(y) * size_t(size) + size_t(x)) * 4];
            p[0] = v; p[1] = uint8_t(v * 0.82f); p[2] = uint8_t(v * 0.66f); p[3] = a;
        }
    }
}

bool write_hair_texture(const std::string& path, int size, std::string* error) {
    Image img;
    make_hair_image(size, &img);
    TextureData tex;
    tex.name = "AliceLHair_DM";
    tex.width = tex.height = size;
    tex.format = TextureFormat::A8R8G8B8;
    tex.srgb = true;
    TextureMip mip;
    mip.width = mip.height = size;
    mip.data.resize(size_t(size) * size_t(size) * 4);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const uint8_t* p = &img.rgba[(size_t(y) * size_t(size) + size_t(x)) * 4];
            uint8_t* q = &mip.data[(size_t(y) * size_t(size) + size_t(x)) * 4];
            q[0] = p[3];  // A8R8G8B8 memory order: A, R, G, B
            q[1] = p[0];
            q[2] = p[1];
            q[3] = p[2];
        }
    }
    tex.mips.push_back(std::move(mip));
    return write_vita_texture(tex, path, error);
}

// --- Wonderland hair --------------------------------------------------------
// CHAR_ArcheTypes.ArcheType_AliceWonderland.Hair_0 (AliceGame; Chapter1_W1_P
// links the same archetype) names
// CH_Alice_Graphic.AliceW.AliceWHair: 118 scalp vertices and a 452-bone strand
// skeleton, more than the u8 bone index of VSK1 can address. The ribbons keep
// every cooked chain point for their shape but are not skinned to strand bones:
// each vertex is weighted to a compact set of the body's own Head, Neck and
// upper Spine bones (never a clavicle, arm or hand bone), so the hair follows
// the head and drapes with the back, and an attack swing cannot stretch it.
// Each VSK bone is a copy of its body anchor's bind world transform; the Vita
// outfit pass (and append_piece) binds a piece bone to the nearest body bone,
// which is then the anchor itself at distance zero, so the hair skins exactly
// like the body vertices of those bones.
struct HairAnchor {
    int body_bone = -1;
    float z = 0.0f;       // bind height of the anchor bone
    std::string name;
};

std::string lower_ascii(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Head, Neck and the upper spine links of the body skeleton, top to bottom.
std::vector<HairAnchor> wonderland_hair_anchors(const SkelMesh& body) {
    std::vector<BoneXform> bind;
    skel_bind_world(body, &bind);
    const char* wanted[] = {"head", "neck", "spine3", "spine2", "spine1"};
    std::vector<HairAnchor> out;
    for (const char* w : wanted) {
        for (size_t b = 0; b < body.bones.size(); ++b) {
            const std::string n = lower_ascii(body.bones[b].name);
            // Last token after '-', '_' or ' ' (Bip01-Head, Bip01-Spine2, ...).
            const size_t cut = n.find_last_of("-_ ");
            const std::string tail = cut == std::string::npos ? n : n.substr(cut + 1);
            if (tail != w) continue;
            if (n.find("clavicle") != std::string::npos || n.find("arm") != std::string::npos ||
                n.find("hand") != std::string::npos || n.find("shoulder") != std::string::npos)
                continue;
            HairAnchor a;
            a.body_bone = int(b);
            a.z = bind[b].pos.z;
            a.name = body.bones[b].name;
            out.push_back(a);
            break;
        }
    }
    std::sort(out.begin(), out.end(),
              [](const HairAnchor& a, const HairAnchor& b) { return a.z > b.z; });
    return out;
}

float smooth01(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    t = std::max(0.0f, std::min(1.0f, t));
    return t * t * (3.0f - 2.0f * t);
}

// Weights for one hair point from its bind height: fully on the head over
// the skull, a short Head->Neck->Spine2 hand-over at the nape, and the drape
// below it on the upper spine. The attack clips carry most of the head turn
// in the Neck and Head bones; hair weighted to them below the nape swings
// into the back, while the back itself follows Spine2.
void hair_weights(const std::vector<HairAnchor>& anchors, float z, SkelVertex* v) {
    for (int k = 0; k < 4; ++k) { v->bone[k] = 0; v->weight[k] = 0; }
    if (anchors.empty()) return;
    std::vector<float> level(anchors.size());
    for (size_t i = 0; i < anchors.size(); ++i) level[i] = anchors[i].z;
    const float offsets[] = {-5.0f, -5.0f, 7.0f, 0.0f};  // head, neck, spine2, spine1
    for (size_t i = 0; i < level.size() && i < 4; ++i) level[i] += offsets[i];
    for (size_t i = 1; i < level.size(); ++i)      // keep the levels descending
        level[i] = std::min(level[i], level[i - 1] - 1.0f);
    if (z >= level[0]) { v->bone[0] = 0; v->weight[0] = 255; return; }
    for (size_t i = 0; i + 1 < level.size(); ++i) {
        if (z < level[i + 1]) continue;
        const float t = smooth01(level[i], level[i + 1], z);
        const int w1 = int(std::lround(255.0f * t));
        v->bone[0] = uint8_t(i);
        v->weight[0] = uint8_t(255 - w1);
        v->bone[1] = uint8_t(i + 1);
        v->weight[1] = uint8_t(w1);
        if (!v->weight[0]) { v->bone[0] = v->bone[1]; v->weight[0] = 255; v->bone[1] = 0; v->weight[1] = 0; }
        else if (!v->weight[1]) v->bone[1] = 0;
        return;
    }
    v->bone[0] = uint8_t(anchors.size() - 1);
    v->weight[0] = 255;
}

struct WonderlandHairStats {
    size_t chains = 0, chain_points = 0, max_chain = 0;
    float width = 0.0f, spacing = 0.0f, lowest_z = 0.0f;
};

SkelMesh build_wonderland_hair(const SkelMesh& guide, const std::vector<HairAnchor>& anchors,
                               const SkelMesh& body, WonderlandHairStats* stats) {
    SkelMesh out;
    out.name = guide.name;
    out.skeletal_depth = 1;
    out.num_uv_sets = 1;
    std::vector<BoneXform> body_bind;
    skel_bind_world(body, &body_bind);
    for (const HairAnchor& a : anchors) {
        SkelBone b;
        b.name = "WHair_" + a.name;
        b.parent = -1;
        b.ref = body_bind[size_t(a.body_bone)];
        out.bones.push_back(b);
    }
    std::vector<BoneXform> bind;
    skel_bind_world(guide, &bind);
    // Chains: a chain starts at a bone whose parent is the root (bone 0) or a
    // branch point, and follows single children. A branch point is repeated
    // as the first point of each child chain so the strands stay connected.
    const size_t nb = guide.bones.size();
    std::vector<std::vector<int>> children(nb);
    for (size_t b = 1; b < nb; ++b) {
        const int p = guide.bones[b].parent;
        if (p >= 0 && size_t(p) < nb && p != int(b)) children[size_t(p)].push_back(int(b));
    }
    std::vector<std::vector<int>> chains;
    for (size_t b = 1; b < nb; ++b) {
        const int p = guide.bones[b].parent;
        if (p < 0 || size_t(p) >= nb) continue;
        if (p != 0 && children[size_t(p)].size() == 1) continue;  // continues the parent's chain
        std::vector<int> chain;
        if (p != 0) chain.push_back(p);
        int at = int(b);
        while (at >= 0 && chain.size() < 128) {
            chain.push_back(at);
            at = children[size_t(at)].size() == 1 ? children[size_t(at)][0] : -1;
        }
        if (chain.size() >= 2) chains.push_back(std::move(chain));
    }
    // Ribbon width from the spacing of the chain roots so neighbouring
    // ribbons close into one sheet of hair instead of separate threads.
    std::vector<float> nearest;
    for (size_t i = 0; i < chains.size(); ++i) {
        float best = 1e30f;
        const Vec3 a = bind[size_t(chains[i][1])].pos;
        for (size_t j = 0; j < chains.size(); ++j) {
            if (i == j) continue;
            const Vec3 d = vsub(a, bind[size_t(chains[j][1])].pos);
            best = std::min(best, std::sqrt(vdot(d, d)));
        }
        if (best < 1e29f) nearest.push_back(best);
    }
    std::sort(nearest.begin(), nearest.end());
    const float spacing = nearest.empty() ? 2.0f : nearest[nearest.size() / 2];
    const float width = std::max(2.5f, std::min(7.0f, spacing * 1.6f));
    // Head centre from the cooked scalp; radial directions below it are
    // horizontal so ribbons hanging down the back face outwards.
    Vec3 head{0, 0, 0};
    for (const SkelVertex& sv : guide.vertices) head = vadd(head, sv.pos);
    if (!guide.vertices.empty()) head = vmul(head, 1.0f / float(guide.vertices.size()));
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    auto grow = [&](const Vec3& p) {
        lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
    };
    size_t points = 0, longest = 0;
    for (const std::vector<int>& chain : chains) {
        points += chain.size();
        longest = std::max(longest, chain.size());
        const uint32_t first = uint32_t(out.vertices.size());
        Vec3 previous_side{};
        for (size_t k = 0; k < chain.size(); ++k) {
            const Vec3 p_bind = bind[size_t(chain[k])].pos;
            const Vec3 prev = bind[size_t(chain[k == 0 ? 0 : k - 1])].pos;
            const Vec3 next = bind[size_t(chain[k + 1 < chain.size() ? k + 1 : k])].pos;
            Vec3 tangent = vsub(next, prev);
            if (vdot(tangent, tangent) < 1e-8f) tangent = v3(0, 0, -1);
            Vec3 c = head;
            if (p_bind.z < c.z) c.z = p_bind.z;
            Vec3 radial = vsub(p_bind, c);
            if (vdot(radial, radial) < 1e-6f) radial = v3(0, -1, 0);
            Vec3 side = vcross(tangent, radial);
            const float len = std::sqrt(vdot(side, side));
            side = len > 1e-6f ? vmul(side, 1.0f / len) : v3(1, 0, 0);
            // Keep the two edges on their own sides when the guide bends
            // over the crown. Swapping them makes a bow-tie with a pinhole.
            if (vdot(side, previous_side) < 0.0f) side = vmul(side, -1.0f);
            previous_side = side;
            // A strip spans only a few pixels in the W1 chase camera. Use
            // the authored guide lengths to form separate, tapered locks.
            // Keep the last pair distinct so neither triangle collapses.
            const float t = float(k) / float(chain.size() - 1);
            const float taper = 1.0f - 0.86f * smooth01(0.79f, 1.0f, t);
            side = vmul(side, width * 0.5f * taper);
            const Vec3 n = vnorm(radial);
            SkelVertex sv;
            sv.normal = n;
            sv.v = 0.02f + 0.96f * t;
            hair_weights(anchors, p_bind.z, &sv);
            // Below the skull the strands are lifted 1 unit off the dress so
            // the hair does not depth-fight the back on the Vita.
            const float push =
                anchors.size() > 1 ? smooth01(anchors[0].z, anchors[1].z - 8.0f, p_bind.z) : 0.0f;
            const Vec3 p = vadd(p_bind, vmul(n, push));
            sv.pos = vadd(p, side);
            sv.u = 0.0f;
            out.vertices.push_back(sv);
            sv.pos = vsub(p, side);
            sv.u = 1.0f;
            out.vertices.push_back(sv);
            grow(vadd(p, side));
            grow(vsub(p, side));
        }
        for (size_t k = 0; k + 1 < chain.size(); ++k) {
            const uint32_t a = first + uint32_t(k) * 2;
            out.indices.push_back(uint16_t(a));
            out.indices.push_back(uint16_t(a + 1));
            out.indices.push_back(uint16_t(a + 2));
            out.indices.push_back(uint16_t(a + 1));
            out.indices.push_back(uint16_t(a + 3));
            out.indices.push_back(uint16_t(a + 2));
        }
    }
    // The scalp and locks use the same opaque material and depth state.
    // Append the cap to the same section for a single draw.
    const uint32_t scalp_base = uint32_t(out.vertices.size());
    for (const SkelVertex& sv : guide.vertices) {
        SkelVertex v = sv;
        for (int k = 0; k < 4; ++k) { v.bone[k] = 0; v.weight[k] = 0; }
        v.weight[0] = 255;
        v.u = 0.5f;
        v.v = 0.06f;
        out.vertices.push_back(v);
        grow(v.pos);
    }
    for (uint16_t i : guide.indices) out.indices.push_back(uint16_t(i + scalp_base));
    SkelSection hair;
    hair.first_index = 0;
    hair.index_count = uint32_t(out.indices.size());
    hair.material_index = 0;
    out.sections.push_back(hair);
    out.bounds_origin = Vec3{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    out.bounds_extent = Vec3{(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f};
    out.bounds_radius = std::max({out.bounds_extent.x, out.bounds_extent.y, out.bounds_extent.z});
    out.ok = !anchors.empty() && !chains.empty() && out.vertices.size() < 65536;
    if (stats) {
        stats->chains = chains.size();
        stats->chain_points = points;
        stats->max_chain = longest;
        stats->width = width;
        stats->spacing = spacing;
        stats->lowest_z = lo.z;
    }
    return out;
}

// Fine strands are tonal detail. Cutting four narrow alpha slots into every
// ribbon exposed the bright apron through the lower half of the drape and
// made it sparkle in motion. Keep the opaque character shader eligible.
void make_wonderland_hair_image(int w, int h, Image* image) {
    image->w = w;
    image->h = h;
    image->rgba.assign(size_t(w) * size_t(h) * 4, 0);
    constexpr float tau = 6.28318530718f;
    for (int y = 0; y < h; ++y) {
        const float v = (float(y) + 0.5f) / float(h);
        for (int x = 0; x < w; ++x) {
            const float u = (float(x) + 0.5f) / float(w);
            // Continuous, periodic strand detail also meets at the U seam.
            const float phase = tau * (u + 0.055f * std::sin(tau * v));
            const float lock = 0.5f - 0.5f * std::cos(phase);
            const float fibre = 0.08f * std::sin(4.0f * phase) + 0.04f * std::cos(7.0f * phase);
            const float shade = 0.77f + 0.36f * lock + fibre;
            const float band = (v - 0.21f - 0.04f * lock) / 0.11f;
            const float sheen = std::exp(-band * band) * (0.42f + 0.58f * lock + fibre);
            const float r = 33.0f * shade + 36.0f * sheen;
            const float g = 24.0f * shade + 29.0f * sheen;
            const float b = 22.0f * shade + 28.0f * sheen;
            uint8_t* p = &image->rgba[(size_t(y) * size_t(w) + size_t(x)) * 4];
            p[0] = uint8_t(std::min(255.0f, r));
            p[1] = uint8_t(std::min(255.0f, g));
            p[2] = uint8_t(std::min(255.0f, b));
            p[3] = 255;
        }
    }
}

bool write_rgba_texture(const Image& img, const std::string& name, const std::string& path,
                        std::string* error) {
    TextureData tex;
    tex.name = name;
    tex.width = img.w;
    tex.height = img.h;
    tex.format = TextureFormat::A8R8G8B8;
    tex.srgb = true;
    TextureMip mip;
    mip.width = img.w;
    mip.height = img.h;
    mip.data.resize(size_t(img.w) * size_t(img.h) * 4);
    for (size_t i = 0; i < size_t(img.w) * size_t(img.h); ++i) {
        const uint8_t* p = &img.rgba[i * 4];
        uint8_t* q = &mip.data[i * 4];
        q[0] = p[3];  // A8R8G8B8 memory order: A, R, G, B
        q[1] = p[0];
        q[2] = p[1];
        q[3] = p[2];
    }
    tex.mips.push_back(std::move(mip));
    return write_vita_texture(tex, path, error);
}

// --- preview composition ----------------------------------------------------
struct ExtraPiece {
    std::string file;
    SkelMesh mesh;
    std::vector<MaterialView> materials;
    std::vector<int> attach;
};

std::vector<int> attach_to_body(const SkelMesh& body, const SkelMesh& piece) {
    std::vector<BoneXform> body_bind, piece_bind;
    skel_bind_world(body, &body_bind);
    skel_bind_world(piece, &piece_bind);
    std::vector<int> attach(piece.bones.size(), -1);
    for (size_t i = 0; i < piece.bones.size(); ++i) {
        int best = -1;
        float best_d2 = 1e30f;
        for (size_t j = 0; j < body.bones.size(); ++j) {
            const Vec3 d = vsub(piece_bind[i].pos, body_bind[j].pos);
            const float d2 = vdot(d, d);
            if (d2 < best_d2) { best_d2 = d2; best = int(j); }
        }
        attach[i] = best;
    }
    return attach;
}

// Appends one rigidly bound piece to a body pose and to the render mesh, using
// the same nearest-bone substitution as the Vita outfit path.
void append_piece(const SkelMesh& body, const std::vector<BoneXform>* body_local,
                  const ExtraPiece& piece, Pose* pose, SkelMesh* cmesh,
                  std::vector<MaterialView>* cmats) {
    std::vector<BoneXform> body_bind;
    skel_bind_world(body, &body_bind);
    std::vector<BoneXform> body_world(body.bones.size());
    for (size_t i = 0; i < body.bones.size(); ++i) {
        if (!body_local) body_world[i] = body_bind[i];
        else if (body.bones[i].parent >= 0)
            body_world[i] = xform_mul(body_world[size_t(body.bones[i].parent)], (*body_local)[i]);
        else
            body_world[i] = (*body_local)[i];
    }
    std::vector<Mat4> skin(piece.mesh.bones.size());
    for (size_t i = 0; i < piece.mesh.bones.size(); ++i) {
        const int j = piece.attach[i];
        if (j < 0 || size_t(j) >= body_world.size()) {
            skin[i] = Mat4{};
            continue;
        }
        skin[i] = mat4_mul(mat4_from_xform(body_world[size_t(j)]),
                           mat4_rigid_inverse(mat4_from_xform(body_bind[size_t(j)])));
    }
    const uint32_t vertex_base = uint32_t(pose->vertices.size());
    for (const SkelVertex& sv : piece.mesh.vertices) {
        SkelVertex out = sv;
        skin_vertex(sv, skin, &out.pos, &out.normal);
        pose->vertices.push_back(out);
        pose->bounds.add(out.pos);
    }
    const uint32_t index_base = uint32_t(cmesh->indices.size());
    for (uint16_t i : piece.mesh.indices) cmesh->indices.push_back(uint16_t(i + vertex_base));
    const int material_base = int(cmats->size());
    for (const MaterialView& mv : piece.materials) cmats->push_back(mv);
    for (const SkelSection& sec : piece.mesh.sections) {
        SkelSection s = sec;
        s.first_index = index_base + sec.first_index;
        s.material_index = sec.material_index >= 0 ? material_base + sec.material_index : -1;
        cmesh->sections.push_back(s);
    }
}

// --- OBJ/MTL ----------------------------------------------------------------
bool export_obj(const Pose& pose, const SkelMesh& mesh,
                const std::vector<MaterialView>& materials, const std::string& dir,
                const std::string& base, int* textures_written, std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::create_directories(dir + "/textures", ec);
    const std::string obj = dir + "/" + base + ".obj";
    const std::string mtl = dir + "/" + base + ".mtl";
    std::FILE* f = std::fopen(obj.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + obj;
        return false;
    }
    std::fprintf(f, "# amr_skel %s, UE units (Z up)\n", base.c_str());
    std::fprintf(f, "mtllib %s.mtl\n", base.c_str());
    for (const SkelVertex& v : pose.vertices)
        std::fprintf(f, "v %.5f %.5f %.5f\n", double(v.pos.x), double(v.pos.y), double(v.pos.z));
    for (const SkelVertex& v : pose.vertices)
        std::fprintf(f, "vt %.6f %.6f\n", double(v.u), double(1.0f - v.v));
    for (const SkelVertex& v : pose.vertices)
        std::fprintf(f, "vn %.5f %.5f %.5f\n", double(v.normal.x), double(v.normal.y),
                     double(v.normal.z));
    for (size_t s = 0; s < mesh.sections.size(); ++s) {
        const SkelSection& sec = mesh.sections[s];
        const int mat = sec.material_index >= 0 ? sec.material_index : -1;
        if (mat >= 0 && size_t(mat) < materials.size())
            std::fprintf(f, "usemtl MAT_%d\n", mat);
        for (uint32_t i = 0; i + 2 < sec.index_count; i += 3) {
            const uint32_t base_i = sec.first_index + i;
            if (base_i + 2 >= mesh.indices.size()) break;
            const uint32_t i0 = mesh.indices[base_i] + 1;
            const uint32_t i1 = mesh.indices[base_i + 1] + 1;
            const uint32_t i2 = mesh.indices[base_i + 2] + 1;
            std::fprintf(f, "f %u/%u/%u %u/%u/%u %u/%u/%u\n", i0, i0, i0, i1, i1, i1, i2, i2,
                         i2);
        }
    }
    std::fclose(f);
    std::FILE* m = std::fopen(mtl.c_str(), "wb");
    if (!m) {
        if (error) *error = "cannot write " + mtl;
        return false;
    }
    std::fprintf(m, "# amr_skel materials\n");
    for (size_t i = 0; i < materials.size(); ++i) {
        const MaterialView& mv = materials[i];
        std::fprintf(m, "\nnewmtl MAT_%zu\nKd 1 1 1\nKa 0 0 0\nKs 0 0 0\nillum 1\n", i);
        if (mv.image >= 0) {
            std::fprintf(m, "map_Kd textures/%s.png\n", sanitize(mv.info.texture_name).c_str());
            ++*textures_written;
        }
        if (mv.info.blend == MaterialBlend::Translucent) std::fprintf(m, "d 0.5\n");
    }
    std::fclose(m);
    return true;
}


struct ClipV {
    float vx = 0, vy = 0, vz = 0, u = 0, v = 0;
};
ClipV lerp_clip(const ClipV& a, const ClipV& b, float t) {
    return ClipV{a.vx + (b.vx - a.vx) * t, a.vy + (b.vy - a.vy) * t,
                 a.vz + (b.vz - a.vz) * t, a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t};
}

void render_pose(const Pose& pose, const SkelMesh& mesh, const std::vector<MaterialView>& materials,
                 const std::vector<Image>& images, int view, const std::string& path, int width,
                 int height) {
    Camera cam = make_camera(pose.bounds, width, height, view);
    std::vector<uint8_t> color(size_t(width) * size_t(height) * 4);
    std::vector<float> depth(size_t(width) * size_t(height), 1e30f);
    for (int y = 0; y < height; ++y) {
        const float t = float(y) / float(height);
        const uint8_t r = uint8_t(18 + 16 * t), g = uint8_t(20 + 18 * t), b = uint8_t(26 + 24 * t);
        for (int x = 0; x < width; ++x) {
            uint8_t* p = &color[(size_t(y) * size_t(width) + size_t(x)) * 4];
            p[0] = r;
            p[1] = g;
            p[2] = b;
            p[3] = 255;
        }
    }
    const Vec3 light = vnorm(v3(-0.4f, -0.6f, 0.7f));
    auto sample = [&](int image, float u, float v, uint8_t out[4]) {
        if (image < 0 || size_t(image) >= images.size() || images[size_t(image)].rgba.empty()) {
            out[0] = 185;
            out[1] = 175;
            out[2] = 170;
            out[3] = 255;
            return;
        }
        const Image& img = images[size_t(image)];
        float fu = u - std::floor(u);
        float fv = v - std::floor(v);
        int x = std::max(0, std::min(img.w - 1, int(fu * float(img.w))));
        int y = std::max(0, std::min(img.h - 1, int(fv * float(img.h))));
        const uint8_t* p = &img.rgba[(size_t(y) * size_t(img.w) + size_t(x)) * 4];
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = p[3];
    };
    for (const SkelSection& sec : mesh.sections) {
        int image = -1;
        bool masked = false, translucent = false;
        if (sec.material_index >= 0 && size_t(sec.material_index) < materials.size()) {
            const MaterialView& mv = materials[size_t(sec.material_index)];
            image = mv.image;
            masked = mv.info.blend == MaterialBlend::Masked;
            translucent = mv.info.blend == MaterialBlend::Translucent;
        }
        for (uint32_t i = 0; i + 2 < sec.index_count; i += 3) {
            const uint32_t bi = sec.first_index + i;
            if (bi + 2 >= mesh.indices.size()) break;
            Vec3 p[3];
            ClipV cv[3];
            bool ok = true;
            for (int k = 0; k < 3; ++k) {
                const uint32_t vi = mesh.indices[bi + uint32_t(k)];
                if (vi >= pose.vertices.size()) {
                    ok = false;
                    break;
                }
                p[k] = pose.vertices[vi].pos;
                const Vec3 rel = vsub(p[k], cam.eye);
                cv[k].vx = vdot(rel, cam.fwd);
                cv[k].vy = vdot(rel, cam.right);
                cv[k].vz = vdot(rel, cam.up);
                cv[k].u = pose.vertices[vi].u;
                cv[k].v = pose.vertices[vi].v;
            }
            if (!ok) continue;
            ClipV poly[5];
            int np = 0;
            for (int k = 0; k < 3; ++k) {
                const ClipV& a = cv[k];
                const ClipV& b = cv[(k + 1) % 3];
                const bool ain = a.vx >= cam.near;
                const bool bin = b.vx >= cam.near;
                if (ain) poly[np++] = a;
                if (ain != bin) poly[np++] = lerp_clip(a, b, (cam.near - a.vx) / (b.vx - a.vx));
            }
            if (np < 3) continue;
            const Vec3 face = vnorm(vcross(vsub(p[1], p[0]), vsub(p[2], p[0])));
            const float ndotl = std::fabs(vdot(face, light));
            const float shade = 0.48f + 0.52f * ndotl;
            for (int tri = 1; tri + 1 < np; ++tri) {
                const ClipV* vv[3] = {&poly[0], &poly[tri], &poly[tri + 1]};
                float sx[3], sy[3], iw[3];
                for (int k = 0; k < 3; ++k) {
                    sx[k] = float(width) * 0.5f + (vv[k]->vy / vv[k]->vx) * cam.focal;
                    sy[k] = float(height) * 0.5f - (vv[k]->vz / vv[k]->vx) * cam.focal;
                    iw[k] = 1.0f / vv[k]->vx;
                }
                const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) -
                                   (sx[2] - sx[0]) * (sy[1] - sy[0]);
                if (std::fabs(area) < 1e-7f) continue;
                const int minx = std::max(0, int(std::floor(std::min({sx[0], sx[1], sx[2]}))));
                const int maxx = std::min(width - 1, int(std::ceil(std::max({sx[0], sx[1], sx[2]}))));
                const int miny = std::max(0, int(std::floor(std::min({sy[0], sy[1], sy[2]}))));
                const int maxy = std::min(height - 1, int(std::ceil(std::max({sy[0], sy[1], sy[2]}))));
                for (int y = miny; y <= maxy; ++y) {
                    for (int x = minx; x <= maxx; ++x) {
                        const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                        float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                        float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                        const float invw = w0 * iw[0] + w1 * iw[1] + w2 * iw[2];
                        if (invw <= 0.0f) continue;
                        const float z = 1.0f / invw;
                        if (z >= depth[size_t(y) * size_t(width) + size_t(x)]) continue;
                        const float u = (w0 * vv[0]->u * iw[0] + w1 * vv[1]->u * iw[1] +
                                         w2 * vv[2]->u * iw[2]) / invw;
                        const float v = (w0 * vv[0]->v * iw[0] + w1 * vv[1]->v * iw[1] +
                                         w2 * vv[2]->v * iw[2]) / invw;
                        uint8_t tex[4];
                        sample(image, u, v, tex);
                        if (masked && tex[3] < 128) continue;
                        auto shade_byte = [&](uint8_t c) {
                            return uint8_t(std::max(0.0f, std::min(255.0f, float(c) * shade)));
                        };
                        uint8_t* px4 = &color[(size_t(y) * size_t(width) + size_t(x)) * 4];
                        const uint8_t r = shade_byte(tex[0]), g = shade_byte(tex[1]),
                                      b = shade_byte(tex[2]);
                        if (translucent) {
                            px4[0] = uint8_t((px4[0] + r) / 2);
                            px4[1] = uint8_t((px4[1] + g) / 2);
                            px4[2] = uint8_t((px4[2] + b) / 2);
                        } else {
                            px4[0] = r;
                            px4[1] = g;
                            px4[2] = b;
                        }
                        px4[3] = 255;
                        depth[size_t(y) * size_t(width) + size_t(x)] = z;
                    }
                }
            }
        }
    }
    write_png(path, color.data(), width, height);
}

// --- Vita files -------------------------------------------------------------
// The VSK1/VAN1 layouts live in host/vsk_write.cpp so the NPC converter writes
// the same bytes; this tool only maps its resolved materials into that table.
bool write_vita_mesh_views(const SkelMesh& mesh, const std::vector<MaterialView>& materials,
                           const std::string& path, std::string* error) {
    std::vector<VitaMeshMaterial> table;
    table.reserve(materials.size());
    for (const MaterialView& m : materials) {
        VitaMeshMaterial v;
        v.name = m.info.name;
        v.texture = m.info.texture_name;
        v.two_sided = m.info.two_sided;
        v.masked = m.info.blend == MaterialBlend::Masked;
        v.translucent = m.info.blend == MaterialBlend::Translucent;
        table.push_back(std::move(v));
    }
    return write_vita_mesh(mesh, table, path, error);
}

bool write_vita_anim_set(const SkelMesh& mesh, const AnimSet& set, const AnimSequence& sequence,
                         const std::string& path, std::string* error) {
    return write_vita_anim(mesh, set, sequence, path, error);
}

// --- AnimTree inventory -----------------------------------------------------
struct TreeInventory {
    std::map<std::string, int> classes;
    std::vector<std::pair<std::string, std::string>> sequences;  // node name -> SeqName
    std::vector<std::string> controls;
    int nodes = 0;
};

void collect_tree(Object* root, TreeInventory* inv) {
    std::vector<Object*> queue{root};
    std::unordered_set<Object*> seen;
    seen.insert(root);
    auto enqueue = [&](Object* o) {
        if (!o || seen.count(o)) return;
        seen.insert(o);
        if (class_starts(o, "AnimNode") || class_starts(o, "Skel") ||
            class_starts(o, "AliceGameAnimNode")) {
            queue.push_back(o);
        }
    };
    while (!queue.empty()) {
        Object* node = queue.back();
        queue.pop_back();
        if (node != root) {
            ++inv->nodes;
            inv->classes[names().str(node->cls->name)] += 1;
            if (class_is(node, "AnimNodeSequence") || class_is(node, "AnimNodeSequenceBlendBase") ||
                class_is(node, "AnimNodeSequenceBlendByAim") ||
                class_is(node, "AliceGameAnimNode_BlendBase")) {
                std::string seq;
                Property* p = find_prop(node, "SeqName");
                if (p && p->pk == PropKind::Name && node->props) {
                    Name n;
                    std::memcpy(&n, node->props + p->offset, sizeof n);
                    seq = names().str(n);
                }
                if (seq.empty()) {
                    p = find_prop(node, "AnimSeqName");
                    if (p && p->pk == PropKind::Name && node->props) {
                        Name n;
                        std::memcpy(&n, node->props + p->offset, sizeof n);
                        seq = names().str(n);
                    }
                }
                inv->sequences.push_back({names().str(node->name), seq});
            }
            if (class_starts(node, "Skel"))
                inv->controls.push_back(names().str(node->name) + " (" +
                                        names().str(node->cls->name) + ")");
        }
        if (!node->props || !node->cls) continue;
        for (Property* p : node->cls->all_props) {
            if (!p) continue;
            const uint8_t* value = node->props + p->offset;
            if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
                Object* o = nullptr;
                std::memcpy(&o, value, sizeof o);
                enqueue(o);
            } else if (p->pk == PropKind::Array) {
                Property* inner = prop_inner(p);
                auto* a = reinterpret_cast<const ScriptArray*>(value);
                if (!inner || !a || !a->data) continue;
                const int32_t stride = prop_element_stride(inner);
                if (stride <= 0) continue;
                if (inner->pk == PropKind::Object || inner->pk == PropKind::Component) {
                    for (int32_t i = 0; i < a->num; ++i) {
                        Object* o = nullptr;
                        std::memcpy(&o, static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride),
                                    sizeof o);
                        enqueue(o);
                    }
                } else if (inner->pk == PropKind::Struct) {
                    Struct* ss = prop_struct_type(inner);
                    if (!ss) continue;
                    for (int32_t i = 0; i < a->num; ++i) {
                        const uint8_t* e =
                            static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
                        for (Property* q : ss->all_props) {
                            if (!q || (q->pk != PropKind::Object && q->pk != PropKind::Component))
                                continue;
                            Object* o = nullptr;
                            std::memcpy(&o, e + q->offset, sizeof o);
                            enqueue(o);
                        }
                    }
                }
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--preview") opt.preview = next();
        else if (a == "--vita") opt.vita = next();
        else if (a == "--textures") opt.textures = next();
        else if (a == "--tfc") opt.tfc = next();
        else if (a == "--ps3") opt.ps3 = true;
        else if (a == "--views") opt.views = std::stoi(next());
        else if (a == "--width") opt.width = std::stoi(next());
        else if (a == "--height") opt.height = std::stoi(next());
        else if (a == "--no-export") opt.export_files = false;
        else if (a == "--mesh") opt.mesh_path = next();
        else if (a == "--set-prefix") opt.set_prefix = next();
        else if (a == "--obj") opt.obj_path = next();
        else if (a == "--render-dir") opt.render_dir = next();
        else if (a == "--render-name") opt.render_name = next();
        else if (a == "--extra-package") opt.extra_packages.push_back(next());
        else if (a == "--pose") opt.pose_specs.push_back(next());
        else if (a == "--list-sequences") opt.list_sequences = true;
        else if (a == "--no-hair") opt.no_hair = true;
        else if (a == "--compare-hair") opt.compare_hair = true;
        else if (a == "--preview-vtex") g_preview_vtex = next();
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    if (opt.ps3 && !ps3_texture_support()) {
        std::fprintf(stderr, "--ps3 requires a host build with zlib >= 1.2.9\n");
        return 2;
    }
    const auto t0 = std::chrono::steady_clock::now();
    Linker lk;
    int packages = 0;
    for (const char* name : kBasePackages) {
        const std::string path = opt.packages + "/" + name + ".upk";
        if (!file_exists(path)) continue;
        std::string err;
        auto p = Package::load_file(path, Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
        ++packages;
    }
    for (const std::string& path : opt.extra_packages) {
        std::string err;
        auto p = Package::load_file(path, Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", path.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
        ++packages;
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);
    const auto t1 = std::chrono::steady_clock::now();
    std::printf("packages %d; load/link/instantiate %.1f ms; link errors %zu\n", packages,
                std::chrono::duration<double, std::milli>(t1 - t0).count(), lk.errors().size());

    Object* component = lk.find(kPawnComponent);
    Object* mesh_object = nullptr;
    Object* tree = nullptr;
    std::vector<Object*> anim_sets;
    if (component) {
        mesh_object = prop_object(component, "SkeletalMesh");
        tree = prop_object(component, "AnimTreeTemplate");
        ScriptArray* sets = prop_array(component, "AnimSets");
        for (int i = 0; sets && i < sets->num; ++i)
            if (Object* s = array_object(sets, i)) anim_sets.push_back(s);
        std::printf("pawn component %s\n", component->path().c_str());
        std::printf("  SkeletalMesh %s\n", mesh_object ? mesh_object->path().c_str() : "None");
        std::printf("  AnimTreeTemplate %s\n", tree ? tree->path().c_str() : "None");
        for (Object* s : anim_sets) std::printf("  AnimSet %s\n", s->path().c_str());
        std::printf("  bPauseAnims %d, GlobalAnimRateScale %.2f, bAnimTreeInitialised %d\n",
                    prop_bool(component, "bPauseAnims") ? 1 : 0,
                    double(prop_float(component, "GlobalAnimRateScale")),
                    prop_bool(component, "bAnimTreeInitialised") ? 1 : 0);
    }
    if (!opt.mesh_path.empty()) mesh_object = lk.find(opt.mesh_path);
    if (!mesh_object) {
        std::fprintf(stderr, "no SkeletalMesh object\n");
        return 1;
    }
    const auto t2 = std::chrono::steady_clock::now();
    SkelMesh mesh;
    std::string err;
    const auto platform = opt.ps3 ? SkelPlatform::PS3 : SkelPlatform::Xenon;
    if (!load_skeletal_mesh(lk, mesh_object, &mesh, &err, platform)) {
        std::fprintf(stderr, "mesh decode failed: %s\n", err.c_str());
        return 1;
    }
    // AliceW (Wonderland) and AliceL (London) are different cooked meshes with
    // the same skeleton; their AnimSets and outfit objects follow the family.
    std::string prefix = opt.set_prefix;
    if (prefix.empty())
        prefix = mesh.name.find("AliceL") != std::string::npos ? "AliceL" : "AliceW";
    const bool london = prefix == "AliceL";
    std::printf("mesh family %s (%s)\n", prefix.c_str(), london ? "London" : "Wonderland");
    size_t triangles = 0;
    for (const SkelSection& s : mesh.sections) triangles += s.index_count / 3;
    std::printf("mesh %s: %zu bones, %zu vertices, %zu indices (%zu triangles), %zu sections, "
                "%zu materials\n",
                mesh.name.c_str(), mesh.bones.size(), mesh.vertices.size(), mesh.indices.size(),
                triangles, mesh.sections.size(), mesh.materials.size());
    std::printf("  bounds (%.2f %.2f %.2f) +- (%.2f %.2f %.2f); radius %.2f; depth %d\n",
                double(mesh.bounds_origin.x), double(mesh.bounds_origin.y),
                double(mesh.bounds_origin.z), double(mesh.bounds_extent.x),
                double(mesh.bounds_extent.y), double(mesh.bounds_extent.z),
                double(mesh.bounds_radius), mesh.skeletal_depth);
    std::printf("  streams: positions %zu B, UVs %zu B, influences %zu B, bone records %zu B; "
                "packed positions %d, full-precision UVs %d\n",
                mesh.bytes_positions, mesh.bytes_uvs, mesh.bytes_influences, mesh.bytes_bones,
                mesh.packed_positions ? 1 : 0, mesh.full_precision_uvs ? 1 : 0);
    int max_inf = 0;
    for (const SkelVertex& v : mesh.vertices) {
        int k = 0;
        for (int i = 0; i < 4; ++i) k += v.weight[i] ? 1 : 0;
        max_inf = std::max(max_inf, k);
    }
    std::printf("  max influences per vertex %d\n", max_inf);
    for (size_t i = 0; i < mesh.materials.size(); ++i)
        std::printf("  material %zu: %s\n", i,
                    mesh.materials[i] ? mesh.materials[i]->path().c_str() : "None");

    if (tree) {
        TreeInventory inv;
        collect_tree(tree, &inv);
        std::printf("AnimTree %s: %d nodes\n", tree->path().c_str(), inv.nodes);
        for (const auto& kv : inv.classes)
            std::printf("  node class %-42s %d\n", kv.first.c_str(), kv.second);
        std::printf("  sequence nodes %zu\n", inv.sequences.size());
        for (size_t i = 0; i < inv.sequences.size(); ++i)
            std::printf("    %-34s -> %s\n", inv.sequences[i].first.c_str(),
                        inv.sequences[i].second.c_str());
        std::printf("  skel controls %zu\n", inv.controls.size());
        for (size_t i = 0; i < inv.controls.size() && i < 16; ++i)
            std::printf("    %s\n", inv.controls[i].c_str());
    }

    // Decode the three sets and keep the one holding idle/walk/run.
    std::vector<AnimSet> sets;
    int anim_failures = 0;
    for (Object* set_object : anim_sets) {
        AnimSet set;
        std::string set_error;
        const bool ok = load_anim_set(lk, set_object, &set, &set_error);
        int failures = 0, additive = 0;
        size_t stream_bytes = 0, key_bytes = 0;
        std::map<int, int> rot_formats, trans_formats, key_formats;
        for (const AnimSequence& s : set.sequences) {
            if (!s.ok) ++failures;
            if (s.additive) ++additive;
            stream_bytes += s.compressed_bytes;
            key_bytes += s.key_bytes;
            ++rot_formats[s.rot_format];
            ++trans_formats[s.trans_format];
            ++key_formats[s.key_format];
        }
        anim_failures += failures;
        std::printf("AnimSet %s: %zu tracks, %zu sequences, %d additive, %d failures, "
                    "compressed %zu B, decoded keys %zu B\n",
                    set.name.c_str(), set.bone_names.size(), set.sequences.size(), additive,
                    failures, stream_bytes, key_bytes);
        auto formats = [](const char* label, const std::map<int, int>& m) {
            std::printf("  %s formats", label);
            for (const auto& kv : m) std::printf(" %d:%d", kv.first, kv.second);
            std::printf("\n");
        };
        formats("rotation", rot_formats);
        formats("translation", trans_formats);
        formats("key", key_formats);
        if (!ok) std::printf("  first error: %s\n", set_error.c_str());
        for (const AnimSequence& s : set.sequences) {
            if (s.name.rfind("AliceW_", 0) == 0 && (s.name.find("Idle") != std::string::npos ||
                                                    s.name == "AliceW_Walk" || s.name == "AliceW_Run"))
                std::printf("  %-28s %4d frames %6.3f s %6zu B\n", s.name.c_str(), s.num_frames,
                            double(s.length), s.compressed_bytes);
        }
        sets.push_back(std::move(set));
    }
    const auto t3 = std::chrono::steady_clock::now();
    std::printf("decode time: mesh %.1f ms, animations %.1f ms\n",
                std::chrono::duration<double, std::milli>(t2 - t1).count(),
                std::chrono::duration<double, std::milli>(t3 - t2).count());

    // Materials and textures (the four mesh sections).
    std::unordered_map<Object*, MaterialInfo> material_cache;
    std::vector<MaterialView> materials;
    std::vector<Image> images;
    std::unordered_map<Object*, int> image_of;
    TextureCacheSet caches(opt.tfc, opt.ps3 ? TexturePlatform::PS3 : TexturePlatform::Xenon);
    int texture_failures = 0;
    for (Object* m : mesh.materials) {
        MaterialView mv;
        mv.object = m;
        if (m) {
            auto it = material_cache.find(m);
            if (it == material_cache.end()) {
                it = material_cache.emplace(m, resolve_material(lk, m)).first;
            }
            mv.info = it->second;
        }
        mv.masked = mv.info.blend == MaterialBlend::Masked;
        mv.translucent = mv.info.blend == MaterialBlend::Translucent;
        if (mv.info.texture && !mv.info.texture_name.empty()) {
            auto it = image_of.find(mv.info.texture);
            if (it != image_of.end()) {
                mv.image = it->second;
            } else {
                Image img;
                std::string terr;
                if (load_texture_image(mv.info.texture, caches, 512, &img, &terr)) {
                    images.push_back(std::move(img));
                    mv.image = int(images.size()) - 1;
                    image_of[mv.info.texture] = mv.image;
                } else {
                    ++texture_failures;
                    std::printf("  texture %s failed: %s\n", mv.info.texture_name.c_str(),
                                terr.c_str());
                }
            }
        }
        std::printf("  material %s -> %s (%s, %s)\n", mv.info.name.c_str(),
                    mv.info.texture_name.empty() ? "no texture" : mv.info.texture_name.c_str(),
                    mv.info.rule.c_str(), material_blend_name(mv.info.blend));
        materials.push_back(std::move(mv));
    }

    // London pieces: the same separate ClothComponents the London archetype
    // names, plus the hair strands. They are loaded here so the previews show
    // the whole costume; the export block writes them as their own .vsk files.
    // Wonderland loads the pawn's own skirt/bow/ribbon the same way, for the
    // previews only (its export block below re-reads them), plus the
    // Wonderland archetype's hair unless --no-hair.
    std::vector<ExtraPiece> pieces;
    SkelMesh hair_mesh;
    MaterialView hair_material;
    struct PieceSpec {
        const char* component;
        const char* file;
    };
    const PieceSpec london_specs[] = {
        {"CHAR_ArcheTypes.Archetype_AliceLondon.AliceSkirt", "alice_skirt.vsk"},
        {"CHAR_ArcheTypes.Archetype_AliceLondon.AliceBow", "alice_bow.vsk"},
        {"CHAR_ArcheTypes.Archetype_AliceLondon.AliceRibbon", "alice_ribbon.vsk"},
    };
    const PieceSpec wonderland_specs[] = {
        {"AliceGame.Default__AlicePawn.AliceSkirt", "alice_skirt.vsk"},
        {"AliceGame.Default__AlicePawn.AliceBow", "alice_bow.vsk"},
        {"AliceGame.Default__AlicePawn.AliceRibbon", "alice_ribbon.vsk"},
    };
    {
        const PieceSpec* specs_begin = london ? london_specs : wonderland_specs;
        const PieceSpec* specs_end = specs_begin + 3;
        for (const PieceSpec* spec_it = specs_begin; spec_it != specs_end; ++spec_it) {
            const PieceSpec& spec = *spec_it;
            Object* comp = lk.find(spec.component);
            Object* obj = comp ? prop_object(comp, "SkeletalMesh") : nullptr;
            if (!obj) continue;
            ExtraPiece piece;
            piece.file = spec.file;
            std::string perr;
            if (!load_skeletal_mesh(lk, obj, &piece.mesh, &perr, platform)) {
                std::printf("piece %s: %s\n", spec.component, perr.c_str());
                continue;
            }
            for (Object* m : piece.mesh.materials) {
                MaterialView mv;
                mv.object = m;
                if (m) {
                    auto it = material_cache.find(m);
                    if (it == material_cache.end())
                        it = material_cache.emplace(m, resolve_material(lk, m)).first;
                    mv.info = it->second;
                }
                mv.masked = mv.info.blend == MaterialBlend::Masked;
                mv.translucent = mv.info.blend == MaterialBlend::Translucent;
                if (mv.info.texture && !mv.info.texture_name.empty()) {
                    auto it = image_of.find(mv.info.texture);
                    if (it != image_of.end()) mv.image = it->second;
                    else {
                        Image img;
                        std::string terr;
                        if (load_texture_image(mv.info.texture, caches, 512, &img, &terr)) {
                            images.push_back(std::move(img));
                            mv.image = int(images.size()) - 1;
                            image_of[mv.info.texture] = mv.image;
                        }
                    }
                }
                piece.materials.push_back(std::move(mv));
            }
            piece.attach = attach_to_body(mesh, piece.mesh);
            std::printf("piece %s: %zu bones, %zu vertices, %zu triangles\n", spec.file,
                        piece.mesh.bones.size(), piece.mesh.vertices.size(),
                        piece.mesh.indices.size() / 3);
            pieces.push_back(std::move(piece));
        }
    }
    if (london) {
        // Hair: the London archetype's Hair actor names CH_Alice_Graphic.AliceL.AliceLHair;
        // HairComponent.Material is the cooked strand material.
        Object* hair_actor = lk.find("CHAR_ArcheTypes.Archetype_AliceLondon.Hair_1");
        Object* hair_object = hair_actor ? prop_object(hair_actor, "SkeletalMesh") : nullptr;
        ExtraPiece hair_piece;
        std::string herr;
        if (hair_object && load_skeletal_mesh(lk, hair_object, &hair_piece.mesh, &herr, platform)) {
            Object* hair_comp = lk.find("CHAR_ArcheTypes.Archetype_AliceLondon.AliceHairComponent");
            Object* hair_mat = hair_comp ? prop_object(hair_comp, "Material") : nullptr;
            hair_mesh = build_hair_strands(hair_piece.mesh, 2.0f, 0.35f);
            hair_material.object = hair_mat;
            if (hair_mat) hair_material.info = resolve_material(lk, hair_mat);
            hair_material.info.name = hair_mat ? names().str(hair_mat->name)
                                               : "AliceLHair_Mat_INST";
            hair_material.info.texture_name = "AliceLHair_DM";
            hair_material.info.blend = MaterialBlend::Translucent;
            hair_material.info.two_sided = true;
            hair_material.info.unresolved = false;
            hair_material.translucent = true;
            Image hair_img;
            make_hair_image(32, &hair_img);
            images.push_back(std::move(hair_img));
            hair_material.image = int(images.size()) - 1;
            hair_piece.mesh = hair_mesh;
            hair_piece.file = "alice_hair.vsk";
            hair_piece.materials.clear();
            hair_piece.materials.push_back(hair_material);
            hair_piece.attach = attach_to_body(mesh, hair_mesh);
            std::printf("hair: %zu bones, %zu vertices, %zu triangles, material %s (translucent, "
                        "two-sided)\n",
                        hair_mesh.bones.size(), hair_mesh.vertices.size(),
                        hair_mesh.indices.size() / 3, hair_material.info.name.c_str());
            pieces.push_back(std::move(hair_piece));
        } else {
            std::printf("hair: %s\n", herr.c_str());
        }
    } else if (!opt.no_hair) {
        // Wonderland hair: CHAR_ArcheTypes.ArcheType_AliceWonderland.Hair_0
        // (AliceGame) names CH_Alice_Graphic.AliceW.AliceWHair; its
        // AliceHairComponent names AliceWHair_Mat_INST_TV. Found by path
        // suffix so a level package's copy (--extra-package) also matches.
        auto find_suffix = [&](const std::string& suffix) -> Object* {
            const std::string want = lower_ascii(suffix);
            for (Object* o : lk.objects()) {
                if (!o) continue;
                const std::string p = lower_ascii(o->path());
                if (p.size() >= want.size() &&
                    p.compare(p.size() - want.size(), want.size(), want) == 0 &&
                    (p.size() == want.size() || p[p.size() - want.size() - 1] == '.'))
                    return o;
            }
            return nullptr;
        };
        Object* hair_actor = find_suffix("ArcheType_AliceWonderland.Hair_0");
        Object* hair_object = hair_actor ? prop_object(hair_actor, "SkeletalMesh") : nullptr;
        if (!hair_object) hair_object = find_suffix("AliceW.AliceWHair");
        Object* hair_comp = find_suffix("ArcheType_AliceWonderland.AliceHairComponent");
        Object* hair_mat = hair_comp ? prop_object(hair_comp, "Material") : nullptr;
        std::printf("wonderland hair: actor %s, mesh %s, material %s\n",
                    hair_actor ? hair_actor->path().c_str() : "None",
                    hair_object ? hair_object->path().c_str() : "None",
                    hair_mat ? hair_mat->path().c_str() : "None");
        ExtraPiece hair_piece;
        std::string herr;
        if (hair_object && load_skeletal_mesh(lk, hair_object, &hair_piece.mesh, &herr, platform)) {
            const std::vector<HairAnchor> anchors = wonderland_hair_anchors(mesh);
            WonderlandHairStats hs;
            hair_mesh = build_wonderland_hair(hair_piece.mesh, anchors, mesh, &hs);
            std::printf("wonderland hair guide: %zu bones, %zu scalp vertices, %zu scalp "
                        "triangles; %zu chains, %zu chain points, longest %zu; spacing %.2f, "
                        "ribbon width %.2f, lowest z %.2f\n",
                        hair_piece.mesh.bones.size(), hair_piece.mesh.vertices.size(),
                        hair_piece.mesh.indices.size() / 3, hs.chains, hs.chain_points,
                        hs.max_chain, double(hs.spacing), double(hs.width),
                        double(hs.lowest_z));
            for (const HairAnchor& a : anchors)
                std::printf("  anchor %-16s body bone %3d, bind z %.2f\n", a.name.c_str(),
                            a.body_bone, double(a.z));
            hair_material.object = hair_mat;
            if (hair_mat) hair_material.info = resolve_material(lk, hair_mat);
            hair_material.info.name = hair_mat ? names().str(hair_mat->name)
                                               : "AliceWHair_Mat_INST_TV";
            hair_material.info.texture = nullptr;
            hair_material.info.texture_name = "AliceWHair_DM";
            hair_material.info.blend = MaterialBlend::Opaque;
            hair_material.info.two_sided = true;
            hair_material.info.unresolved = false;
            hair_material.masked = false;
            hair_material.translucent = false;
            Image hair_img;
            make_wonderland_hair_image(32, 64, &hair_img);
            images.push_back(std::move(hair_img));
            hair_material.image = int(images.size()) - 1;
            hair_piece.mesh = hair_mesh;
            hair_piece.file = "alice_hair.vsk";
            hair_piece.materials.clear();
            hair_piece.materials.push_back(hair_material);
            hair_piece.attach = attach_to_body(mesh, hair_mesh);
            // The nearest-bone binding must land on the anchors themselves.
            int misbound = 0;
            for (size_t i = 0; i < anchors.size(); ++i)
                if (hair_piece.attach[i] != anchors[i].body_bone) ++misbound;
            int max_bone = 0;
            for (const SkelVertex& v : hair_mesh.vertices)
                for (int k = 0; k < 4; ++k)
                    if (v.weight[k]) max_bone = std::max(max_bone, int(v.bone[k]));
            std::printf("wonderland hair: %zu bones (max index %d), %zu vertices, %zu triangles, "
                        "material %s (opaque, two-sided), %d anchors misbound\n",
                        hair_mesh.bones.size(), max_bone, hair_mesh.vertices.size(),
                        hair_mesh.indices.size() / 3, hair_material.info.name.c_str(), misbound);
            if (misbound || !hair_mesh.ok || hair_mesh.bones.size() > 255) {
                std::printf("wonderland hair: rejected\n");
                hair_mesh = SkelMesh{};
            } else {
                pieces.push_back(std::move(hair_piece));
            }
        } else {
            std::printf("wonderland hair: %s\n",
                        hair_object ? herr.c_str() : "no AliceWHair mesh linked");
        }
    }

    // --obj: re-render one pose dumped by amr_world --anim-trace with the same
    // materials, textures and rasteriser as the previews.
    if (!opt.obj_path.empty()) {
        std::ifstream in(opt.obj_path);
        if (!in) {
            std::fprintf(stderr, "cannot open %s\n", opt.obj_path.c_str());
            return 1;
        }
        std::vector<SkelVertex> verts;
        verts.resize(mesh.vertices.size());
        size_t nv = 0, nt = 0, nn = 0;
        std::string line;
        while (std::getline(in, line)) {
            if (line.size() > 2 && line[0] == 'v' && line[1] == ' ') {
                if (nv >= verts.size()) continue;
                float x = 0, y = 0, z = 0;
                if (std::sscanf(line.c_str() + 2, "%f %f %f", &x, &y, &z) == 3) {
                    verts[nv].pos = Vec3{x, y, z};
                    ++nv;
                }
            } else if (line.size() > 3 && line[0] == 'v' && line[1] == 't') {
                if (nt >= verts.size()) continue;
                float u = 0, v = 0;
                if (std::sscanf(line.c_str() + 3, "%f %f", &u, &v) == 2) {
                    verts[nt].u = u;
                    verts[nt].v = 1.0f - v;
                    ++nt;
                }
            } else if (line.size() > 3 && line[0] == 'v' && line[1] == 'n') {
                if (nn >= verts.size()) continue;
                float x = 0, y = 0, z = 1;
                if (std::sscanf(line.c_str() + 3, "%f %f %f", &x, &y, &z) == 3) {
                    verts[nn].normal = Vec3{x, y, z};
                    ++nn;
                }
            }
        }
        if (nv != mesh.vertices.size()) {
            std::fprintf(stderr, "%s: %zu vertices, the mesh has %zu\n", opt.obj_path.c_str(), nv,
                         mesh.vertices.size());
            return 1;
        }
        Pose pose;
        pose.name = opt.render_name;
        pose.vertices = std::move(verts);
        for (const SkelVertex& v : pose.vertices) pose.bounds.add(v.pos);
        const std::string dir = opt.render_dir.empty() ? opt.preview : opt.render_dir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        render_pose(pose, mesh, materials, images, 1, dir + "/" + opt.render_name + "_front.png",
                    opt.width, opt.height);
        if (opt.views >= 2)
            render_pose(pose, mesh, materials, images, 0, dir + "/" + opt.render_name + "_side.png",
                        opt.width, opt.height);
        std::printf("rendered %s (%zu vertices) to %s\n", opt.obj_path.c_str(), pose.vertices.size(),
                    dir.c_str());
        return 0;
    }

    // Poses to export and render.
    struct NamedPose {
        std::string label;
        Pose pose;
        std::vector<BoneXform> local;
        bool has_local = false;
        bool ok = false;
    };
    std::vector<NamedPose> poses;
    {
        NamedPose bind;
        bind.label = "bind";
        skin_mesh(mesh, nullptr, &bind.pose);
        bind.ok = true;
        poses.push_back(std::move(bind));
    }
    const std::string idle_name = prefix + "_Idle";
    const std::string walk_name = prefix + "_Walk";
    const std::string run_name = prefix + "_Run";
    const AnimSet* set = nullptr;
    for (const AnimSet& s : sets)
        for (const AnimSequence& q : s.sequences)
            if (q.name == idle_name || q.name == run_name) set = &s;
    if (set) {
        int positional = 0, by_name = 0;
        std::unordered_map<std::string, int> mesh_bones;
        for (size_t b = 0; b < mesh.bones.size(); ++b) mesh_bones.emplace(mesh.bones[b].name, int(b));
        for (size_t i = 0; i < set->bone_names.size(); ++i) {
            if (i < mesh.bones.size() && set->bone_names[i] == mesh.bones[i].name) ++positional;
            if (mesh_bones.count(set->bone_names[i])) ++by_name;
        }
        std::printf("track-to-bone: %s, %d of %zu names match the mesh order, %d by name; "
                    "the Vita file maps by name\n",
                    set->name.c_str(), positional, set->bone_names.size(), by_name);
        auto add = [&](const AnimSequence& seq, const std::string& label, float time) {
            NamedPose p;
            p.label = label;
            std::string perr;
            if (pose_from_animation(mesh, *set, seq, time, &p.pose, &perr, &p.local)) {
                p.ok = true;
                p.has_local = true;
                poses.push_back(std::move(p));
            } else {
                std::printf("pose %s failed: %s\n", label.c_str(), perr.c_str());
            }
        };
        for (const AnimSequence& q : set->sequences) {
            if (q.name == idle_name) {
                add(q, "idle_f27", q.length * 0.18f);
                add(q, "idle_f90", q.length * 0.60f);
            } else if (q.name == run_name) {
                add(q, "run_f5", q.length * 0.22f);
                add(q, "run_f14", q.length * 0.61f);
            }
        }
    }
    if (opt.list_sequences) {
        for (const AnimSet& s : sets)
            for (const AnimSequence& q : s.sequences)
                std::printf("sequence %s %s %.3f s%s\n", s.name.c_str(), q.name.c_str(),
                            double(q.length), q.additive ? " additive" : "");
    }
    // --pose LABEL=SEQUENCE@FRACTION: any sequence of any of the pawn's sets.
    for (const std::string& spec : opt.pose_specs) {
        const size_t eq = spec.find('=');
        const size_t at = spec.rfind('@');
        if (eq == std::string::npos || at == std::string::npos || at < eq) {
            std::printf("pose spec %s: expected LABEL=SEQUENCE@FRACTION\n", spec.c_str());
            continue;
        }
        const std::string label = spec.substr(0, eq);
        const std::string seq_name = spec.substr(eq + 1, at - eq - 1);
        const float frac = std::strtof(spec.c_str() + at + 1, nullptr);
        bool found = false;
        for (const AnimSet& s : sets) {
            for (const AnimSequence& q : s.sequences) {
                if (q.name != seq_name) continue;
                found = true;
                NamedPose p;
                p.label = label;
                std::string perr;
                if (pose_from_animation(mesh, s, q, q.length * frac, &p.pose, &perr, &p.local)) {
                    p.ok = true;
                    p.has_local = true;
                    poses.push_back(std::move(p));
                } else {
                    std::printf("pose %s failed: %s\n", label.c_str(), perr.c_str());
                }
                break;
            }
            if (found) break;
        }
        if (!found) std::printf("pose %s: no sequence %s\n", label.c_str(), seq_name.c_str());
    }
    for (const NamedPose& p : poses) {
        if (!p.ok) continue;
        const Vec3 c = p.pose.bounds.center();
        std::printf("pose %-10s bounds (%.2f %.2f %.2f)..(%.2f %.2f %.2f)\n", p.label.c_str(),
                    double(p.pose.bounds.min.x), double(p.pose.bounds.min.y),
                    double(p.pose.bounds.min.z), double(p.pose.bounds.max.x),
                    double(p.pose.bounds.max.y), double(p.pose.bounds.max.z));
        (void)c;
    }

    if (opt.export_files) {
        std::error_code ec;
        std::filesystem::create_directories(opt.preview, ec);
        std::filesystem::create_directories(opt.preview + "/textures", ec);
        for (size_t i = 0; i < materials.size(); ++i) {
            if (materials[i].image < 0) continue;
            const Image& img = images[size_t(materials[i].image)];
            const std::string png =
                opt.preview + "/textures/" + sanitize(materials[i].info.texture_name) + ".png";
            if (!file_exists(png))
                write_png(png, img.rgba.data(), img.w, img.h);
        }
        int textures_written = 0;
        for (const NamedPose& p : poses) {
            if (!p.ok) continue;
            SkelMesh render_mesh = mesh;
            std::vector<MaterialView> render_mats = materials;
            Pose render_data = p.pose;
            if (!pieces.empty()) {
                for (const ExtraPiece& piece : pieces)
                    append_piece(mesh, p.has_local ? &p.local : nullptr, piece, &render_data,
                                 &render_mesh, &render_mats);
            }
            export_obj(render_data, render_mesh, render_mats, opt.preview, "alice_" + p.label,
                       &textures_written, &err);
            // --compare-hair: the same pose and camera framing without the hair
            // piece, written as <label>_<view>_nohair.png beside the hair views.
            if (opt.compare_hair && hair_mesh.ok) {
                SkelMesh bare_mesh = mesh;
                std::vector<MaterialView> bare_mats = materials;
                Pose bare = p.pose;
                for (const ExtraPiece& piece : pieces)
                    if (piece.file != "alice_hair.vsk")
                        append_piece(mesh, p.has_local ? &p.local : nullptr, piece, &bare,
                                     &bare_mesh, &bare_mats);
                bare.bounds = render_data.bounds;
                const char* suffix[4] = {"_side", "_front", "_three", "_back"};
                const int order[4] = {1, 0, 2, 3};
                for (int k = 0; k < opt.views && k < 4; ++k)
                    render_pose(bare, bare_mesh, bare_mats, images, order[k],
                                opt.preview + "/" + p.label + suffix[order[k]] + "_nohair.png",
                                opt.width, opt.height);
            }
            if (opt.views >= 1) {
                render_pose(render_data, render_mesh, render_mats, images, 1,
                            opt.preview + "/" + p.label + "_front.png", opt.width, opt.height);
            }
            if (opt.views >= 2) {
                render_pose(render_data, render_mesh, render_mats, images, 0,
                            opt.preview + "/" + p.label + "_side.png", opt.width, opt.height);
            }
            if (opt.views >= 3) {
                render_pose(render_data, render_mesh, render_mats, images, 2,
                            opt.preview + "/" + p.label + "_three.png", opt.width, opt.height);
            }
            if (opt.views >= 4) {
                render_pose(render_data, render_mesh, render_mats, images, 3,
                            opt.preview + "/" + p.label + "_back.png", opt.width, opt.height);
            }
        }
        std::printf("preview: %zu poses, %zu textures, %d texture decode failures\n", poses.size(),
                    images.size(), texture_failures);

        std::filesystem::create_directories(opt.vita, ec);
        write_vita_mesh_views(mesh, materials, opt.vita + "/alice.vsk", &err);
        if (set) {
            for (const AnimSequence& q : set->sequences) {
                if (q.name == idle_name)
                    write_vita_anim_set(mesh, *set, q, opt.vita + "/alice_idle.van", &err);
                else if (q.name == walk_name)
                    write_vita_anim_set(mesh, *set, q, opt.vita + "/alice_walk.van", &err);
                else if (q.name == run_name)
                    write_vita_anim_set(mesh, *set, q, opt.vita + "/alice_run.van", &err);
            }
        }

        // The pawn's other outfit meshes are separate ClothComponents with
        // their own skeletons and AnimTrees (docs/SKELETAL.md "Outfit"). They
        // are authored in the body's bind space, so the Vita game loop rigidly
        // attaches each of their bones to the nearest body bone and skins them
        // with the body's live pose. No .van is needed for them.
        const struct {
            const char* component;
            const char* file;
        } outfits[] = {
            {"AliceGame.Default__AlicePawn.AliceSkirt", "alice_skirt.vsk"},
            {"AliceGame.Default__AlicePawn.AliceBow", "alice_bow.vsk"},
            {"AliceGame.Default__AlicePawn.AliceRibbon", "alice_ribbon.vsk"},
        };
        if (london) {
            // The London pieces were loaded for the previews; write the same
            // meshes the Vita loop will draw, with their cooked materials.
            for (size_t i = 0; i < pieces.size(); ++i) {
                const ExtraPiece& piece = pieces[i];
                const std::string path = opt.vita + "/" + piece.file;
                if (!write_vita_mesh_views(piece.mesh, piece.materials, path, &err))
                    std::printf("outfit %s: %s\n", path.c_str(), err.c_str());
                else
                    std::printf("outfit %s: %zu bones, %zu vertices, %zu triangles, %zu sections\n",
                                path.c_str(), piece.mesh.bones.size(), piece.mesh.vertices.size(),
                                piece.mesh.indices.size() / 3, piece.mesh.sections.size());
            }
            if (hair_mesh.ok) {
                std::error_code tec;
                std::filesystem::create_directories(opt.vita + "/textures", tec);
                const std::string hair_tex = opt.vita + "/textures/AliceLHair_DM.vtex";
                if (!write_hair_texture(hair_tex, 32, &err))
                    std::printf("hair texture %s\n", err.c_str());
                else
                    std::printf("hair texture %s: 32x32 A8R8G8B8\n", hair_tex.c_str());
            }
        } else {
            for (const auto& outfit : outfits) {
                Object* component = lk.find(outfit.component);
                Object* outfit_mesh_object =
                    component ? prop_object(component, "SkeletalMesh") : nullptr;
                if (!outfit_mesh_object) {
                    std::printf("outfit %s: no SkeletalMesh\n", outfit.component);
                    continue;
                }
                SkelMesh outfit_mesh;
                std::string outfit_error;
                if (!load_skeletal_mesh(lk, outfit_mesh_object, &outfit_mesh, &outfit_error, platform)) {
                    std::printf("outfit %s: %s\n", outfit.component, outfit_error.c_str());
                    continue;
                }
                std::vector<MaterialView> outfit_materials;
                for (Object* m : outfit_mesh.materials) {
                    MaterialView mv;
                    mv.object = m;
                    if (m) {
                        auto it = material_cache.find(m);
                        if (it == material_cache.end())
                            it = material_cache.emplace(m, resolve_material(lk, m)).first;
                        mv.info = it->second;
                    }
                    mv.masked = mv.info.blend == MaterialBlend::Masked;
                    mv.translucent = mv.info.blend == MaterialBlend::Translucent;
                    outfit_materials.push_back(std::move(mv));
                }
                const std::string path = opt.vita + "/" + outfit.file;
                if (!write_vita_mesh_views(outfit_mesh, outfit_materials, path, &outfit_error))
                    std::printf("outfit %s: %s\n", outfit.file, outfit_error.c_str());
                else
                    std::printf("outfit %s: %zu bones, %zu vertices, %zu triangles, %zu sections\n",
                                outfit.file, outfit_mesh.bones.size(), outfit_mesh.vertices.size(),
                                outfit_mesh.indices.size() / 3, outfit_mesh.sections.size());
            }
            // The Wonderland hair, when the level package supplied it: the
            // anchored ribbon mesh and its generated strand texture.
            if (hair_mesh.ok) {
                const std::string path = opt.vita + "/alice_hair.vsk";
                const std::vector<MaterialView> hair_mats = {hair_material};
                if (!write_vita_mesh_views(hair_mesh, hair_mats, path, &err))
                    std::printf("outfit %s: %s\n", path.c_str(), err.c_str());
                else
                    std::printf("outfit %s: %zu bones, %zu vertices, %zu triangles, %zu sections\n",
                                path.c_str(), hair_mesh.bones.size(), hair_mesh.vertices.size(),
                                hair_mesh.indices.size() / 3, hair_mesh.sections.size());
                std::error_code tec;
                std::filesystem::create_directories(opt.vita + "/textures", tec);
                const std::string hair_tex = opt.vita + "/textures/AliceWHair_DM.vtex";
                Image hair_img;
                make_wonderland_hair_image(32, 64, &hair_img);
                if (!write_rgba_texture(hair_img, "AliceWHair_DM", hair_tex, &err))
                    std::printf("hair texture %s\n", err.c_str());
                else
                    std::printf("hair texture %s: 32x64 A8R8G8B8\n", hair_tex.c_str());
                write_png(opt.preview + "/textures/AliceWHair_DM.png", hair_img.rgba.data(),
                          hair_img.w, hair_img.h);
            }
        }
    }
    std::printf("anim decode failures %d\n", anim_failures);
    return anim_failures || (opt.ps3 && texture_failures) ? 3 : 0;
}
