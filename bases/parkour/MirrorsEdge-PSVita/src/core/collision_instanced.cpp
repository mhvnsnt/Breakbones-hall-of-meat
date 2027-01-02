#include "collision_instanced.h"
#include "cache_hash.h"
#include "collision_solids.h"
#include "level_collision.h"

#include <cstring>
#include <map>
#include <numeric>
#include <type_traits>

namespace amr {
namespace {
using namespace alc3;

uint32_t word(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
void put(std::vector<uint8_t>& b, size_t offset, uint32_t value) {
    for (int i = 0; i < 4; ++i) b[offset + i] = uint8_t(value >> (8 * i));
}
template <class T>
void append(std::vector<uint8_t>& image, const std::vector<T>& records) {
    if (records.empty()) return;
    const auto* start = reinterpret_cast<const uint8_t*>(records.data());
    image.insert(image.end(), start, start + records.size() * sizeof(T));
}
void hash_terrain(CacheHash& hash, const TerrainTile* tiles, size_t count, const uint8_t* data) {
    for (size_t i = 0; i < count; ++i) {
        const auto& tile = tiles[i];
        const auto* samples = data + tile.offset;
        for (uint32_t cell = 0; cell < tile.cells(); ++cell) {
            const uint8_t flags = tile.flags(samples, cell);
            if (flags & kHole) continue;
            Vec3 quad[4];
            tile.corners(samples, cell, quad);
            for (const auto& indices : kTerrainCorners[bool(flags & kFlip)]) {
                const Vec3 tri[] = {quad[indices[0]], quad[indices[1]], quad[indices[2]]};
                hash.update(tri, sizeof tri);
            }
        }
    }
}

Box triangle_box(const Vec3 p[3]) {
    return unite(unite({p[0], p[0]}, {p[1], p[1]}), {p[2], p[2]});
}
bool valid_box(const Box& box) {
    return finite(box.lo) && finite(box.hi) && encloses(box, {box.lo, box.lo});
}
float component(const Vec3& p, int axis) {
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}
float center(const Box& b, int axis) {
    return 0.5f * component(b.lo, axis) + 0.5f * component(b.hi, axis);
}

// Same median tree as the prototype, with leaf bounds refitted from positions.
// Each tree uses indices relative to its own node and primitive arrays.
uint32_t build_packed_node(std::vector<Node>& nodes, const std::vector<Box>& boxes,
                    std::vector<uint32_t>& order, uint32_t first, uint32_t count,
                    uint32_t leaf_size) {
    const uint32_t index = uint32_t(nodes.size());
    nodes.push_back({});
    // Before the box: of -0 and 0 it keeps the first. The file is then the same from each compiler.
    if (count <= leaf_size) std::sort(order.begin() + first, order.begin() + first + count);
    Box bounds = boxes[order[first]];
    for (uint32_t i = first + 1; i < first + count; ++i) bounds = unite(bounds, boxes[order[i]]);
    if (count <= leaf_size) {
        nodes[index] = {bounds, (count << kCountShift) | first};
        return index;
    }
    const float x = bounds.hi.x - bounds.lo.x, y = bounds.hi.y - bounds.lo.y;
    const float z = bounds.hi.z - bounds.lo.z;
    const int axis = z > std::max(x, y) ? 2 : y > x ? 1 : 0;
    const uint32_t left = count / 2;
    std::nth_element(order.begin() + first, order.begin() + first + left, order.begin() + first + count,
        [&](uint32_t a, uint32_t b) {
            const float ac = center(boxes[a], axis), bc = center(boxes[b], axis);
            return ac < bc || (ac == bc && a < b);
        });
    build_packed_node(nodes, boxes, order, first, left, leaf_size);
    const uint32_t right = build_packed_node(nodes, boxes, order, first + left, count - left, leaf_size);
    nodes[index] = {unite(nodes[index + 1].box, nodes[right].box), right};
    return index;
}

struct MeshData {
    std::vector<Vec3> vertices;
    std::vector<alc3::Triangle> triangles;
    std::vector<Node> nodes;
};
Sha256Digest mesh_hash(const Mesh& mesh, const Vec3* vertices, const alc3::Triangle* triangles,
                       const Node* nodes) {
    Sha256 sha;
    sha.update(&mesh.vertices, sizeof mesh.vertices);
    sha.update(vertices, size_t(mesh.vertices) * sizeof(*vertices));
    sha.update(&mesh.triangles, sizeof mesh.triangles);
    sha.update(triangles, size_t(mesh.triangles) * sizeof(*triangles));
    sha.update(&mesh.nodes, sizeof mesh.nodes);
    sha.update(nodes, size_t(mesh.nodes) * sizeof(*nodes));
    return sha.digest();
}
bool make_mesh(const std::vector<LocalTriangle>& local, MeshData& out) {
    std::map<std::array<uint32_t, 3>, uint32_t> pool;
    std::vector<alc3::Triangle> triangles(local.size());
    std::vector<Box> boxes;
    boxes.reserve(local.size());
    for (size_t i = 0; i < local.size(); ++i) {
        const auto& t = local[i];
        auto& dst = triangles[i];
        for (int c = 0; c < 3; ++c) {
            if (!finite(t.p[c])) return false;
            std::array<uint32_t, 3> key;
            std::memcpy(key.data(), &t.p[c], sizeof(Vec3));
            auto inserted = pool.emplace(key, uint32_t(out.vertices.size()));
            if (inserted.second) {
                if (out.vertices.size() == kMeshLimit) return false;
                out.vertices.push_back(t.p[c]);
            }
            dst.vertex[c] = uint16_t(inserted.first->second);
        }
        dst.ordinal = uint16_t(i);
        if (t.section > kMostSection || t.split > kMostSplit) return false;
        dst.source = uint8_t(t.source) & 15;
        dst.section = t.section & kMostSection;
        dst.set_split(t.split);
        boxes.push_back(triangle_box(t.p));
    }
    std::vector<uint32_t> order(local.size());
    std::iota(order.begin(), order.end(), 0u);
    build_packed_node(out.nodes, boxes, order, 0, uint32_t(order.size()), 6);
    out.triangles.reserve(order.size());
    for (uint32_t i : order) out.triangles.push_back(triangles[i]);
    return true;
}

bool regular(const Instance& in) {
    for (float v : in.matrix) if (!std::isfinite(v)) return false;
    if (!finite(in.scale) || in.scale.x == 0 || in.scale.y == 0 || in.scale.z == 0) return false;
    const auto* m = in.matrix;
    const double a = m[0], b = m[3], c = m[6], d = m[1], e = m[4], f = m[7],
                 g = m[2], h = m[5], i = m[8];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    return det != 0.0;
}

template <class Leaf>
bool validate_tree(const Node* nodes, uint32_t count, uint32_t primitives, uint32_t leaf_size,
                   size_t& leaves, Leaf leaf) {
    struct Frame { uint32_t node, end, first, count; const Box* parent; };
    Frame stack[64];
    size_t pending = 0;
    stack[pending++] = {0, count, 0, primitives, nullptr};
    while (pending) {
        const auto f = stack[--pending];
        if (f.node >= f.end) return false;
        const Node& n = nodes[f.node];
        if (!valid_box(n.box) || (f.parent && !encloses(*f.parent, n.box))) return false;
        if (n.count()) {
            if (n.count() > leaf_size || f.node + 1 != f.end || n.index() != f.first ||
                n.count() != f.count || !leaf(n)) return false;
            ++leaves;
        } else {
            const uint32_t left = f.count / 2, right = n.index();
            if (right <= f.node + 1 || right >= f.end || f.count <= leaf_size || pending + 2 > 64)
                return false;
            stack[pending++] = {right, f.end, f.first + left, f.count - left, &n.box};
            stack[pending++] = {f.node + 1, right, f.first, left, &n.box};
        }
    }
    return true;
}

// The cook independently refits world-space bounds from every transformed
// leaf and checks every projected ancestor against that world-space subtree.
bool verify_projection(const Node* nodes, uint32_t index, const std::vector<Box>& world,
                       const Instance& instance, Box& exact) {
    const Node& node = nodes[index];
    if (node.count()) {
        exact = world[node.index()];
        for (uint32_t i = 1; i < node.count(); ++i) exact = unite(exact, world[node.index() + i]);
    } else {
        Box left, right;
        if (!verify_projection(nodes, index + 1, world, instance, left) ||
            !verify_projection(nodes, node.index(), world, instance, right)) return false;
        exact = unite(left, right);
    }
    const Box projected = instance.project(node.box);
    return valid_box(projected) && encloses(projected, exact);
}

class Permutation {
public:
    explicit Permutation(uint32_t count) : bits_((count + 7) / 8), count_(count) {}
    bool insert(uint32_t i) {
        if (i >= count_) return false;
        uint8_t& value = bits_[i >> 3];
        const uint8_t bit = uint8_t(1u << (i & 7));
        if (value & bit) return false;
        value |= bit;
        return true;
    }
private:
    std::vector<uint8_t> bits_;
    uint32_t count_;
};
} // namespace

Vec3 alc3::TerrainTile::vertex(const uint8_t* data, uint32_t column, uint32_t row) const {
    const size_t index = row * (width + 1) + column;
    if (world_positions) {
        Vec3 p;
        std::memcpy(&p, data + index * sizeof p, sizeof p);
        return p;
    }
    const uint8_t* sample = data + index * 2;
    return project(column, row, uint16_t(sample[0] | sample[1] << 8));
}

void alc3::TerrainTile::corners(const uint8_t* data, uint32_t cell, Vec3 out[4]) const {
    const uint32_t column = cell % width, row = cell / width;
    out[0] = vertex(data, column, row);
    out[1] = vertex(data, column + 1, row);
    out[2] = vertex(data, column, row + 1);
    out[3] = vertex(data, column + 1, row + 1);
}

bool CollisionGeometry::has_terrain_section() const {
    return instanced_ && instanced_->tiles;
}

bool CollisionGeometry::prepare_terrain(size_t offset, std::string* error) {
    using namespace alc3;
    auto fail = [&](const char* reason) {
        if (error) *error = std::string("ALC3 terrain: ") + reason;
        return false;
    };
    const auto* b = level_block_.get();
    const auto& view = *instanced_;
    const size_t aligned = (offset + 3) & ~size_t(3);
    if (aligned > level_relocations_ || level_relocations_ - aligned < 4)
        return fail("section length");
    const uint32_t count = word(b + aligned);
    if (count > (level_relocations_ - aligned - 4) / sizeof(TerrainTile)) return fail("tile count");
    const auto* tiles = reinterpret_cast<const TerrainTile*>(b + aligned + 4);
    const auto* data = reinterpret_cast<const uint8_t*>(tiles + count);
    const size_t length = b + level_relocations_ - data;
    size_t cursor = 0;
    uint32_t first = view.mesh_triangles;
    Box combined{};
    bool has_bounds = view.instance_count != 0;
    if (has_bounds) combined = view.tlas[0].box;
    const uint32_t groups = word(b + 24);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& tile = tiles[i];
        if (!tile.width || !tile.height || tile.width > kTileCells || tile.height > kTileCells ||
            tile.world_positions > 1 || tile.offset != cursor || tile.first_id != first ||
            tile.group >= groups || b[level_relocations_ + size_t(tile.group) * 20 + 16] !=
                                   uint8_t(CollisionSource::Terrain))
            return fail("tile descriptor");
        if (tile.data_bytes() > length - cursor || !valid_box(tile.box)) return fail("tile bounds or data size");
        for (float v : tile.matrix) if (!std::isfinite(v)) return fail("transform");
        const auto* samples = data + cursor;
        for (uint32_t y = 0; y <= tile.height; ++y) {
            for (uint32_t x = 0; x <= tile.width; ++x) {
                const Vec3 p = tile.vertex(samples, x, y);
                if (!finite(p) || !encloses(tile.box, {p, p})) return fail("sample outside tile");
            }
        }
        uint32_t visible = 0;
        for (uint32_t j = 0; j < tile.cells(); ++j)
            if (!(tile.flags(samples, j) & kHole)) ++visible;
        if (!visible || first > uint32_t(INT32_MAX) - visible * 2) return fail("visible cell count");
        first += visible * 2;
        cursor = (cursor + tile.data_bytes() + 3) & ~size_t(3);
        if (cursor > length) return fail("tile padding");
        combined = has_bounds ? unite(combined, tile.box) : tile.box;
        has_bounds = true;
    }
    Box global{};
    std::memcpy(&global, b + 32, sizeof global);
    if (cursor != length || !encloses(global, combined) || !encloses(combined, global))
        return fail("section coverage or level bounds");
    instanced_->tiles = tiles;
    instanced_->tile_count = count;
    instanced_->terrain_data = data;
    stats_.terrain_bytes += level_relocations_ - offset;
    stats_.terrain_triangles = first - view.mesh_triangles;
    return true;
}

bool CollisionGeometry::cook_level_instanced(const std::string& path, Linker& lk, const std::string& level,
        const std::vector<uint8_t>& key, const std::vector<std::string>& sources, std::string* error) {
    alc3::Cook cook;
    return build_geometry(lk, {level}, error, true, true, &cook) &&
           cook_terrain(lk, level, cook, error) &&
           save_level_instanced(path, lk, key, sources, error, &cook);
}

bool CollisionGeometry::save_level_instanced(const std::string& path, Linker& lk,
        const std::vector<uint8_t>& key, const std::vector<std::string>& sources, std::string* error,
        const alc3::Cook* cook) const {
    using namespace alc3;
    auto fail = [&](const char* why) { if (error) *error = std::string("ALC3 cook: ") + why; return false; };
    if (key.empty() || key.size() % 8 || level_block_ || order_.size() != triangles_.size() ||
        triangles_.size() > kTriangleLimit) return fail("invalid input or 24-bit rank capacity exceeded");

    std::vector<Mesh> meshes;
    std::vector<Vec3> positions;
    std::vector<alc3::Triangle> triangles;
    std::vector<Node> nodes, tlas;
    std::vector<Instance> instances;
    std::vector<uint8_t> rank;
    rank.reserve(triangles_.size() * 3);
    std::map<Sha256Digest, uint32_t> mesh_ids;
    std::vector<uint32_t> ranks(order_.size());
    for (size_t i = 0; i < order_.size(); ++i) ranks[order_[i]] = uint32_t(i);
    const bool solids = key_wants_solids(key);
    std::vector<MeshHulls> mesh_hulls;
    HullLists hulls;
    bool hulls_fit = true;
    uint32_t baked_with_hulls = 0;
    std::vector<uint32_t> local_ids(cook ? cook->meshes.size() : 0, UINT32_MAX);
    // The list of the BSP, then those of the meshes, each once.
    std::vector<int32_t> material_words;
    std::vector<uint32_t> material_at;
    if (solids) {
        const std::vector<int32_t> none, &bsp = cook ? cook->solids.materials : none;
        material_words = {-1, 0, int32_t(bsp.size())};
        material_words.insert(material_words.end(), bsp.begin(), bsp.end());
        if (cook) for (const auto& list : cook->materials) {
            material_at.push_back(uint32_t(material_words.size()));
            material_words.insert(material_words.end(), list.begin(), list.end());
        }
    }
    const auto materials_of = [&](uint32_t list) { return list < material_at.size() ? material_at[list] : kNoGroup; };
    CacheHash corners_hash;
    for (const auto& t : triangles_) {
        const Vec3 corners[3] = {vertices_[t.v[0]], vertices_[t.v[1]], vertices_[t.v[2]]};
        corners_hash.update(corners, sizeof corners);
    }

    auto store = [&](const std::vector<LocalTriangle>& local, const std::vector<LocalHull>* solid = nullptr) -> uint32_t {
        MeshData data;
        if (local.empty() || local.size() > kMeshLimit || !make_mesh(local, data)) return UINT32_MAX;
        Mesh mesh{{}, uint32_t(positions.size()), uint32_t(data.vertices.size()),
                  uint32_t(triangles.size()), uint32_t(data.triangles.size()),
                  uint32_t(nodes.size()), uint32_t(data.nodes.size())};
        auto hash = mesh_hash(mesh, data.vertices.data(), data.triangles.data(), data.nodes.data());
        std::vector<uint32_t> packed(solid && !solid->empty() ? data.triangles.size() : 0);
        for (size_t i = 0; i < packed.size(); ++i) packed[data.triangles[i].ordinal] = uint32_t(i);
        if (!packed.empty()) {  // equal triangles with other hulls are another mesh
            Sha256 sha;
            sha.update(hash.data(), hash.size());
            for (const auto& hull : *solid) {
                sha.update(&hull.box, sizeof hull.box);
                sha.update(&hull.source, sizeof hull.source);
                for (const auto* list : {&hull.points, &hull.faces, &hull.edges}) {
                    const uint32_t count = uint32_t(list->size());
                    sha.update(&count, sizeof count);
                    sha.update(list->data(), count * sizeof(Vec3));
                }
                sha.update(hull.triangles.data(), hull.triangles.size() * sizeof(uint32_t));
            }
            hash = sha.digest();
        }
        if (meshes.size() >> kSpareShift) return UINT32_MAX;
        const auto result = mesh_ids.emplace(hash, uint32_t(meshes.size()));
        if (result.second) {
            std::copy_n(hash.begin(), sizeof mesh.hash, mesh.hash);
            meshes.push_back(mesh);
            positions.insert(positions.end(), data.vertices.begin(), data.vertices.end());
            triangles.insert(triangles.end(), data.triangles.begin(), data.triangles.end());
            nodes.insert(nodes.end(), data.nodes.begin(), data.nodes.end());
            mesh_hulls.push_back({uint32_t(hulls.hulls.size()), 0});
            if (!packed.empty()) for (LocalHull hull : *solid) {
                for (uint32_t& t : hull.triangles) {
                    if (t >= packed.size()) return UINT32_MAX;
                    t = packed[t];
                }
                if (!hulls.add(hull)) { hulls_fit = false; return UINT32_MAX; }
                mesh_hulls.back().count = uint32_t(hulls.hulls.size()) - mesh_hulls.back().first;
            }
        }
        return result.first->second;
    };
    auto place = [&](Instance in, uint32_t mesh_id, uint32_t first) {
        const Mesh& mesh = meshes[mesh_id];
        in.mesh_flags |= mesh_id;
        in.first_id = first;
        if (!solids) in.materials = first;
        if (rank.size() != size_t(first) * 3) return false;
        std::fill(std::begin(in.groups), std::end(in.groups), kNoGroup);
        std::vector<Box> world(mesh.triangles);
        for (uint32_t i = 0; i < mesh.triangles; ++i) {
            const auto& t = triangles[mesh.triangle + i];
            const uint32_t id = first + t.ordinal;
            const auto& flat = triangles_[id];
            if (t.source == 0 || t.source >= kSources || t.source != groups_[flat.group].source)
                return false;
            auto& group = in.groups[t.source];
            if (group != kNoGroup && group != flat.group) return false;
            group = flat.group;
            Vec3 corners[3];
            for (int c = 0; c < 3; ++c) {
                corners[c] = in.world(positions[mesh.vertex + t.vertex[c]]);
                if (std::memcmp(&corners[c], &vertices_[flat.v[c]], sizeof(Vec3))) return false;
            }
            world[i] = triangle_box(corners);
            const uint32_t r = ranks[id];
            for (int byte = 0; byte < 3; ++byte) rank.push_back(uint8_t(r >> (8 * byte)));
        }
        if (!verify_projection(nodes.data() + mesh.node, 0, world, in, in.box)) return false;
        instances.push_back(in);
        return true;
    };
    auto bake = [&](uint32_t first, uint32_t end, uint32_t materials = kNoGroup) {
        // A large private world run is split to fit the 16-bit vertex/ordinal
        // representation. Preserve original IDs across the resulting instances.
        while (first < end) {
            const uint32_t group = triangles_[first].group;
            std::vector<LocalTriangle> world;
            const uint32_t limit = std::min(end, first + kMeshLimit / 3);
            for (uint32_t i = first; i < limit && triangles_[i].group == group; ++i) {
                const auto& t = triangles_[i];
                world.push_back({{vertices_[t.v[0]], vertices_[t.v[1]], vertices_[t.v[2]]},
                                 CollisionSource(groups_[group].source),
                                 solids && i < sections_.size() ? sections_[i] : uint8_t(0)});
            }
            Instance in{};
            in.mesh_flags = kIdentity;
            in.materials = materials;
            const uint32_t mesh = store(world);
            if (mesh == UINT32_MAX || !place(in, mesh, first)) return false;
            first += uint32_t(world.size());
        }
        return true;
    };

    uint32_t first = 0, baked = 0;
    if (cook) for (const Placement& p : cook->placements) {
        if (p.first_id < first || p.first_id > triangles_.size() || !p.count ||
            p.count > triangles_.size() - p.first_id ||
            (p.local_mesh != UINT32_MAX && p.local_mesh >= local_ids.size()))
            return fail("invalid placement range");
        if (!bake(first, p.first_id)) return fail("world residual");
        first = p.first_id + p.count;
        Instance in{};
        std::copy_n(p.matrix, 12, in.matrix);
        in.scale = p.scale;
        in.materials = materials_of(p.materials);
        in.mesh_flags = p.spare << kSpareShift;
        uint32_t mesh = UINT32_MAX;
        if (p.local_mesh != UINT32_MAX && regular(in)) {
            auto& id = local_ids[p.local_mesh];
            const auto* solid = solids && p.local_mesh < cook->hulls.size() ? &cook->hulls[p.local_mesh] : nullptr;
            if (id == UINT32_MAX) id = store(cook->meshes[p.local_mesh], solid);
            if (!hulls_fit) return fail("a hull with more than 65,535 points, directions or triangles");
            mesh = id;
        }
        // Without a mesh of its own nothing could take a spare placement out of the way.
        if (mesh == UINT32_MAX && p.spare) return fail("a spare placement without its mesh");
        if (mesh == UINT32_MAX) {
            ++baked;
            for (uint32_t i = p.first_id; i < first; ++i) {
                const auto source = CollisionSource(groups_[triangles_[i].group].source);
                if (source != CollisionSource::Convex && source != CollisionSource::Brush) continue;
                ++baked_with_hulls;
                break;
            }
            if (!bake(p.first_id, first, in.materials)) return fail("baked-degenerate placement");
        } else if (meshes[mesh].triangles != p.count || !place(in, mesh, p.first_id)) {
            return fail("placement corners, source, flags or node containment");
        }
    }
    if (!bake(first, uint32_t(triangles_.size()))) return fail("world residual");

    std::vector<uint32_t> order(instances.size());
    std::iota(order.begin(), order.end(), 0u);
    std::vector<Box> boxes;
    for (const Instance& in : instances) boxes.push_back(in.box);
    if (!order.empty()) build_packed_node(tlas, boxes, order, 0, uint32_t(order.size()), 1);

    const TerrainInput* terrain = cook && cook->terrain.present ? &cook->terrain : nullptr;
    auto image = level_image_header("ALC3", solids ? kSolidsVersion : terrain ? kTerrainVersion : 3, key);
    if (terrain && !terrain->tiles.empty()) {
        Box bounds = tlas.empty() ? terrain->tiles.front().box : tlas.front().box;
        for (const auto& tile : terrain->tiles) bounds = unite(bounds, tile.box);
        std::memcpy(image.data() + 32, &bounds, sizeof bounds);
    }
    put(image, 16, uint32_t(positions.size()));
    put(image, 28, uint32_t(nodes.size() + tlas.size()));
    put(image, 136, uint32_t(meshes.size()));
    put(image, 140, uint32_t(triangles.size()));
    put(image, 144, uint32_t(nodes.size()));
    put(image, 148, uint32_t(instances.size()));
    put(image, 152, uint32_t(tlas.size()));
    put(image, 156, baked);
    std::vector<uint8_t> shared;
    if (!solids) {
        append(image, meshes); append(image, positions); append(image, nodes);
        append(image, instances); append(image, tlas); append(image, order);
        append(image, triangles); append(image, rank);
    } else {
        std::vector<uint8_t> small;
        std::vector<uint64_t> sums;
        for (const Mesh& mesh : meshes) {
            auto& to = mesh_bytes(mesh) < kSharedBytes ? small : shared;
            const size_t start = to.size();
            const auto add = [&](const auto* records, uint32_t count) {
                const auto* bytes = reinterpret_cast<const uint8_t*>(records);
                to.insert(to.end(), bytes, bytes + size_t(count) * sizeof *records);
            };
            add(positions.data() + mesh.vertex, mesh.vertices);
            add(nodes.data() + mesh.node, mesh.nodes);
            add(triangles.data() + mesh.triangle, mesh.triangles);
            to.resize(start + mesh_bytes(mesh), 0);
            if (&to != &shared) continue;
            CacheHash sum;
            sum.update(to.data() + start, to.size() - start);
            sums.push_back(sum.digest());
        }
        append(image, std::vector<Front>{{0, uint32_t(sums.size())}});  // write_level_image knows the length
        append(image, meshes); append(image, sums); append(image, instances); append(image, tlas); append(image, order);
        append(image, rank);
        image.resize((image.size() + 3) & ~size_t(3), 0);
        append(image, small);
    }
    if (solids) {
        image.resize((image.size() + 3) & ~size_t(3), 0);
        const SolidsInput none;
        const auto& bsp = cook ? cook->solids : none;
        uint32_t bare = 0;
        for (const auto& hull : hulls.hulls) bare += !hull.triangles;
        SolidCounts counts{0, (bsp.root_outside ? SolidCounts::RootOutside : 0u) | (terrain ? SolidCounts::Terrain : 0u),
                           uint32_t(bsp.nodes.size()), uint32_t(bsp.leaves.size()), uint32_t(bsp.planes.size()),
                           uint32_t(hulls.hulls.size()), uint32_t(hulls.vectors.size()), uint32_t(hulls.triangles.size()),
                           bsp.placements_without_hulls + baked_with_hulls, bare, uint32_t(material_words.size())};
        const size_t at = image.size();
        append(image, std::vector<SolidCounts>{counts});
        append(image, bsp.nodes); append(image, bsp.leaves);
        append(image, mesh_hulls); append(image, hulls.hulls); append(image, hulls.vectors);
        append(image, material_words);
        append(image, bsp.planes); append(image, hulls.triangles);
        image.resize((image.size() + 3) & ~size_t(3), 0);
        put(image, at, uint32_t(image.size() - at));
    }
    if (terrain) {
        image.resize((image.size() + 3) & ~size_t(3), 0);
        const size_t at = image.size();
        image.resize(at + 4);
        put(image, at, uint32_t(terrain->tiles.size()));
        append(image, terrain->tiles);
        append(image, terrain->data);
        hash_terrain(corners_hash, terrain->tiles.data(), terrain->tiles.size(), terrain->data.data());
    }
    const uint64_t hash = corners_hash.digest();
    std::memcpy(image.data() + kCornerHashOffset, &hash, sizeof hash);
    return write_level_image(image, path, lk, sources, error, solids ? &shared : nullptr);
}

bool own_meshes = std::getenv("ME_OWN_MESHES") != nullptr;

std::shared_ptr<const SharedMesh> CollisionMeshList::find(const Mesh& mesh, uint64_t sum, size_t size, size_t& after) {
    std::lock_guard<std::mutex> hold(lock_);
    for (; after < sums_.size(); ++after) {
        if (sums_[after] != sum) continue;
        // One step: either this is an owner before the last one leaves, or there is no mesh any more.
        if (auto owner = known_[after].lock(); owner && owner->named_like(mesh, sum, size)) {
            ++after;
            return owner;
        }
    }
    return {};
}
void CollisionMeshList::add(const std::shared_ptr<const SharedMesh>& mesh) {
    std::lock_guard<std::mutex> hold(lock_);
    for (size_t i = 0; i < known_.size(); ++i) {
        if (!known_[i].expired()) continue;
        known_[i] = mesh;
        sums_[i] = mesh->sum;
        return;
    }
    known_.push_back(mesh);
    sums_.push_back(mesh->sum);
}
size_t CollisionMeshList::alive() const {
    std::lock_guard<std::mutex> hold(lock_);
    return size_t(std::count_if(known_.begin(), known_.end(), [](const auto& mesh) { return !mesh.expired(); }));
}

namespace {
// Reads one mesh. As long as its bytes are those of a resident one, only a small window of the file is in memory.
struct SharedMeshReader {
    const std::function<bool(void*, size_t)>& read;
    CollisionMeshList* known;
    std::vector<uint8_t> window;

    std::shared_ptr<const SharedMesh> take(const Mesh& mesh, uint64_t sum, size_t size, std::unique_ptr<SharedMesh>& fresh) {
        std::shared_ptr<const SharedMesh> like;
        size_t after = 0, done = 0, got = 0;
        if (known && !own_meshes) like = known->find(mesh, sum, size, after);
        if (like) window.resize(64 * 1024);
        while (like && done < size) {
            got = std::min(size - done, window.size());
            if (!read(window.data(), got)) return {};
            if (std::memcmp(window.data(), like->bytes.get() + done, got)) break;
            done += got;
            got = 0;
        }
        if (like && done == size) return like;
        auto own = std::make_unique<SharedMesh>();
        own->mesh = mesh;
        own->sum = sum;
        own->size = size;
        own->bytes.reset(new uint8_t[size]);
        if (done) std::memcpy(own->bytes.get(), like->bytes.get(), done);
        if (got) std::memcpy(own->bytes.get() + done, window.data(), got);
        if (!read(own->bytes.get() + done + got, size - done - got)) return {};
        CacheHash hash;
        hash.update(own->bytes.get(), size);
        if (hash.digest() != sum) return {};
        // Another mesh of this name can still be the one.
        while (like && (like = known->find(mesh, sum, size, after)))
            if (!std::memcmp(like->bytes.get(), own->bytes.get(), size)) return like;
        fresh = std::move(own);
        return {};
    }
};
}

bool CollisionGeometry::prepare_instanced_arrays(std::string* error, const ImageRead& read, size_t shared_bytes,
                                                 CollisionMeshList* known) {
    using namespace alc3;
    auto fail = [&](const char* why) { if (error) *error = std::string("ALC3: ") + why; return false; };
    const uint8_t* b = level_block_.get();
    const uint32_t nv = word(b + 16), nt = word(b + 20), ng = word(b + 24), nn = word(b + 28);
    const uint32_t nm = word(b + 136), ns = word(b + 140), nb = word(b + 144);
    const uint32_t ni = word(b + 148), nl = word(b + 152);
    const bool solids = word(b + 4) == kSolidsVersion;
    if (uint64_t(nb) + nl != nn || nt > kTriangleLimit || ni > nt ||
        (nt && (!nm || !ns || !nb || !ni || !nl)) || (!nt && (nm || ns || nb || ni || nl)))
        return fail("array counts");

    View view;
    size_t at = kHeader + word(b + 12);
    auto view_array = [&](auto& array, uint32_t count) {
        using Record = std::remove_pointer_t<std::decay_t<decltype(array)>>;
        array = reinterpret_cast<const Record*>(b + at);
        at += size_t(count) * sizeof(Record);
    };
    const Vec3* all_vertices = nullptr;
    const Node* all_nodes = nullptr;
    const alc3::Triangle* all_triangles = nullptr;
    const uint8_t* sums = nullptr;
    uint32_t shared_count = 0;
    size_t small = 0;
    if (solids) {
        shared_count = word(b + at + 4);
        at += sizeof(Front);
        // The other sections check their own ends, against each other and against the relocations.
        if (shared_count > nm || at + uint64_t(nm) * sizeof(Mesh) + uint64_t(shared_count) * 8 +
                uint64_t(ni) * (sizeof(Instance) + 4) + uint64_t(nl) * sizeof(Node) + uint64_t(nt) * 3 > level_relocations_)
            return fail("front length");
        view_array(view.meshes, nm);
        sums = b + at;
        at += size_t(shared_count) * 8;
        view_array(view.instances, ni);
        view_array(view.tlas, nl);
        view_array(view.order, ni);
        view.rank = b + at;
        small = (at + size_t(nt) * 3 + 3) & ~size_t(3);
    } else {
        view_array(view.meshes, nm);
        view_array(all_vertices, nv);
        view_array(all_nodes, nb);
        view_array(view.instances, ni);
        view_array(view.tlas, nl);
        view_array(view.order, ni);
        view_array(all_triangles, ns);
        view.rank = b + at;
    }
    mesh_parts_.resize(nm);
    view.parts = mesh_parts_.data();
    shared_meshes_.reserve(shared_count);
    SharedMeshReader reader{read, known, {}};
    view.instance_count = ni;
    view.mesh_triangles = nt;

    uint32_t v = 0, t = 0, n = 0;
    size_t leaves = 0;
    std::vector<uint32_t> sources(nm);
    for (uint32_t j = 0; j < nm; ++j) {
        const auto& mesh = view.meshes[j];
        if (mesh.vertex != v || mesh.triangle != t || mesh.node != n ||
            !mesh.vertices || !mesh.triangles || !mesh.nodes ||
            mesh.vertices > kMeshLimit || mesh.triangles > kMeshLimit ||
            mesh.vertices > nv - v || mesh.triangles > ns - t || mesh.nodes > nb - n)
            return fail("mesh ranges");
        auto& part = mesh_parts_[j];
        SharedMesh* own = nullptr;
        const size_t leaves_before = leaves;
        if (!solids) {
            part.vertices = all_vertices + v;
            part.nodes = all_nodes + n;
            part.triangles = all_triangles + t;
        } else if (const size_t size = mesh_bytes(mesh); size < kSharedBytes) {
            if (size > level_relocations_ - small) return fail("small mesh");
            part = Part(b + small, mesh);
            small += size;
        } else {
            const size_t index = shared_meshes_.size();
            if (index == shared_count || size > shared_bytes) return fail("shared mesh");
            shared_bytes -= size;
            uint64_t sum;
            std::memcpy(&sum, sums + index * 8, 8);
            std::unique_ptr<SharedMesh> fresh;
            auto same = reader.take(mesh, sum, size, fresh);
            if (same) {
                part = Part(same->bytes.get(), mesh);
                sources[j] = same->sources;
                leaves += same->leaves;
                shared_meshes_.push_back(std::move(same));
                v += mesh.vertices;
                t += mesh.triangles;
                n += mesh.nodes;
                continue;
            }
            if (!fresh) return fail("payload hash");
            own = fresh.get();
            part = Part(own->bytes.get(), mesh);
            if (known) fresh->count_in(known->held());
            shared_meshes_.push_back(std::move(fresh));
        }
        const auto* vertices = part.vertices;
        const auto* triangles = part.triangles;
        const auto* nodes = part.nodes;
        for (uint32_t i = 0; i < mesh.vertices; ++i)
            if (!finite(vertices[i])) return fail("mesh position");
        Permutation ordinals(mesh.triangles);
        for (uint32_t i = 0; i < mesh.triangles; ++i) {
            const auto& tri = triangles[i];
            if (tri.source == 0 || tri.source >= kSources ||
                (tri.section && (!solids || tri.source != uint8_t(CollisionSource::StaticMesh))) ||
                !ordinals.insert(tri.ordinal)) return fail("triangle source/ordinal");
            for (uint16_t index : tri.vertex) if (index >= mesh.vertices) return fail("vertex index");
            sources[j] |= 1u << tri.source;
        }
        if (!validate_tree(nodes, mesh.nodes, mesh.triangles, 6, leaves, [&](const Node& leaf) {
            for (uint32_t i = 0; i < leaf.count(); ++i)
                for (uint16_t index : triangles[leaf.index() + i].vertex)
                    if (!encloses(leaf.box, {vertices[index], vertices[index]})) return false;
            return true;
        })) return fail("mesh BVH");
        if (own) {  // checked: other levels may use it from now on
            own->sources = sources[j];
            own->leaves = uint32_t(leaves - leaves_before);
            if (known && !own_meshes) known->add(shared_meshes_.back());
        }
        v += mesh.vertices;
        t += mesh.triangles;
        n += mesh.nodes;
    }
    if (v != nv || t != ns || n != nb || shared_meshes_.size() != shared_count || (solids && shared_bytes))
        return fail("unowned mesh ranges");

    Box global{};
    std::memcpy(&global, b + 32, sizeof global);
    uint32_t first = 0;
    for (uint32_t j = 0; j < ni; ++j) {
        const auto& in = view.instances[j];
        for (float value : in.matrix) if (!std::isfinite(value)) return fail("nonfinite instance matrix");
        if (!finite(in.scale) || !valid_box(in.box) || !encloses(global, in.box) || in.mesh() >= nm || in.first_id != first ||
            (!solids && in.materials != first) || (!in.identity() && !regular(in))) return fail("instance ranges/transform");
        const auto& mesh = view.meshes[in.mesh()];
        const Box projected = in.project(view.parts[in.mesh()].nodes[0].box);
        if (!valid_box(projected) || !encloses(projected, in.box) || mesh.triangles > nt - first)
            return fail("instance bounds/triangle range");
        for (uint32_t s = 0; s < kSources; ++s) {
            const uint32_t group = in.groups[s];
            if (!(sources[in.mesh()] & (1u << s))) {
                if (group != kNoGroup) return fail("unused instance group");
            } else if (group >= ng || b[level_relocations_ + size_t(group) * 20 + 16] != s) {
                return fail("instance group/source");
            }
        }
        first += mesh.triangles;
    }
    if (first != nt) return fail("instance triangle coverage");
    {
        Permutation ranks(nt);
        for (uint32_t i = 0; i < nt; ++i)
            if (!ranks.insert(rank_at(view.rank, i))) return fail("rank permutation");
    }
    if (ni) {
        Permutation order(ni);
        if (!validate_tree(view.tlas, nl, ni, 1, leaves, [&](const Node& leaf) {
            const uint32_t instance = view.order[leaf.index()];
            return order.insert(instance) && encloses(leaf.box, view.instances[instance].box);
        }) || !encloses(global, view.tlas[0].box) ||
            (word(b + 4) == 3 && !encloses(view.tlas[0].box, global)))
            return fail("instance BVH");
    }
    at = solids ? small : at + size_t(nt) * 3;
    bool terrain = word(b + 4) == kTerrainVersion;
    if (solids && !prepare_solids(view, at, level_relocations_, b, nt, &terrain, error)) return false;
    stats_.bvh_leaves = leaves;
    instanced_ = std::make_unique<View>(view);
    return !terrain || prepare_terrain(at, error);
}
bool CollisionGeometry::instanced_corner_hash(uint64_t& stored, uint64_t& computed,
                                               bool& contains_corners, std::string* error) const {
    using namespace alc3;
    if (!instanced_) {
        if (error) *error = "ALC3: no prepared image";
        return false;
    }
    std::memcpy(&stored, level_block_.get() + kCornerHashOffset, sizeof stored);
    CacheHash hash;
    contains_corners = true;
    const auto& view = *instanced_;
    // Instances are in first-ID order. Invert the mesh's BVH permutation
    // using one mesh's worth of scratch, reused for all instances.
    try {
        std::vector<uint16_t> by_ordinal;
        uint32_t previous_mesh = UINT32_MAX;
        for (uint32_t j = 0; j < view.instance_count; ++j) {
            const auto& in = view.instances[j];
            const auto& mesh = view.meshes[in.mesh()];
            const auto* triangles = view.parts[in.mesh()].triangles;
            const auto* vertices = view.parts[in.mesh()].vertices;
            if (in.mesh() != previous_mesh) {
                by_ordinal.resize(mesh.triangles);
                for (uint32_t i = 0; i < mesh.triangles; ++i)
                    by_ordinal[triangles[i].ordinal] = uint16_t(i);
                previous_mesh = in.mesh();
            }
            for (uint16_t index : by_ordinal) {
                Vec3 corners[3];
                for (int c = 0; c < 3; ++c) {
                    corners[c] = in.world(vertices[triangles[index].vertex[c]]);
                    contains_corners &= encloses(in.box, {corners[c], corners[c]});
                }
                hash.update(corners, sizeof corners);
            }
        }
    } catch (const std::bad_alloc&) {
        if (error) *error = "ALC3: corner verification allocation failed";
        return false;
    }
    hash_terrain(hash, view.tiles, view.tile_count, view.terrain_data);
    computed = hash.digest();
    return true;
}
} // namespace amr
