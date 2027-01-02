#include "vita/mesh_shapes.h"

#include <algorithm>

namespace amr::vita {
namespace {
float component(uint8_t b) { return float(b) * (1.f / 127.5f) - 1.f; }
}  // namespace

bool MeshShapes::add(const AliceMesh& mesh, const MorphShape& shape, std::string* error) {
    const bool lines = !mesh.lines.empty();
    if (shape.base_vertices != mesh.vertices.size() ||
        (lines ? mesh.lines.size() != mesh.vertices.size() : mesh.bind_normals.size() != 4 * mesh.vertices.size() ||
                                                              mesh.skin_stream.size() != mesh.vertices.size())) {
        if (error) *error = "a shape of another mesh: " + names().str(shape.name);
        return false;
    }
    const auto index = uint32_t(shapes_.size());
    // More than 32 shapes can share a bit: a collision only visits an extra row.
    const uint32_t bit = 1u << (index % 32);
    shapes_.push_back({shape.name, shape.deltas.size(), bit});
    const auto previous = moves_.size();
    moves_.reserve(previous + shape.deltas.size());
    for (const auto& d : shape.deltas) {
        auto row = std::find_if(rows_.begin(), rows_.end(), [&](const Row& r) { return r.vertex == d.vertex; });
        if (row == rows_.end()) {
            Row bind{};
            bind.vertex = d.vertex;
            bind.position = mesh.vertices[d.vertex].pos;
            std::copy_n(lines ? mesh.lines[d.vertex].normal : &mesh.bind_normals[4 * size_t(d.vertex)], 3, bind.normal);
            bind.decoded = {component(bind.normal[0]), component(bind.normal[1]), component(bind.normal[2])};
            row = rows_.insert(rows_.end(), bind);
        }
        // The PC packs "no change" as 128, which is 1/255 of a unit.
        row->mask |= bit;
        moves_.push_back({uint32_t(row - rows_.begin()), index, d.position,
                          {component(d.normal[0]), component(d.normal[1]), component(d.normal[2])}});
    }
    // Stable order is essential: each vertex must see additions in package order.
    const auto earlier = [](const Move& a, const Move& b) { return a.row < b.row; };
    const auto middle = moves_.begin() + previous;
    std::stable_sort(middle, moves_.end(), earlier);
    std::inplace_merge(moves_.begin(), middle, moves_.end(), earlier);
    for (size_t i = 0; i < moves_.size(); ++i) rows_[moves_[i].row].end = uint32_t(i + 1);
    return true;
}

void MeshShapes::apply(AliceMesh& mesh, const std::vector<ActiveMorph>& active) {
    uint32_t changed = 0;
    for (auto& s : shapes_) {
        s.next = 0.f;
        for (const auto& a : active)
            if (a.name == s.name) s.next += a.weight;
        if (s.next != s.weight) changed |= s.bit;
    }
    if (!changed) return;
    ++counts_.applied;
    // A departing shape can restore authored normal bytes when other deltas
    // cancel. The next update must pack the remaining contributors as usual.
    changed |= released_;
    released_ = 0;
    for (const auto& s : shapes_) {
        if (s.weight == 0.f && s.next == 0.f) continue;
        if (s.next == 0.f) released_ |= s.bit;
        counts_.most = std::max(counts_.most, s.next);
        counts_.vertices += s.count;
    }
    size_t i = 0;
    for (const auto& row : rows_) {
        if (!(row.mask & changed)) {
            i = row.end;
            continue;
        }
        Vec3 p = row.position, n = row.decoded;
        bool write = false, bind = false;
        for (; i < row.end; ++i) {
            const auto& m = moves_[i];
            const auto& shape = shapes_[m.shape];
            const float w = shape.next;
            if (w == 0.f && shape.weight == 0.f) continue;
            write = true;
            // The last contributing shape used to do the last store, even when turning off.
            bind = w == 0.f;
            if (bind) continue;
            p = {p.x + m.position.x * w, p.y + m.position.y * w, p.z + m.position.z * w};
            n = {n.x + m.normal.x * w, n.y + m.normal.y * w, n.z + m.normal.z * w};
        }
        if (!write) continue;
        uint8_t* bytes;
        if (!mesh.lines.empty()) {
            auto& v = mesh.lines[row.vertex];
            v.x = p.x, v.y = p.y, v.z = p.z;
            bytes = v.normal;
        } else {
            mesh.skin_stream[row.vertex].pos = p;
            bytes = &mesh.bind_normals[4 * size_t(row.vertex)];
        }
        if (bind && n.x == row.decoded.x && n.y == row.decoded.y && n.z == row.decoded.z)
            std::copy_n(row.normal, 3, bytes);
        else alice_pack_normal(n.x, n.y, n.z, bytes, bytes + 1, bytes + 2);
    }
    for (auto& s : shapes_) s.weight = s.next;
}

}  // namespace amr::vita
