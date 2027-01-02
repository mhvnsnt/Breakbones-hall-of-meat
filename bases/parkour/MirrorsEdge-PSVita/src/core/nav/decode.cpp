#include "core/nav/navigation.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <string_view>

#include "core/package.h"

namespace amr::nav {
namespace {

bool fail(std::string& error, const char* message) {
    error = message;
    return false;
}

bool range(size_t end, size_t start, uint64_t count, size_t stride) {
    return start <= end && count <= (end - start) / stride;
}

bool magic(const Reader& r, size_t offset, std::string_view expected) {
    return range(r.loaded(), offset, expected.size(), 1) &&
           std::memcmp(r.data() + offset, expected.data(), expected.size()) == 0;
}

uint32_t word(Reader& r, size_t offset) {
    r.seek(offset);
    return r.u32();
}

Vec3 point(Reader& r) {
    return {r.f32(), r.f32(), r.f32()};
}

bool coordinate(float a) { return std::isfinite(a) && std::abs(a) <= 1.e7f; }
bool position(Vec3 a) { return coordinate(a.x) && coordinate(a.y) && coordinate(a.z); }
bool segment(Reader& r, size_t start, Segment& s) {
    r.seek(start);
    s = {point(r), point(r)};
    return r.ok() && position(s.a) && position(s.b);
}

// Export tag headers are Xbox big-endian. Data[] payloads are little-endian.
struct Tag {
    std::string name, type, struct_name;
    Reader value;
    int32_t index;
};

template<class Callback>
bool tags(Reader r, const Package& package, Callback callback) {
    while (r.ok()) {
        const Name name = package.read_name(r);
        if (!r.ok()) break;
        if (name.none()) return true;
        const std::string type = names().str(package.read_name(r));
        const int32_t size = r.i32(), index = r.i32();
        std::string extra;
        if (type == "StructProperty" || type == "ByteProperty")
            extra = names().str(package.read_name(r));
        const size_t payload = type == "BoolProperty" ? 1 : size;
        if (!r.ok() || size < 0 || !range(r.loaded(), r.pos(), payload, 1)) break;
        if (!callback(Tag{names().str(name), type, extra, Reader(r.here(), payload), index}))
            return false;
        r.skip(payload);
    }
    return false;
}

Reader property_list(const Package& package, size_t index) {
    Reader r = package.export_reader(index);
    if (package.exports()[index].object_flags & RF_HasStack) {
        const int32_t node = r.i32();
        r.skip(14); // StateNode, ProbeMask and LatentAction.
        const int32_t frames = r.i32();
        if (frames < 0 || !range(r.loaded(), r.pos(), size_t(frames), 12)) r.fail();
        else r.skip(size_t(frames) * 12 + (node != 0 ? 4 : 0));
    }
    r.i32(); // NetIndex
    return r;
}

bool data_tag(const Package& package, size_t index, Reader& data) {
    bool found = false;
    return tags(property_list(package, index), package, [&](Tag t) {
        if (t.name != "Data") return true;
        if (found || t.index != 0 || t.type != "ArrayProperty") return false;
        const uint32_t count = t.value.u32();
        if (!t.value.ok() || count != t.value.remaining()) return false;
        data = Reader(t.value.here(), count, false);
        found = true;
        return true;
    }) && found;
}

struct BuilderRefs { int32_t graph = 0, mesh = 0, udg = 0, tag = 0; };

bool decode_builder(Reader r, const Package& package, BuilderRefs& refs) {
    return tags(r, package, [&](Tag t) {
        int32_t* ref = nullptr;
        if (t.name == "outputLinkedGraph") ref = &refs.graph;
        if (t.name == "outputLinkedAiMesh") ref = &refs.mesh;
        if (t.name == "outputUDG") ref = &refs.udg;
        if (t.name == "DataTag") ref = &refs.tag;
        if (!ref) return true;
        if (t.type != "ObjectProperty" || t.value.size() != 4 || t.index != 0) return false;
        *ref = t.value.i32();
        return true;
    });
}

template<class T>
uint32_t index_of(const std::vector<T>& records, uint32_t id) {
    for (uint32_t i = 0; i < records.size(); ++i)
        if (records[i].export_id == id) return i;
    return kInvalid;
}
} // namespace

bool decode_graph(Reader r, Graph& out, std::string& error) {
    if (r.loaded() < 0x80 || word(r, 0) != 0x12345678 ||
        !magic(r, 4, "Kynapse FPD graph - in place") || word(r, 0x24) != 1)
        return fail(error, "unsupported FPD graph header");
    // The vertex table follows the 0x28 graph header, the edge table its own
    // 0x20-byte array object prefix. Both section offsets are relative to the
    // marker at 0.
    constexpr size_t vertex_base = 0x28, edge_base = 0x20;
    constexpr size_t vertex_stride = 72, edge_stride = 32;
    const size_t v = word(r, 0x50), e = word(r, 0x60);
    const uint32_t nv = word(r, 0x58), ne = word(r, 0x68);
    if (word(r, 0x5c) != nv || word(r, 0x6c) != ne || v < 0x80 - vertex_base || e < v ||
        !range(e, v, nv, vertex_stride) || !range(r.loaded(), edge_base, e, 1) ||
        !range(r.loaded(), edge_base + e, ne, edge_stride))
        return fail(error, "FPD graph section bounds");

    Graph graph;
    graph.nodes.resize(nv);
    graph.offsets.resize(size_t(nv) + 1);
    graph.targets.resize(ne);
    for (uint32_t i = 0; i < nv; ++i) {
        const size_t at = vertex_base + v + size_t(i) * vertex_stride;
        if (word(r, at + 4) != i) return fail(error, "FPD vertex index");
        r.seek(at + 12);
        graph.nodes[i] = point(r);
        if (!position(graph.nodes[i])) return fail(error, "FPD vertex coordinates");
    }
    // Each eight-word row is a reserved pair, the edge ordinal, the source and
    // destination graph and node, then a trailing word. The reserved pair and
    // the trailing word are zero in every serialized W1 graph; the ordinal is
    // the row index.
    for (uint32_t i = 0; i < ne; ++i) {
        const size_t at = edge_base + e + size_t(i) * edge_stride;
        if (word(r, at) || word(r, at + 4) || word(r, at + 8) != i || word(r, at + 28))
            return fail(error, "FPD edge record");
        const uint32_t from = word(r, at + 16), to = word(r, at + 24);
        if (from >= nv || to >= nv) return fail(error, "FPD edge endpoint");
        ++graph.offsets[from + 1];
    }
    std::partial_sum(graph.offsets.begin(), graph.offsets.end(), graph.offsets.begin());
    auto cursor = graph.offsets;
    for (uint32_t i = 0; i < ne; ++i) {
        const size_t at = edge_base + e + size_t(i) * edge_stride;
        const uint32_t from = word(r, at + 16), to = word(r, at + 24);
        graph.targets[cursor[from]++] = to;
    }
    out = std::move(graph);
    return true;
}

bool decode_mesh(Reader r, Mesh& out, std::string& error) {
    // Version and flags are adjacent u16 words; the flag bits are retained raw
    // because retail only clears bit 1 in its own working copy.
    r.seek(0x14);
    const uint16_t version = r.u16(), flags = r.u16();
    if (!magic(r, 0, "KynogonRuntimeMesh") || version != 2 || word(r, 0x44) != 0x50)
        return fail(error, "unsupported runtime AiMesh header");
    Mesh mesh;
    mesh.flags = flags;
    mesh.columns = word(r, 0x38);
    mesh.rows = word(r, 0x3c);
    const uint64_t count = uint64_t(mesh.columns) * mesh.rows;
    if (count == 0 || count >= UINT32_MAX || !range(r.loaded(), 0x50, size_t(count) + 1, 4))
        return fail(error, "AiMesh cell table bounds");

    size_t cell = word(r, 0x50);
    if (cell < 0x50 + 4 * (size_t(count) + 1))
        return fail(error, "AiMesh cell starts inside table");
    mesh.cells.reserve(size_t(count) + 1);
    std::vector<uint32_t> floor_offsets;
    for (size_t c = 0; c < count; ++c) {
        mesh.cells.push_back(uint32_t(mesh.floors.size()));
        const size_t end = word(r, 0x54 + 4 * c);
        if (end > r.loaded() || !range(end, cell, 1, 4))
            return fail(error, "AiMesh cell bounds");
        const uint32_t nf = word(r, cell);
        if (!nf) {
            if (end - cell != 4) return fail(error, "AiMesh empty cell bounds");
            cell = end;
            continue;
        }
        if (!range(end, cell + 4, nf, 12) || !range(end, cell + 4 + size_t(nf) * 12, 1, 4) ||
            word(r, cell + 4 + size_t(nf) * 12) != end)
            return fail(error, "AiMesh floor table bounds");
        size_t floor = word(r, cell + 4);
        if (floor < cell + 8 + size_t(nf) * 12)
            return fail(error, "AiMesh floor starts inside table");
        for (uint32_t i = 0; i < nf; ++i) {
            const size_t next = word(r, cell + 16 + size_t(i) * 12);
            if (next > end || !range(next, floor, 1, 80))
                return fail(error, "AiMesh floor bounds");
            r.seek(cell + 8 + size_t(i) * 12);
            const float a = r.f32(), b = r.f32();
            if (!coordinate(a) || !coordinate(b)) return fail(error, "AiMesh floor altitude");
            Floor decoded{std::min(a, b), std::max(a, b), uint32_t(mesh.obstacles.size()), 0,
                          uint32_t(mesh.portals.size()), 0};
            const size_t length = next - floor;
            const size_t np = word(r, floor + 40), portal = word(r, floor + 44);
            if (np && (portal < 80 || !range(length, portal, np, 32)))
                return fail(error, "AiMesh portal bounds");
            for (size_t j = 0; j < np; ++j) {
                const size_t at = floor + portal + j * 32;
                Portal p;
                if (!segment(r, at, p.segment)) return fail(error, "AiMesh portal coordinates");
                p.floor = r.u32(); // Relocate this file offset after discovering all floors.
                mesh.portals.push_back(p);
            }
            const size_t no = word(r, floor + 64), obstacle = word(r, floor + 68);
            if (no && (obstacle < 80 || !range(length, obstacle, uint64_t(no) + 1, 4)))
                return fail(error, "AiMesh obstacle table bounds");
            for (size_t j = 0; j < no; ++j) {
                const size_t at = word(r, floor + obstacle + j * 4);
                const size_t stop = r.u32();
                Segment s;
                if (at < obstacle + (no + 1) * 4 || stop > length || stop < at ||
                    stop - at != 24 || !segment(r, floor + at, s))
                    return fail(error, "AiMesh obstacle segment");
                mesh.obstacles.push_back(s);
            }
            decoded.obstacle_end = uint32_t(mesh.obstacles.size());
            decoded.portal_end = uint32_t(mesh.portals.size());
            floor_offsets.push_back(uint32_t(floor));
            mesh.floors.push_back(decoded);
            floor = next;
        }
        cell = end;
    }
    if (!range(r.loaded(), cell, 1, 4) || cell + 4 != r.size())
        return fail(error, "AiMesh trailer bounds");
    mesh.cells.push_back(uint32_t(mesh.floors.size()));
    for (Portal& p : mesh.portals) {
        const auto it = std::lower_bound(floor_offsets.begin(), floor_offsets.end(), p.floor);
        if (it == floor_offsets.end() || *it != p.floor)
            return fail(error, "AiMesh portal destination");
        p.floor = uint32_t(it - floor_offsets.begin());
    }
    mesh.floors.shrink_to_fit();
    mesh.obstacles.shrink_to_fit();
    mesh.portals.shrink_to_fit();
    out = std::move(mesh);
    return true;
}

bool decode_udg(Reader r, const Package& package, std::string& error) {
    // All surveyed W1 user-defined graphs serialize only NetIndex and None.
    if (r.remaining() != 8 || !package.read_name(r).none() || !r.ok())
        return fail(error, "non-empty or malformed KynapseUDG");
    return true;
}

bool decode_database(Reader r, const Package& package, Database& out, std::string& error) {
    std::string name;
    const bool ok = tags(r, package, [&](Tag t) {
        if (t.name != "Settings") return true;
        if (t.type != "StructProperty" || t.struct_name != "FpdDatabase" || t.index != 0)
            return false;
        return tags(t.value, package, [&](Tag setting) {
            if (setting.name != "DatabaseName") return true;
            if (setting.type != "StrProperty" || setting.index != 0 || !name.empty()) return false;
            name = setting.value.fstring();
            return setting.value.ok() && setting.value.remaining() == 0;
        });
    });
    if (!ok || name.empty()) return fail(error, "invalid FpdDatabase settings");
    out.name = std::move(name);
    return true;
}

bool export_location(const Package& package, uint32_t id, Vec3& out) {
    if (!id || id > package.exports().size()) return false;
    bool found = false;
    Vec3 result{};
    if (!tags(property_list(package, id - 1), package, [&](Tag t) {
        if (t.name != "Location") return true;
        if (found || t.index != 0 || t.struct_name != "Vector" || t.value.size() != 12)
            return false;
        result = point(t.value);
        found = position(result);
        return found;
    }) || !found) return false;
    out = result;
    return true;
}

bool decode_level(const Package& package, Level& out, std::string& error) {
    Level level;
    std::vector<std::pair<uint32_t, BuilderRefs>> builders;
    error.clear();
    for (size_t i = 0; i < package.exports().size(); ++i) {
        const auto& entry = package.exports()[i];
        if (!entry.class_index || (entry.object_flags & RF_ClassDefaultObject)) continue;
        const std::string cls = package.class_name_of_export(i);
        if (cls.compare(0, 7, "Kynapse") != 0) continue;
        const uint32_t id = uint32_t(i + 1);
        const std::string name = names().str(entry.name);
        if (cls == "KynapseGraph" && name.find("KynapseFPDPathdataGraph-") == 0) {
            Graph graph;
            Reader data;
            if (!data_tag(package, i, data)) error = "missing FPD graph Data";
            else if (decode_graph(data, graph, error)) {
                graph.export_id = id;
                level.graphs.push_back(std::move(graph));
            }
        } else if (cls == "KynapseMesh" && name.find("KynapseFPDPathdataAiMesh-KynapseWorldServiceMapBuilder") == 0) {
            Mesh mesh;
            Reader data;
            if (!data_tag(package, i, data)) error = "missing runtime AiMesh Data";
            else if (decode_mesh(data, mesh, error)) {
                mesh.export_id = id;
                level.meshes.push_back(std::move(mesh));
            }
        } else if (cls == "KynapseUDG") {
            if (decode_udg(property_list(package, i), package, error)) level.empty_udgs.push_back(id);
        } else if (cls == "KynapseFpdDatabase") {
            Database database{id, {}};
            if (decode_database(property_list(package, i), package, database, error))
                level.databases.push_back(std::move(database));
        } else if (cls == "KynapseWorldServiceMapBuilder") {
            BuilderRefs refs;
            if (decode_builder(property_list(package, i), package, refs))
                builders.emplace_back(id, refs);
            else error = "invalid map builder properties";
        }
        if (!error.empty()) {
            error = package.name() + " #" + std::to_string(id) + ": " + error;
            return false;
        }
    }

    for (const auto& entry : builders) {
        const auto& refs = entry.second;
        if (!refs.graph && !refs.mesh) continue;
        const uint32_t graph = index_of(level.graphs, uint32_t(refs.graph));
        const uint32_t mesh = index_of(level.meshes, uint32_t(refs.mesh));
        if (graph == kInvalid || mesh == kInvalid ||
            (refs.udg && !std::binary_search(level.empty_udgs.begin(), level.empty_udgs.end(),
                                             uint32_t(refs.udg))) ||
            (level.graphs[graph].mesh != kInvalid && level.graphs[graph].mesh != mesh)) {
            error = package.name() + " map builder #" + std::to_string(entry.first) +
                    ": unresolved linked graph, mesh or UDG";
            return false;
        }
        level.graphs[graph].mesh = mesh;
        level.layers.push_back({entry.first, graph, mesh, uint32_t(refs.udg), refs.tag});
    }
    level.graphs.shrink_to_fit();
    level.meshes.shrink_to_fit();
    level.layers.shrink_to_fit();
    level.databases.shrink_to_fit();
    level.empty_udgs.shrink_to_fit();
    out = std::move(level);
    return true;
}

size_t Level::resident_bytes() const {
    if (graphs.empty() && meshes.empty() && layers.empty() && databases.empty() && empty_udgs.empty())
        return 0;
    size_t bytes = sizeof(Level) + graphs.capacity() * sizeof(Graph) +
                   meshes.capacity() * sizeof(Mesh) + layers.capacity() * sizeof(Layer) +
                   databases.capacity() * sizeof(Database) + empty_udgs.capacity() * sizeof(uint32_t);
    for (const auto& g : graphs)
        bytes += g.nodes.capacity() * sizeof(Vec3) +
                 (g.offsets.capacity() + g.targets.capacity()) * sizeof(uint32_t);
    for (const auto& m : meshes)
        bytes += m.cells.capacity() * sizeof(uint32_t) + m.floors.capacity() * sizeof(Floor) +
                 m.portals.capacity() * sizeof(Portal) + m.obstacles.capacity() * sizeof(Segment);
    for (const auto& d : databases) {
        // Short strings live inside Database. The observed data tags are long.
        if (d.name.capacity() > sizeof(std::string)) bytes += d.name.capacity() + 1;
    }
    return bytes;
}

} // namespace amr::nav
