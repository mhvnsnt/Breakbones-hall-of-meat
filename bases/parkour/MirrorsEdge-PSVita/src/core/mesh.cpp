// Render geometry decoders: UStaticMesh LOD0 and UModel BSP. See mesh.h for
// the serialised layouts and docs/SCENE.md for the inventory and figures.
#include "core/mesh.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "core/linker.h"

namespace amr {
namespace {

inline bool in_range(size_t pos, size_t need, size_t size) {
    return pos <= size && need <= size - pos;
}

inline uint16_t be16(const uint8_t* p) { return uint16_t((uint16_t(p[0]) << 8) | p[1]); }
inline uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline int32_t bei32(const uint8_t* p) { return int32_t(be32(p)); }
inline float bef32(const uint8_t* p) {
    const uint32_t v = be32(p);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
inline Vec3 bevec(const uint8_t* p) { return Vec3{bef32(p), bef32(p + 4), bef32(p + 8)}; }
inline Vec3 normalize3(const Vec3& a) {
    const float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    return l > 1e-9f ? Vec3{a.x / l, a.y / l, a.z / l} : Vec3{0, 0, 1};
}

struct Bulk {
    int32_t elem_size = 0;
    int32_t count = 0;
    size_t data = 0;
    size_t end = 0;
};

bool read_bulk(const uint8_t* d, size_t n, size_t pos, Bulk* b, bool big_endian = true) {
    if (!in_range(pos, 8, n)) return false;
    Reader header(d + pos, 8, big_endian);
    b->elem_size = header.i32();
    b->count = header.i32();
    b->data = pos + 8;
    if (b->elem_size <= 0 || b->count < 0) return false;
    const uint64_t bytes = uint64_t(b->elem_size) * uint64_t(b->count);
    if (b->data > n || bytes > size_t(n - b->data)) return false;
    b->end = b->data + size_t(bytes);
    return true;
}

// Walk tagged properties without requiring the native payload in memory.
bool native_offset(const Package& pkg, const ExportEntry& ex, const uint8_t* d,
                   size_t n, size_t loaded, size_t* tail, bool* needs_more) {
    auto has = [&](size_t at, size_t count) {
        if (!in_range(at, count, n)) return false;
        if (!in_range(at, count, loaded)) { *needs_more = true; return false; }
        return true;
    };
    size_t base = 0;
    if (ex.object_flags & RF_HasStack) {
        // Node, StateNode, ProbeMask, LatentAction, stack count, stack, Offset.
        if (!has(0, 22)) return false;
        const int32_t node = bei32(d);
        const int32_t count = bei32(d + 18);
        base = 22;
        if (count < 0 || count > 4096 || !has(base, size_t(count) * 12)) return false;
        base += size_t(count) * 12;
        if (node != 0) base += 4;
    }
    if (!has(base, 4)) return false;
    base += 4;  // NetIndex
    const size_t offsets[] = {0, 4, 8, 12, 16};
    const size_t tries = ex.outer > 0 ? 5 : 1;
    size_t best_end = 0;
    size_t best_score = 0;
    for (size_t k = 0; k < tries; ++k) {
        size_t start = base + offsets[k];
        if (start > n) continue;
        ReaderTrace trace;
        Reader tr(d, n, true);
        tr.set_loaded(loaded);
        tr.trace(&trace);
        tr.seek(start);
        size_t tags = 0;
        bool ended = false;
        for (int guard = 0; guard < 65536; ++guard) {
            const Name name = pkg.read_name(tr);
            if (!tr.ok()) break;
            if (name.none() && name.number == 0) {
                ended = true;
                break;
            }
            const Name type = pkg.read_name(tr);
            if (!tr.ok()) break;
            const int32_t tsize = tr.i32();
            tr.i32();  // array index
            if (!tr.ok()) break;
            if (type == names().make("StructProperty")) {
                pkg.read_name(tr);
            } else if (type == names().make("BoolProperty")) {
                tr.u8();
            } else if (type == names().make("ByteProperty")) {
                pkg.read_name(tr);
            }
            if (!tr.ok() || tsize < 0) break;
            tr.skip(size_t(tsize));
            if (!tr.ok()) break;
            ++tags;
        }
        *needs_more |= trace.overrun;
        const size_t score = tags + (ended ? 1 : 0);
        if (ended && score > best_score) {
            best_score = score;
            best_end = tr.pos();
        }
    }
    if (!best_score) return false;
    *tail = best_end;
    return true;
}

// Full-image decoders still use the original complete native export.
bool native_tail(const Package& pkg, size_t export_index, std::vector<uint8_t>* owned,
                 size_t* tail, const uint8_t** data, size_t* size) {
    Reader r = pkg.export_reader(export_index);
    if (pkg.released() || !r.ok() || r.loaded() < r.size()) {
        if (!pkg.read_native_export(export_index, *owned)) return false;
        r = Reader(owned->data(), owned->size(), true);
    }
    bool more = false;
    if (!r.ok() || !native_offset(pkg, pkg.exports()[export_index], r.data(), r.size(),
                                 r.loaded(), tail, &more)) return false;
    *data = r.data();
    *size = r.size();
    return true;
}

Object* resolve_ref(Package* pkg, Linker* lk, int32_t index) {
    if (!pkg || !lk) return nullptr;
    return lk->resolve(pkg, index);
}

template<class Read>
bool skip_section_data(int32_t ranges, size_t size, size_t& pos, const Read& read, bool* ps3 = nullptr) {
    if (pos > size || ranges < 0 || uint64_t(ranges) * 8 + 1 > size - pos) return false;
    pos += size_t(ranges) * 8;
    uint8_t flag;
    if (!read(pos, &flag, 1)) return false;
    ++pos;
    if (ps3) *ps3 = flag == 1;
    if (!flag) return true;  // Xenon
    if (flag != 1) return false;

    // CookedPS3 has eight separately counted arrays per section. The two
    // 32-bit arrays and six 16-bit arrays have the same group count. There
    // is no padding between arrays, even when the count is odd.
    int32_t groups = 0;
    for (int i = 0; i < 8; ++i) {
        uint8_t header[4];
        if (!read(pos, header, sizeof header)) return false;
        pos += sizeof header;
        const int32_t count = bei32(header);
        if (i == 0) groups = count;
        const size_t stride = i < 2 ? 4 : 2;
        if (count < 0 || count != groups || size_t(count) > (size - pos) / stride) return false;
        pos += size_t(count) * stride;
    }
    return true;
}

bool read_mesh_lod(const uint8_t* d, size_t n, size_t& pos, Package* pkg, Linker* lk,
                   RenderMesh* out, int32_t* first_material, std::string* error) {
    auto fail = [&](const char* why) {
        if (error) *error = std::string(why) + " at " + std::to_string(pos);
        if (out) out->ok = false;
        return false;
    };
    // LOD0 FByteBulkData: flags, count, size on disk, offset.
    if (!in_range(pos, 16, n)) return fail("truncated LOD bulk");
    const int32_t bulk_size = bei32(d + pos + 8);
    const int32_t bulk_offset = bei32(d + pos + 12);
    pos += 16;
    if (bulk_size > 0 && size_t(bulk_offset) == pos) {
        if (!in_range(pos, size_t(bulk_size), n)) return fail("truncated LOD bulk data");
        pos += size_t(bulk_size);
    }
    if (!in_range(pos, 4, n)) return fail("truncated section count");
    const int32_t section_count = bei32(d + pos);
    pos += 4;
    if (section_count < 0 || section_count > 4096) return fail("bad section count");
    struct RawSection {
        int32_t material = 0;
        int32_t first_index = 0;
        int32_t num_faces = 0;
        int32_t index = 0;
    };
    std::vector<RawSection> raw_sections;
    bool ps3 = false;
    if (out) raw_sections.reserve(size_t(section_count));
    for (int32_t s = 0; s < section_count; ++s) {
        if (!in_range(pos, 36, n)) return fail("truncated section");
        RawSection rs;
        rs.material = bei32(d + pos);
        rs.first_index = bei32(d + pos + 16);
        rs.num_faces = bei32(d + pos + 20);
        rs.index = bei32(d + pos + 32);
        if (s == 0 && first_material) *first_material = rs.material;
        if (out) raw_sections.push_back(rs);
        pos += 36;
        bool platform = false;
        if (!skip_mesh_section_tail(d, n, pos, &platform)) return fail("invalid section tail");
        if (s && platform != ps3) return fail("inconsistent section platforms");
        ps3 = platform;
    }
    // Vertex stream (positions).
    if (!in_range(pos, 8, n)) return fail("truncated vertex stream");
    const int32_t vertex_size = bei32(d + pos);
    const int32_t num_verts = bei32(d + pos + 4);
    pos += 8;
    Bulk positions;
    if (!read_bulk(d, n, pos, &positions)) return fail("truncated position bulk");
    if (positions.elem_size < 12 || positions.count != num_verts) return fail("bad position bulk");
    const size_t position_base = positions.data;
    const size_t position_stride = size_t(positions.elem_size);
    if (num_verts <= 0 || num_verts > 1000000) return fail("bad vertex count");
    (void)vertex_size;
    pos = positions.end;

    // UV stream: NumTexCoords, ItemSize, NumVerts, bUseFullPrecisionUVs, bulk.
    if (!in_range(pos, 16, n)) return fail("truncated UV stream");
    const int32_t num_tex = bei32(d + pos);
    const int32_t item_size = bei32(d + pos + 4);
    const int32_t uv_verts = bei32(d + pos + 8);
    const int32_t full_precision = bei32(d + pos + 12);
    pos += 16;
    if (num_tex < 0 || num_tex > 4 || item_size < 8 || uv_verts != num_verts)
        return fail("bad UV stream header");
    Bulk uv_bulk;
    if (!read_bulk(d, n, pos, &uv_bulk)) return fail("truncated UV bulk");
    if (uv_bulk.elem_size != item_size || uv_bulk.count != num_verts) return fail("bad UV bulk");
    const int32_t uv_bytes = full_precision ? 8 : 4;
    const int32_t uv_count = (item_size - 8) / uv_bytes;
    if (uv_count < 0) return fail("bad UV item size");
    pos = uv_bulk.end;

    // Colour stream: ItemSize, NumVerts, data only when NumVerts != 0.
    if (!in_range(pos, 8, n)) return fail("truncated colour stream");
    const int32_t colour_verts = bei32(d + pos + 4);
    pos += 8;
    if (colour_verts > 0) {
        Bulk colours;
        if (!read_bulk(d, n, pos, &colours)) return fail("truncated colour bulk");
        if (colours.count != num_verts) return fail("bad colour bulk");
        pos = colours.end;
    }
    if (!in_range(pos, 4, n)) return fail("truncated LOD vertex count");
    pos += 4;  // Lod.NumVerts

    // Index buffer: revision, count, big-endian uint16 index data.
    if (!in_range(pos, 8, n)) return fail("truncated index header");
    const int32_t index_revision = bei32(d + pos);
    const int32_t index_count = bei32(d + pos + 4);
    pos += 8;
    if (index_revision < 0 || index_revision > 16) return fail("bad index revision");
    if (index_count < 0 || !in_range(pos, size_t(index_count) * 2, n))
        return fail("truncated index data");

    if (!out) {
        pos += size_t(index_count) * 2;
        return true;
    }

    out->num_tex_coords = uint32_t(std::min(uv_count, 3));
    out->full_precision_uvs = full_precision != 0;
    out->vertices.resize(size_t(num_verts));
    for (int32_t i = 0; i < num_verts; ++i) {
        const uint8_t* vp = d + position_base + size_t(i) * position_stride;
        RenderVertex& v = out->vertices[size_t(i)];
        v.pos = decode_position_f32(vp);
        const uint8_t* up = d + uv_bulk.data + size_t(i) * size_t(item_size);
        if (ps3) {
            const uint8_t tangent[] = {up[3], up[2], up[1], up[0]};
            const uint8_t normal[] = {up[7], up[6], up[5], up[4]};
            v.tangent = decode_packed_normal(tangent);
            v.normal = decode_packed_normal(normal);
        } else {
            v.tangent = decode_packed_normal(up);
            v.normal = decode_packed_normal(up + 4);
        }
        const uint8_t* uv = up + 8;
        auto read_uv = [&](int32_t index, float* u, float* w) {
            if (index >= uv_count) {
                *u = 0.0f;
                *w = 0.0f;
                return;
            }
            if (full_precision)
                decode_uv_float2(uv + size_t(index) * 8, u, w);
            else
                decode_uv_half2(uv + size_t(index) * 4, u, w);
        };
        read_uv(0, &v.u, &v.v);
        read_uv(1, &v.u2, &v.v2);
    }

    std::vector<uint32_t> raw_indices(static_cast<size_t>(index_count), 0);
    for (int32_t i = 0; i < index_count; ++i)
        raw_indices[size_t(i)] = be16(d + pos + size_t(i) * 2);

    // Keep only triangles whose three indices address the vertex stream, like
    // the collision reader; ranges stay contiguous per section.
    out->indices.clear();
    out->sections.clear();
    auto append_range = [&](uint64_t first, uint64_t count, Object* material, int32_t index) {
        if (first >= raw_indices.size()) return;
        const uint64_t end = std::min<uint64_t>(first + count - count % 3, raw_indices.size());
        RenderSection section;
        section.material = material;
        section.first_index = uint32_t(out->indices.size());
        section.source_index = index;
        for (uint64_t i = first; i + 2 < end; i += 3) {
            const uint32_t a = raw_indices[size_t(i)];
            const uint32_t b = raw_indices[size_t(i + 1)];
            const uint32_t c = raw_indices[size_t(i + 2)];
            // PS3 sections pad groups with repeated-index triangles. Keep
            // section offsets in source units until after the range lookup.
            if (ps3 && (a == b || b == c || c == a)) continue;
            if (a >= uint32_t(num_verts) || b >= uint32_t(num_verts) || c >= uint32_t(num_verts))
                continue;
            out->indices.push_back(a);
            out->indices.push_back(b);
            out->indices.push_back(c);
        }
        section.index_count = uint32_t(out->indices.size()) - section.first_index;
        if (section.index_count) out->sections.push_back(section);
    };
    for (const RawSection& rs : raw_sections) {
        if (rs.num_faces <= 0 || rs.first_index < 0) continue;
        append_range(uint64_t(rs.first_index), uint64_t(rs.num_faces) * 3,
                     resolve_ref(pkg, lk, rs.material), rs.index);
    }
    if (out->sections.empty() && !raw_indices.empty()) {
        append_range(0, raw_indices.size(), nullptr, 0);
    }
    out->ok = true;
    return true;
}

bool load_lod0(const uint8_t* d, size_t n, size_t pos, Package* pkg, Linker* lk,
               RenderMesh* out, std::string* error) {
    if (!in_range(pos, 4, n) || bei32(d + pos) < 1) {
        if (error) *error = "missing LOD models at " + std::to_string(pos);
        return false;
    }
    pos += 4;
    return read_mesh_lod(d, n, pos, pkg, lk, out, nullptr, error);
}

bool static_mesh_models(Object* mesh, std::vector<uint8_t>& owned, const uint8_t*& data,
                        size_t& size, size_t& pos) {
    if (!mesh || !mesh->package || mesh->export_index < 0 ||
        !native_tail(*mesh->package, size_t(mesh->export_index), &owned, &pos, &data, &size) ||
        !in_range(pos, 32, size))
        return false;
    pos += 32;  // FBoxSphereBounds and BodySetup
    Bulk nodes, triangles;
    if (!read_bulk(data, size, pos, &nodes) ||
        !read_bulk(data, size, nodes.end, &triangles) ||
        !in_range(triangles.end, 4, size))
        return false;
    pos = triangles.end + 4;  // InternalVersion
    return true;
}

// Use the exact v536 tag sizes and component prelude rather than trying
// console-native offsets until a plausible count is found.
bool me_tail(Object& object, bool component, std::vector<uint8_t>& bytes, Reader& r,
             std::string* error, int32_t* lightmap_channel = nullptr) {
    auto& pkg = *object.package;
    const auto index = size_t(object.export_index);
    if (!pkg.read_native_export(index, bytes, error)) return false;
    r = Reader(bytes.data(), bytes.size(), false);
    if (pkg.summary().has_state_frame(object.flags)) {
        const int32_t node = r.i32();
        r.skip(16);
        const auto count = r.u32();
        if (count > r.remaining() / 12) return false;
        r.skip(count * 12);
        if (node) r.skip(4);
    }
    if (component) r.skip(object.outer && (object.outer->flags & RF_ClassDefaultObject) ? 12 : 4);
    r.skip(4);
    while (r.ok() && r.remaining() >= 8) {
        const Name name = pkg.read_name(r);
        if (r.ok() && name.none() && !name.number) return true;
        const Name type = pkg.read_name(r);
        const auto size = r.u32();
        r.skip(4);
        if (type == names().make("StructProperty")) r.skip(8);
        if (type == names().make("BoolProperty")) r.skip(4);
        if (size > r.remaining()) break;
        // The cooked UStaticMesh tag is present even when the stripped
        // reflected class does not expose the editor's UV channel property.
        if (lightmap_channel && name == names().make("LightMapCoordinateIndex")) {
            if (type != names().make("IntProperty") || size != 4) break;
            *lightmap_channel = r.i32();
            continue;
        }
        r.skip(size);
    }
    if (error) *error = "invalid PC mesh tag list";
    return false;
}

bool me_bulk(Reader& r, uint32_t stride, uint32_t& count, Reader& data) {
    const auto element_size = r.u32();
    count = r.u32();
    if (!r.ok() || !stride || element_size != stride || count > r.remaining() / stride) return false;
    data = Reader(r.here(), count * stride, false);
    r.skip(count * stride);
    return true;
}

// GOG 41238: UStaticMesh::Serialize (00BF0B30) reads a counted array
// (00BF09C0). GarageBoom and SprinklerStation have four render LODs and
// four component lightmap records. Keep the bound at the observed maximum.
constexpr uint32_t kMaxMeLods = 4;

bool me_lod(Reader& r, Package& pkg, Linker* lk, RenderMesh& mesh, std::string* error,
            int32_t serial_offset = -1) {
    auto fail = [&](const char* why) {
        if (error) *error = std::string(why) + " at " + std::to_string(r.pos());
        return false;
    };
    const auto lods = r.u32();
    if (!lods || lods > kMaxMeLods || r.u32() || r.u32() || r.u32())
        return fail("unexpected PC LOD header");
    const auto offset = r.u32();
    if (serial_offset >= 0 && offset != uint64_t(serial_offset) + r.pos()) return fail("raw triangle offset");
    const auto sections = r.u32();
    if (!r.ok() || sections > r.remaining() / 40 || sections > 4096) return fail("PC section count");
    struct Range { uint32_t lo, hi; };
    std::vector<Range> ranges;
    mesh.sections.clear();
    for (uint32_t i = 0; i < sections; ++i) {
        RenderSection s;
        const auto ref = r.i32();
        s.material = resolve_ref(&pkg, lk, ref);
        if (ref && lk && !s.material) return fail("PC material reference");
        r.skip(12);
        s.first_index = r.u32();
        const auto faces = r.u32();
        if (faces > UINT32_MAX / 3) return fail("PC face count");
        s.index_count = 3 * faces;
        ranges.push_back({r.u32(), r.u32()});
        s.source_index = r.i32();
        const auto fragments = r.u32();
        if (!r.ok() || fragments > r.remaining() / 8) return fail("PC section fragments");
        r.skip(fragments * 8);
        mesh.sections.push_back(s);
    }
    me_section_materials(mesh.sections);
    Reader positions, attribs, aux, indices;
    uint32_t count;
    const auto stride = r.u32(), stored = r.u32();
    if (stride != 12 || !me_bulk(r, 12, count, positions) || count != stored)
        return fail("PC position stream");
    const auto channels = r.u32(), width = r.u32(), uv_count = r.u32(), full = r.u32();
    if (!channels || channels > 4 || full > 1 || width != 12 + channels * (full ? 8 : 4) ||
        uv_count != stored || !me_bulk(r, width, count, attribs) || count != stored)
        return fail("PC attribute stream");
    if (r.u32() != 4 || r.u32() != stored || !me_bulk(r, 4, count, aux) || count != stored)
        return fail("PC auxiliary stream");
    const auto vertices = r.u32();
    if (!vertices || vertices > 65536 || stored != 2 * vertices ||
        !me_bulk(r, 2, count, indices) || count % 3) return fail("PC render counts");
    // The cooked LODInfo array (00BEF750) has no editor payload. Its
    // count precedes the four final words at 00BF0BB4..00BF0BE3. Check
    // the independent count even though we only consume render LOD0.
    constexpr size_t trailer = 5 * sizeof(uint32_t);
    if (r.remaining() < trailer ||
        Reader(r.data() + r.size() - trailer, trailer, false).u32() != lods)
        return fail("PC LODInfo count");
    // The position/attribute arrays include a second copy which is never
    // indexed by a render section. Check every range before discarding it.
    uint32_t covered = 0;
    mesh.indices.clear();
    mesh.indices.reserve(count);
    for (size_t i = 0; i < sections; ++i) {
        const auto& s = mesh.sections[i];
        if (s.first_index > count) return fail("PC first index");
        if (!s.index_count) continue;
        if (s.first_index != covered || s.index_count > count - covered || ranges[i].hi >= vertices)
            return fail("PC section bounds");
        for (uint32_t j = 0; j < s.index_count; ++j) {
            const auto index = indices.u16();
            if (index < ranges[i].lo || index > ranges[i].hi) return fail("PC vertex index");
            mesh.indices.push_back(index);
        }
        covered += s.index_count;
    }
    if (covered != count) return fail("PC uncovered triangle");
    mesh.num_tex_coords = channels;
    mesh.full_precision_uvs = full != 0;
    mesh.vertices.assign(vertices, {});
    mesh.vertex_colors.resize(vertices);
    for (uint32_t c = 0; c < 2; ++c) mesh.more_uvs[c].resize(channels > c + 2 ? vertices : 0);
    auto basis = [&] {
        const auto bits = attribs.u32();
        auto unit = [&](int shift) { return float((bits >> shift) & 255) / 127.5f - 1.0f; };
        return Vec3{unit(0), unit(8), unit(16)};
    };
    auto coord = [&] { return full ? attribs.f32() : half_to_float(attribs.u16()); };
    for (uint32_t i = 0; i < vertices; ++i) {
        auto& v = mesh.vertices[i];
        v.pos = {positions.f32(), positions.f32(), positions.f32()};
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z))
            return fail("non-finite PC vertex");
        v.tangent = basis();
        v.normal = basis();
        mesh.vertex_colors[i] = attribs.u32();
        for (uint32_t c = 0; c < channels; ++c) {
            const float u = coord();
            float w = coord();
            // 00BF07B0 -> 00BEEFA0 serializes the half pairs verbatim.
            // PlazaOverpass_03 has a quiet NaN (FE1B) in UV1.V at two
            // indexed vertices, in both copies. Retail expansion (004B6DE0)
            // preserves it. Keep the host UV finite only for a duplicated
            // half NaN outside the lightmap, without disturbing UV1.U.
            if (!full && channels == 2 && c == 1 && mesh.lightmap_channel == 0 &&
                std::isnan(w)) {
                const auto* pair = attribs.here() - 4;
                if ((pair[3] & 0x7e) == 0x7e &&
                    std::memcmp(pair, pair + size_t(vertices) * width, 4) == 0)
                    w = 0.0f;
            }
            if (!std::isfinite(u) || !std::isfinite(w)) return fail("non-finite PC UV");
            if (c == 0) { v.u = u; v.v = w; }
            else if (c == 1) { v.u2 = u; v.v2 = w; }
            else mesh.more_uvs[c - 2][i] = {u, w};
        }
    }
    mesh.ok = positions.ok() && attribs.ok() && indices.ok();
    return mesh.ok;
}

}  // namespace

// The material that the PC draws a section with. FLODInfo (0x00db6602) asks the component with the MaterialIndex of the section,
// and GetMaterial (0x00be5640) uses that number as a place in the list of the sections, takes the MaterialIndex found there,
// and then the first section that has it. The number read twice changes the material when a mesh keeps its sections in
// another order than its numbers. A material that the component sets is asked before, with the number itself.
void me_section_materials(std::vector<RenderSection>& sections) {
    const auto stored = sections;
    for (auto& s : sections) {
        const auto place = uint32_t(s.source_index);
        const auto wanted = place < stored.size() ? stored[place].source_index : s.source_index;
        const auto found = std::find_if(stored.begin(), stored.end(), [&](const auto& x) { return x.source_index == wanted; });
        s.material = found->material;  // the section itself has the number at least
    }
}

bool skip_mesh_section_tail(const uint8_t* data, size_t size, size_t& pos, bool* ps3) {
    if (!in_range(pos, 4, size)) return false;
    const int32_t ranges = bei32(data + pos);
    pos += 4;
    return skip_section_data(ranges, size, pos, [&](size_t at, void* dst, size_t len) {
        if (!in_range(at, len, size)) return false;
        std::memcpy(dst, data + at, len);
        return true;
    }, ps3);
}

// --- public decoders -------------------------------------------------------
float half_to_float(uint16_t h) {
    const uint32_t sign = uint32_t(h & 0x8000) << 16;
    uint32_t exp = (h >> 10) & 0x1F;
    uint32_t mant = h & 0x3FF;
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            // Subnormal: normalise into a float32.
            exp = 127 - 15 + 1;
            while ((mant & 0x400) == 0) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3FF;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp - 15 + 127) << 23) | (mant << 13);
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

uint16_t float_to_half(float f) {
    uint32_t bits;
    std::memcpy(&bits, &f, 4);
    const uint32_t sign = (bits >> 16) & 0x8000;
    int32_t exp = int32_t((bits >> 23) & 0xFF) - 127;
    uint32_t mant = bits & 0x7FFFFF;
    if (exp > 15) return uint16_t(sign | 0x7C00);          // overflow to inf
    if (exp < -14) {
        // Subnormal, or zero when far below the half range.
        if (exp < -24) return uint16_t(sign);
        mant |= 0x800000;
        const int shift = -14 - exp;
        const uint32_t half_mant = mant >> (shift + 13);
        return uint16_t(sign | half_mant);
    }
    return uint16_t(sign | uint32_t(exp + 15) << 10 | (mant >> 13));
}

Vec3 decode_packed_normal(const uint8_t packed[4]) {
    auto component = [](uint8_t b) { return float(b) / 127.5f - 1.0f; };
    // Console layout: x in byte 3, y in byte 2, z in byte 1; byte 0 is spare.
    return Vec3{component(packed[3]), component(packed[2]), component(packed[1])};
}

void encode_packed_normal(const Vec3& n, uint8_t packed[4]) {
    auto byte_for = [](float v) {
        int b = int(std::lround((std::max(-1.0f, std::min(1.0f, v)) + 1.0f) * 127.5f));
        return uint8_t(std::max(0, std::min(255, b)));
    };
    packed[3] = byte_for(n.x);
    packed[2] = byte_for(n.y);
    packed[1] = byte_for(n.z);
    packed[0] = 0xFF;
}

Vec3 decode_position_f32(const uint8_t* p) { return bevec(p); }

void decode_uv_half2(const uint8_t* p, float* u, float* v) {
    *u = half_to_float(be16(p));
    *v = half_to_float(be16(p + 2));
}

void decode_uv_float2(const uint8_t* p, float* u, float* v) {
    *u = bef32(p);
    *v = bef32(p + 4);
}

// --- static mesh objects ---------------------------------------------------
bool read_static_mesh_lod0(const uint8_t* data, size_t size, size_t pos, Package* pkg,
                           Linker* lk, RenderMesh* out, std::string* error) {
    out->ok = false;
    if (pkg && pkg->summary().is_me()) {
        out->lightmap_channel = 0;
        Reader r(data, size, false);
        r.seek(pos);
        return me_lod(r, *pkg, lk, *out, error);
    }
    return load_lod0(data, size, pos, pkg, lk, out, error);
}

bool load_static_mesh(Linker& lk, Object* mesh, RenderMesh* out, std::string* error) {
    out->ok = false;
    out->lightmap_channel = 0;
    std::vector<uint8_t> owned;
    if (mesh && mesh->package && mesh->package->summary().is_me()) {
        Reader r, nodes, triangles;
        if (!me_tail(*mesh, false, owned, r, error, &out->lightmap_channel)) return false;
        out->bounds_origin.x = r.f32();
        out->bounds_origin.y = r.f32();
        out->bounds_origin.z = r.f32();
        r.skip(20);  // the rest of the bounds and BodySetup
        uint32_t count;
        if (!me_bulk(r, 32, count, nodes) || !me_bulk(r, 8, count, triangles) || r.u32() != 16) {
            if (error) *error = "invalid PC kDOP or mesh revision";
            return false;
        }
        out->name = names().str(mesh->name);
        return me_lod(r, *mesh->package, &lk, *out, error,
                      mesh->package->exports()[mesh->export_index].serial_offset);
    }
    for (auto& pairs : out->more_uvs) pairs.clear();
    out->vertex_colors.clear();
    const uint8_t* d = nullptr;
    size_t n = 0;
    size_t pos = 0;
    if (!static_mesh_models(mesh, owned, d, n, pos)) {
        if (error) *error = "cannot read the cooked static mesh header";
        return false;
    }
    out->name = names().str(mesh->name);
    return load_lod0(d, n, pos, mesh->package, &lk, out, error);
}

namespace {
bool skip_me_array(Reader& r, size_t stride) {
    const auto n = r.u32();
    if (!r.ok() || n > r.remaining() / stride) return false;
    r.skip(stride * n);
    return true;
}

// Static mesh LODs and BSP model elements use the same v536 coefficients.
const char* read_me_coefficients(Linker& lk, Package& pkg, Reader& r, MeLightMap& lm) {
    const bool atlas = lm.type == MeLightMap::Type::Atlas;
    for (size_t i = 0; i < 4; ++i) {
        if (atlas) {
            auto* plane = lk.resolve(&pkg, r.i32());
            if (!plane || !plane->cls || plane->cls->name != names().make("LightMapTexture2D"))
                return "PC lightmap plane";
            lm.planes[i] = plane;
        }
        for (float& scale : lm.scales[i]) {
            scale = r.f32();
            if (!std::isfinite(scale)) return "non-finite PC lightmap scale";
        }
    }
    if (atlas) {
        for (float& v : lm.uv_scale) v = r.f32();
        for (float& v : lm.uv_bias) v = r.f32();
        for (int k = 0; k < 2; ++k)
            if (!std::isfinite(lm.uv_scale[k]) || !std::isfinite(lm.uv_bias[k]))
                return "non-finite PC atlas UVs";
    }
    return r.ok() ? nullptr : "truncated PC lightmap coefficients";
}
}  // namespace

bool read_me_lightmaps(Linker& lk, Object* component, std::vector<MeLightMap>* lods,
                       std::string* error) {
    if (!component || !component->package || !component->package->summary().is_me() || !lods)
        return false;
    Reader r;
    std::vector<uint8_t> owned;
    if (!me_tail(*component, true, owned, r, error)) return false;
    auto& pkg = *component->package;
    const auto base = pkg.exports()[component->export_index].serial_offset;
    auto fail = [&](const char* why) {
        if (error) *error = std::string(why) + " at " + std::to_string(r.pos());
        return false;
    };
    const auto count = r.u32();
    if (!r.ok() || count > kMaxMeLods) return fail("PC lightmap LOD count");
    std::vector<MeLightMap> result(count);
    auto samples = [&](auto& out) {
        const auto flags = r.u32(), n = r.u32(), size = r.u32(), offset = r.u32();
        if (!r.ok() || flags || n > 65536 || offset != uint64_t(base) + r.pos() ||
            size != n * sizeof(out[0]) || size > r.remaining()) return false;
        out.resize(n);
        for (auto& sample : out) {
            if constexpr (sizeof(sample) == 4) sample = r.u32();
            else for (auto& coefficient : sample) coefficient = r.u32();
        }
        return true;
    };
    for (auto& lm : result) {
        if (!skip_me_array(r, 4) || !skip_me_array(r, 4)) return fail("PC shadow arrays");
        const auto type = r.u32();
        if (!r.ok() || type > 2) return fail("PC lightmap type");
        lm.type = MeLightMap::Type(type);
        if (!type) continue;
        if (!skip_me_array(r, 16)) return fail("PC light GUIDs");
        if (type == 1 && (r.i32() != component->export_index + 1 || !samples(lm.directional)))
            return fail("PC vertex lightmap");
        if (const char* why = read_me_coefficients(lk, pkg, r, lm)) return fail(why);
        if (type == 1 && (!samples(lm.simple) || lm.simple.size() != lm.directional.size()))
            return fail("PC simple vertex lightmap");
    }
    if (!r.ok() || r.remaining()) return fail("PC lightmap extent");
    *lods = std::move(result);
    return true;
}

bool read_me_decal(Linker& lk, Object* component, std::vector<MeDecalPiece>* pieces, std::string* error) {
    if (!component || !component->package || !component->package->summary().is_me() || !pieces) return false;
    Reader r;
    std::vector<uint8_t> owned;
    if (!me_tail(*component, true, owned, r, error)) return false;
    auto& pkg = *component->package;
    auto fail = [&](const char* why) {
        if (error) *error = std::string(why) + " at " + std::to_string(r.pos());
        return false;
    };
    const auto count = r.u32();
    if (!r.ok() || count > 65536) return fail("decal receiver count");
    const auto base = pkg.exports()[component->export_index].serial_offset;
    std::vector<MeDecalPiece> result(count);
    for (auto& piece : result) {
        piece.receiver = lk.resolve(&pkg, r.i32());
        const auto stride = r.u32(), points = r.u32();
        if (!r.ok() || stride != 52 || points > 65535 || points > r.remaining() / stride) return fail("decal corners");
        for (uint32_t i = 0; i < points; ++i) {
            float v[13];
            for (float& x : v) x = r.f32();
            for (int k : {0, 1, 2, 5, 6}) if (!std::isfinite(v[k])) return fail("decal corner value");
            piece.points.push_back({v[0], v[1], v[2]});
            piece.uvs.push_back({v[5], v[6]});
        }
        const auto width = r.u32(), indices = r.u32();
        if (!r.ok() || (indices && width != 2) || indices % 3 || indices > r.remaining() / 2) return fail("decal indices");
        for (uint32_t i = 0; i < indices; ++i) {
            piece.indices.push_back(r.u16());
            if (piece.indices.back() >= points) return fail("decal index");
        }
        if (r.u32() * 3 != indices) return fail("decal triangle count");
        // Only a lit decal reads its light map. Step over it.
        MeLightMap light;
        const auto type = r.u32();
        if (!r.ok() || type > 2) return fail("decal light map type");
        if (!type) continue;
        light.type = MeLightMap::Type(type);
        if (!skip_me_array(r, 16)) return fail("decal light GUIDs");
        // One light for each corner: three directions, then the simple one after the scales.
        const auto step_over = [&](uint32_t size) {
            const auto flags = r.u32(), n = r.u32(), bytes = r.u32(), offset = r.u32();
            if (!r.ok() || flags || (n && n != points) || bytes != n * size || offset != uint64_t(base) + r.pos() ||
                bytes > r.remaining()) return false;
            for (uint32_t i = 0; i < bytes / 4; ++i) r.u32();
            return true;
        };
        if (type == 1 && (r.i32(), !step_over(12)))  // The owner is not always this component.
            return fail("decal vertex light map");
        if (const char* why = read_me_coefficients(lk, pkg, r, light)) return fail(why);
        if (type == 1 && !step_over(4)) return fail("decal simple vertex light map");
    }
    if (!r.ok() || r.remaining()) return fail("decal extent");
    *pieces = std::move(result);
    return true;
}

void retain_static_mesh_trace_data(Object* mesh) {
    if (!mesh || !mesh->package || mesh->export_index < 0) return;
    auto& pkg = *mesh->package;
    const auto index = size_t(mesh->export_index);
    if (index >= pkg.exports().size() || pkg.trace_mesh_refs_.count(index) || pkg.released()) return;
    if (pkg.summary().is_me()) return;  // big-endian below. The collision cook of a PC level holds these references.

    const auto& ex = pkg.exports()[index];
    if (ex.serial_size <= 0 || ex.serial_offset < 0) return;
    const size_t size = size_t(ex.serial_size);
    const auto offset = uint64_t(ex.serial_offset);
    if (offset > pkg.file_size() || size > pkg.file_size() - offset) return;
    std::vector<uint8_t> owned;
    Reader prefix = pkg.export_reader(index);
    const uint8_t* data = prefix.data();
    size_t loaded = prefix.loaded();
    size_t pos = 0;
    bool needs_more = false;
    bool offset_ok = native_offset(pkg, ex, data, size, loaded, &pos, &needs_more);
    if (needs_more) {
        // The AMB1 prefix can stop before another plausible tag start. Give
        // the same tag-selection algorithm more bytes, without pulling the
        // mesh just to disambiguate its header.
        owned.resize(std::min<size_t>(size, 1024));
        if (!pkg.read_range(offset, owned.data(), owned.size())) return;
        data = owned.data();
        loaded = owned.size();
        needs_more = false;
        offset_ok = native_offset(pkg, ex, data, size, loaded, &pos, &needs_more);
        if (needs_more) {
            if (!pkg.read_native_export(index, owned)) return;
            data = owned.data();
            loaded = owned.size();
            needs_more = false;
            offset_ok = native_offset(pkg, ex, data, size, loaded, &pos, &needs_more);
        }
    }
    if (!offset_ok || needs_more) return;

    auto read = [&](size_t off, void* dst, size_t count) {
        if (!in_range(off, count, size)) return false;
        if (in_range(off, count, loaded)) {
            std::memcpy(dst, data + off, count);
            return true;
        }
        return pkg.read_range(offset + off, dst, count);
    };
    auto bulk = [&](size_t off, Bulk& b) {
        uint8_t h[8];
        if (!read(off, h, sizeof h)) return false;
        b.elem_size = bei32(h);
        b.count = bei32(h + 4);
        b.data = off + sizeof h;
        if (b.elem_size <= 0 || b.count < 0) return false;
        const uint64_t bytes = uint64_t(b.elem_size) * uint64_t(b.count);
        if (bytes > size - b.data) return false;
        b.end = b.data + size_t(bytes);
        return true;
    };

    Package::TraceMeshRefs refs;
    uint8_t header[32];
    if (!read(pos, header, sizeof header)) return;
    refs.body = bei32(header + 28);
    pos += sizeof header;
    Bulk nodes, triangles;
    if (!bulk(pos, nodes) || !bulk(nodes.end, triangles)) return;
    pos = triangles.end;
    if (!read(pos, header, 24) || bei32(header + 4) <= 0) return;
    const int32_t bulk_size = bei32(header + 16);
    const int32_t bulk_offset = bei32(header + 20);
    pos += 24;
    if (bulk_size > 0 && size_t(bulk_offset) == pos) {
        if (!in_range(pos, size_t(bulk_size), size)) return;
        pos += size_t(bulk_size);
    }
    if (!read(pos, header, 4)) return;
    const int32_t count = bei32(header);
    pos += 4;
    if (count < 0 || count > 4096) return;
    uint8_t section[40];
    for (int32_t i = 0; i < count; ++i) {
        if (!read(pos, section, sizeof section)) return;
        refs.sections.push_back(bei32(section));
        const int32_t ranges = bei32(section + 36);
        pos += sizeof section;
        if (!skip_section_data(ranges, size, pos, read)) return;
    }
    Bulk positions;
    if (!in_range(pos, 8, size) || !bulk(pos + 8, positions)) return;
    refs.wide_indices = positions.count > 32768 && triangles.count > 0;
    // Triangle material is only consumed for meshes with more than one
    // section. Never pull KDOP nodes, vertices, render LODs or textures here.
    if (count > 1 && triangles.elem_size >= 8) {
        refs.triangle_sections.reserve(size_t(triangles.count));
        const size_t stride = size_t(triangles.elem_size);
        const size_t block_rows = std::max<size_t>(1, (64 * 1024) / stride);
        std::vector<uint8_t> block;
        for (size_t i = 0; i < size_t(triangles.count);) {
            const size_t rows = std::min(block_rows, size_t(triangles.count) - i);
            const size_t at = triangles.data + i * stride;
            const size_t span = (rows - 1) * stride + 8;
            const uint8_t* bytes;
            if (in_range(at, span, loaded)) bytes = data + at;
            else {
                block.resize(span);
                if (!read(at, block.data(), block.size())) return;
                bytes = block.data();
            }
            for (size_t j = 0; j < rows; ++j) {
                const uint8_t* tri = bytes + j * stride;
                if (be16(tri) >= positions.count || be16(tri + 2) >= positions.count ||
                    be16(tri + 4) >= positions.count)
                    continue;
                refs.triangle_sections.push_back(be16(tri + 6));
            }
            i += rows;
        }
    }
    pkg.trace_mesh_refs_.emplace(index, std::move(refs));
}

Object* static_mesh_trace_body(Linker& lk, Object* mesh) {
    retain_static_mesh_trace_data(mesh);
    if (!mesh || !mesh->package) return nullptr;
    const auto& refs = mesh->package->trace_mesh_refs_;
    const auto it = refs.find(size_t(mesh->export_index));
    return it != refs.end() ? lk.resolve(mesh->package, it->second.body) : nullptr;
}

bool static_mesh_may_use_wide_indices(Object* mesh) {
    if (!mesh || !mesh->package || mesh->export_index < 0) return false;
    auto& pkg = *mesh->package;
    if (pkg.summary().is_me()) return false;
    const size_t index = size_t(mesh->export_index);
    // A wide LOD0 requires at least this many position bytes. Small meshes
    // therefore need no extra reads during source-key construction.
    if (index >= pkg.exports().size() || pkg.exports()[index].serial_size < 32769 * 12) return false;
    retain_static_mesh_trace_data(mesh);
    const auto it = pkg.trace_mesh_refs_.find(index);
    // If metadata is unavailable, never accept a potentially stale key.
    return it == pkg.trace_mesh_refs_.end() || it->second.wide_indices;
}

size_t static_mesh_trace_slots(Object* mesh) {
    retain_static_mesh_trace_data(mesh);
    if (!mesh || !mesh->package) return 0;
    const auto& refs = mesh->package->trace_mesh_refs_;
    const auto it = refs.find(size_t(mesh->export_index));
    return it != refs.end() ? it->second.sections.size() : 0;
}

int32_t static_mesh_trace_section(Object* mesh, int32_t triangle) {
    const auto count = static_mesh_trace_slots(mesh);
    if (count == 1) return 0;
    if (count == 0 || triangle < 0) return -1;
    const auto& sections = mesh->package->trace_mesh_refs_.at(size_t(mesh->export_index)).triangle_sections;
    if (size_t(triangle) >= sections.size() || sections[size_t(triangle)] >= count) return -1;
    return sections[size_t(triangle)];
}

Object* static_mesh_trace_slot(Linker& lk, Object* mesh, size_t slot) {
    if (slot >= static_mesh_trace_slots(mesh)) return nullptr;
    const auto& refs = mesh->package->trace_mesh_refs_.at(size_t(mesh->export_index));
    return lk.resolve(mesh->package, refs.sections[slot]);
}

int32_t read_static_mesh_first_material_ref(const uint8_t* data, size_t size, size_t pos) {
    if (!in_range(pos, 4, size)) return 0;
    const int32_t models = bei32(data + pos);
    pos += 4;
    if (models <= 0) return 0;
    int32_t first_material = 0;
    for (int32_t i = 0; i < models; ++i) {
        Bulk wireframe;
        if (!read_mesh_lod(data, size, pos, nullptr, nullptr, nullptr,
                           i == 0 ? &first_material : nullptr, nullptr) ||
            !read_bulk(data, size, pos, &wireframe))
            return 0;
        // The v690 cook follows each render LOD with its wireframe index array.
        pos = wireframe.end;
    }
    // LODInfo is a separately serialized count. The individual editor rows
    // have no serialized fields in this cook.
    if (!in_range(pos, 4, size) || bei32(data + pos) <= 0) return 0;
    return first_material;
}

bool read_static_mesh_component_lightmap(Linker& lk, Object* component, LightMapBinding* out,
                                         std::string* error) {
    if (out) *out = LightMapBinding{};
    if (!component || !component->package || component->export_index < 0) {
        if (error) *error = "component has no export";
        return false;
    }
    Package& pkg = *component->package;
    std::vector<uint8_t> owned;
    const uint8_t* d = nullptr;
    size_t n = 0;
    size_t pos = 0;
    if (!native_tail(pkg, size_t(component->export_index), &owned, &pos, &d, &n)) {
        if (error) *error = "cannot find the component native tail";
        return false;
    }
    if (!in_range(pos, 4, n)) {
        if (error) *error = "truncated LODData count";
        return false;
    }
    const int32_t lod_count = bei32(d + pos);
    pos += 4;
    if (lod_count < 1 || lod_count > 8) {
        if (error) *error = "bad LODData count";
        return false;
    }
    // LOD0 is the only cooked level. ShadowMaps and ShadowVertexBuffers are
    // arrays of object references; this level has neither.
    if (!in_range(pos, 8, n)) {
        if (error) *error = "truncated LOD info header";
        return false;
    }
    const int32_t shadow_maps = bei32(d + pos);
    const int32_t shadow_vertices = bei32(d + pos + 4);
    pos += 8;
    if (shadow_maps < 0 || shadow_maps > 100000 || shadow_vertices < 0 ||
        shadow_vertices > 1000000)
        return false;
    if (!in_range(pos, size_t(shadow_maps) * 4 + size_t(shadow_vertices) * 4, n)) return false;
    pos += size_t(shadow_maps) * 4 + size_t(shadow_vertices) * 4;
    if (!in_range(pos, 8, n)) return false;
    const int32_t lightmap_type = bei32(d + pos);
    const int32_t guid_count = bei32(d + pos + 4);
    pos += 8;
    // FLightMap::LMT_2D is 2. LMT_1D (1) is not present in this cook.
    if (lightmap_type != 2 || guid_count < 0 || guid_count > 100000) return false;
    if (!in_range(pos, size_t(guid_count) * 16, n)) return false;
    pos += size_t(guid_count) * 16;
    struct SlotRef {
        int32_t ref = 0;
        float scale[3] = {1, 1, 1};
    };
    SlotRef slots[3];
    if (!in_range(pos, sizeof slots, n)) return false;
    for (SlotRef& slot : slots) {
        slot.ref = bei32(d + pos);
        for (int k = 0; k < 3; ++k) slot.scale[k] = bef32(d + pos + 4 + size_t(k) * 4);
        pos += 16;
    }
    if (!in_range(pos, 17, n)) return false;
    float coord[4];
    for (int k = 0; k < 4; ++k) coord[k] = bef32(d + pos + size_t(k) * 4);
    pos += 16;
    pos += 1;  // bHasSkyShadowing / padding
    LightMapBinding bind;
    // The cooked slot order is NormalizedAverageColor, DirectionalMaxComponent,
    // then an empty slot. Classify by name so the order is not assumed.
    for (const SlotRef& slot : slots) {
        Object* texture = resolve_ref(&pkg, &lk, slot.ref);
        if (!texture) continue;
        const std::string name = names().str(texture->name);
        const bool directional = name.find("Directional") != std::string::npos ||
                                 name.find("direction") != std::string::npos;
        const bool color = name.find("Normalized") != std::string::npos ||
                           name.find("normalized") != std::string::npos;
        if (directional && !bind.directional) {
            bind.directional = texture;
            for (int k = 0; k < 3; ++k) bind.directional_scale[k] = slot.scale[k];
        } else if (color && !bind.color) {
            bind.color = texture;
            for (int k = 0; k < 3; ++k) bind.color_scale[k] = slot.scale[k];
        } else if (!bind.color) {
            bind.color = texture;
            for (int k = 0; k < 3; ++k) bind.color_scale[k] = slot.scale[k];
        }
    }
    if (!bind.color && !bind.directional) {
        if (error) *error = "component lightmap has no texture";
        return false;
    }
    if (!bind.color) {
        bind.color = bind.directional;
        for (int k = 0; k < 3; ++k) bind.color_scale[k] = bind.directional_scale[k];
    }
    bind.two_textures = bind.directional && bind.directional != bind.color;
    // FLightMap2D serializes CoordinateScale then CoordinateBias; the vertex
    // factory transforms `uv * scale + bias`. The cooked bias values are the
    // second pair (e.g. 0.329/0.970 for a poster at the atlas edge).
    bind.uv_scale[0] = coord[0];
    bind.uv_scale[1] = coord[1];
    bind.uv_bias[0] = coord[2];
    bind.uv_bias[1] = coord[3];
    bind.valid = true;
    *out = bind;
    return true;
}

// --- BSP -------------------------------------------------------------------
void bsp_surface_uv(const Vec3& point, const Vec3& base, const Vec3& tex_u, const Vec3& tex_v,
                    float scale, float* u, float* v) {
    const float s = scale != 0.0f ? scale : 128.0f;
    *u = ((point.x - base.x) * tex_u.x + (point.y - base.y) * tex_u.y +
          (point.z - base.z) * tex_u.z) /
         s;
    *v = ((point.x - base.x) * tex_v.x + (point.y - base.y) * tex_v.y +
          (point.z - base.z) * tex_v.z) /
         s;
}

namespace {

struct BspRaw {
    std::vector<Vec3> vectors;
    std::vector<Vec3> points;
    std::vector<BspSurfaceData> surfaces;
    const uint8_t* nodes = nullptr;
    int32_t node_count = 0;
    const uint8_t* verts = nullptr;
    int32_t vert_count = 0;
    int32_t vert_stride = 0;
    size_t end = 0;  // of what decode_bsp has read
};

bool decode_bsp(const uint8_t* d, size_t n, size_t pos, Package* pkg, Linker* lk, BspRaw* raw,
                std::string* error) {
    const bool pc = pkg && pkg->summary().is_me();
    if (!in_range(pos, 28, n)) {
        if (error) *error = "truncated BSP bounds";
        return false;
    }
    pos += 28;
    Bulk vectors;
    Bulk points;
    Bulk nodes;
    if (!read_bulk(d, n, pos, &vectors, !pc) || vectors.elem_size != 12) {
        if (error) *error = "bad BSP vectors";
        return false;
    }
    pos = vectors.end;
    if (!read_bulk(d, n, pos, &points, !pc) || points.elem_size != 12) {
        if (error) *error = "bad BSP points";
        return false;
    }
    pos = points.end;
    if (!read_bulk(d, n, pos, &nodes, !pc) || nodes.elem_size != 64) {
        if (error) *error = "bad BSP nodes";
        return false;
    }
    pos = nodes.end;
    if (!in_range(pos, 4, n)) {
        if (error) *error = "truncated BSP polys ref";
        return false;
    }
    pos += 4;  // Polys object ref
    if (!in_range(pos, 4, n)) {
        if (error) *error = "truncated BSP surface count";
        return false;
    }
    const int32_t surface_count = Reader(d + pos, 4, !pc).i32();
    const size_t surface_size = pc ? 56 : 60;
    pos += 4;
    if (surface_count < 0 || surface_count > 100000 ||
        !in_range(pos, size_t(surface_count) * surface_size, n)) {
        if (error) *error = "bad BSP surface array";
        return false;
    }
    raw->surfaces.resize(size_t(surface_count));
    for (int32_t s = 0; s < surface_count; ++s) {
        Reader sp(d + pos + size_t(s) * surface_size, surface_size, !pc);
        BspSurfaceData& su = raw->surfaces[size_t(s)];
        su.reference = sp.i32();
        su.material = resolve_ref(pkg, lk, su.reference);
        su.poly_flags = sp.u32();
        su.base_point = sp.i32();
        su.normal_vector = sp.i32();
        su.tex_u_vector = sp.i32();
        su.tex_v_vector = sp.i32();
        su.brush_poly = sp.i32();
        su.brush_actor = sp.i32();
        su.normal = {sp.f32(), sp.f32(), sp.f32()};
        su.plane_w = sp.f32();
        su.shadow_map_scale = sp.f32();
    }
    pos += size_t(surface_count) * surface_size;
    Bulk verts;
    if (!read_bulk(d, n, pos, &verts, !pc) || verts.elem_size < 8 || (pc && verts.elem_size != 24)) {
        if (error) *error = "bad BSP vertex pool";
        return false;
    }
    auto read_vectors = [&](const Bulk& bulk, std::vector<Vec3>& target) {
        Reader r(d + bulk.data, bulk.end - bulk.data, !pc);
        target.resize(size_t(bulk.count));
        for (auto& v : target) v = {r.f32(), r.f32(), r.f32()};
    };
    read_vectors(vectors, raw->vectors);
    read_vectors(points, raw->points);
    raw->nodes = d + nodes.data;
    raw->node_count = nodes.count;
    raw->verts = d + verts.data;
    raw->vert_count = verts.count;
    raw->vert_stride = verts.elem_size;
    raw->end = verts.end;
    return true;
}

}  // namespace

bool read_bsp_model(const uint8_t* data, size_t size, size_t pos, Package* pkg, Linker* lk,
                    BspMesh* out, std::string* error, BspUse use) {
    out->ok = false;
    BspRaw raw;
    if (!decode_bsp(data, size, pos, pkg, lk, &raw, error)) return false;
    const bool pc = pkg && pkg->summary().is_me();
    auto invalid = [&](const char* why) { if (error) *error = why; return false; };
    out->surfaces = raw.surfaces.size();
    out->nodes = size_t(raw.node_count);
    auto vertex_in_range = [&](int32_t v) {
        return v >= 0 && size_t(v) < raw.points.size();
    };
    auto vector_at = [&](int32_t i, const Vec3& def) -> Vec3 {
        return (i >= 0 && size_t(i) < raw.vectors.size()) ? raw.vectors[size_t(i)] : def;
    };
    for (int32_t ni = 0; ni < raw.node_count; ++ni) {
        const uint8_t* node = raw.nodes + size_t(ni) * 64;
        Reader nr(node + 16, 8, !pc);
        const int32_t i_vert_pool = nr.i32();
        const int32_t i_surf = nr.i32();
        const int num_vertices = node[54];
        if (num_vertices < 3) continue;
        if (i_surf < 0 || size_t(i_surf) >= raw.surfaces.size() || i_vert_pool < 0 ||
            size_t(i_vert_pool) + size_t(num_vertices) > size_t(raw.vert_count)) {
            if (pc) return invalid("PC BSP node outside surface or vertex pool");
            continue;
        }
        const BspSurfaceData& su = raw.surfaces[size_t(i_surf)];
        const Vec3 plane_normal = su.normal;
        // Pressure the texture basis. The six surface indices point at the
        // model's Vectors/Points; a missing index falls back to a basis in the
        // surface plane.
        const Vec3 base = (su.base_point >= 0 && size_t(su.base_point) < raw.points.size())
                              ? raw.points[size_t(su.base_point)]
                              : Vec3{0, 0, 0};
        Vec3 fallback_u{1, 0, 0};
        if (std::fabs(plane_normal.x) > 0.9f) fallback_u = Vec3{0, 1, 0};
        const Vec3 tex_u = vector_at(su.tex_u_vector, fallback_u);
        const Vec3 tex_v = vector_at(su.tex_v_vector,
                                     Vec3{plane_normal.y * fallback_u.z -
                                              plane_normal.z * fallback_u.y,
                                          plane_normal.z * fallback_u.x -
                                              plane_normal.x * fallback_u.z,
                                          plane_normal.x * fallback_u.y -
                                              plane_normal.y * fallback_u.x});
        std::vector<RenderVertex> poly(static_cast<size_t>(num_vertices), RenderVertex{});
        bool valid = true;
        for (int k = 0; k < num_vertices; ++k) {
            const uint8_t* vp = raw.verts + size_t(i_vert_pool + k) * size_t(raw.vert_stride);
            Reader vr(vp, size_t(raw.vert_stride), !pc);
            const int32_t pv = vr.i32();
            if (!vertex_in_range(pv)) {
                if (pc) return invalid("PC BSP point outside position array");
                valid = false;
                break;
            }
            RenderVertex& v = poly[size_t(k)];
            v.pos = raw.points[size_t(pv)];
            v.normal = normalize3(plane_normal);
            bsp_surface_uv(v.pos, base, tex_u, tex_v, 128.0f, &v.u, &v.v);
            // The cooked vertex pool stores the vertex's shadow-map coordinate
            // right after pVertex/iSide. In this engine build lightmass writes
            // the lightmap group coordinate there (the BSP has no separate
            // lightmap UV stream), so it is the surface's lightmap UV before
            // the element's CoordinateScale/Bias. FVert stride is 8 without it.
            v.u2 = 0.0f;
            v.v2 = 0.0f;
            if (raw.vert_stride >= 16) {
                vr.skip(4);
                v.u2 = vr.f32();
                v.v2 = vr.f32();
            }
        }
        if (!valid) continue;
        BspDraw draw;
        draw.material = su.material;
        draw.poly_flags = su.poly_flags;
        draw.node = ni;
        draw.surface = i_surf;
        draw.first_index = uint32_t(out->indices.size());
        for (int k = 1; k + 1 < num_vertices; ++k) {
            RenderVertex a = poly[0];
            RenderVertex b = poly[size_t(k)];
            RenderVertex c = poly[size_t(k + 1)];
            const Vec3 ab{b.pos.x - a.pos.x, b.pos.y - a.pos.y, b.pos.z - a.pos.z};
            const Vec3 ac{c.pos.x - a.pos.x, c.pos.y - a.pos.y, c.pos.z - a.pos.z};
            const Vec3 nrm{ab.y * ac.z - ab.z * ac.y, ab.z * ac.x - ab.x * ac.z,
                           ab.x * ac.y - ab.y * ac.x};
            if (nrm.x * nrm.x + nrm.y * nrm.y + nrm.z * nrm.z < 1e-12f) continue;
            // v536 UModelComponent (01042a56) emits B, B+k, B+k-1. Even
            // within a single node the sign against the plane can vary.
            const bool reverse = (pc && use == BspUse::Render) ||
                nrm.x * plane_normal.x + nrm.y * plane_normal.y + nrm.z * plane_normal.z < 0.0f;
            if (reverse) std::swap(b, c);
            const uint32_t base_index = uint32_t(out->vertices.size());
            out->vertices.push_back(a);
            out->vertices.push_back(b);
            out->vertices.push_back(c);
            out->indices.push_back(base_index);
            out->indices.push_back(base_index + 1);
            out->indices.push_back(base_index + 2);
            out->triangles++;
        }
        draw.index_count = uint32_t(out->indices.size()) - draw.first_index;
        if (draw.index_count) out->draws.push_back(draw);
    }
    out->ok = true;
    return true;
}

void shift_bsp_uv(BspMesh& bsp) {
    for (size_t i = 0; i + 2 < bsp.vertices.size(); i += 3) {
        const auto by = bsp_uv_shift(bsp.vertices[i], 1.0f, 1.0f);
        for (size_t k = i; k < i + 3; ++k) {
            // The light map coordinate addresses a private rectangle of a page: it never wraps.
            bsp.vertices[k].u -= by[0];
            bsp.vertices[k].v -= by[1];
        }
    }
}

bool read_me_bsp_lightmaps(Linker& lk, Object* model, const BspMesh& bsp,
                           std::vector<MeLightMap>* maps, std::string* error, std::vector<Object*>* receivers) {
    if (!maps || !model || !model->package || !model->package->summary().is_me() ||
        model->export_index < 0 || !bsp.ok) return false;
    auto& pkg = *model->package;
    std::vector<MeLightMap> result(bsp.nodes);
    if (receivers) receivers->assign(bsp.nodes, nullptr);
    std::vector<Object*> materials(bsp.nodes);
    std::vector<uint8_t> assigned(bsp.nodes);
    const auto component_class = names().make("ModelComponent");
    for (auto* component : lk.objects()) {
        if (!component || component->package != &pkg || !component->cls ||
            component->cls->name != component_class || component->export_index < 0 ||
            (component->flags & RF_ArchetypeObject)) continue;
        Reader r;
        std::vector<uint8_t> bytes;
        if (!me_tail(*component, true, bytes, r, error)) return false;
        auto fail = [&](const char* why) {
            if (error) *error = component->path() + ": " + why + " at " + std::to_string(r.pos());
            return false;
        };
        const auto ref = r.i32();
        if (!r.ok()) return fail("truncated BSP model reference");
        if (ref != model->export_index + 1) continue;
        r.skip(4); // ZoneIndex
        const auto count = r.u32();
        if (!r.ok() || count > r.remaining() / 24) return fail("BSP element count");
        std::vector<uint16_t> nodes;
        for (uint32_t i = 0; i < count; ++i) {
            MeLightMap light;
            const auto type = r.u32();
            if (type == 2) {
                light.type = MeLightMap::Type::Atlas;
                if (!skip_me_array(r, 16)) return fail("BSP light GUIDs");
                if (const char* why = read_me_coefficients(lk, pkg, r, light)) return fail(why);
            } else if (type) return fail("unsupported BSP lightmap type");
            if (r.i32() != component->export_index + 1) return fail("BSP element owner");
            auto* material = lk.resolve(&pkg, r.i32());
            const auto n = r.u32();
            if (!r.ok() || n > r.remaining() / 2) return fail("BSP node count");
            for (uint32_t j = 0; j < n; ++j) {
                const auto id = r.u16();
                if (id >= bsp.nodes || assigned[id]) return fail("duplicate or invalid BSP node");
                nodes.push_back(id);
                assigned[id] = 1;
                if (receivers) (*receivers)[id] = component;
                materials[id] = material;
                result[id] = light;
            }
            if (!skip_me_array(r, 4) || !skip_me_array(r, 4)) return fail("BSP shadow arrays");
        }
        r.skip(2); // ComponentIndex
        const auto n = r.u32();
        if (!r.ok() || n != nodes.size() || r.remaining() != n * sizeof(uint16_t))
            return fail("BSP component node count");
        std::vector<uint16_t> declared(n);
        for (auto& id : declared) id = r.u16();
        std::sort(nodes.begin(), nodes.end());
        std::sort(declared.begin(), declared.end());
        if (nodes != declared) return fail("BSP element membership");
    }
    for (const auto& draw : bsp.draws) {
        if (draw.node < 0 || size_t(draw.node) >= bsp.nodes || !assigned[draw.node] ||
            materials[draw.node] != draw.material) {
            if (error) *error = "missing or mismatched BSP binding for node " + std::to_string(draw.node);
            return false;
        }
    }
    *maps = std::move(result);
    return true;
}

bool read_model_component_lightmaps(Linker& lk, Object* component,
                                    std::vector<BspNodeLightmap>* out, std::string* error) {
    if (out) out->clear();
    if (!component || !component->package || component->export_index < 0) {
        if (error) *error = "component has no export";
        return false;
    }
    Package& pkg = *component->package;
    std::vector<uint8_t> owned;
    const uint8_t* d = nullptr;
    size_t n = 0;
    size_t pos = 0;
    if (!native_tail(pkg, size_t(component->export_index), &owned, &pos, &d, &n)) {
        if (error) *error = "cannot find the component native tail";
        return false;
    }
    auto resolves_to = [&](int32_t ref, const char* cls) -> Object* {
        Object* o = resolve_ref(&pkg, &lk, ref);
        if (!o || !o->cls) return nullptr;
        const Name want = names().make(cls);
        for (const Class* c = o->cls; c; c = c->super_class())
            if (c->name == want) return o;
        return nullptr;
    };
    auto finite = [](float f) { return f == f && f > -1e6f && f < 1e6f; };
    // The element array has no count of its own in this cook: each element is
    // an inline FLightMap2D followed by its Component/Material refs and the BSP
    // nodes it lights. Locate elements by their exact cooked shape and verify
    // the component reference so a coincidental word pattern cannot match.
    size_t found = 0;
    for (size_t o = pos; o + 8 <= n; ++o) {
        if (bei32(d + o) != 2) continue;  // FLightMap::LMT_2D
        const int32_t guids = bei32(d + o + 4);
        if (guids < 0 || guids > 4096) continue;
        const size_t base = o + 8 + size_t(guids) * 16;
        if (!in_range(base, 64, n)) continue;
        BspNodeLightmap hit;
        bool ok = true;
        for (int slot = 0; slot < 3 && ok; ++slot) {
            const size_t at = base + size_t(slot) * 16;
            const int32_t ref = bei32(d + at);
            Object* texture = nullptr;
            if (ref != 0) {
                texture = resolve_ref(&pkg, &lk, ref);
                if (!texture || !texture->cls) ok = false;
            }
            float scale[3];
            for (int k = 0; k < 3; ++k) {
                scale[k] = bef32(d + at + 4 + size_t(k) * 4);
                if (!finite(scale[k]) || std::fabs(scale[k]) > 1024.0f) ok = false;
            }
            if (!texture) continue;
            const std::string name = names().str(texture->name);
            const bool directional = name.find("Directional") != std::string::npos;
            const bool color = name.find("Normalized") != std::string::npos;
            if (directional && !hit.directional) {
                hit.directional = texture;
                for (int k = 0; k < 3; ++k) hit.directional_scale[k] = scale[k];
            } else if (color && !hit.color) {
                hit.color = texture;
                for (int k = 0; k < 3; ++k) hit.color_scale[k] = scale[k];
            } else if (!hit.color) {
                hit.color = texture;
                for (int k = 0; k < 3; ++k) hit.color_scale[k] = scale[k];
            }
        }
        if (!ok || !hit.color) continue;
        float coord[4];
        for (int k = 0; k < 4; ++k) {
            coord[k] = bef32(d + base + 48 + size_t(k) * 4);
            if (!finite(coord[k])) ok = false;
        }
        if (!ok) continue;
        // CoordinateScale then CoordinateBias; the engine samples the page at
        // `stored_uv * scale + bias`.
        if (!(coord[0] > 0.0f && coord[0] <= 1.0f && coord[1] > 0.0f && coord[1] <= 1.0f))
            continue;
        if (std::fabs(coord[2]) > 1.0f || std::fabs(coord[3]) > 1.0f) continue;
        if (!in_range(base + 64, 12, n)) continue;
        Object* owner = resolves_to(bei32(d + base + 64), "ModelComponent");
        if (!owner) continue;
        const int32_t node_count = bei32(d + base + 72);
        if (node_count <= 0 || node_count > 4096) continue;
        if (!in_range(base + 76, size_t(node_count) * 2, n)) continue;
        hit.uv_scale[0] = coord[0];
        hit.uv_scale[1] = coord[1];
        hit.uv_bias[0] = coord[2];
        hit.uv_bias[1] = coord[3];
        hit.material = resolve_ref(&pkg, &lk, bei32(d + base + 68));
        hit.valid = true;
        for (int32_t k = 0; k < node_count; ++k) {
            BspNodeLightmap one = hit;
            one.node = int32_t(be16(d + base + 76 + size_t(k) * 2));
            out->push_back(one);
        }
        ++found;
        o = base + 76 + size_t(node_count) * 2 - 1;  // continue after the node list
    }
    if (!found) {
        if (error) *error = "component has no cooked lightmap element";
        return false;
    }
    return true;
}

bool load_me_bsp_tree(Linker& lk, Object* model, BspTree* out, std::string* error) {
    const auto fail = [&](const char* why) { if (error) *error = why; return false; };
    *out = {};
    if (!model || !model->package || model->export_index < 0 || !model->package->summary().is_me())
        return fail("not the model of a PC level");
    std::vector<uint8_t> owned;
    Reader at;
    if (!me_tail(*model, false, owned, at, error)) return false;
    const uint8_t* d = owned.data();
    const size_t n = owned.size();
    BspRaw raw;
    if (!decode_bsp(d, n, at.pos(), model->package, &lk, &raw, error)) return false;
    Reader r(d, n, false);
    r.seek(raw.end);
    r.i32();  // shared sides
    const uint32_t zones = r.u32();
    if (!r.ok() || zones > 64 || !in_range(r.pos(), size_t(zones) * 24 + 4, n)) return fail("BSP zones");
    Bulk leaves, visible;
    if (!read_bulk(d, n, r.pos() + size_t(zones) * 24 + 4, &leaves, false) || (leaves.count && leaves.elem_size != 4) ||
        !read_bulk(d, n, leaves.end, &visible, false) || !in_range(visible.end, 8, n)) return fail("BSP leaf hulls");
    r.seek(visible.end);
    const uint32_t outside = r.u32(), linked = r.u32();
    if (outside > 1 || linked > 1) return fail("BSP root");
    out->root_outside = outside != 0;
    for (const auto& surface : raw.surfaces) out->materials.push_back(surface.reference);
    for (int32_t i = 0; i < raw.node_count; ++i) {
        const uint8_t* bytes = raw.nodes + size_t(i) * 64;
        Reader node(bytes, 64, false);
        BspTree::Node one;
        one.normal = {node.f32(), node.f32(), node.f32()};
        one.w = node.f32();
        node.seek(20);
        one.surface = node.i32();
        node.seek(36);
        one.back = node.i32();
        one.front = node.i32();
        one.coplanar = node.i32();
        one.leaf = node.i32();
        one.vertices = bytes[54];
        one.flags = bytes[55];
        out->nodes.push_back(one);
    }
    r.seek(leaves.data);
    for (int32_t i = 0; i < leaves.count; ++i) out->leaf_hulls.push_back(r.i32());
    return r.ok() || fail("BSP tree");
}

bool load_bsp(Linker& lk, Object* model, BspMesh* out, std::string* error, BspUse use) {
    out->ok = false;
    if (!model || !model->package || model->export_index < 0) {
        if (error) *error = "model object has no export";
        return false;
    }
    Package& pkg = *model->package;
    std::vector<uint8_t> owned;
    if (pkg.summary().is_me()) {
        Reader r;
        if (!me_tail(*model, false, owned, r, error)) return false;
        *out = BspMesh{};
        out->name = names().str(model->name);
        return read_bsp_model(owned.data(), owned.size(), r.pos(), &pkg, &lk, out, error, use);
    }
    const uint8_t* d = nullptr;
    size_t n = 0;
    size_t pos = 0;
    if (!native_tail(pkg, size_t(model->export_index), &owned, &pos, &d, &n)) {
        if (error) *error = "cannot find the BSP native tail";
        return false;
    }
    out->name = names().str(model->name);
    return read_bsp_model(d, n, pos, &pkg, &lk, out, error, use);
}

}  // namespace amr
