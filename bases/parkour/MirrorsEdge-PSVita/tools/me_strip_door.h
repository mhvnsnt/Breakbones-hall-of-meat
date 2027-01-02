// The plastic strip doors: the one PhysX extra that the port draws. The PC adds these cloth actors to a level
// only when PhysX is on (actor group PhysXOnly), and the port answers that PhysX is off. The player looks
// through these doors at the policemen, so the cook puts them in the scene at rest, without a cloth solver.
// See docs/engine/rule-plastic-strip-doors.md.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <numeric>
#include <string>
#include <tuple>
#include <vector>

#include "core/particle_source.h"
#include "core/skelmesh.h"
#include "core/vm.h"

namespace amr::me::strip {

// One cloth actor at rest, in world space. The solver of the PC never moves a pinned vertex.
struct Cloth {
    std::vector<Vec3> at;
    std::vector<uint32_t> indices;
    std::vector<bool> pinned;
};

struct Box {
    Vec3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
    void add(const Vec3& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    float height() const { return hi.z - lo.z; }
    float width() const { return std::hypot(hi.x - lo.x, hi.y - lo.y); }
    bool meets(const Box& b) const {
        return lo.x <= b.hi.x && b.lo.x <= hi.x && lo.y <= b.hi.y && b.lo.y <= hi.y && lo.z <= b.hi.z && b.lo.z <= hi.z;
    }
};

// The ribbons of one cloth, or none when a part of it is not a ribbon. A part is what triangles join. A ribbon
// hangs from its upper edge and is at least four times longer than wide.
inline std::vector<Box> ribbons(const Cloth& c) {
    // Vertices are doubled where the UVs or the normals change. The place alone says what is joined.
    std::map<std::tuple<long, long, long>, uint32_t> places;
    std::vector<uint32_t> parent(c.at.size()), id(c.at.size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](uint32_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (uint32_t i = 0; i < c.at.size(); ++i) {
        const auto& p = c.at[i];
        id[i] = places.try_emplace({std::lround(p.x * 16), std::lround(p.y * 16), std::lround(p.z * 16)}, i).first->second;
    }
    for (size_t i = 0; i + 2 < c.indices.size(); i += 3)
        for (int k = 1; k < 3; ++k) parent[root(id[c.indices[i + k]])] = root(id[c.indices[i]]);
    std::map<uint32_t, std::pair<Box, float>> parts;  // with its lowest pinned vertex
    for (const auto i : c.indices) {
        auto& part = parts.try_emplace(root(id[i]), Box{}, INFINITY).first->second;
        part.first.add(c.at[i]);
        if (c.pinned.at(i)) part.second = std::min(part.second, c.at[i].z);
    }
    std::vector<Box> out;
    for (const auto& [_, part] : parts) {
        const auto& [box, pin] = part;
        if (box.height() < 4 * box.width() || !std::isfinite(pin) || pin < box.hi.z - box.height() / 4) return {};
        out.push_back(box);
    }
    return out;
}

// The doors that these cloths make: at least three ribbons side by side. Each door lists its cloths. A flag or
// one strip of paper is a ribbon too, but it hangs alone.
inline std::vector<std::vector<size_t>> doors(const std::vector<Cloth>& cloths) {
    struct Hung { Box box; size_t cloth; };
    std::vector<Hung> all;
    for (size_t i = 0; i < cloths.size(); ++i)
        for (const auto& box : ribbons(cloths[i])) all.push_back({box, i});
    std::vector<size_t> parent(cloths.size()), count(cloths.size());
    std::iota(parent.begin(), parent.end(), size_t(0));
    const auto root = [&](size_t i) { while (parent[i] != i) i = parent[i]; return i; };
    std::vector<bool> lonely(cloths.size());
    for (const auto& a : all) {
        bool side = false;
        for (const auto& b : all) {
            if (&a == &b) continue;
            const float reach = std::min(a.box.width(), b.box.width()) / 2;
            const float dx = std::max({a.box.lo.x - b.box.hi.x, b.box.lo.x - a.box.hi.x, 0.f});
            const float dy = std::max({a.box.lo.y - b.box.hi.y, b.box.lo.y - a.box.hi.y, 0.f});
            if (std::hypot(dx, dy) > reach || std::abs(a.box.hi.z - b.box.hi.z) > reach) continue;
            side = true;
            parent[root(b.cloth)] = root(a.cloth);
        }
        if (!side) lonely[a.cloth] = true;
    }
    for (const auto& a : all) ++count[root(a.cloth)];
    std::map<size_t, std::vector<size_t>> found;
    for (size_t i = 0; i < cloths.size(); ++i)
        if (count[root(i)] >= 3 && !lonely[i]) found[root(i)].push_back(i);
    std::vector<std::vector<size_t>> out;
    for (auto& [_, door] : found) out.push_back(std::move(door));
    return out;
}

// The groups that Engine.GameInfo.CheckRelevance reads: "only" is absent and "remove" present without PhysX.
enum class Group { None, Only, Remove };
inline Group physx_group(const Object* actor) {
    if (!apt::property(actor, "bPhysXMutatable").flag()) return Group::None;
    const auto text = NameTable::lower(names().str(apt::property(actor, "Group").as<Name>(PropKind::Name)));
    return text.find("physxonly") != std::string::npos ? Group::Only
         : text.find("physxremove") != std::string::npos ? Group::Remove : Group::None;
}

// The cloth of a placed skeletal actor at rest. `to_world` places a vertex of the mesh.
template<class Place>
Cloth cloth(const Object* asset, const SkelMesh& mesh, const Place& to_world) {
    Cloth out;
    for (const auto& v : mesh.vertices) out.at.push_back(to_world(v.pos));
    out.indices.assign(mesh.indices.begin(), mesh.indices.end());
    out.pinned.resize(mesh.vertices.size());
    // The solver knows each place once: first the free ones, then the pinned ones.
    const auto map = apt::property(asset, "ClothToGraphicsVertMap").as<ScriptArray>(PropKind::Array);
    const auto free = apt::property(asset, "NumFreeClothVerts").as<int32_t>(PropKind::Int);
    for (int i = std::max(free, 0); i < map.num; ++i) {
        const auto id = static_cast<const int32_t*>(map.data)[i];
        if (id < 0 || size_t(id) >= mesh.vertices.size()) return {};
        const auto& p = mesh.vertices[id].pos;
        for (size_t j = 0; j < mesh.vertices.size(); ++j) {
            const auto& q = mesh.vertices[j].pos;
            if (std::abs(p.x - q.x) + std::abs(p.y - q.y) + std::abs(p.z - q.z) < .1f) out.pinned[j] = true;
        }
    }
    return out;
}

}  // namespace amr::me::strip
