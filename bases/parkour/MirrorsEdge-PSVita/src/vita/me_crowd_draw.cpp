#include "core/vfs.h"
#include "vita/me_crowd_draw.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

#include "core/animtree.h"
#include "core/mesh.h"
#include "core/world.h"

namespace amr::vita {
namespace {
bool same_skeleton(const std::vector<AliceBone>& a, const std::vector<AliceBone>& b, bool bind) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](const AliceBone& x, const AliceBone& y) {
        return same_name(x.name, y.name) && x.parent == y.parent && (!bind || !std::memcmp(&x.inv_bind, &y.inv_bind, sizeof x.inv_bind));
    });
}
bool same_skeleton(const AliceMesh& cooked, const SkelMesh& live) {
    if (cooked.bones.size() != live.bones.size()) return false;
    for (size_t i = 0; i < live.bones.size(); ++i)
        if (!same_name(cooked.bones[i].name, live.bones[i].name) || cooked.bones[i].parent != live.bones[i].parent) return false;
    return true;
}
}  // namespace

bool MeCrowdDraw::load(const std::string& dir, std::string& error) {
    auto in = amr::vfs::input(dir + "/crowd.list");
    if (!in) return error = "no crowd.list", false;
    std::string line;
    size_t largest = 0;
    std::vector<std::pair<Clothes*, std::string>> worn;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string kind, path;
        std::getline(row, kind, '\t');
        std::getline(row, path, '\t');
        path = NameTable::lower(path);
        if (kind == "clothes") {
            auto& c = clothes_[path];
            if (!(row >> c.corner[0] >> c.corner[1])) return error = "crowd.list: " + line, false;
            for (std::string mesh; row >> mesh;) worn.push_back({&c, NameTable::lower(mesh)});
            continue;
        }
        std::string file;
        std::getline(row, file, '\t');
        if (kind != "mesh" || file.empty() || file.find_first_of("/\\:") != file.npos) return error = "crowd.list: " + line, false;
        Body body;
        body.path = path;
        body.first = meshes_.size();
        for (int level = 0, levels = 1; level < levels; ++level) {
            auto& mesh = meshes_.emplace_back();
            const auto name = dir + "/" + (level ? alice_level_file(file, level) : file);
            if (!load_alice_mesh(name, &mesh, &error, BindNormals::Authored, SkinLayout::Lines)) return false;
            if (!level) levels = std::max<int>(1, mesh.levels);
            else if (mesh.level != level || mesh.levels != levels || !same_skeleton(mesh.bones, meshes_[body.first].bones, true))
                return error = "not a level of its mesh: " + name, false;
            else body.rules.push_back(mesh.rule);
            // One draw can hold kCopies of it, with 16-bit indices.
            if (mesh.vertices.size() * kCopies > 65536) return error = "too many vertices: " + name, false;
            largest = std::max(largest, mesh.vertices.size());
        }
        body.bind = npc_bind_sphere(meshes_[body.first], kNpcCullMargin, kNpcCullPad);
        bodies_.push_back(std::move(body));
    }
    if (bodies_.empty()) return error = "crowd.list names no mesh", false;
    // Now, and not in the picture where somebody is seen for the first time.
    for (const auto& [clothes, path] : worn)
        for (const auto& body : bodies_)
            if (body.path == path)
                for (size_t level = 0; level <= body.rules.size(); ++level) uv_of(*clothes, body.first + level);
    capacity_ = largest * kBodies;
    rows_.resize(kPeople);
    for (auto& lane : lanes_) lane.vertices.resize(largest);
    return true;
}

void MeCrowdDraw::note(const Object* what, const char* why) {
    undrawn_.push_back((what ? what->path() : std::string("a pedestrian")) + ": " + why);
}

MeCrowdDraw::Known& MeCrowdDraw::body_of(const Object* mesh) {
    const auto [row, fresh] = known_bodies_.try_emplace(mesh);
    if (!fresh) return row->second;
    const auto path = NameTable::lower(mesh->path());
    for (size_t i = 0; i < bodies_.size(); ++i)
        if (bodies_[i].path == path) row->second.body = int(i);
    if (row->second.body < 0) note(mesh, "no cooked pedestrian");
    return row->second;
}

MeCrowdDraw::Clothes* MeCrowdDraw::clothes_of(const Object* material) {
    const auto [row, fresh] = known_clothes_.try_emplace(material, nullptr);
    if (!fresh) return row->second;
    const auto found = material ? clothes_.find(NameTable::lower(material->path())) : clothes_.end();
    if (found != clothes_.end()) return row->second = &found->second;
    note(material, "no cooked clothes");
    return nullptr;
}

const std::array<uint16_t, 2>* MeCrowdDraw::uv_of(Clothes& clothes, size_t index) {
    auto& uv = clothes.uv[index];
    if (!uv.empty()) return uv.data();
    const auto& mesh = meshes_[index];
    uv.resize(mesh.lines.size());
    for (size_t i = 0; i < uv.size(); ++i) uv[i] = {mesh.lines[i].u, mesh.lines[i].v};
    std::vector<bool> done(uv.size());
    for (const auto& section : mesh.sections) {
        // The shadow at his feet has a picture of its own.
        if (section.material >= 0 && (mesh.materials.at(size_t(section.material)).flags & kAliceTranslucent)) continue;
        for (uint32_t k = 0; k < section.index_count; ++k) {
            const size_t i = mesh.indices.at(section.first_index + k);
            if (done.at(i)) continue;
            done[i] = true;
            uv[i] = {float_to_half(half_to_float(uv[i][0]) * .25f + clothes.corner[0]),
                     float_to_half(half_to_float(uv[i][1]) * .25f + clothes.corner[1])};
        }
    }
    return uv.data();
}

void MeCrowdDraw::capture(World& w, const Frustum& frustum, const LevelView& view, DrawnPoses& bodies) {
    hide();
    vertices_ = left_out_ = 0;
    if (const auto now = w.linker().binding_revision(); now != revision_) {
        revision_ = now;
        known_bodies_.clear();
        known_clothes_.clear();
        drawn_level_.clear();
    }
    me_crowd_people(w, all_);
    if (drawn_level_.size() > 4 * kPeople) drawn_level_.clear();  // of people who are gone
    const auto away = [&](size_t i) {
        const Vec3 d{all_[i].at.x - view.eye.x, all_[i].at.y - view.eye.y, all_[i].at.z - view.eye.z};
        return d.x * d.x + d.y * d.y + d.z * d.z;
    };
    order_.clear();
    for (size_t i = 0; i < all_.size(); ++i) {
        const int index = body_of(all_[i].mesh).body;
        if (index < 0) continue;
        // Around his own place first: his placement takes longer than the test.
        const auto& bind = bodies_[size_t(index)].bind;
        const float reach = 2.f * (std::hypot(bind.center.x, bind.center.y, bind.center.z) + bind.radius);
        if (sphere_in_frustum(frustum, all_[i].at, reach)) order_.push_back(i);
    }
    // The nearest have the room when it is short.
    if (order_.size() > kBodies) std::sort(order_.begin(), order_.end(), [&](size_t a, size_t b) { return away(a) < away(b); });

    for (const size_t i : order_) {
        const auto& who = all_[i];
        auto& known = body_of(who.mesh);
        if (known.body < 0) continue;
        const auto& body = bodies_[size_t(known.body)];
        const auto& detailed = meshes_[body.first];
        auto* tree = animtree_runtime(w, who.component);
        const auto* live = tree ? tree->mesh() : nullptr;
        if (!live) continue;
        if (known.same != live) {
            if (!same_skeleton(detailed, *live)) {
                note(who.mesh, "another skeleton");
                known.body = -1;
                continue;
            }
            known.same = live;
        }
        auto* clothes = clothes_of(who.clothes);
        if (!clothes) continue;
        const auto* turn = live->rot_origin;
        Mat4 placement;
        if (!animtree_mesh_matrix(w, who.component, live->mesh_origin, {turn[0], turn[1], turn[2]}, placement)) continue;
        const auto sphere = npc_world_sphere(body.bind, placement);
        if (!sphere_in_frustum(frustum, sphere.center, sphere.radius)) continue;
        if (people_ == kPeople) {
            ++left_out_;
            continue;
        }
        auto& row = rows_[people_];
        const auto* plan = drawn_poses_slow ? nullptr : tree->drawn_plan(false);
        if (plan && plan->mesh->bones.size() != detailed.bones.size()) plan = nullptr;
        if (!plan && (!tree->render_bones(&row.pose) || row.pose.size() != detailed.bones.size())) continue;
        int level = 0;
        if (!body.rules.empty() && view.screen > 0) {
            BoneSet root;
            root.set(0);
            if (plan) tree->some_component_bones(root, &root_);
            auto& drawn = drawn_level_[who.component];
            level = drawn = me_choose_level(me_level_size(me_mesh_bounds(detailed, plan ? root_ : row.pose, placement), view), drawn,
                                            body.rules.data(), int(body.rules.size()));
        }
        row.mesh = body.first + size_t(level);
        if (vertices_ + meshes_[row.mesh].vertices.size() > capacity_) {
            ++left_out_;
            continue;
        }
        row.uv = uv_of(*clothes, row.mesh);
        row.placement = placement;
        if (plan) bodies.add(*plan, row.pose);
        me_crowd_seen(w, who.agent);
        vertices_ += meshes_[row.mesh].vertices.size();
        ++people_;
    }

    size_t first = 0;
    for (size_t mesh = 0; mesh < meshes_.size(); ++mesh) {
        Group group{mesh, first, 0};
        for (size_t i = 0; i < people_; ++i)
            if (rows_[i].mesh == mesh) {
                rows_[i].first_vertex = first;
                first += meshes_[mesh].vertices.size();
                ++group.people;
            }
        if (group.people) groups_.push_back(group);
    }
}

void MeCrowdDraw::begin_skin(AliceDrawVertex* out) {
    out_ = out;
    next_ = lane_ = 0;
}

void MeCrowdDraw::run_lane() {
    if (!out_ || !people_) return;
    const size_t index = lane_.fetch_add(1, std::memory_order_relaxed);
    if (index >= lanes_.size()) return;
    auto& lane = lanes_[index];
    for (size_t i; (i = next_.fetch_add(1, std::memory_order_relaxed)) < people_;) {
        const auto& row = rows_[i];
        const auto& mesh = meshes_[row.mesh];
        const size_t count = mesh.vertices.size();
        lane.bones.build(mesh.bones.size(), [&](size_t bone) {
            return mat4_mul(row.placement, mat4_mul(mat4_from_xform(row.pose[bone]), mesh.bones[bone].inv_bind));
        });
        // The memory of the picture is slow to write in small pieces: one copy, with the clothes in it.
        skin_lines_range(mesh, lane.bones, lane.vertices.data(), 0, count);
        for (size_t v = 0; v < count; ++v) lane.vertices[v].u = row.uv[v][0], lane.vertices[v].v = row.uv[v][1];
        std::memcpy(out_ + row.first_vertex, lane.vertices.data(), count * sizeof(AliceDrawVertex));
    }
}

size_t MeCrowdDraw::bytes() const {
    size_t all = sizeof *this + rows_.capacity() * sizeof(Person);
    for (const auto& m : meshes_)
        all += m.vertices.capacity() * sizeof m.vertices[0] + m.lines.capacity() * sizeof(SkinLine) + m.indices.capacity() * 2 +
               m.bones.capacity() * sizeof m.bones[0];
    for (const auto& row : rows_) all += row.pose.capacity() * sizeof(BoneXform);
    for (const auto& lane : lanes_) all += lane.vertices.capacity() * sizeof(AliceDrawVertex) + lane.bones.bones.capacity() * sizeof(SkinBone);
    for (const auto& [path, c] : clothes_)
        for (const auto& [mesh, uv] : c.uv) all += uv.capacity() * sizeof uv[0];
    return all;
}

}  // namespace amr::vita
