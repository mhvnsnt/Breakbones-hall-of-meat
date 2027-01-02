// Readers and CPU skinning for Alice's character files (docs/SKELETAL.md).
//
// `alice.vsk` is the converted SK_AliceW mesh: 104 bones with their local
// reference transforms and inverse bind matrices, 4,757 vertices with four
// bone indices/weights, 23,727 uint16 indices, four material sections and the
// three diffuse texture names. `alice_idle.van` / `alice_run.van` are the
// converted AnimSequences: int16-quantised position and rotation keys, evenly
// spaced over the sequence duration.
//
// The reader has no <psp2/...> dependency so the host builds can read the same
// files; render.cpp uploads the result to GXM. The mesh is authored Z up with
// the bind pose facing +Y, origin at the feet; the pawn's actor rotation faces
// +X, so the actor-to-mesh yaw is the pawn yaw minus 90 degrees.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/material.h"
#include "core/skelmesh.h"  // Vec3, Quat, BoneXform, Mat4 (core build, no psp2)

namespace amr {
class Linker;
namespace vita {

// VSK1 material flags (same values as the level scene file).
enum : uint32_t {
    kAliceTwoSided = 1,
    kAliceMasked = 2,
    kAliceTranslucent = 4,
    // Optional SP01 effects. The first three bits keep their VSK1 meaning.
    kMeRotorPan = 8,
    kMeRotorSpin = 16,
    // Upper bits on a rotor describe its Rotator, never LOI paint.
    kMeRotorSpeedTwo = 1u << 8,
    kMeAircraftGlass = 32,
    // Not a surface: the light that LOI_Strength adds to the material with the same name. No section
    // draws this row. Its texture times the colour in the upper 24 bits, 8 bits a channel in eighths.
    kMeLoiGlow = 64,
    // Runner Vision multiplies the paint by the colour in the upper 24 bits, 8 bits a channel.
    kMeLoiTint = 128,
    // Not a surface either: the second light (MeSecondLight of core/material.h) of the material with the same name, in the upper
    // 24 bits.
    kMeSecondLight = kMeLoiGlow | kMeLoiTint,
};
inline float loi_tint_channel(uint32_t material_flags, int channel, float strength) {
    if (!(material_flags & kMeLoiTint)) return 1.f;
    return 1.f + strength * (float(material_flags >> (8 + 8 * channel) & 0xff) / 255.f - 1.f);
}
inline float loi_glow_channel(uint32_t material_flags, int channel) {
    return float(material_flags >> (8 + 8 * channel) & 0xff) / 8.f;
}

// Four numbers of 6 bits: the edge and the greys in twentieths, the share in quarters. 0 when one does not fit.
inline uint32_t second_light_flags(const MeSecondLight& l) {
    const float steps[4] = {l.edge*20, l.share*4, (l.down + 1)*20, (l.up + 1)*20};
    uint32_t out = kMeSecondLight;
    for (int k = 0; k < 4; ++k) {
        const float whole = std::round(steps[k]);
        if (!(whole >= 0 && whole <= 63 && std::fabs(whole - steps[k]) < .02f)) return 0;
        out |= uint32_t(whole) << (8 + 6*k);
    }
    return l.share > 0 ? out : 0;
}
inline MeSecondLight second_light(uint32_t material_flags) {
    if ((material_flags & kMeSecondLight) != kMeSecondLight) return {};
    const auto step = [&](int k) { return float(material_flags >> (8 + 6*k) & 63); };
    return {step(0)/20, step(1)/4, step(2)/20 - 1, step(3)/20 - 1};
}

// The PC never draws the inner faces of a skinned mesh, unless its material is two-sided. The
// near plane opens the player's own body when the view looks down: what shows is the ground.
inline bool draws_inner_faces(uint32_t material_flags) { return material_flags & kAliceTwoSided; }

struct AliceBone {
    std::string name;
    int16_t parent = -1;       // 0xFFFF in the file is the root
    uint16_t flags = 0;
    BoneXform ref;             // local reference (bind) transform
    Mat4 inv_bind;             // inverse of the bind-pose world transform
};

struct AliceVertex {
    Vec3 pos{0, 0, 0};
    Vec3 normal{0, 0, 1};
    uint16_t u = 0, v = 0;     // half float bits, as stored
    uint8_t bone[4] = {0, 0, 0, 0};
    uint8_t weight[4] = {0, 0, 0, 0};  // 0..255, 0 means unused
};

struct AliceSection {
    int32_t material = -1;
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    uint32_t flags = 0;
};

struct AliceMaterial {
    int32_t texture = -1;      // into AliceMesh::textures, -1 none
    uint32_t flags = 0;
    std::string name;
    uint32_t second = 0;       // the flags of its kMeSecondLight row, 0 without one: filled by the reader
};
void join_second_lights(std::vector<AliceMaterial>& materials);
// The row with the LOI light of one material, or -1.
int loi_glow_row(const std::vector<AliceMaterial>& materials, int material);

struct PackedSkinVertex {
    Vec3 pos;
    float factor[4];
    uint16_t bone[4];
    uint8_t weight[4];
    uint16_t total, u, v;
};
// The same vertex and its bind normal in one Cortex-A9 cache line, for
// skin_kernel.h. The nonzero weights come first, in their stored order.
struct alignas(32) SkinLine {
    float x, y, z;
    uint8_t normal[3], influences;
    uint8_t bone[4], weight[4];
    uint16_t u, v;
    uint32_t run;  // vertices from this one on that follow this one bone alone, or 0
};
static_assert(sizeof(SkinLine) == 32, "one cache line per vertex");
// What the loader prepares for the skin lanes: PackedSkinVertex and
// bind_normals (52 bytes per vertex), or SkinLine alone (32 bytes).
enum class SkinLayout { Split, Lines };
enum class SkinImpl { Scalar, Neon };
// Set once before starting render workers. No gameplay state depends on it.
void set_skin_impl(SkinImpl impl);
SkinImpl skin_impl();

// When a lighter level of a mesh is drawn, from the mesh's LODInfo.
struct AliceLevelRule {
    float factor = 0, hysteresis = 0;
};

struct AliceMesh {
    std::vector<AliceBone> bones;
    // Original indices, in skeleton order. Bone zero sets the scale of the normal palette.
    std::vector<uint8_t> used_bones;
    void collect_used_bones();
    std::vector<AliceVertex> vertices;
    // Optional VSK1 tangent-space surface. Packed sign,Z,Y,X from the mesh.
    std::vector<uint32_t> tangents;
    std::vector<uint16_t> indices;
    std::vector<AliceSection> sections;
    std::vector<AliceMaterial> materials;
    std::vector<std::string> textures;
    Vec3 bounds_min{0, 0, 0};
    Vec3 bounds_max{0, 0, 0};
    // A mesh with lighter levels keeps each one in a file of its own. All zero
    // in a mesh with a single level and in the packs cooked before the levels.
    uint16_t level = 0, levels = 0;
    float bounds_radius = 0;
    AliceLevelRule rule;
    int root_bone = -1;        // "Bip01", whose baked translation is root motion
    std::vector<BoneXform> bind_world;  // filled by load_alice_mesh
    // Smooth bind-space normals, 4 bytes per vertex (nx, ny, nz, 0), packed the
    // way the 24-byte draw stream stores them. Filled once when the mesh is
    // built; the skin path rotates them by the weighted palette so the vertex
    // buffer is only ever written, never read back.
    std::vector<uint8_t> bind_normals;
    std::vector<PackedSkinVertex> skin_stream; // immutable, prepared at mesh load
    std::vector<SkinLine> lines;  // replaces both arrays above with SkinLayout::Lines
    bool unit_normals = false;    // no bind normal in `lines` is far from unit length
    size_t file_bytes = 0;
    bool ok = false;
};

// Packs one normal component into the draw stream's 0..255 byte.
inline uint8_t pack_normal_unorm8(float c) {
    const float b = std::min(255.0f, std::max(0.0f, c * 127.5f + 127.5f));
    return uint8_t(b + 0.5f);
}

// Area-weighted triangle normals for one vertex array, oriented away from the
// mesh centre (winding order irrelevant). `out` is 3 floats per vertex. This is
// the rule the character light was derived with, applied to whichever space the
// positions are in.
void mesh_smooth_normals(const float* positions, size_t vertex_count,
                         const uint16_t* indices, const std::vector<AliceSection>& sections,
                         float* out);

// PC characters have authored split normals. Keep the area-weighted
// reconstruction available to legacy meshes and generated geometry.
enum class BindNormals { Smooth, Authored };
void alice_mesh_bind_normals(AliceMesh* mesh, BindNormals source = BindNormals::Smooth,
                             SkinLayout layout = SkinLayout::Split);
void alice_prepare_skin_stream(AliceMesh* mesh);
// Fills mesh->lines from the vertices and bind normals, then releases the bind
// normals. False when a vertex has weights the format cannot hold.
bool alice_prepare_skin_lines(AliceMesh* mesh);

// Unpacks one vertex's cached bind normal into three components.
inline void alice_bind_normal(const AliceMesh& mesh, size_t i, float* x, float* y, float* z) {
    const uint8_t* b = mesh.bind_normals.data() + i * 4;
    *x = float(b[0]) * (1.0f / 127.5f) - 1.0f;
    *y = float(b[1]) * (1.0f / 127.5f) - 1.0f;
    *z = float(b[2]) * (1.0f / 127.5f) - 1.0f;
}

// Stacked palette rotation of one bind normal: the same weights, the same 255
// scale and the palette's basis vectors the position blend uses (a uniform
// actor scale cancels in the normalize below).
inline void alice_blend_normal(const AliceVertex& v, const std::vector<Mat4>& palette, float bx,
                               float by, float bz, int total, float scale, float* nx, float* ny,
                               float* nz) {
    *nx = bx;
    *ny = by;
    *nz = bz;
    if (total <= 0) return;
    *nx = *ny = *nz = 0.0f;
    for (int k = 0; k < 4; ++k) {
        const int w = v.weight[k];
        if (!w || v.bone[k] >= palette.size()) continue;
        const Mat4& m = palette[v.bone[k]];
        const float f = float(w) * scale / 255.0f;
        *nx += (m.m[0] * bx + m.m[4] * by + m.m[8] * bz) * f;
        *ny += (m.m[1] * bx + m.m[5] * by + m.m[9] * bz) * f;
        *nz += (m.m[2] * bx + m.m[6] * by + m.m[10] * bz) * f;
    }
}

// Normalizes one blended normal and writes the stream's three bytes.
inline void alice_pack_normal(float nx, float ny, float nz, uint8_t* out_nx, uint8_t* out_ny,
                              uint8_t* out_nz) {
    const float len2 = nx * nx + ny * ny + nz * nz;
    if (len2 > 1e-12f) {
        const float inv = 1.0f / std::sqrt(len2);
        nx *= inv;
        ny *= inv;
        nz *= inv;
    }
    *out_nx = pack_normal_unorm8(nx);
    *out_ny = pack_normal_unorm8(ny);
    *out_nz = pack_normal_unorm8(nz);
}

// The packed bytes are the same bound as the draw stream's, but the cost of the
// pose-space normal on the Vita was 2.7 ms a frame against a 0.8 ms budget, so
// the per-vertex path is built around what the Cortex-A9 is bad at:
//
//  - no divide and no sqrt per vertex. The weight sum only ever divides by an
//    integer in 1..1020, so a table holds 1/total; the normalize goes away
//    because tex_char_v.cg already decodes and normalizes the vector
//    (`normalize(n)` in the vertex program, unchanged since before d7e5cd2).
//  - no clamp and one conversion per component: the palette's rotation is
//    pre-scaled by 127.5, so a blended normal already lands in the stream's
//    0..255 units after one offset. Headroom is baked into the cached bind
//    normal (kNormalHeadroom) so no component can leave the range.
//  - the single-influence case (39%-83% of the vertices) skips the weight
//    multiply entirely: f is exactly 1 there.
//
// A rotation cannot lengthen a vector, so the blend of unit bind normals is at
// most 1 long and the packed bytes are a direction with a bounded magnitude;
// the vertex program's normalize makes the magnitude irrelevant.
constexpr float kNormalHeadroom = 0.988f;  // see alice_mesh_bind_normals
// Squared length every bind normal of AliceMesh::unit_normals exceeds. A packed
// unit normal keeps .981 of its length: the headroom less three roundings.
constexpr float kUnitNormal = 0.9f;
// Squared length, in the stream's units, under which a blended normal takes the
// exact normalize. tex_char_v.cg reads less than half a unit as "no normal" and
// lights the vertex from +Z. A stored component is up to half a step short, so
// three of them can take .87 step from the length: the limit is above both.
constexpr float kShortNormal = (.5f * 127.5f + .9f) * (.5f * 127.5f + .9f);

struct AliceWeightTables {
    float weight[256];   // float(w), no int-to-float conversion in the loop
    float recip[1025];   // 1/total, no per-vertex divide
    // 255/total, the position blend's per-vertex scale. Same expression as the
    // core's skin_vertex_position evaluates, so the bits match; it only moves
    // the divide out of the per-vertex path.
    float scale[1025];
};
constexpr AliceWeightTables make_weight_tables() {
    AliceWeightTables t{};
    for (int w = 0; w < 256; ++w) t.weight[w] = float(w);
    for (int total = 1; total < 1025; ++total) {
        t.recip[total] = 1.0f / float(total);
        t.scale[total] = 255.0f / float(total);
    }
    return t;
}
// Computed at compile time: a function-local static would put a guarded call
// in the per-vertex path, and the lanes read this from three threads.
inline constexpr AliceWeightTables kWeights = make_weight_tables();

// The per-dispatch palette the normal path reads: for each skin matrix, its
// 3x3 rotation scaled by 127.5 so a blended normal is in the draw stream's
// 0..255 units. One uniform actor scale is removed, since the bind normal is
// unit and the vertex program normalizes the result. 9 floats per bone
// (X, Y, Z basis), 36 B, so a mesh's whole palette stays in L1.
void alice_normal_palette(const std::vector<Mat4>& palette, std::vector<float>* rot,
                          const std::vector<uint8_t>* used = nullptr);

// The body's weighted world position: src/core/skelmesh.cpp's
// skin_vertex_position, step for step, with the per-vertex `255/total` divide
// read from kWeights.scale (the same correctly rounded value) instead of
// executed. The body is skinned on the Vita every frame, so this keeps the
// divide out of the hot path without touching the core's arithmetic.
inline Vec3 alice_skin_position(const SkelVertex& vertex, const std::vector<Mat4>& palette) {
    Vec3 p{0, 0, 0};
    int total = 0;
    for (int i = 0; i < 4; ++i) total += int(vertex.weight[i]);
    if (total <= 0) return vertex.pos;
    const float scale = kWeights.scale[total];
    for (int i = 0; i < 4; ++i) {
        const int w = int(vertex.weight[i]);
        if (!w) continue;
        const uint32_t bone = vertex.bone[i];
        if (bone >= palette.size()) continue;
        const float f = float(w) * scale / 255.0f;
        const Vec3 q = mat4_point(palette[bone], vertex.pos);
        // The product and the add stay in separate statements: the core's
        // vadd(p, vmul(...)) cannot contract into an FMA either, and the two
        // must round identically.
        const float qx = q.x * f, qy = q.y * f, qz = q.z * f;
        p.x = p.x + qx;
        p.y = p.y + qy;
        p.z = p.z + qz;
    }
    return p;
}

// Writes the pose-space normal word of one vertex: the cached bind normal
// rotated by the weighted byte-space palette, plus the 0..255 offset.
inline void alice_skin_normal(const AliceVertex& v, const uint8_t* bind_normal, int total,
                              const float* rot, size_t bone_count, uint8_t* out_nx,
                              uint8_t* out_ny, uint8_t* out_nz) {
    const float bx = float(bind_normal[0]) * (1.0f / 127.5f) - 1.0f;
    const float by = float(bind_normal[1]) * (1.0f / 127.5f) - 1.0f;
    const float bz = float(bind_normal[2]) * (1.0f / 127.5f) - 1.0f;
    if (total <= 0) {
        // No influence moves the vertex: the bind normal is already packed.
        *out_nx = bind_normal[0];
        *out_ny = bind_normal[1];
        *out_nz = bind_normal[2];
        return;
    }
    float nx = 128.0f, ny = 128.0f, nz = 128.0f;
    // Weights cannot be negative, so a weight that covers the whole sum is the
    // only influence and its f is exactly 1: no multiply, no table read.
    for (int k = 0; k < 4; ++k) {
        const int w = v.weight[k];
        if (!w || size_t(v.bone[k]) >= bone_count) continue;
        const float* m = rot + size_t(v.bone[k]) * 9;
        if (w == total) {
            nx += m[0] * bx + m[3] * by + m[6] * bz;
            ny += m[1] * bx + m[4] * by + m[7] * bz;
            nz += m[2] * bx + m[5] * by + m[8] * bz;
            continue;
        }
        const float f = kWeights.weight[w] * kWeights.recip[total];
        nx += (m[0] * bx + m[3] * by + m[6] * bz) * f;
        ny += (m[1] * bx + m[4] * by + m[7] * bz) * f;
        nz += (m[2] * bx + m[5] * by + m[8] * bz) * f;
    }
    // Two influences more than about 120 degrees apart nearly cancel. Those
    // rare vertices take the exact normalize, which is one sqrt and one divide
    // but is not paid per vertex.
    const float dx = nx - 128.0f, dy = ny - 128.0f, dz = nz - 128.0f;
    if (dx * dx + dy * dy + dz * dz < kShortNormal) {
        alice_pack_normal(dx, dy, dz, out_nx, out_ny, out_nz);
        return;
    }
    *out_nx = uint8_t(nx);
    *out_ny = uint8_t(ny);
    *out_nz = uint8_t(nz);
}

// The file of a lighter level, beside the detailed one: body.vsk, body.l1.vsk, body.l2.vsk.
std::string alice_level_file(const std::string& file, int level);
// Reads and validates one VSK1 file. On failure sets *error and returns false.
bool load_alice_mesh(const std::string& path, AliceMesh* out, std::string* error,
                     BindNormals normals = BindNormals::Smooth, SkinLayout layout = SkinLayout::Split);

// Builds the runtime mesh from the live AnimTree's SkelMesh: bones, vertices,
// indices and sections as decoded, and each material resolved to its diffuse
// texture and blend flags through the linker. Used by the game loop so the
// drawn body is the tree's mesh, not a separately chosen file.
bool alice_mesh_from_skel(Linker& linker, const SkelMesh& mesh, AliceMesh* out,
                          std::string* error);

struct AliceTrack {
    uint16_t bone = 0;
    uint16_t flags = 0;        // 1 positions, 2 rotations
    uint32_t frames = 0;
    std::vector<Vec3> pos;     // decoded, one per position key
    std::vector<Quat> rot;     // decoded local rotations, one per rotation key
};

struct AliceAnim {
    bool pc_keys = false;  // VAN1 flag 2: v536 timing and quaternion interpolation
    std::string name;          // "AliceW_Idle"
    float duration = 0.0f;
    float rate = 30.0f;
    uint32_t frames = 0;
    std::vector<AliceTrack> tracks;  // one per skeleton bone in practice
    size_t key_count = 0;
    size_t file_bytes = 0;
    bool ok = false;
};

// Reads and validates one VAN1 file. On failure sets *error and returns false.
bool load_alice_anim(const std::string& path, AliceAnim* out, std::string* error);

// Samples every track at `time` (seconds) into local bone transforms, starting
// from the bind pose for bones without a channel. Looping wraps the last key
// interval; a non-looping sample clamps at the end. `drop_root_motion` resets
// the root bone's forward (mesh +Y) translation to its bind value, so the
// baked run/walk translation does not move the mesh away from its pawn.
void alice_pose(const AliceMesh& mesh, const AliceAnim& anim, float time, bool loop,
                bool drop_root_motion, std::vector<BoneXform>* out);

// Per-bone world-space skin matrix: world * anim_world * inverse(bind_world).
void alice_skin_palette(const AliceMesh& mesh, const std::vector<BoneXform>& pose,
                        const Mat4& world, std::vector<Mat4>* out);

// 24-byte GXM vertex: position, UV half bits, packed normal bytes, unused
// second UV. It shares the level renderer's tex_v stream layout.
struct AliceDrawVertex {
    float x = 0, y = 0, z = 0;
    uint16_t u = 0, v = 0;
    uint8_t nx = 128, ny = 128, nz = 255, reserved = 0;
    uint16_t u2 = 0, v2 = 0;
};
static_assert(sizeof(AliceDrawVertex) == 24, "Alice vertex matches the tex_v stride");
void alice_skin_tangents(const AliceMesh& mesh, const std::vector<Mat4>& palette, AliceDrawVertex* out);
void alice_skin_neon_range(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                          const std::vector<float>& normal_rot, AliceDrawVertex* out,
                          size_t begin, size_t end, bool write_normals,
                          const Mat4* post_world = nullptr);

// Skins every vertex with the palette (world-space matrices) into `out`, which
// is resized to mesh.vertices.size(). The packed normal bytes are the bind
// normal rotated by the same weights, so the character light follows the pose.
void alice_skin_vertices(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                         std::vector<AliceDrawVertex>* out);

// Caller sizes/owns the output before dispatch. Writes only [begin, end).
// `normal_rot` is the byte-space palette from alice_normal_palette (empty: the
// normal word is left alone, which is the positions-only cost). With
// `write_normals` false the position and UV are written and the previous
// normal bytes stay in place, so a caller can rotate the normal work between
// frames without ever reading the buffer back.
void alice_skin_vertices_range(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                               const std::vector<float>& normal_rot, AliceDrawVertex* out,
                               size_t begin, size_t end, bool write_normals = true);

// Convenience for a one-off pass (tests, tools, the host proof): builds the
// byte-space palette and skins [begin, end). A per-frame dispatch builds it
// once instead.
inline void alice_skin_vertices_range(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                                      AliceDrawVertex* out, size_t begin, size_t end) {
    std::vector<float> normal_rot;
    if (mesh.bind_normals.size() >= mesh.vertices.size() * 4)
        alice_normal_palette(palette, &normal_rot);
    alice_skin_vertices_range(mesh, palette, normal_rot, out, begin, end, true);
}

// Actor-to-mesh transform: origin at `feet`, yaw = pawn yaw - 90 degrees so the
// +Y bind pose faces the pawn's +X forward. `pawn_yaw` is a UE rotator.
Mat4 alice_actor_matrix(const Vec3& feet, int pawn_yaw);

// The same transform with a uniform actor scale on the mesh basis (the level's
// SkeletalMeshActors carry DrawScale 1.25).
Mat4 alice_actor_matrix_scaled(const Vec3& feet, int pawn_yaw, float scale);

}  // namespace vita
}  // namespace amr
