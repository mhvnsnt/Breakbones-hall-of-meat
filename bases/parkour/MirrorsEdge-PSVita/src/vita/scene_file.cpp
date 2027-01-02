#include "core/vfs.h"
#include "vita/scene_file.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cmath>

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
int32_t rdi32(const uint8_t* p) { return int32_t(rd32(p)); }

constexpr size_t kReadBytes = 256 * 1024;

struct FileCloser {
    std::FILE* f = nullptr;
    ~FileCloser() {
        if (f) std::fclose(f);
    }
};

bool read_exact(std::FILE* f, uint64_t offset, void* dst, size_t bytes, const std::string& path,
                std::string* error) {
    if (!bytes) return true;
    if (std::fseek(f, long(offset), SEEK_SET) != 0) {
        if (error) *error = "cannot seek " + path;
        return false;
    }
    auto* p = static_cast<uint8_t*>(dst);
    while (bytes) {
        const size_t n = std::min(bytes, kReadBytes);
        if (std::fread(p, 1, n, f) != n) {
            if (error) *error = "short read " + path;
            return false;
        }
        p += n;
        bytes -= n;
    }
    return true;
}

bool read_table(std::FILE* f, uint64_t offset, size_t bytes, std::vector<uint8_t>* out,
                const std::string& path, std::string* error) {
    out->resize(bytes);
    return read_exact(f, offset, out->data(), bytes, path, error);
}

bool cstring_at(const std::vector<uint8_t>& strings, size_t base, std::string* out) {
    if (base >= strings.size()) return false;
    size_t e = base;
    while (e < strings.size() && strings[e] != 0) ++e;
    if (e == strings.size()) return false;
    out->assign(reinterpret_cast<const char*>(strings.data() + base), e - base);
    return true;
}

}  // namespace

size_t SceneData::triangle_count() const {
    size_t n = 0;
    for (const SceneDraw& d : draws) n += d.index_count / 3;
    return n;
}

size_t SceneData::textured_draws() const {
    size_t n = 0;
    for (const SceneDraw& d : draws) {
        if (d.material_index >= 0 && size_t(d.material_index) < materials.size() &&
            materials[size_t(d.material_index)].texture_index >= 0)
            ++n;
    }
    return n;
}

namespace {
size_t count_with_flag(const SceneData& s, uint32_t flag) {
    size_t n = 0;
    for (const SceneDraw& d : s.draws) {
        if (d.material_index >= 0 && size_t(d.material_index) < s.materials.size() &&
            (s.materials[size_t(d.material_index)].flags & flag))
            ++n;
    }
    return n;
}
}  // namespace

size_t SceneData::two_sided_draws() const { return count_with_flag(*this, kMaterialTwoSided); }
size_t SceneData::masked_draws() const { return count_with_flag(*this, kMaterialMasked); }
size_t SceneData::translucent_draws() const {
    return count_with_flag(*this, kMaterialTranslucent);
}
size_t SceneData::additive_draws() const { return count_with_flag(*this, kMaterialAdditive); }
size_t SceneData::modulate_draws() const { return count_with_flag(*this, kMaterialModulate); }
size_t SceneData::lightmapped_draws() const {
    size_t n = 0;
    for (const SceneDraw& d : draws)
        if (d.lightmap_index >= 0 && size_t(d.lightmap_index) < lightmaps.size()) ++n;
    return n;
}

namespace {
bool load_scene_impl(const std::string& path, SceneData* out_scene,
                     std::vector<SceneBinding>* out_bindings, std::string* error,
                     SceneFallback fallback, bool expect_empty_bindings = false) try {
    std::vector<char> buffer(kReadBytes); // Must outlive fclose.
    FileCloser file{amr::vfs::open_stdio(path.c_str())};
    if (!file.f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::setvbuf(file.f, buffer.data(), _IOFBF, buffer.size());
    if (std::fseek(file.f, 0, SEEK_END) != 0) {
        if (error) *error = "cannot seek " + path;
        return false;
    }
    const long raw_size = std::ftell(file.f);
    if (raw_size <= 0) {
        if (error) *error = "empty file " + path;
        return false;
    }
    const size_t file_size = size_t(raw_size);
    if (file_size < 96) {
        if (error) *error = "not a VSC1 file: " + path;
        return false;
    }
    uint8_t hdr[96] = {};
    if (!read_exact(file.f, 0, hdr, sizeof hdr, path, error)) return false;
    if (std::memcmp(hdr, "VSC1", 4) != 0) {
        if (error) *error = "not a VSC1 file: " + path;
        return false;
    }
    const uint16_t version = rd16(&hdr[4]);
    const uint16_t header_size = rd16(&hdr[6]);
    if ((version != 1 && version != 2 && version != 3) || header_size < 96 ||
        header_size > file_size) {
        if (error) {
            *error = "unsupported VSC1 version " + std::to_string(version) + " header " +
                     std::to_string(header_size);
        }
        return false;
    }
    SceneData scene;
    scene.flags = rd32(&hdr[8]);
    const uint32_t vertex_count = rd32(&hdr[12]);
    const uint32_t index_count = rd32(&hdr[16]);
    const uint32_t draw_count = rd32(&hdr[20]);
    const uint32_t material_count = rd32(&hdr[24]);
    const uint32_t texture_count = rd32(&hdr[28]);
    for (int i = 0; i < 3; ++i) scene.bounds_min[i] = rdf(&hdr[32 + 4 * i]);
    for (int i = 0; i < 3; ++i) scene.bounds_max[i] = rdf(&hdr[44 + 4 * i]);
    const uint32_t off_vertices = rd32(&hdr[56]);
    const uint32_t off_indices = rd32(&hdr[60]);
    const uint32_t off_draws = rd32(&hdr[64]);
    const uint32_t off_materials = rd32(&hdr[68]);
    const uint32_t off_textures = rd32(&hdr[72]);
    const uint32_t off_strings = rd32(&hdr[76]);
    const uint32_t string_bytes = rd32(&hdr[80]);
    const uint32_t lightmap_count = version >= 2 ? rd32(&hdr[84]) : 0;
    const uint32_t off_lightmaps = version >= 2 ? rd32(&hdr[88]) : 0;
    scene.file_bytes = file_size;

    if ((scene.flags & kSceneRunnerActors) &&
        (version != 3 || !(scene.flags & kSceneDistinctMaterials))) {
        if (error) *error = "Runner Vision actors require distinct VSC3 materials";
        return false;
    }
    if (!(scene.flags & kScene16BitLocalIndices)) {
        if (error) *error = "VSC1 without 16-bit local indices";
        return false;
    }
    // Every table must sit inside the file; string offsets are checked against
    // string_bytes, not the whole file, so a malformed table cannot read code.
    const uint64_t need = uint64_t(off_vertices) + uint64_t(vertex_count) * 24;
    if (need > file_size) {
        if (error) *error = "vertex table outside the file";
        return false;
    }
    if (uint64_t(off_indices) + uint64_t(index_count) * 2 > file_size) {
        if (error) *error = "index table outside the file";
        return false;
    }
    if (uint64_t(off_draws) + uint64_t(draw_count) * 32 > file_size) {
        if (error) *error = "draw table outside the file";
        return false;
    }
    if (uint64_t(off_materials) + uint64_t(material_count) * 24 > file_size) {
        if (error) *error = "material table outside the file";
        return false;
    }
    if (uint64_t(off_textures) + uint64_t(texture_count) * 4 > file_size) {
        if (error) *error = "texture table outside the file";
        return false;
    }
    if (version >= 2 && lightmap_count > 0 &&
        (uint64_t(off_lightmaps) + uint64_t(lightmap_count) * 56 > file_size)) {
        if (error) *error = "lightmap table outside the file";
        return false;
    }
    if (uint64_t(off_strings) + uint64_t(string_bytes) > file_size) {
        if (error) *error = "string blob outside the file";
        return false;
    }
    // VSC1 writers may order the tables differently. No nonempty table can
    // alias the header or another table, including the optional v3 bindings.
    struct Span { uint64_t begin, end; };
    Span spans[8];
    size_t used = 0;
    auto distinct = [&](uint32_t start, uint64_t bytes) {
        if (!bytes) return true;
        const auto end = uint64_t(start) + bytes;
        if (start < header_size || end > file_size) return false;
        for (size_t i = 0; i < used; ++i)
            if (start < spans[i].end && spans[i].begin < end) return false;
        spans[used++] = {start, end};
        return true;
    };
    if (!distinct(off_vertices, uint64_t(vertex_count) * 24) ||
        !distinct(off_indices, uint64_t(index_count) * 2) ||
        !distinct(off_draws, uint64_t(draw_count) * 32) ||
        !distinct(off_materials, uint64_t(material_count) * 24) ||
        !distinct(off_textures, uint64_t(texture_count) * 4) ||
        !distinct(off_lightmaps, uint64_t(lightmap_count) * 56) ||
        !distinct(off_strings, string_bytes)) {
        if (error) *error = "overlapping VSC1 tables or header";
        return false;
    }

    std::vector<uint8_t> strings;
    if (expect_empty_bindings && version != 3) {
        if (error) *error = "scene has no explicit binding table";
        return false;
    }
    if (!expect_empty_bindings && !read_table(file.f, off_strings, string_bytes, &strings, path, error))
        return false;

    if (version == 3) {
        const uint32_t off = rd32(&hdr[92]);
        if (uint64_t(off) + 4 > file_size) {
            if (error) *error = "binding header outside file";
            return false;
        }
        uint8_t count_buf[4] = {};
        if (!read_exact(file.f, off, count_buf, 4, path, error)) return false;
        const uint32_t count = rd32(count_buf);
        if (count > 65535 || !distinct(off, 4 + uint64_t(count) * 76)) {
            if (error) *error = "unsupported or truncated bounded binding table";
            return false;
        }
        if (expect_empty_bindings) {
            if (count && error) *error = "empty plan for scene with " + std::to_string(count) + " bindings";
            return count == 0;
        }
        std::vector<uint8_t> table;
        if (!read_table(file.f, uint64_t(off) + 4, size_t(count) * 76, &table, path, error))
            return false;
        scene.bindings.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* p = table.data() + size_t(i) * 76;
            auto& b = scene.bindings[i];
            std::string* texts[] = {&b.actor, &b.component, &b.level};
            for (int k = 0; k < 3; ++k) {
                const uint32_t soff = rd32(p + 4 * k);
                if (soff >= string_bytes || !cstring_at(strings, soff, texts[k]) ||
                    texts[k]->empty()) {
                    if (error) *error = "invalid binding identity";
                    return false;
                }
            }
            for (int k = 0; k < 16; ++k) {
                b.baked_actor[k] = rdf(p + 12 + 4 * k);
                if (!std::isfinite(b.baked_actor[k])) {
                    if (error) *error = "nonfinite binding pose";
                    return false;
                }
            }
            float delta[16];
            if (!scene_binding_delta(b.baked_actor, b.baked_actor, delta)) {
                if (error) *error = "invalid baked actor transform";
                return false;
            }
        }
    }

    if (out_bindings) {
        *out_bindings = std::move(scene.bindings);
        return true;
    }

    scene.vertices = SceneArray<SceneVertex>(SceneAllocator<SceneVertex>(fallback));
    scene.indices = SceneArray<uint16_t>(SceneAllocator<uint16_t>(fallback));
    scene.vertices.resize(vertex_count);
    scene.indices.resize(index_count);
    static_assert(sizeof(SceneVertex) == 24 && offsetof(SceneVertex, u) == 12 &&
                  offsetof(SceneVertex, nx) == 16 && offsetof(SceneVertex, u2) == 20);
    if (!read_exact(file.f, off_vertices, scene.vertices.data(),
                    scene.vertices.size() * sizeof(SceneVertex), path, error) ||
        !read_exact(file.f, off_indices, scene.indices.data(),
                    scene.indices.size() * sizeof(uint16_t), path, error)) return false;
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
    // Convert in place. The normal bytes already have the right order.
    for (auto& v : scene.vertices) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        v.x = rdf(p);
        v.y = rdf(p + 4);
        v.z = rdf(p + 8);
        v.u = rd16(p + 12);
        v.v = rd16(p + 14);
        v.u2 = rd16(p + 20);
        v.v2 = rd16(p + 22);
    }
    for (auto& i : scene.indices) i = rd16(reinterpret_cast<const uint8_t*>(&i));
#endif

    std::vector<uint8_t> table;
    if (!read_table(file.f, off_draws, size_t(draw_count) * 32, &table, path, error)) return false;
    scene.draws.resize(draw_count);
    for (uint32_t i = 0; i < draw_count; ++i) {
        const uint8_t* p = table.data() + size_t(i) * 32;
        SceneDraw& dr = scene.draws[i];
        dr.first_index = rd32(p);
        dr.index_count = rd32(p + 4);
        dr.first_vertex = rd32(p + 8);
        dr.vertex_count = rd32(p + 12);
        dr.material_index = rdi32(p + 16);
        dr.flags = rd32(p + 20);
        dr.lightmap_index = rdi32(p + 24);
        const uint32_t binding = version == 3 ? rd32(p + 28) : 0;
        if (binding > scene.bindings.size()) {
            if (error) *error = "draw binding out of range";
            return false;
        }
        dr.binding_index = int32_t(binding) - 1;
        if (dr.first_index > index_count || dr.index_count > index_count - dr.first_index ||
            dr.first_vertex > vertex_count ||
            dr.vertex_count > vertex_count - dr.first_vertex) {
            if (error) *error = "draw " + std::to_string(i) + " outside the vertex/index tables";
            return false;
        }
        if (dr.index_count % 3 != 0) {
            if (error) *error = "draw " + std::to_string(i) + " index count is not a multiple of 3";
            return false;
        }
        for (uint32_t j = 0; j < dr.index_count; ++j) {
            if (scene.indices[dr.first_index + j] >= dr.vertex_count) {
                if (error) *error = "draw " + std::to_string(i) + " local vertex index out of range";
                return false;
            }
        }
        if (dr.material_index < -1 || dr.material_index >= int32_t(material_count)) {
            if (error) *error = "draw " + std::to_string(i) + " material index out of range";
            return false;
        }
        if (dr.lightmap_index < -1 || dr.lightmap_index >= int32_t(lightmap_count)) {
            if (error) *error = "draw " + std::to_string(i) + " lightmap index out of range";
            return false;
        }
    }

    if (!read_table(file.f, off_materials, size_t(material_count) * 24, &table, path, error))
        return false;
    scene.materials.resize(material_count);
    for (uint32_t i = 0; i < material_count; ++i) {
        const uint8_t* p = table.data() + size_t(i) * 24;
        SceneMaterial& m = scene.materials[i];
        m.texture_index = rdi32(p);
        m.flags = rd32(p + 4);
        const uint32_t name_offset = rd32(p + 8);
        if ((m.flags & kMaterialConstantOpacity) &&
            (version != 3 || !(m.flags & kMaterialTranslucent) ||
             (m.flags & (kMaterialMasked | kMaterialAdditive | kMaterialModulate)))) {
            if (error) *error = "invalid constant opacity material";
            return false;
        }
        if ((m.flags & kMaterialRunnerVision) || m.has_base_tint()) {
            for (int k = 0; k < 3; ++k) {
                const float c = rdf(p + 12 + k * 4);
                if (version < 3 || !std::isfinite(c) || c < 0) {
                    if (error) *error = "invalid scene material color";
                    return false;
                }
                m.loi_color[k] = c;
            }
        }
        if (m.texture_index < -1 || m.texture_index >= int32_t(texture_count)) {
            if (error) *error = "material " + std::to_string(i) + " texture index out of range";
            return false;
        }
        if (name_offset >= string_bytes || !cstring_at(strings, name_offset, &m.name)) {
            if (error) *error = "material " + std::to_string(i) + " name outside the string blob";
            return false;
        }
        if ((scene.flags & kSceneRunnerActors) && (m.flags & kMaterialRunnerVision)) {
            const size_t path = size_t(name_offset) + m.name.size() + 1;
            if (!cstring_at(strings, path, &m.runner_actor) || m.runner_actor.empty()) {
                if (error) *error = "missing Runner Vision actor path";
                return false;
            }
        }
        if (!unpack_surface(m.name,m.surface) ||
            (m.depth_emission() && (m.surface->emission.texture >= int32_t(texture_count) ||
                                    m.surface->emission.addition >= int32_t(texture_count))) ||
            (m.surface && m.surface->water && std::any_of(m.surface->water->image.begin(), m.surface->water->image.end(),
                                                          [&](int i) { return unsigned(i) >= texture_count; }))) {
            if (error) *error = "invalid surface effect";
            return false;
        }
    }

    if (!read_table(file.f, off_lightmaps, size_t(lightmap_count) * 56, &table, path, error))
        return false;
    scene.lightmaps.resize(lightmap_count);
    for (uint32_t i = 0; i < lightmap_count; ++i) {
        const uint8_t* p = table.data() + size_t(i) * 56;
        SceneLightmap& lm = scene.lightmaps[i];
        lm.texture_index = rdi32(p);
        lm.directional_texture_index = rdi32(p + 4);
        for (int k = 0; k < 3; ++k) lm.color_scale[k] = rdf(p + 8 + 4 * k);
        for (int k = 0; k < 3; ++k) lm.directional_scale[k] = rdf(p + 20 + 4 * k);
        lm.uv_scale[0] = rdf(p + 32);
        lm.uv_scale[1] = rdf(p + 36);
        lm.uv_bias[0] = rdf(p + 40);
        lm.uv_bias[1] = rdf(p + 44);
        lm.flags = rd32(p + 48);
        const uint32_t name_offset = rd32(p + 52);
        if (lm.texture_index < -1 || lm.texture_index >= int32_t(texture_count) ||
            lm.directional_texture_index < -1 ||
            lm.directional_texture_index >= int32_t(texture_count)) {
            if (error) *error = "lightmap " + std::to_string(i) + " texture index out of range";
            return false;
        }
        if (name_offset >= string_bytes || !cstring_at(strings, name_offset, &lm.name)) {
            if (error) *error = "lightmap " + std::to_string(i) + " name outside the string blob";
            return false;
        }
    }

    if (!read_table(file.f, off_textures, size_t(texture_count) * 4, &table, path, error))
        return false;
    scene.textures.resize(texture_count);
    for (uint32_t i = 0; i < texture_count; ++i) {
        const uint32_t name_offset = rd32(table.data() + size_t(i) * 4);
        if (name_offset >= string_bytes || !cstring_at(strings, name_offset, &scene.textures[i])) {
            if (error) *error = "texture " + std::to_string(i) + " name outside the string blob";
            return false;
        }
    }

    if (out_scene) *out_scene = std::move(scene);
    return true;
} catch (const std::bad_alloc&) {
    SceneStorage::describe_failure(error);
    return false;
}
}  // namespace

bool load_scene_file(const std::string& path, SceneData* out, std::string* error,
                     SceneFallback fallback) {
    return load_scene_impl(path, out, nullptr, error, fallback);
}

bool load_scene_bindings(const std::string& path, std::vector<SceneBinding>* out,
                         std::string* error) {
    return load_scene_impl(path, nullptr, out, error, SceneFallback::None);
}

bool scene_declares_no_bindings(const std::string& path, std::string* error) {
    return load_scene_impl(path, nullptr, nullptr, error, SceneFallback::None, true);
}

}  // namespace vita
}  // namespace amr
