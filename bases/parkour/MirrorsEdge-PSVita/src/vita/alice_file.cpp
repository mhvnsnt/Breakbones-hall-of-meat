#include "core/vfs.h"
#include "core/anim_sampling.h"
#include "vita/alice_file.h"
#include "vita/skin_neon.h"
#include <atomic>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/linker.h"
#include "core/material.h"
#include "core/mesh.h"
#include "core/names.h"

namespace amr {
namespace vita {
namespace {

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}
float rdf(const uint8_t* p) {
    const uint32_t bits = rd32(p);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}
int16_t rdi16(const uint8_t* p) { return int16_t(rd16(p)); }
int32_t rdi32(const uint8_t* p) { return int32_t(rd32(p)); }

bool read_all(const std::string& path, std::vector<uint8_t>* out, std::string* error) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        if (error) *error = "cannot seek " + path;
        return false;
    }
    const long size = std::ftell(f);
    if (size <= 0) {
        std::fclose(f);
        if (error) *error = "empty file " + path;
        return false;
    }
    std::rewind(f);
    out->assign(size_t(size), 0);
    const size_t got = std::fread(out->data(), 1, out->size(), f);
    std::fclose(f);
    if (got != out->size()) {
        if (error) *error = "short read " + path;
        return false;
    }
    return true;
}

std::string cstring_at(const std::vector<uint8_t>& d, size_t offset, size_t end) {
    if (offset >= end || end > d.size()) return std::string();
    size_t e = offset;
    while (e < end && d[e] != 0) ++e;
    if (e == end) return std::string();
    return std::string(reinterpret_cast<const char*>(d.data() + offset), e - offset);
}

}  // namespace

void mesh_smooth_normals(const float* positions, size_t vertex_count, const uint16_t* indices,
                         const std::vector<AliceSection>& sections, float* out) {
    if (!positions || !indices || !out || vertex_count < 3) return;
    for (size_t i = 0; i < vertex_count * 3; ++i) out[i] = 0.0f;
    size_t triangles = 0;
    for (const AliceSection& section : sections) {
        for (uint32_t i = 0; i + 2 < section.index_count; i += 3) {
            const size_t ia = indices[section.first_index + i];
            const size_t ib = indices[section.first_index + i + 1];
            const size_t ic = indices[section.first_index + i + 2];
            if (ia >= vertex_count || ib >= vertex_count || ic >= vertex_count) continue;
            const float* a = positions + ia * 3;
            const float* b = positions + ib * 3;
            const float* c = positions + ic * 3;
            const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1],
                                e1[2] * e2[0] - e1[0] * e2[2],
                                e1[0] * e2[1] - e1[1] * e2[0]};
            const size_t at[3] = {ia, ib, ic};
            for (size_t k = 0; k < 3; ++k)
                for (int c2 = 0; c2 < 3; ++c2) out[at[k] * 3 + size_t(c2)] += n[c2];
            ++triangles;
        }
    }
    if (!triangles) return;
    // A character is roughly convex, so its normals must point away from its
    // centre; this also makes the winding order irrelevant.
    double centre[3] = {0, 0, 0};
    for (size_t i = 0; i < vertex_count; ++i)
        for (int k = 0; k < 3; ++k) centre[k] += double(positions[i * 3 + size_t(k)]);
    for (int k = 0; k < 3; ++k) centre[k] /= double(vertex_count);
    double vote = 0.0;
    for (size_t i = 0; i < vertex_count; ++i)
        for (int k = 0; k < 3; ++k)
            vote += (double(positions[i * 3 + size_t(k)]) - centre[k]) *
                    double(out[i * 3 + size_t(k)]);
    const float sign = vote < 0.0 ? -1.0f : 1.0f;
    for (size_t i = 0; i < vertex_count * 3; ++i) out[i] *= sign;
    for (size_t i = 0; i < vertex_count; ++i) {
        float* n = out + i * 3;
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!(len > 1e-6f)) continue;
        for (int k = 0; k < 3; ++k) n[k] /= len;
    }
}

void alice_mesh_bind_normals(AliceMesh* mesh, BindNormals source, SkinLayout layout) {
    if (!mesh) return;
    if (layout == SkinLayout::Split) alice_prepare_skin_stream(mesh);
    const size_t count = mesh->vertices.size();
    mesh->bind_normals.clear();
    if (count < 3 || mesh->indices.empty()) return;
    if (source == BindNormals::Authored) {
        mesh->bind_normals.assign(count * 4, 0);
        // Only a few weapon vertices have unset normals. If encountered,
        // reconstruct those vertices without smoothing the authored seams.
        bool missing = false;
        for (size_t i = 0; i < count; ++i) {
            const auto& n = mesh->vertices[i].normal;
            const float length2 = n.x*n.x + n.y*n.y + n.z*n.z;
            if (!(length2 >= .25f && length2 <= 2.25f)) {
                missing = true;
                continue;
            }
            const float scale = kNormalHeadroom / std::sqrt(length2);
            mesh->bind_normals[i * 4 + 0] = pack_normal_unorm8(n.x * scale);
            mesh->bind_normals[i * 4 + 1] = pack_normal_unorm8(n.y * scale);
            mesh->bind_normals[i * 4 + 2] = pack_normal_unorm8(n.z * scale);
        }
        if (!missing) return;
    }
    // Copied once at load: the vertex array is interleaved and the rule reads
    // positions three floats at a time.
    std::vector<float> positions(count * 3);
    for (size_t i = 0; i < count; ++i) {
        positions[i * 3 + 0] = mesh->vertices[i].pos.x;
        positions[i * 3 + 1] = mesh->vertices[i].pos.y;
        positions[i * 3 + 2] = mesh->vertices[i].pos.z;
    }
    std::vector<float> normals(count * 3, 0.0f);
    mesh_smooth_normals(positions.data(), count, mesh->indices.data(), mesh->sections,
                        normals.data());
    mesh->bind_normals.resize(count * 4, 0);
    for (size_t i = 0; i < count; ++i) {
        // A normalized, headroom-scaled vector cannot encode as (0,0,0).
        if (mesh->bind_normals[i*4] || mesh->bind_normals[i*4+1] || mesh->bind_normals[i*4+2]) continue;
        const float* n = &normals[i * 3];
        // A vertex no triangle reached keeps the stream's +Z fallback.
        if (n[0] == 0.0f && n[1] == 0.0f && n[2] == 0.0f) n = nullptr;
        // kNormalHeadroom leaves room for the 8-bit quantization itself: a
        // decoded component can be up to 0.0068 longer than the unit vector it
        // was packed from, and the pose blend adds no length of its own, so
        // scaled this way the byte-space blend of alice_skin_normal can never
        // leave 0..255 (and needs no clamp per component). The vertex program
        // normalizes the decoded normal, so only its direction matters.
        mesh->bind_normals[i * 4 + 0] = pack_normal_unorm8(n ? n[0] * kNormalHeadroom : 0.0f);
        mesh->bind_normals[i * 4 + 1] = pack_normal_unorm8(n ? n[1] * kNormalHeadroom : 0.0f);
        mesh->bind_normals[i * 4 + 2] = pack_normal_unorm8(n ? n[2] * kNormalHeadroom : 1.0f);
    }
}

void alice_normal_palette(const std::vector<Mat4>& palette, std::vector<float>* rot,
                          const std::vector<uint8_t>* used) {
    rot->resize(palette.size() * 9);
    if (palette.empty()) return;
    // The skin matrices are world * rigid, so one uniform actor scale covers
    // every bone (the level's skeletal actors carry DrawScale 1.25 and the
    // bind normal is unit); measure it once instead of per bone.
    const Mat4& m0 = palette[0];
    const float sx = m0.m[0], sy = m0.m[1], sz = m0.m[2];
    const float len = std::sqrt(sx * sx + sy * sy + sz * sz);
    const float s = len > 1e-6f ? 127.5f / len : 127.5f;
    const auto write = [&](size_t b) {
        const Mat4& m = palette[b];
        float* r = rot->data() + b * 9;
        // Basis X, Y, Z, the same rows the position blend multiplies by.
        r[0] = m.m[0] * s; r[1] = m.m[1] * s; r[2] = m.m[2] * s;
        r[3] = m.m[4] * s; r[4] = m.m[5] * s; r[5] = m.m[6] * s;
        r[6] = m.m[8] * s; r[7] = m.m[9] * s; r[8] = m.m[10] * s;
    };
    if (used && !used->empty()) {
        for (const auto b : *used) write(b);
    } else {
        for (size_t b = 0; b < palette.size(); ++b) write(b);
    }
}

std::string alice_level_file(const std::string& file, int level) {
    return file.substr(0, file.rfind('.')) + ".l" + std::to_string(level) + ".vsk";
}

int loi_glow_row(const std::vector<AliceMaterial>& materials, int material) {
    if (material < 0 || size_t(material) >= materials.size() || materials[size_t(material)].flags & kMeLoiGlow) return -1;
    for (size_t i = 0; i < materials.size(); ++i)
        if ((materials[i].flags & kMeSecondLight) == kMeLoiGlow && materials[i].name == materials[size_t(material)].name) return int(i);
    return -1;
}

void join_second_lights(std::vector<AliceMaterial>& materials) {
    for (const auto& row : materials) if ((row.flags & kMeSecondLight) == kMeSecondLight)
        for (auto& m : materials) if (!(m.flags & kMeLoiGlow) && m.name == row.name) m.second = row.flags;
}

bool load_alice_mesh(const std::string& path, AliceMesh* out, std::string* error,
                     BindNormals normals, SkinLayout layout) {
    *out = AliceMesh{};
    std::vector<uint8_t> d;
    if (!read_all(path, &d, error)) return false;
    const size_t size = d.size();
    if (size < 112 || std::memcmp(d.data(), "VSK1", 4) != 0) {
        if (error) *error = "not a VSK1 file: " + path;
        return false;
    }
    const uint16_t version = rd16(d.data() + 4);
    const uint16_t header = rd16(d.data() + 6);
    if (version != 1 || header < 92 || size_t(header) > size) {
        if (error) *error = "unsupported VSK1 header " + path;
        return false;
    }
    const uint32_t flags = rd32(d.data() + 8);
    const uint32_t bone_count = rd32(d.data() + 12);
    const uint32_t vertex_count = rd32(d.data() + 16);
    const uint32_t index_count = rd32(d.data() + 20);
    const uint32_t section_count = rd32(d.data() + 24);
    const uint32_t material_count = rd32(d.data() + 28);
    const uint32_t texture_count = rd32(d.data() + 32);
    if ((flags & 1u) == 0 || bone_count == 0 || bone_count > 4096 ||
        vertex_count == 0 || vertex_count > 200000 || index_count == 0 ||
        index_count > 2000000 || section_count > 256 || material_count > 256 ||
        texture_count > 256) {
        if (error) *error = "implausible VSK1 counts in " + path;
        return false;
    }
    out->bounds_min = Vec3{rdf(d.data() + 36), rdf(d.data() + 40), rdf(d.data() + 44)};
    out->bounds_max = Vec3{rdf(d.data() + 48), rdf(d.data() + 52), rdf(d.data() + 56)};
    const uint32_t off_bones = rd32(d.data() + 60);
    const uint32_t off_vertices = rd32(d.data() + 64);
    const uint32_t off_indices = rd32(d.data() + 68);
    const uint32_t off_sections = rd32(d.data() + 72);
    const uint32_t off_materials = rd32(d.data() + 76);
    const uint32_t off_textures = rd32(d.data() + 80);
    const uint32_t off_strings = rd32(d.data() + 84);
    const uint32_t string_bytes = rd32(d.data() + 88);
    if (header >= 112) {  // the spare words of older files are zero
        out->level = rd16(d.data() + 92);
        out->levels = rd16(d.data() + 94);
        out->bounds_radius = rdf(d.data() + 96);
        out->rule = {rdf(d.data() + 100), rdf(d.data() + 104)};
    }
    const size_t strings_end = size_t(off_strings) + string_bytes;
    // String table offsets are relative to the pool start.
    auto pool_string = [&](uint32_t offset) {
        return cstring_at(d, size_t(off_strings) + offset, strings_end);
    };
    if (strings_end > size ||
        size_t(off_bones) + size_t(bone_count) * 84 > size ||
        size_t(off_vertices) + size_t(vertex_count) * 28 > size ||
        size_t(off_indices) + size_t(index_count) * 2 > size ||
        size_t(off_sections) + size_t(section_count) * 16 > size ||
        size_t(off_materials) + size_t(material_count) * 12 > size ||
        size_t(off_textures) + size_t(texture_count) * 4 > size) {
        if (error) *error = "VSK1 table out of bounds: " + path;
        return false;
    }
    out->bones.resize(bone_count);
    for (uint32_t i = 0; i < bone_count; ++i) {
        const uint8_t* p = d.data() + off_bones + size_t(i) * 84;
        AliceBone& b = out->bones[i];
        b.name = pool_string(rd32(p));
        const int16_t parent = rdi16(p + 4);
        b.parent = parent == -1 ? -1 : int16_t(parent);
        b.flags = rd16(p + 6);
        b.ref.pos = Vec3{rdf(p + 8), rdf(p + 12), rdf(p + 16)};
        b.ref.rot = Quat{rdf(p + 20), rdf(p + 24), rdf(p + 28), rdf(p + 32)};
        b.ref.rot = quat_normalize(b.ref.rot);
        if (b.parent >= int(i) || b.parent < -1) {
            if (error) *error = "VSK1 bone parent order broken at " + std::to_string(i);
            return false;
        }
        if (same_name(b.name, "Bip01")) out->root_bone = int(i);
    }
    const size_t tangent = header >= 112 ? rd32(d.data() + 108) : 0;
    if (tangent) {
        if (tangent != size_t(off_vertices) + 28 * size_t(vertex_count) || tangent + 4 * size_t(vertex_count) != off_indices) {
            if (error) *error = "invalid VSK1 tangent block: " + path;
            return false;
        }
        out->tangents.resize(vertex_count);
        std::memcpy(out->tangents.data(), d.data()+tangent, 4 * size_t(vertex_count));
    }
    out->vertices.resize(vertex_count);
    for (uint32_t i = 0; i < vertex_count; ++i) {
        const uint8_t* p = d.data() + off_vertices + size_t(i) * 28;
        AliceVertex& v = out->vertices[i];
        v.pos = Vec3{rdf(p), rdf(p + 4), rdf(p + 8)};
        // VSK1 stores encode_packed_normal's four bytes verbatim (W,Z,Y,X).
        v.normal = decode_packed_normal(p + 12);
        v.u = rd16(p + 16);
        v.v = rd16(p + 18);
        int total = 0;
        for (int k = 0; k < 4; ++k) {
            v.bone[k] = p[20 + k];
            v.weight[k] = p[24 + k];
            if (v.bone[k] >= bone_count && v.weight[k] != 0) {
                if (error) *error = "VSK1 vertex bone out of range: " + path;
                return false;
            }
            total += v.weight[k];
        }
        if (total != 0 && total != 255) {
            if (error) *error = "VSK1 vertex weights do not sum to 255: " + path;
            return false;
        }
    }
    out->indices.resize(index_count);
    for (uint32_t i = 0; i < index_count; ++i) {
        const uint16_t index = rd16(d.data() + off_indices + size_t(i) * 2);
        if (index >= vertex_count) {
            if (error) *error = "VSK1 index out of range: " + path;
            return false;
        }
        out->indices[i] = index;
    }
    out->sections.resize(section_count);
    for (uint32_t i = 0; i < section_count; ++i) {
        const uint8_t* p = d.data() + off_sections + size_t(i) * 16;
        AliceSection& s = out->sections[i];
        s.material = rdi32(p);
        s.first_index = rd32(p + 4);
        s.index_count = rd32(p + 8);
        s.flags = rd32(p + 12);
        if (s.material >= int(material_count) || s.first_index > index_count ||
            s.index_count > index_count - s.first_index) {
            if (error) *error = "VSK1 section out of range: " + path;
            return false;
        }
    }
    // The texture table is written before the materials' names are resolved;
    // the material's first u32 is the same string offset the table holds.
    out->textures.resize(texture_count);
    for (uint32_t i = 0; i < texture_count; ++i) {
        const uint32_t offset = rd32(d.data() + off_textures + size_t(i) * 4);
        out->textures[i] = offset == 0xFFFFFFFFu ? std::string() : pool_string(offset);
    }
    out->materials.resize(material_count);
    for (uint32_t i = 0; i < material_count; ++i) {
        const uint8_t* p = d.data() + off_materials + size_t(i) * 12;
        AliceMaterial& m = out->materials[i];
        const uint32_t texture_offset = rd32(p);
        const std::string texture_name =
            texture_offset == 0xFFFFFFFFu ? std::string() : pool_string(texture_offset);
        m.flags = rd32(p + 4);
        m.name = pool_string(rd32(p + 8));
        // VSK1 files cooked before the Rotator speed was carried explicitly.
        if ((m.flags & kMeRotorSpin) && m.name == "SWAT_Blackhawk.Materials.M_UH_60_RotorBlur")
            m.flags |= kMeRotorSpeedTwo;
        m.texture = -1;
        for (uint32_t t = 0; t < texture_count; ++t)
            if (out->textures[t] == texture_name) m.texture = int(t);
        if (!texture_name.empty() && m.texture < 0) {
            if (error) *error = "VSK1 material texture name not in the table: " + path;
            return false;
        }
    }
    if (!out->tangents.empty()) {
        if (material_count < 9 || (out->materials[0].flags & kMeSecondLight) != kMeLoiTint ||
            std::any_of(out->materials.begin(), out->materials.begin()+9, [](const auto& m) { return m.texture < 0; })) {
            if (error) *error = "incomplete VSK1 reflective paint inputs: " + path;
            return false;
        }
    }
    join_second_lights(out->materials);
    // Bind-pose world transforms, parent before child. The inverse bind is
    // recomputed from them: the file's 3x4 rows are row-major (translation in
    // the fourth column) and do not map directly onto Mat4's column layout,
    // and the bind pose is exact, so this is both simpler and safer.
    out->collect_used_bones();
    out->bind_world.resize(bone_count);
    for (uint32_t i = 0; i < bone_count; ++i) {
        const AliceBone& b = out->bones[i];
        out->bind_world[i] = b.parent < 0
                                 ? b.ref
                                 : xform_mul(out->bind_world[size_t(b.parent)], b.ref);
    }
    for (uint32_t i = 0; i < bone_count; ++i)
        out->bones[i].inv_bind = mat4_rigid_inverse(mat4_from_xform(out->bind_world[i]));
    alice_mesh_bind_normals(out, normals, layout);
    if (layout == SkinLayout::Lines && !alice_prepare_skin_lines(out)) {
        if (error) *error = "VSK1 mesh has no bind normals for its skin lines: " + path;
        return false;
    }
    out->file_bytes = size;
    out->ok = true;
    return true;
}

bool alice_mesh_from_skel(Linker& linker, const SkelMesh& mesh, AliceMesh* out,
                          std::string* error) {
    *out = AliceMesh{};
    if (mesh.bones.empty() || mesh.vertices.empty() || mesh.indices.empty()) {
        if (error) *error = "tree mesh has no geometry";
        return false;
    }
    if (mesh.bones.size() > 255 || mesh.vertices.size() > 200000 ||
        mesh.indices.size() > 2000000) {
        if (error) *error = "tree mesh exceeds the VSK1 limits";
        return false;
    }
    out->bones.resize(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        AliceBone& b = out->bones[i];
        b.name = mesh.bones[i].name;
        b.parent = int16_t(mesh.bones[i].parent);
        b.flags = 0;
        b.ref = mesh.bones[i].ref;
        if (same_name(b.name, "Bip01")) out->root_bone = int(i);
    }
    out->bind_world.resize(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const AliceBone& b = out->bones[i];
        out->bind_world[i] =
            b.parent < 0 ? b.ref : xform_mul(out->bind_world[size_t(b.parent)], b.ref);
    }
    for (size_t i = 0; i < mesh.bones.size(); ++i)
        out->bones[i].inv_bind = mat4_rigid_inverse(mat4_from_xform(out->bind_world[i]));

    out->vertices.resize(mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const SkelVertex& src = mesh.vertices[i];
        AliceVertex& v = out->vertices[i];
        v.pos = src.pos;
        v.normal = src.normal;
        v.u = float_to_half(src.u);
        v.v = float_to_half(src.v);
        for (int k = 0; k < 4; ++k) {
            v.bone[k] = src.bone[k];
            v.weight[k] = src.weight[k];
        }
    }
    out->indices = mesh.indices;
    out->sections.resize(mesh.sections.size());
    out->materials.resize(mesh.materials.size());
    std::vector<std::string> texture_names;
    for (size_t i = 0; i < mesh.materials.size(); ++i) {
        AliceMaterial& m = out->materials[i];
        m.name = mesh.materials[i] ? names().str(mesh.materials[i]->name) : std::string();
        if (mesh.materials[i]) {
            const MaterialInfo info = resolve_material(linker, mesh.materials[i]);
            m.texture = -1;
            if (!info.texture_name.empty()) {
                auto it = std::find(texture_names.begin(), texture_names.end(), info.texture_name);
                if (it == texture_names.end()) {
                    texture_names.push_back(info.texture_name);
                    it = texture_names.end() - 1;
                }
                m.texture = int(it - texture_names.begin());
            }
            if (info.blend == MaterialBlend::Masked) m.flags |= kAliceMasked;
            if (info.blend == MaterialBlend::Translucent) m.flags |= kAliceTranslucent;
            if (info.two_sided) m.flags |= kAliceTwoSided;
        }
    }
    out->textures = texture_names;
    for (size_t i = 0; i < mesh.sections.size(); ++i) {
        AliceSection& s = out->sections[i];
        s.material = mesh.sections[i].material_index;
        s.first_index = mesh.sections[i].first_index;
        s.index_count = mesh.sections[i].index_count;
        s.flags = 0;
    }
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const AliceVertex& v : out->vertices) {
        lo.x = std::min(lo.x, v.pos.x); lo.y = std::min(lo.y, v.pos.y); lo.z = std::min(lo.z, v.pos.z);
        hi.x = std::max(hi.x, v.pos.x); hi.y = std::max(hi.y, v.pos.y); hi.z = std::max(hi.z, v.pos.z);
    }
    out->bounds_min = lo;
    out->bounds_max = hi;
    alice_mesh_bind_normals(out);
    out->file_bytes = 0;
    out->ok = true;
    return true;
}

bool load_alice_anim(const std::string& path, AliceAnim* out, std::string* error) {    *out = AliceAnim{};
    std::vector<uint8_t> d;
    if (!read_all(path, &d, error)) return false;
    const size_t size = d.size();
    if (size < 48 || std::memcmp(d.data(), "VAN1", 4) != 0) {
        if (error) *error = "not a VAN1 file: " + path;
        return false;
    }
    const uint16_t version = rd16(d.data() + 4);
    const uint16_t header = rd16(d.data() + 6);
    const uint32_t track_count = rd32(d.data() + 8);
    const uint32_t frame_count = rd32(d.data() + 12);
    const float duration = rdf(d.data() + 16);
    const float rate = rdf(d.data() + 20);
    const uint32_t flags = rd32(d.data() + 24);
    const uint32_t name_offset = rd32(d.data() + 28);
    const uint32_t name_bytes = rd32(d.data() + 32);
    if (version != 1 || header < 48 || size_t(header) > size ||
        track_count == 0 || track_count > 4096 || frame_count == 0 ||
        !(duration > 0.0f) || (flags & 1u) == 0 ||
        size_t(name_offset) + name_bytes > size) {
        if (error) *error = "unsupported VAN1 header " + path;
        return false;
    }
    out->name = cstring_at(d, name_offset, size_t(name_offset) + name_bytes);
    out->pc_keys = (flags & 2u) != 0;
    out->duration = duration;
    out->rate = rate;
    out->frames = frame_count;
    size_t at = header;
    out->tracks.resize(track_count);
    for (uint32_t t = 0; t < track_count; ++t) {
        if (at + 40 > size) {
            if (error) *error = "VAN1 track record out of bounds: " + path;
            return false;
        }
        const uint8_t* p = d.data() + at;
        AliceTrack& track = out->tracks[t];
        track.bone = rd16(p);
        track.flags = rd16(p + 2);
        track.frames = rd32(p + 4);
        const uint32_t pos_keys = rd32(p + 8);
        const uint32_t rot_keys = rd32(p + 12);
        const Vec3 pmin{rdf(p + 16), rdf(p + 20), rdf(p + 24)};
        const Vec3 prange{rdf(p + 28), rdf(p + 32), rdf(p + 36)};
        at += 40;
        if (track.bone >= 4096 || pos_keys > frame_count || rot_keys > frame_count ||
            at + size_t(pos_keys) * 6 + size_t(rot_keys) * 8 > size) {
            if (error) *error = "VAN1 key data out of bounds: " + path;
            return false;
        }
        track.pos.resize(pos_keys);
        for (uint32_t k = 0; k < pos_keys; ++k) {
            const uint8_t* q = d.data() + at + size_t(k) * 6;
            track.pos[k] = Vec3{pmin.x + (float(rdi16(q)) + 32768.0f) / 65535.0f * prange.x,
                                pmin.y + (float(rdi16(q + 2)) + 32768.0f) / 65535.0f * prange.y,
                                pmin.z + (float(rdi16(q + 4)) + 32768.0f) / 65535.0f * prange.z};
        }
        at += size_t(pos_keys) * 6;
        track.rot.resize(rot_keys);
        for (uint32_t k = 0; k < rot_keys; ++k) {
            const uint8_t* q = d.data() + at + size_t(k) * 8;
            Quat r{float(rdi16(q)) / 32767.0f, float(rdi16(q + 2)) / 32767.0f,
                   float(rdi16(q + 4)) / 32767.0f, float(rdi16(q + 6)) / 32767.0f};
            track.rot[k] = quat_normalize(r);
        }
        at += size_t(rot_keys) * 8;
        out->key_count += size_t(pos_keys) + size_t(rot_keys);
    }
    out->file_bytes = size;
    out->ok = true;
    return true;
}

void alice_pose(const AliceMesh& mesh, const AliceAnim& anim, float time, bool loop,
                bool drop_root_motion, std::vector<BoneXform>* out) {
    out->resize(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) (*out)[i] = mesh.bones[i].ref;
    for (const AliceTrack& track : anim.tracks) {
        if (track.bone >= out->size()) continue;
        BoneXform& local = (*out)[track.bone];
        sample_anim_keys(track, time, anim.duration, loop, anim.pc_keys, false, &local.pos, &local.rot);
    }
    if (drop_root_motion && mesh.root_bone >= 0 && size_t(mesh.root_bone) < out->size()) {
        // The run/walk clips carry their forward travel in the root bone's local
        // +Y translation (the mesh faces +Y). The pawn's world location already
        // supplies the movement, so keep the bind value on that axis and the
        // animated X/Z (lateral sway and vertical bob).
        (*out)[size_t(mesh.root_bone)].pos.y = mesh.bones[size_t(mesh.root_bone)].ref.pos.y;
    }
}

void alice_skin_palette(const AliceMesh& mesh, const std::vector<BoneXform>& pose,
                        const Mat4& world, std::vector<Mat4>* out) {
    const size_t bones = mesh.bones.size();
    out->resize(bones);
    // Most prop rigs fit here. Keep this scratch local to each capture or
    // skin lane, including the default transforms for a short input pose.
    BoneXform local[64];
    std::vector<BoneXform> large;
    if (bones > 64) large.resize(bones);
    auto* world_pose = large.empty() ? local : large.data();
    for (size_t i = 0; i < bones && i < pose.size(); ++i) {
        const int16_t parent = mesh.bones[i].parent;
        world_pose[i] = parent < 0 ? pose[i] : xform_mul(world_pose[size_t(parent)], pose[i]);
    }
    for (size_t i = 0; i < bones; ++i) {
        const Mat4 anim = mat4_from_xform(world_pose[i]);
        (*out)[i] = mat4_mul(world, mat4_mul(anim, mesh.bones[i].inv_bind));
    }
}

void alice_skin_tangents(const AliceMesh& mesh, const std::vector<Mat4>& palette, AliceDrawVertex* out) {
    for (size_t i = 0; i < mesh.tangents.size(); ++i) {
        const auto* packed = reinterpret_cast<const uint8_t*>(&mesh.tangents[i]);
        const Vec3 t = decode_packed_normal(packed);
        const auto& v = mesh.vertices[i];
        Vec3 sum{};
        for (unsigned j = 0; j < 4; ++j) if (v.weight[j]) {
            const Vec3 d = mat4_dir(palette[v.bone[j]], t);
            const float w = v.weight[j] / 255.f;
            sum.x += d.x*w;
            sum.y += d.y*w;
            sum.z += d.z*w;
        }
        uint8_t bytes[4] = {pack_normal_unorm8(sum.x),pack_normal_unorm8(sum.y),pack_normal_unorm8(sum.z),packed[0]};
        static_assert(offsetof(AliceDrawVertex, v2) == offsetof(AliceDrawVertex, u2) + 2);
        std::memcpy(reinterpret_cast<uint8_t*>(&out[i]) + offsetof(AliceDrawVertex, u2), bytes, sizeof bytes);
    }
}

void alice_skin_vertices(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                         std::vector<AliceDrawVertex>* out) {
    out->resize(mesh.vertices.size());
    std::vector<float> normal_rot;
    if (mesh.bind_normals.size() >= mesh.vertices.size() * 4)
        alice_normal_palette(palette, &normal_rot);
    alice_skin_vertices_range(mesh, palette, normal_rot, out->data(), 0, mesh.vertices.size());
    alice_skin_tangents(mesh, palette, out->data());
}

namespace { std::atomic<SkinImpl> selected_skin{SkinImpl::Scalar}; }
void set_skin_impl(SkinImpl impl) { selected_skin.store(impl); }
SkinImpl skin_impl() { return selected_skin.load(); }

void AliceMesh::collect_used_bones() {
    bool used[256]{};
    used[0] = !bones.empty();
    for (const auto& vertex : vertices)
        for (int k = 0; k < 4; ++k)
            if (vertex.weight[k] && vertex.bone[k] < bones.size()) used[vertex.bone[k]] = true;
    used_bones.clear();
    for (unsigned i = 0; i < 256; ++i)
        if (used[i]) used_bones.push_back(uint8_t(i));
}

void alice_prepare_skin_stream(AliceMesh* mesh) {
    mesh->skin_stream.resize(mesh->vertices.size());
    for (size_t i=0;i<mesh->vertices.size();++i) {
        const auto& v=mesh->vertices[i]; auto& p=mesh->skin_stream[i];
        p.pos=v.pos; p.u=v.u; p.v=v.v;
        p.total=v.weight[0]+v.weight[1]+v.weight[2]+v.weight[3];
        for(int k=0;k<4;++k) {
            p.bone[k]=v.bone[k]; p.weight[k]=v.weight[k];
            p.factor[k]=p.total ? float(v.weight[k])*kWeights.scale[p.total]/255.0f : 0;
        }
    }
}

bool alice_prepare_skin_lines(AliceMesh* mesh) {
    const size_t count = mesh->vertices.size();
    if (mesh->bind_normals.size() != count * 4) return false;
    const auto decode = [](uint8_t b) { return float(b) * (1.0f / 127.5f) - 1.0f; };
    mesh->lines.resize(count);
    mesh->unit_normals = true;
    // Backwards: a vertex knows how many of its followers share its only bone.
    for (size_t i = count; i-- > 0;) {
        const auto& v = mesh->vertices[i];
        const auto* bind = mesh->bind_normals.data() + 4 * i;
        auto& line = mesh->lines[i];
        line = SkinLine{};
        line.x = v.pos.x, line.y = v.pos.y, line.z = v.pos.z;
        line.u = v.u, line.v = v.v;
        std::memcpy(line.normal, bind, sizeof line.normal);
        const float x = decode(bind[0]), y = decode(bind[1]), z = decode(bind[2]);
        mesh->unit_normals = mesh->unit_normals && x*x + y*y + z*z >= kUnitNormal;
        int total = 0;
        for (int k = 0; k < 4; ++k) {
            if (!v.weight[k]) continue;
            if (v.bone[k] >= mesh->bones.size()) return false;
            line.bone[line.influences] = v.bone[k];
            line.weight[line.influences++] = v.weight[k];
            total += v.weight[k];
        }
        if (total != 0 && total != 255) return false;
        if (line.influences == 1) {
            const bool same = i + 1 < count && mesh->lines[i + 1].influences == 1 &&
                              mesh->lines[i + 1].bone[0] == line.bone[0];
            line.run = 1 + (same ? mesh->lines[i + 1].run : 0);
        }
    }
    std::vector<uint8_t>().swap(mesh->bind_normals);
    return true;
}

void alice_skin_neon_range(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                          const std::vector<float>& rot, AliceDrawVertex* out,
                          size_t begin, size_t end, bool write_normals, const Mat4* world) {
    const bool normals=write_normals && !rot.empty() && mesh.bind_normals.size()>=mesh.vertices.size()*4;
    // Cached, contiguous blocks. Never read the GPU-visible stream, including
    // on cadence-skipped frames. Only fully owned fields are written then.
    AliceDrawVertex block[64];
    for(size_t base=begin;base<end;base+=64) {
        const size_t n=std::min(size_t(64),end-base);
        for(size_t j=0;j<n;++j) {
            const size_t i=base+j; const auto& v=mesh.skin_stream[i]; auto& d=block[j];
            Vec3 p=skin_position_neon(v,palette);
            if(world) { float q[4]; vst1q_f32(q,skin_transform4(*world,p)); p={q[0],q[1],q[2]}; }
            d.x=p.x; d.y=p.y; d.z=p.z; d.u=v.u; d.v=v.v;
            if(normals) skin_normal_neon(v,mesh.bind_normals.data()+i*4,rot.data(),rot.size()/9,&d);
        }
        // Leave reserved/secondary UV untouched, just like the scalar oracle.
        for(size_t j=0;j<n;++j) {
            std::memcpy(out+base+j,block+j,16);
            if(normals) std::memcpy(&out[base+j].nx,&block[j].nx,3);
        }
    }
}

void alice_skin_vertices_range(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                               const std::vector<float>& normal_rot, AliceDrawVertex* out,
                               size_t begin, size_t end, bool write_normals) {
    if (skin_impl()==SkinImpl::Neon && mesh.skin_stream.size()==mesh.vertices.size()) {
        alice_skin_neon_range(mesh,palette,normal_rot,out,begin,end,write_normals); return;
    }
    // A mesh that caches a bind normal for every vertex writes the normal word;
    // one without (an unusual file) keeps leaving the bytes as allocated. An
    // empty byte palette, or write_normals false, leaves them alone too.
    const bool normals = write_normals && !normal_rot.empty() &&
                         mesh.bind_normals.size() >= mesh.vertices.size() * 4;
    const uint8_t* bind = normals ? mesh.bind_normals.data() : nullptr;
    const size_t bones = normal_rot.size() / 9;
    for (size_t i = begin; i < end; ++i) {
        const AliceVertex& v = mesh.vertices[i];
        AliceDrawVertex& d = out[i];
        d.u = v.u;
        d.v = v.v;
        int total = v.weight[0] + v.weight[1] + v.weight[2] + v.weight[3];
        if (total <= 0) {
            d.x = v.pos.x;
            d.y = v.pos.y;
            d.z = v.pos.z;
        } else {
            const float scale = kWeights.scale[total];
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
        if (normals)
            alice_skin_normal(v, bind + i * 4, total, normal_rot.data(), bones, &d.nx, &d.ny,
                              &d.nz);
    }
}

Mat4 alice_actor_matrix(const Vec3& feet, int pawn_yaw) {
    // UE rotator to radians; the mesh's bind pose faces +Y while the pawn's
    // forward is +X, hence the -90 degree correction.
    const float yaw = float(pawn_yaw) * 3.14159265358979323846f / 32768.0f -
                      1.57079632679489661923f;
    const float c = std::cos(yaw * 0.5f);
    const float s = std::sin(yaw * 0.5f);
    BoneXform xform;
    xform.rot = Quat{0.0f, 0.0f, s, c};
    xform.pos = feet;
    return mat4_from_xform(xform);
}

Mat4 alice_actor_matrix_scaled(const Vec3& feet, int pawn_yaw, float scale) {
    Mat4 m = alice_actor_matrix(feet, pawn_yaw);
    for (int axis = 0; axis < 3; ++axis)
        for (int row = 0; row < 3; ++row) m.m[axis * 4 + row] *= scale;
    return m;
}

}  // namespace vita
}  // namespace amr
