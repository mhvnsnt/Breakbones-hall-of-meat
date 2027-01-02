#include "host/vsk_write.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <vector>

#include "core/mesh.h"  // float_to_half, encode_packed_normal
#include "core/ue_math.h"

namespace amr {
namespace {

void put_u16(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x));
    v->push_back(uint8_t(x >> 8));
}
void put_u32(std::vector<uint8_t>* v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v->push_back(uint8_t(x >> (8 * i)));
}
void put_i16(std::vector<uint8_t>* v, int16_t x) { put_u16(v, uint16_t(x)); }
void put_f32(std::vector<uint8_t>* v, float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    put_u32(v, x);
}
void put_half(std::vector<uint8_t>* v, float f) {
    // float_to_half from mesh.h writes the half bits in host order; store LE.
    put_u16(v, float_to_half(f));
}
void put_str(std::vector<uint8_t>* v, const std::string& s) {
    v->insert(v->end(), s.begin(), s.end());
}
void patch_u32(std::vector<uint8_t>* v, size_t at, uint32_t x) {
    for (int i = 0; i < 4; ++i) (*v)[at + size_t(i)] = uint8_t(x >> (8 * i));
}

}  // namespace

bool write_vita_mesh(const SkelMesh& mesh, const std::vector<VitaMeshMaterial>& materials,
                     const std::string& path, std::string* error, const VitaMeshLevel& level) {
    std::vector<uint8_t> out;
    std::vector<uint8_t> strings;
    std::map<std::string, uint32_t> string_offsets;
    auto add_string = [&](const std::string& s) -> uint32_t {
        auto it = string_offsets.find(s);
        if (it != string_offsets.end()) return it->second;
        const uint32_t at = uint32_t(strings.size());
        strings.insert(strings.end(), s.begin(), s.end());
        strings.push_back(0);
        string_offsets[s] = at;
        return at;
    };
    std::vector<uint32_t> bone_names, material_names;
    std::vector<uint32_t> texture_names;
    for (const SkelBone& b : mesh.bones) bone_names.push_back(add_string(b.name));
    for (const VitaMeshMaterial& m : materials) {
        material_names.push_back(add_string(m.name));
        texture_names.push_back(m.texture.empty() ? 0xFFFFFFFFu : add_string(m.texture));
    }
    // Header, 112 bytes.
    const uint32_t header_size = 112;
    put_str(&out, "VSK1");
    put_u16(&out, 1);
    put_u16(&out, header_size);
    put_u32(&out, 1);  // flags: 16-bit indices
    put_u32(&out, uint32_t(mesh.bones.size()));
    put_u32(&out, uint32_t(mesh.vertices.size()));
    put_u32(&out, uint32_t(mesh.indices.size()));
    put_u32(&out, uint32_t(mesh.sections.size()));
    put_u32(&out, uint32_t(materials.size()));
    put_u32(&out, uint32_t(texture_names.size()));
    put_f32(&out, mesh.bounds_origin.x - mesh.bounds_extent.x);
    put_f32(&out, mesh.bounds_origin.y - mesh.bounds_extent.y);
    put_f32(&out, mesh.bounds_origin.z - mesh.bounds_extent.z);
    put_f32(&out, mesh.bounds_origin.x + mesh.bounds_extent.x);
    put_f32(&out, mesh.bounds_origin.y + mesh.bounds_extent.y);
    put_f32(&out, mesh.bounds_origin.z + mesh.bounds_extent.z);
    const size_t offset_pos = out.size();
    for (int i = 0; i < 8; ++i) put_u32(&out, 0);  // filled below
    if (level.levels) {
        put_u16(&out, level.level);
        put_u16(&out, level.levels);
        put_f32(&out, mesh.bounds_radius);
        put_f32(&out, level.factor);
        put_f32(&out, level.hysteresis);
    }
    while (out.size() < header_size) out.push_back(0);
    const uint32_t bone_offset = uint32_t(out.size());
    std::vector<BoneXform> bind;
    skel_bind_world(mesh, &bind);
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const SkelBone& b = mesh.bones[i];
        put_u32(&out, bone_names[i]);
        put_u16(&out, uint16_t(b.parent < 0 ? 0xFFFF : b.parent));
        put_u16(&out, 0);
        put_f32(&out, b.ref.pos.x);
        put_f32(&out, b.ref.pos.y);
        put_f32(&out, b.ref.pos.z);
        put_f32(&out, b.ref.rot.x);
        put_f32(&out, b.ref.rot.y);
        put_f32(&out, b.ref.rot.z);
        put_f32(&out, b.ref.rot.w);
        const Mat4 inv = mat4_rigid_inverse(mat4_from_xform(bind[i]));
        // Three rows of four floats: [r00 r01 r02 tx; r10 r11 r12 ty; r20 r21 r22 tz].
        // The 4x4 matrix is column-major, so row r column c is m[c*4+r].
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col) put_f32(&out, inv.m[col * 4 + row]);
    }
    const uint32_t vertex_offset = uint32_t(out.size());
    for (const SkelVertex& v : mesh.vertices) {
        put_f32(&out, v.pos.x);
        put_f32(&out, v.pos.y);
        put_f32(&out, v.pos.z);
        uint8_t packed[4];
        encode_packed_normal(v.normal, packed);
        out.insert(out.end(), packed, packed + 4);
        put_half(&out, v.u);
        put_half(&out, v.v);
        for (int k = 0; k < 4; ++k) out.push_back(v.bone[k]);
        for (int k = 0; k < 4; ++k) out.push_back(v.weight[k]);
    }
    for (const auto& material : materials) if (material.tangent_space) {
        // VSK1 spare header word. Keep the 28-byte vertex table unchanged.
        patch_u32(&out, 108, uint32_t(out.size()));
        for (const auto& v : mesh.vertices) {
            uint8_t packed[4];
            encode_packed_normal(v.tangent, packed);
            packed[0] = v.tangent_sign;
            out.insert(out.end(), packed, packed + 4);
        }
        break;
    }
    const uint32_t index_offset = uint32_t(out.size());
    for (uint16_t i : mesh.indices) put_u16(&out, i);
    const uint32_t section_offset = uint32_t(out.size());
    for (const SkelSection& s : mesh.sections) {
        put_u32(&out, uint32_t(s.material_index));
        put_u32(&out, s.first_index);
        put_u32(&out, s.index_count);
        put_u32(&out, 0);
    }
    const uint32_t material_offset = uint32_t(out.size());
    for (size_t i = 0; i < materials.size(); ++i) {
        const VitaMeshMaterial& m = materials[i];
        put_u32(&out, i < texture_names.size() ? texture_names[i] : 0xFFFFFFFFu);
        uint32_t flags = m.surface_flags;
        if (m.two_sided) flags |= 1;
        if (m.masked) flags |= 2;
        if (m.translucent) flags |= 4;
        put_u32(&out, flags);
        put_u32(&out, material_names[i]);
    }
    const uint32_t texture_offset = uint32_t(out.size());
    for (uint32_t n : texture_names) put_u32(&out, n);
    const uint32_t string_offset = uint32_t(out.size());
    out.insert(out.end(), strings.begin(), strings.end());
    // offsets: bones, vertices, indices, sections, materials, textures, strings, string bytes
    const uint32_t offs[8] = {bone_offset, vertex_offset, index_offset, section_offset,
                              material_offset, texture_offset, string_offset,
                              uint32_t(strings.size())};
    for (int i = 0; i < 8; ++i) patch_u32(&out, offset_pos + size_t(i) * 4, offs[i]);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    if (!ok && error) *error = "short write " + path;
    std::printf("vita mesh %s: %zu bytes\n", path.c_str(), out.size());
    return ok;
}

bool write_vita_anim(const SkelMesh& mesh, const AnimSet& set, const AnimSequence& sequence,
                     const std::string& path, std::string* error) {
    std::vector<uint8_t> out;
    put_str(&out, "VAN1");
    put_u16(&out, 1);          // version
    put_u16(&out, 48);         // header size
    put_u32(&out, uint32_t(sequence.tracks.size()));
    put_u32(&out, uint32_t(sequence.num_frames));
    put_f32(&out, sequence.length);
    put_f32(&out, sequence.rate());
    put_u32(&out, 1u | (sequence.pc_keys ? 2u : 0u));  // int16 keys, PC interpolation
    put_u32(&out, 0);          // name offset, patched after the tracks
    put_u32(&out, 0);          // name bytes, patched
    while (out.size() < 48) out.push_back(0);
    // Track order is the AnimSet's bone list; map each track to the mesh
    // skeleton by name. The adult movement/combat sets order the 34 face bones
    // differently from the mesh, so using the track index directly would drive
    // the wrong face bones.
    std::unordered_map<std::string, int> bone_by_name;
    for (size_t b = 0; b < mesh.bones.size(); ++b) bone_by_name.emplace(mesh.bones[b].name, int(b));
    uint32_t written_tracks = 0;
    for (size_t i = 0; i < sequence.tracks.size(); ++i) {
        const AnimTrack& t = sequence.tracks[i];
        int bone_index = -1;
        if (i < set.bone_names.size()) {
            auto it = bone_by_name.find(set.bone_names[i]);
            if (it != bone_by_name.end()) bone_index = it->second;
        }
        if (bone_index < 0) continue;
        // VAN1 stores local rotations. Convert exactly once, after mapping.
        AnimTrack local = t;
        if (sequence.basis(size_t(bone_index)) != AnimBasis::PcRoot)
            for (size_t k = 0; k < local.rot.size(); ++k) {
                const Quat r = local.rot[k];
                local.rot.set(k, Quat{-r.x, -r.y, -r.z, r.w});
            }
        const QuantisedTrack q = quantise_track(local);
        const int16_t bone = int16_t(bone_index);
        put_i16(&out, bone);
        uint16_t flags = 0;
        if (!q.pos.empty()) flags |= 1;
        if (!q.rot.empty()) flags |= 2;
        put_u16(&out, flags);
        put_u32(&out, uint32_t(sequence.num_frames));
        put_u32(&out, uint32_t(t.pos.size()));
        put_u32(&out, uint32_t(t.rot.size()));
        put_f32(&out, q.pos_mins.x);
        put_f32(&out, q.pos_mins.y);
        put_f32(&out, q.pos_mins.z);
        put_f32(&out, q.pos_ranges.x);
        put_f32(&out, q.pos_ranges.y);
        put_f32(&out, q.pos_ranges.z);
        for (int16_t v : q.pos) put_i16(&out, v);
        for (int16_t v : q.rot) put_i16(&out, v);
        ++written_tracks;
    }
    const uint32_t name_offset = uint32_t(out.size());
    put_str(&out, sequence.name);
    out.push_back(0);
    const uint32_t name_bytes = uint32_t(sequence.name.size() + 1);
    patch_u32(&out, 8, written_tracks);
    patch_u32(&out, 28, name_offset);
    patch_u32(&out, 32, name_bytes);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    if (!ok && error) *error = "short write " + path;
    std::printf("vita anim %s: %s, %d frames, %zu bytes\n", path.c_str(), sequence.name.c_str(),
                sequence.num_frames, out.size());
    return ok;
}

}  // namespace amr
