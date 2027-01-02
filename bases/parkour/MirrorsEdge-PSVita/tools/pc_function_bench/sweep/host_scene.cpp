// Our side of the sweep bench (sweep.py). host_scene OUT PACKAGE_DIR LEVEL... links the levels from the packages, then
// writes OUT.json and OUT.bin: each placed mesh and brush with the numbers of the package, nothing worked out. Then it
// answers lines of the standard input:
//   sweep IN OUT      rows of the struct Row, answers of the struct Answer, by the same reader as the game (ALC3)
//   cylinder IN OUT   rows of the struct Round, answers of the struct Contact: the checks of an upright cylinder
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

#include "core/find_spot.h"
#include "core/collision.cpp"
#include "core/cylinder_check.h"
#include "core/level_collision.h"
#include "core/me_runtime.h"
#include "core/me_trace.h"
#include "core/world.h"

using namespace amr;
namespace {

constexpr uint32_t kNoShape = 1u << 31, kBlocked = 1u << 30;  // of a recorded ray: asked with neither shape bit; yes or no
struct Row { int32_t component; uint32_t mode; Vec3 start, end, extent; };
struct Answer { int32_t hit; float raw, time; Vec3 location, normal; int32_t inside, component, source, material, physical; };
struct Round { UprightCylinder cylinder; int32_t point; Vec3 start, end, extent; };
struct Contact { int32_t hit; CylinderAnswer answer; };
static_assert(sizeof(Row) == 44 && sizeof(Answer) == 56 && sizeof(Round) == 60 && sizeof(Contact) == 32);

template <class In, class Ask>
size_t answer(const std::string& from, const std::string& to, Ask ask) {
    std::ifstream f(from, std::ios::binary);
    std::ofstream t(to, std::ios::binary);
    size_t n = 0;
    for (In row; f.read(reinterpret_cast<char*>(&row), sizeof row); ++n) {
        const auto a = ask(row);
        t.write(reinterpret_cast<const char*>(&a), sizeof a);
    }
    return n;
}

std::ofstream blobs;
size_t blob_at = 0;
std::string blob(const void* data, size_t bytes, size_t count) {
    blobs.write(static_cast<const char*>(data), std::streamsize(bytes));
    std::string out = "[" + std::to_string(blob_at) + "," + std::to_string(bytes) + "," + std::to_string(count) + "]";
    blob_at += bytes;
    return out;
}
std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// A property as the words that lie in memory, so that no digit is lost.
std::string words(Object* o, const char* name) {
    const Property* p = find_prop(o, name);
    if (!p || !o->props) return "null";
    if (p->pk == PropKind::Bool) return bool_get(p, o->props + p->offset) ? "1" : "0";
    std::string out = "[";
    for (int i = 0; i < p->size() / 4; ++i) {
        uint32_t v;
        std::memcpy(&v, o->props + p->offset + 4 * i, 4);
        out += (i ? "," : "") + std::to_string(v);
    }
    return out + "]";
}

std::string convex(const uint8_t* aggregate, const Struct* type) {
    std::string out = "[";
    for (Property* q : type->all_props) {
        if (q->pk != PropKind::Array) continue;
        const auto& list = *reinterpret_cast<const ScriptArray*>(aggregate + q->offset);
        if (q->name != names().make("ConvexElems")) {
            // Balls, boxes and capsules: TM, their sizes and two flags, as they lie in memory.
            if (list.num) out += (out.size() > 1 ? "," : "") + ("{\"other\":" + quoted(names().str(q->name)) + ",\"elements\":" +
                                 blob(list.data, size_t(list.num) * size_t(prop_inner(q)->elem_size), size_t(list.num)) + "}");
            continue;
        }
        const Property* inner = prop_inner(q);
        const Struct* element = prop_struct_type(inner);
        for (int i = 0; i < list.num; ++i) {
            const auto* e = static_cast<const uint8_t*>(list.data) + size_t(i) * size_t(inner->elem_size);
            std::string one;
            for (Property* f : element->all_props) {
                one += (one.empty() ? "" : ",") + quoted(names().str(f->name)) + ":";
                if (f->pk == PropKind::Array) {
                    const auto& a = *reinterpret_cast<const ScriptArray*>(e + f->offset);
                    one += blob(a.data, size_t(a.num) * size_t(prop_element_stride(prop_inner(f))), size_t(a.num));
                } else one += blob(e + f->offset, size_t(f->size()), 1);
            }
            out += (out.size() > 1 ? ",{" : "{") + one + "}";
        }
    }
    return out + "]";
}
std::string aggregate(Object* o, const char* name) {
    const Property* p = find_prop(o, name);
    const Struct* type = p ? prop_struct_type(p) : nullptr;
    return type && o->props ? convex(o->props + p->offset, type) : "[]";
}

std::string mesh_row(Linker& lk, Object* mesh) {
    BodyTags tags;
    Bulk nodes, triangles;
    MeshData data;
    if (!parse_body_tags(*mesh->package, size_t(mesh->export_index), mesh, &tags) ||
        !read_bulk(tags.data, tags.size, tags.end + 32, &nodes, false) || nodes.elem_size != 32 ||
        !read_bulk(tags.data, tags.size, nodes.end, &triangles, false) || !parse_static_mesh(lk, mesh, &data))
        throw std::runtime_error("cannot read " + mesh->path());
    const auto flag = [&](const char* name) {
        const RawTag* t = tags.find(name);
        return std::string(!t ? "null" : t->bool_value ? "1" : "0");
    };
    const auto file_flag = [&](const char* name) { return words(mesh, name); };
    return "{\"path\":" + quoted(mesh->path()) + ",\"bounds\":" + blob(tags.data + tags.end, 28, 7) + ",\"line_tag\":" + flag("UseSimpleLineCollision") + ",\"box_tag\":" + flag("UseSimpleBoxCollision") +
           ",\"line\":" + file_flag("UseSimpleLineCollision") + ",\"box\":" + file_flag("UseSimpleBoxCollision") +
           ",\"nodes\":" + blob(tags.data + nodes.data, size_t(nodes.count) * 32, size_t(nodes.count)) +
           ",\"triangles\":" + blob(tags.data + triangles.data, size_t(triangles.count) * 8, size_t(triangles.count)) +
           ",\"vertices\":" + blob(data.verts.data(), data.verts.size() * 12, data.verts.size()) +
           ",\"body\":" + (data.body_setup ? std::to_string(data.body_setup->export_index + 1) : "0") + ",\"convex\":" + (data.body_setup ? aggregate(data.body_setup, "AggGeom") : "[]") + "}";
}

// The actors of a level in the order of ULevel::Actors, the order in which their components enter the octree.
void read_order(const Linker& lk, Object* level, std::map<const Object*, size_t>& order) {
    BodyTags tags;
    if (!parse_body_tags(*level->package, size_t(level->export_index), level, &tags)) throw std::runtime_error("cannot read " + level->path());
    int32_t head[2];  // the level itself, how many
    if (!in_range(tags.end, 8, tags.size)) throw std::runtime_error("short level " + level->path());
    std::memcpy(head, tags.data + tags.end, 8);
    if (head[1] < 0 || !in_range(tags.end + 8, size_t(head[1]) * 4, tags.size)) throw std::runtime_error("another layout " + level->path());
    for (int32_t i = 0; i < head[1]; ++i) {
        int32_t at;
        std::memcpy(&at, tags.data + tags.end + 8 + size_t(i) * 4, 4);
        if (const Object* actor = lk.resolve(level->package, at)) order.emplace(actor, size_t(i));
    }
}

// The solid of a level: UModel::Serialize up to the flag of its outside.
std::string bsp_row(Object* model) {
    BodyTags tags;
    if (!parse_body_tags(*model->package, size_t(model->export_index), model, &tags)) throw std::runtime_error("cannot read " + model->path());
    size_t at = tags.end + 28;
    const auto word = [&] {
        if (!in_range(at, 4, tags.size)) throw std::runtime_error("short model " + model->path());
        uint32_t v;
        std::memcpy(&v, tags.data + at, 4);
        at += 4;
        return v;
    };
    const auto bulk = [&](int32_t size) {
        Bulk b;
        if (!read_bulk(tags.data, tags.size, at, &b, false) || (b.count && b.elem_size != size)) throw std::runtime_error("another layout " + model->path());
        at = b.end;
        return b;
    };
    bulk(12);
    const Bulk points = bulk(12);
    const Bulk nodes = bulk(64);
    word();
    const uint32_t surfaces = word();
    const size_t surface_at = at;
    at += size_t(surfaces) * 56;
    const Bulk corners = bulk(24);
    word();
    const uint32_t zones = word();
    at += size_t(zones) * 24;
    word();
    const Bulk hulls = bulk(4);
    Bulk leaves;
    if (!read_bulk(tags.data, tags.size, at, &leaves, false)) at += 8;
    else at = leaves.end;
    const uint32_t outside = word();
    if (outside > 1) throw std::runtime_error("another layout " + model->path());
    return "{\"level\":" + quoted(model->package->name()) + ",\"outside\":" + std::to_string(outside) +
           ",\"nodes\":" + blob(tags.data + nodes.data, size_t(nodes.count) * 64, size_t(nodes.count)) +
           ",\"points\":" + blob(tags.data + points.data, size_t(points.count) * 12, size_t(points.count)) +
           ",\"surfaces\":" + blob(tags.data + surface_at, size_t(surfaces) * 56, size_t(surfaces)) +
           ",\"corners\":" + blob(tags.data + corners.data, size_t(corners.count) * 24, size_t(corners.count)) +
           ",\"hulls\":" + blob(tags.data + hulls.data, size_t(hulls.count) * 4, size_t(hulls.count)) + "}";
}

std::string actor_row(Object* actor, Object* component) {
    std::string out = "\"level\":" + quoted(component->package->name()) + ",\"name\":" + quoted(names().str(actor->name)) + ",\"class\":" + quoted(names().str(actor->cls->name));
    for (const char* n : {"Location", "Rotation", "DrawScale", "DrawScale3D", "PrePivot", "bCollideActors", "bBlockActors", "bWorldGeometry", "bStatic", "bMovable", "bHidden", "bCollideComplex"})
        out += "," + quoted(n) + ":" + words(actor, n);
    out += ",\"component\":{\"class\":" + quoted(names().str(component->cls->name));
    for (const char* n : {"Translation", "Rotation", "Scale", "Scale3D", "AbsoluteTranslation", "AbsoluteRotation", "AbsoluteScale", "CollideActors", "BlockActors",
                          "BlockZeroExtent", "BlockNonZeroExtent", "CollisionRadius", "CollisionHeight"})
        out += "," + quoted(n) + ":" + words(component, n);
    return out + "}";
}

struct Levels {
    LevelCollisionWorld world;
    std::vector<Object*> components;

    Answer ask(const Row& row) {
        const Object* only = row.component >= 0 ? components.at(size_t(row.component)) : nullptr;
        LineTraceQuery query;
        const bool move = row.mode == 0;
        if (move) query.retail_move_extent = query.td_move_extent = true;  // trace_move() for TdPhysics
        else {  // me_trace::movement_hit() for a trace of a move
            query.material = true;
            query.bsp_material = (row.mode & 0x800u) != 0;
            query.simple_box = query.simple_line = !(row.mode & (0x20100u | kNoShape));
            query.complex = (row.mode & 0x20000u) != 0;
        }
        // The one who moves is the player: volumes for policemen let them through. -2 asks the BSP alone.
        query.accept = [](const void* bsp, Object* actor, Object*, CollisionSource source) {
            return *static_cast<const bool*>(bsp) ? source == CollisionSource::Bsp : !actor || !class_named(actor, "TdAIPawnBlockingVolume");
        };
        query.first_found = (row.mode & 0x200u) != 0;
        query.past_end = true;  // component_contact() follows, as in the game
        const bool bsp = row.component == -2;
        query.context = &bsp;
        if (row.mode & kBlocked) {
            Answer out{};
            out.component = -1;
            out.hit = world.ray_blocked(row.start, row.end, &query, nullptr, RayPurpose::Route, nullptr);
            return out;
        }
        CollisionHit best;
        world.line_trace(row.start, row.end, row.extent, &best, only, -2.f, move, move ? SweepContact::Blocking : SweepContact::Any, &query);
        Answer out{};
        out.hit = best.hit;
        out.component = -1;
        if (!best.hit) return out;
        out.raw = best.time;
        me_trace::component_contact(best, row.start, row.end, row.extent);
        out.time = best.time;
        out.location = best.location;
        out.normal = best.normal;
        out.inside = best.start_penetrating;
        out.source = int(best.source);
        // In the words of pc_sweep.py: the element of the mesh, the body, or the reference that a surface of the BSP holds.
        if (best.materials && best.source == CollisionSource::StaticMesh) out.material = best.section < 0 ? 0 : 0x50000000 | best.section;
        else if (best.materials && best.source != CollisionSource::Bsp) out.physical = 0x51000000 | best.materials->body;
        else if (best.materials && best.section >= 0) out.material = best.materials->list()[best.section];
        const auto at = std::find(components.begin(), components.end(), best.component);
        if (best.component && at != components.end()) out.component = int32_t(at - components.begin());
        return out;
    }

    // A box that stands still. The check of the world looks at everything; for one thing the filter lets only its actor in.
    Answer stands(const Row& row) {
        const Object* only = row.component >= 0 ? components.at(size_t(row.component))->outer : nullptr;
        const CollisionActorFilter filter = [&](const Object* actor) {
            const bool level = !actor || class_named(actor, "Level");
            return only ? actor == only : row.component == -2 ? level : level || !class_named(actor, "TdAIPawnBlockingVolume");
        };
        CollisionHit hit;
        Answer out{};
        out.component = -1;
        out.hit = world.point_check(row.start, row.extent, &hit, (row.mode & 0x20000u) != 0, &filter);
        if (!out.hit) return out;
        out.location = hit.location;
        out.normal = hit.normal;
        out.source = int(hit.source);
        const auto at = std::find(components.begin(), components.end(), hit.component);
        if (hit.component && at != components.end()) out.component = int32_t(at - components.begin());
        return out;
    }
};

}  // namespace

int main(int argc, char** argv) try {
    if (argc < 4) return std::fprintf(stderr, "host_scene OUT PACKAGE_DIR LEVEL...\n"), 2;
    const std::string out = argv[1], dir = argv[2];
    std::vector<std::string> levels(argv + 3, argv + argc), packages{"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "TdSharedContent", "TdSpContent"};
    packages.insert(packages.end(), levels.begin(), levels.end());
    Linker lk;
    std::string why;
    for (const auto& name : packages) {
        auto pkg = Package::load_file(dir + "/" + name + ".upk", &why);
        if (!pkg) throw std::runtime_error(name + ": " + why);
        lk.add_package(std::move(pkg));
    }
    if (!lk.link()) throw std::runtime_error("link");
    decltype(MeRuntime::instances) instances;
    if (!instantiate_all(lk, &instances)) throw std::runtime_error("instances");
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    instance_me_meshes(world);

    blobs.open(out + ".bin", std::ios::binary);
    std::ofstream json(out + ".json");
    Levels ours;
    std::map<Object*, size_t> meshes;
    std::map<const Object*, size_t> order;
    std::string mesh_rows, rows, bsp_rows;
    const std::unordered_set<std::string> wanted(levels.begin(), levels.end());
    for (Object* o : lk.objects()) {
        if (!o || !is_in_levels(o, wanted)) continue;
        if (class_named(o, "Level") && !(o->flags & RF_ArchetypeObject)) {
            read_order(lk, o, order);
            continue;
        }
        if (class_named(o, "Model") && class_named(o->outer, "Level")) {
            bsp_rows += (bsp_rows.empty() ? "" : ",\n") + bsp_row(o);
            continue;
        }
        if (auto* inherited = me_inherited_mesh(o)) o = inherited;
        if (!me_placed_actor(o->outer) || (o->flags & RF_ArchetypeObject)) continue;
        std::string shape;
        if (class_named(o, "StaticMeshComponent")) {
            Object* mesh = prop_object(o, "StaticMesh");
            if (!mesh || !mesh->package || mesh->export_index < 0) continue;
            const auto entry = meshes.emplace(mesh, meshes.size());
            if (entry.second) mesh_rows += (mesh_rows.empty() ? "" : ",\n") + mesh_row(lk, mesh);
            shape = "\"mesh\":" + std::to_string(entry.first->second);
        } else if (class_named(o, "BrushComponent")) {
            shape = "\"convex\":" + aggregate(o, "BrushAggGeom");
        } else continue;
        ours.components.push_back(o);
        rows += (rows.empty() ? "{" : ",\n{") + shape + "," + actor_row(o->outer, o) + "}";
    }
    std::string places;
    for (const Object* c : ours.components) {
        const auto at = order.find(c->outer);
        places += (places.empty() ? "" : ",") + (at == order.end() ? "-1" : std::to_string(at->second));
    }
    std::string named;
    for (const auto& level : levels) named += (named.empty() ? "" : ",") + quoted(level);
    json << "{\"levels\":[" << named << "],\n\"order\":[" << places << "],\n\"meshes\":[" << mesh_rows << "],\n\"bsp\":[" << bsp_rows << "],\n\"components\":[" << rows << "]}\n";
    json.close();
    blobs.close();

    LevelCollisionSourceHashes hashes;
    for (const auto& level : levels) {
        LevelCollisionIdentity id;
        const auto file = out + "." + level + ".alc";
        CollisionGeometry cook;
        auto g = std::make_unique<CollisionGeometry>();
        if (!level_collision_identity(lk, level, "", &id, &why, &hashes, 3) || !cook.cook_level_instanced(file, lk, level, id.key, id.sources, &why) ||
            !g->load_level_cooked(file, lk, id.key, id.sources, &why, 3)) throw std::runtime_error(level + ": " + why);
        g->bind_moving_brushes(lk, level);
        if (!ours.world.adopt(level, std::move(g))) throw std::runtime_error("adopt " + level);
        std::filesystem::remove(file);
        std::fprintf(stderr, "%s: %zu triangles, %zu meshes missing, %zu bad\n", level.c_str(), cook.stats().triangles, cook.stats().missing_meshes, cook.stats().bad_exports);
    }
    std::printf("ready %zu components, %zu meshes\n", ours.components.size(), meshes.size());
    std::fflush(stdout);
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream in(line);
        std::string what, from, to;
        in >> what >> from >> to;
        size_t n = 0;
        if (what == "sweep") n = answer<Row>(from, to, [&](const Row& row) { return ours.ask(row); });
        else if (what == "point") n = answer<Row>(from, to, [&](const Row& row) { return ours.stands(row); });
        else if (what == "spot") n = answer<Row>(from, to, [&](const Row& row) {
            const CollisionActorFilter filter = [](const Object* actor) { return !actor || !class_named(actor, "TdAIPawnBlockingVolume"); };
            Answer out{};
            out.location = row.start;
            out.hit = find_spot(ours.world, row.extent, (row.mode & 0x20000u) != 0, &filter, true, &out.location);
            return out;
        });
        else if (what == "cylinder") n = answer<Round>(from, to, [](const Round& r) {
            Contact c{};
            c.hit = r.point ? cylinder_point_check(r.cylinder, r.start, r.extent, &c.answer) : cylinder_line_check(r.cylinder, r.start, r.end, r.extent, &c.answer);
            return c;
        });
        else throw std::runtime_error("unknown order " + line);
        std::printf("done %zu\n", n);
        std::fflush(stdout);
    }
} catch (const std::exception& e) {
    std::fprintf(stderr, "host_scene: %s\n", e.what());
    return 1;
}
