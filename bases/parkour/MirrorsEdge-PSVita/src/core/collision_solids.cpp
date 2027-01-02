#include "collision_solids.h"

#include <cstring>

namespace amr::alc3 {

bool key_wants_solids(const std::vector<uint8_t>& key) {
    const size_t length = std::strlen(kSolidsAlgorithm);
    return key.size() >= 4 + length && !std::memcmp(key.data() + 4, kSolidsAlgorithm, length);
}

bool HullLists::add(const LocalHull& local) {
    if (local.flat) return true;
    if (std::max({local.points.size(), local.faces.size(), local.edges.size(), local.triangles.size()}) > UINT16_MAX)
        return false;
    for (const uint32_t t : local.triangles) if (t > UINT16_MAX) return false;
    hulls.push_back({local.box, uint32_t(vectors.size()), uint32_t(triangles.size()), uint16_t(local.points.size()),
                     uint16_t(local.faces.size()), uint16_t(local.edges.size()), uint16_t(local.triangles.size()),
                     uint8_t(local.source), {}});
    for (const auto* list : {&local.points, &local.faces, &local.edges})
        vectors.insert(vectors.end(), list->begin(), list->end());
    triangles.insert(triangles.end(), local.triangles.begin(), local.triangles.end());
    return true;
}

namespace {
bool ordered(const Box& box) { return finite(box.lo) && finite(box.hi) && encloses(box, {box.lo, box.lo}); }
}

bool prepare_solids(View& view, size_t& at, size_t end, const uint8_t* image, uint32_t level_triangles, bool* terrain,
                    std::string* error) {
    const auto fail = [&](const char* why) { if (error) *error = std::string("ALC3 solids: ") + why; return false; };
    at = (at + 3) & ~size_t(3);
    if (at > end || end - at < sizeof(SolidCounts)) return fail("section length");
    const auto& n = *reinterpret_cast<const SolidCounts*>(image + at);
    const uint32_t meshes = uint32_t(reinterpret_cast<const uint32_t*>(image)[136 / 4]);
    if (n.bytes > end - at || n.bytes % 4 || n.flags > 3 || n.nodes > INT16_MAX || n.leaves > INT16_MAX) return fail("counts");
    uint64_t want = sizeof n + uint64_t(n.nodes) * sizeof(BspNode) + uint64_t(n.leaves) * sizeof(BspLeaf) +
                    uint64_t(meshes) * sizeof(MeshHulls) + uint64_t(n.hulls) * sizeof(Hull) +
                    uint64_t(n.vectors) * sizeof(Vec3) + uint64_t(n.material_words) * 4 + (uint64_t(n.planes) + n.triangles) * 2;
    if (((want + 3) & ~uint64_t(3)) != n.bytes) return fail("section length");
    size_t next = at + sizeof n;
    const auto array = [&](auto& pointer, uint32_t count) {
        using Record = std::remove_pointer_t<std::decay_t<decltype(pointer)>>;
        pointer = reinterpret_cast<const Record*>(image + next);
        next += size_t(count) * sizeof(Record);
    };
    array(view.bsp_nodes, n.nodes);
    array(view.bsp_leaves, n.leaves);
    array(view.mesh_hulls, meshes);
    array(view.hulls, n.hulls);
    array(view.hull_vectors, n.vectors);
    array(view.materials, n.material_words);
    array(view.bsp_planes, n.planes);
    array(view.hull_triangles, n.triangles);

    // Every list lies behind the one before it, and what points at one finds its start and all the sections it needs.
    std::vector<uint32_t> lists;
    constexpr uint32_t head = sizeof(MeshMaterials) / 4;
    for (uint32_t i = 0; i < n.material_words;) {
        if (n.material_words - i < head) return fail("material list");
        const auto& list = *reinterpret_cast<const MeshMaterials*>(view.materials + i);
        if (list.mesh < (i ? 0 : -1) || (!i && list.mesh != -1) || (i && list.count > MeshMaterials::kMost) ||
            list.count > n.material_words - i - head) return fail("material list");
        lists.push_back(i);
        i += head + list.count;
    }
    if (lists.empty()) return fail("no list of the BSP");
    const uint32_t bsp_materials = reinterpret_cast<const MeshMaterials*>(view.materials)->count;
    std::vector<uint8_t> most(meshes);
    for (uint32_t m = 0; m < meshes; ++m)
        for (uint32_t i = 0; i < view.meshes[m].triangles; ++i)
            most[m] = std::max(most[m], view.parts[m].triangles[i].section);
    for (uint32_t i = 0; i < view.instance_count; ++i) {
        const auto& in = view.instances[i];
        if (in.materials == kNoGroup) {
            if (most[in.mesh()]) return fail("section without a material list");
        } else if (!in.materials || !std::binary_search(lists.begin(), lists.end(), in.materials) ||
                   (most[in.mesh()] && most[in.mesh()] >= reinterpret_cast<const MeshMaterials*>(view.materials + in.materials)->count)) {
            return fail("materials of a placement");
        }
    }

    for (uint32_t i = 0; i < n.nodes; ++i) {
        const auto& node = view.bsp_nodes[i];
        const uint32_t first = node.triangles & 0xffffff, count = node.triangles >> 24;
        if (!finite(node.plane.normal) || !std::isfinite(node.plane.w) || first > level_triangles ||
            count > level_triangles - first || node.material >= bsp_materials || node.leaf < -1 || node.leaf >= int32_t(n.leaves)) return fail("BSP node");
        for (const int16_t to : {node.child[0], node.child[1], node.coplanar})
            if (to != -1 && (to <= 0 || to >= int32_t(n.nodes))) return fail("BSP tree");
    }
    // One way from the root to each node: the walks end. A package can hold spare nodes that no walk reaches, and these
    // point at nodes in use (Cranes_Off_Art, Cranes_Off_Outside).
    std::vector<bool> reached(n.nodes);
    std::vector<int16_t> open;
    if (n.nodes) open.push_back(0);
    while (!open.empty()) {
        const auto& node = view.bsp_nodes[open.back()];
        open.pop_back();
        for (const int16_t to : {node.child[0], node.child[1], node.coplanar}) {
            if (to == -1) continue;
            if (reached[size_t(to)]) return fail("BSP tree");
            reached[size_t(to)] = true;
            open.push_back(to);
        }
    }
    uint32_t planes = 0;
    for (uint32_t i = 0; i < n.leaves; ++i) {
        const auto& leaf = view.bsp_leaves[i];
        if (!ordered(leaf.box) || leaf.first != planes || !leaf.count || leaf.count > n.planes - planes) return fail("leaf hull");
        planes += leaf.count;
    }
    for (uint32_t i = 0; i < n.planes; ++i)
        if (uint32_t(view.bsp_planes[i] & ~kTurned) >= n.nodes) return fail("plane of a leaf hull");
    uint32_t hulls = 0, vectors = 0, triangles = 0;
    for (uint32_t m = 0; m < meshes; ++m) {
        const auto& set = view.mesh_hulls[m];
        if (set.first != hulls || set.count > n.hulls - hulls) return fail("hulls of a mesh");
        for (; hulls < set.first + set.count; ++hulls) {
            const auto& hull = view.hulls[hulls];
            const uint32_t count = uint32_t(hull.points) + hull.faces + hull.edges;
            const bool box = hull.source == uint8_t(CollisionSource::Box) && hull.points == 4 && hull.faces == 1 && !hull.edges;
            if (!ordered(hull.box) || !hull.points || hull.vectors != vectors || count > n.vectors - vectors ||
                hull.triangle != triangles || hull.triangles > n.triangles - triangles ||
                (!box && hull.source != uint8_t(CollisionSource::Convex) && hull.source != uint8_t(CollisionSource::Brush)))
                return fail("hull");
            for (uint32_t i = 0; i < hull.triangles; ++i) {
                const uint32_t t = view.hull_triangles[triangles + i];
                if (t >= view.meshes[m].triangles || view.parts[m].triangles[t].source != hull.source)
                    return fail("triangle of a hull");
            }
            vectors += count;
            triangles += hull.triangles;
        }
    }
    for (uint32_t i = 0; i < n.vectors; ++i) if (!finite(view.hull_vectors[i])) return fail("hull vector");
    if (planes != n.planes || hulls != n.hulls || vectors != n.vectors || triangles != n.triangles)
        return fail("arrays that nothing owns");
    *terrain = (n.flags & SolidCounts::Terrain) != 0;
    at += n.bytes;
    if (!*terrain && at != end) return fail("section length");
    view.solids = &n;
    if (n.leaves) {
        view.bsp_box = view.bsp_leaves[0].box;
        for (uint32_t i = 1; i < n.leaves; ++i) view.bsp_box = unite(view.bsp_box, view.bsp_leaves[i].box);
    }
    const uint32_t groups = reinterpret_cast<const uint32_t*>(image)[24 / 4];
    for (uint32_t i = 0; i < groups && view.bsp_group == kNoGroup; ++i)
        if (image[end + size_t(i) * 20 + 16] == uint8_t(CollisionSource::Bsp)) view.bsp_group = i;
    return true;
}

namespace {

constexpr uint32_t kLeafPlanes = 64;  // 0x00f09cf3: the PC looks at no more

BspHullView leaf_hull(const View& view, const BspLeaf& at, BspPlane (&planes)[kLeafPlanes]) {
    const uint32_t count = std::min(at.count, kLeafPlanes);
    for (uint32_t i = 0; i < count; ++i) {
        const uint16_t reference = view.bsp_planes[at.first + i];
        planes[i] = view.bsp_nodes[reference & ~kTurned].plane;
        if (reference & kTurned) {
            planes[i].normal = {-planes[i].normal.x, -planes[i].normal.y, -planes[i].normal.z};
            planes[i].w = -planes[i].w;
        }
    }
    return {planes, count, at.box.lo, at.box.hi};
}

struct BoxWalk {
    const View& view;
    const Vec3 start, end, half;
    Box sweep;  // the move, the box and more than the pull-back: a hull that stays clear of it gives no contact
    float limit = 2.f;
    Vec3 normal{0, 0, 0};
    const BspLeaf* leaf = nullptr;

    static bool apart(const Box& a, const Box& b) {
        return (a.lo.x > b.hi.x) | (b.lo.x > a.hi.x) | (a.lo.y > b.hi.y) | (b.lo.y > a.hi.y) | (a.lo.z > b.hi.z) |
               (b.lo.z > a.hi.z);
    }
    void hull(const BspLeaf& at) {
        if (apart(sweep, at.box)) return;
        BspPlane planes[kLeafPlanes];
        const auto answer = box_bsp_check(leaf_hull(view, at, planes), start, end, half, limit);
        if (answer.kind != BspAnswer::Entry) return;
        limit = answer.time;
        normal = answer.normal;
        leaf = &at;
    }
    void walk(int32_t parent, int32_t at, bool outside) {
        while (at != -1) {
            const auto& node = view.bsp_nodes[at];
            const Vec3& n = node.plane.normal;
            const float from = n.x * start.x + n.y * start.y + n.z * start.z - node.plane.w;
            const float to = n.x * end.x + n.y * end.y + n.z * end.z - node.plane.w;
            const float reach = 1.1f * (std::fabs(n.x * half.x) + std::fabs(n.y * half.y) + std::fabs(n.z * half.z));
            const bool on[2] = {from <= reach || to <= reach, from >= -reach || to >= -reach};
            const bool divides = node.divides();
            const bool open[2] = {outside && !divides, outside || divides};
            const int first = from >= to;  // the side that the move comes from
            if (on[first]) walk(at, node.child[first], open[first]);
            if (!on[1 - first]) return;
            parent = at;
            outside = open[1 - first];
            at = node.child[1 - first];
        }
        if (outside || parent < 0) return;
        const int16_t solid = view.bsp_nodes[parent].leaf;
        if (solid >= 0) hull(view.bsp_leaves[solid]);
    }
};

}  // namespace

BspContact bsp_box(const View& view, const Vec3& start, const Vec3& motion, const Vec3& half, bool late) {
    const Vec3 end{start.x + motion.x, start.y + motion.y, start.z + motion.z};
    const float length = std::sqrt(motion.x * motion.x + motion.y * motion.y + motion.z * motion.z);
    const float more = .1f * length + .5f;
    BoxWalk w{view, start, end, half,
              {{std::min(start.x, end.x) - half.x - more, std::min(start.y, end.y) - half.y - more, std::min(start.z, end.z) - half.z - more},
               {std::max(start.x, end.x) + half.x + more, std::max(start.y, end.y) + half.y + more, std::max(start.z, end.z) + half.z + more}}};
    if (!view.solids || !view.solids->leaves || BoxWalk::apart(w.sweep, view.bsp_box)) return {};
    w.walk(-1, 0, (view.solids->flags & SolidCounts::RootOutside) != 0);
    if (!w.leaf || (late ? !(box_bsp_time(w.limit, length) < 1.f) : !(w.limit < 1.f))) return {};
    BspContact out{true, std::max(w.limit, 0.f), w.normal, -1};
    float best = -2.f;
    for (uint32_t i = 0; i < w.leaf->count; ++i) {
        const uint16_t reference = view.bsp_planes[w.leaf->first + i];
        const auto& node = view.bsp_nodes[reference & ~kTurned];
        const auto& n = node.plane.normal;
        const float along = (n.x * w.normal.x + n.y * w.normal.y + n.z * w.normal.z) * (reference & kTurned ? -1.f : 1.f);
        if (along > best + 1e-4f && node.triangles >> 24) {
            best = along;
            out.triangle = int32_t(node.triangles & 0xffffff);
        }
    }
    return out;
}

namespace {

struct RayWalk {
    const View& view;
    Vec3 met{0, 0, 0};
    int32_t node = 0;

    bool blocked(int32_t parent, int32_t at, const Vec3& to, Vec3 from, bool outside) {
        while (at != -1) {
            const auto& here = view.bsp_nodes[at];
            const Vec3& n = here.plane.normal;
            const float a = ((n.z * from.z + n.x * from.x) + n.y * from.y) - here.plane.w;
            const float b = ((n.y * to.y + n.x * to.x) + n.z * to.z) - here.plane.w;
            const bool divides = here.divides();
            if (a > -.001f && b > -.001f) {
                outside = outside || divides;
                at = here.child[1];
                continue;
            }
            if (.001f > a && .001f > b) {
                outside = outside && !divides;
                at = here.child[0];
                continue;
            }
            const float part = a / (b - a);
            const Vec3 cut{(from.x - to.x) * part + from.x, (from.y - to.y) * part + from.y, (from.z - to.z) * part + from.z};
            const int side = a > 0.f;
            const bool open[2] = {outside && !divides, outside || divides};
            if (blocked(parent, here.child[side], cut, from, open[side])) return true;
            from = cut;
            parent = at;
            outside = open[1 - side];
            at = here.child[1 - side];
        }
        if (outside) return false;
        met = from;
        node = parent;
        return true;
    }
};

}  // namespace

BspRay bsp_ray(const View& view, const Vec3& start, const Vec3& end) {
    if (!view.solids || !view.solids->leaves) return {};
    const Box line{{std::min(start.x, end.x) - 1.f, std::min(start.y, end.y) - 1.f, std::min(start.z, end.z) - 1.f},
                   {std::max(start.x, end.x) + 1.f, std::max(start.y, end.y) + 1.f, std::max(start.z, end.z) + 1.f}};
    if (BoxWalk::apart(line, view.bsp_box)) return {};
    RayWalk w{view};
    if (!w.blocked(0, 0, end, start, (view.solids->flags & SolidCounts::RootOutside) != 0)) return {};
    const Vec3 d{end.x - start.x, end.y - start.y, end.z - start.z}, way{w.met.x - start.x, w.met.y - start.y, w.met.z - start.z};
    const float square = (d.z * d.z + d.y * d.y) + d.x * d.x;
    BspRay out{true, ((way.z * d.z + way.y * d.y) + way.x * d.x) / square, view.bsp_nodes[w.node].plane.normal, w.node};
    Vec3& n = out.normal;
    if (0.f > (n.z * -d.z + n.y * -d.y) + n.x * -d.x) n = {-n.x, -n.y, -n.z};  // 0x00f0c7c7
    return out;
}

namespace {

// 0x00f09f20: the front of a node first, and all that the box reaches.
struct PlaceWalk {
    const View& view;
    BspPlace place;
    bool solid = false;

    void walk(int32_t parent, int32_t at, bool outside) {
        while (at != -1) {
            const auto& node = view.bsp_nodes[at];
            const Vec3 &n = node.plane.normal, &half = place.half;
            const float from = n.x * place.at.x + n.y * place.at.y + n.z * place.at.z - node.plane.w;
            const float reach = 1.1f * (std::fabs(n.x * half.x) + std::fabs(n.y * half.y) + std::fabs(n.z * half.z));
            const bool divides = node.divides();
            if (from > -reach) walk(at, node.child[1], outside || divides);
            if (from > reach) return;
            parent = at;
            outside = outside && !divides;
            at = node.child[0];
        }
        if (outside || parent < 0) return;
        const int16_t leaf = view.bsp_nodes[parent].leaf;
        if (leaf < 0) return;
        BspPlane planes[kLeafPlanes];
        solid |= box_bsp_place(leaf_hull(view, view.bsp_leaves[leaf], planes), &place);
    }
};

}  // namespace

bool bsp_point(const View& view, const Vec3& at, const Vec3& half, Vec3* aside, Vec3* normal) {
    if (!view.solids || !view.solids->leaves) return false;
    const Box& all = view.bsp_box;
    if (BoxWalk::apart({{at.x - half.x - 1.f, at.y - half.y - 1.f, at.z - half.z - 1.f}, {at.x + half.x + 1.f, at.y + half.y + 1.f, at.z + half.z + 1.f}}, all)) return false;
    const bool outside = (view.solids->flags & SolidCounts::RootOutside) != 0;
    *aside = at;
    *normal = {0, 0, 0};
    if (half.x == 0.f && half.y == 0.f && half.z == 0.f) {  // 0x00f0ae6b: a point is on one side of every node
        bool out = outside;
        for (int32_t i = 0; i != -1;) {
            const auto& node = view.bsp_nodes[i];
            const Vec3& n = node.plane.normal;
            const bool front = ((n.y * at.y + n.z * at.z) + n.x * at.x) - node.plane.w > 0.f;
            out = front ? out || node.divides() : out && !node.divides();
            i = node.child[front];
        }
        return !out;
    }
    PlaceWalk w{view, {at, half}};
    w.walk(-1, 0, outside);
    *aside = w.place.aside;
    *normal = w.place.normal;
    return w.solid;
}

void FaceTree::make(const Part& part, uint32_t triangles) {
    of = part.triangles;
    nodes.clear();
    const auto face = [&](uint32_t i) { return of[i].source == uint8_t(CollisionSource::StaticMesh); };
    uint32_t count = 0;
    for (uint32_t i = 0; i < triangles; ++i) count += face(i);
    at.resize(count);
    uint32_t divided = 0;  // nodes with two children
    for (uint32_t i = 0; i < triangles; ++i) {
        if (!face(i)) continue;
        if (of[i].ordinal >= count) return;  // the kDOP triangles come first in a mesh
        at[of[i].ordinal] = uint16_t(i);
        divided += of[i].ordinal && of[i].split();
    }
    if (!divided && (!count || count > kKdopLeaf)) return;
    // The PC keeps the box of each node. It is the one around its triangles (docs/engine/rule-box-meets-a-triangle.md).
    const auto add = [&](const auto& self, uint32_t first, uint32_t end) -> Box {
        uint32_t middle = first, height = 0;
        for (uint32_t i = first + 1; i < end; ++i)
            if (const uint32_t split = of[at[i]].split(); split > height) height = split, middle = i;
        const size_t own = nodes.size();
        nodes.emplace_back();
        Box box;
        if (height) {
            box = self(self, first, middle);
            nodes[own].link = uint32_t(nodes.size());
            box = unite(box, self(self, middle, end));
        } else {
            box.lo = box.hi = part.vertices[of[at[first]].vertex[0]];
            for (uint32_t i = first; i < end; ++i)
                for (const uint16_t v : of[at[i]].vertex) box = unite(box, {part.vertices[v], part.vertices[v]});
            nodes[own].link = first | (end - first) << kCountShift;
        }
        nodes[own].box = box;
        return box;
    };
    nodes.reserve(2 * divided + 1);
    add(add, 0, count);
}

namespace {
struct FaceWalk {
    const FaceTree& tree;
    const Vec3* vertices;
    const MovingBox& box;
    Vec3 dir, inverse;
    float best = 3.4028235e38f;
    HullAnswer answer{};
    uint32_t which = UINT32_MAX;

    // 0x00db0dc0. `time`: 0 for a start inside.
    bool meets(const Box& node, float* time) const {
        const float lo[3] = {node.lo.x - box.reach.x, node.lo.y - box.reach.y, node.lo.z - box.reach.z};
        const float hi[3] = {node.hi.x + box.reach.x, node.hi.y + box.reach.y, node.hi.z + box.reach.z};
        const float from[3] = {box.from.x, box.from.y, box.from.z}, way[3] = {dir.x, dir.y, dir.z};
        const float by[3] = {inverse.x, inverse.y, inverse.z};
        float when[3] = {0.f, 0.f, 0.f};
        bool outside = false;
        for (int k = 0; k < 3; ++k) {
            const bool below = lo[k] > from[k];
            if (!below && !(from[k] > hi[k])) continue;
            if (below ? 0.f >= way[k] : way[k] >= 0.f) return false;
            when[k] = ((below ? lo[k] : hi[k]) - from[k]) * by[k];
            outside = true;
        }
        *time = 0.f;
        if (!outside) return true;
        float t = when[0] >= when[1] ? when[0] : when[1];
        if (!(t >= when[2])) t = when[2];
        *time = t;
        if (!(t >= 0.f && 1.f >= t)) return false;
        for (int k = 0; k < 3; ++k) {
            const float p = from[k] + way[k] * t;
            if (!(p > lo[k] - .1f && hi[k] + .1f > p)) return false;
        }
        return true;
    }
    // 0x00dba660. Whether a triangle under this node gave a better answer.
    bool node(uint32_t i) {
        const Node& own = tree.nodes[i];
        if (own.count()) return leaf(own.index(), own.count());
        uint32_t near = i + 1, far = own.index();
        float near_time, far_time;
        bool near_met = meets(tree.nodes[near].box, &near_time), far_met = meets(tree.nodes[far].box, &far_time);
        if (far_met && (!near_met || near_time > far_time)) {
            std::swap(near, far);
            std::swap(near_time, far_time);
            std::swap(near_met, far_met);
        }
        bool found = near_met && best > near_time && node(near);
        // Without an answer from the first child the PC asks the second one whatever its time is (0x00dba842).
        if (far_met && (best > far_time || !found)) found |= node(far);
        return found;
    }
    bool leaf(uint32_t first, uint32_t count) {
        bool found = false;
        for (uint32_t i = first; i < first + count; ++i) {
            const auto* v = tree.of[tree.at[i]].vertex;
            const Vec3 corner[3] = {vertices[v[0]], vertices[v[1]], vertices[v[2]]};
            const auto met = box_triangle_check(corner, box.axes, box.from, box.to, box.half);
            const float time = met.kind == HullAnswer::Inside ? -1.f : met.time;
            if (met.kind == HullAnswer::Miss || !(best > time)) continue;
            best = time;
            answer = met;
            which = tree.at[i];
            found = true;
        }
        return found;
    }
};
}

void FaceTree::walk(const Part& part, const MovingBox& box, HullAnswer* met, uint32_t* which) const {
    const Vec3 dir{box.to.x - box.from.x, box.to.y - box.from.y, box.to.z - box.from.z};
    const auto inverse = [](float d) { return d != 0.f ? 1.f / d : 0.f; };
    FaceWalk walk{*this, part.vertices, box, dir, {inverse(dir.x), inverse(dir.y), inverse(dir.z)}};
    float time;
    if (walk.meets(nodes[0].box, &time)) walk.node(0);
    *met = walk.answer;
    *which = walk.which;
}

}  // namespace amr::alc3
