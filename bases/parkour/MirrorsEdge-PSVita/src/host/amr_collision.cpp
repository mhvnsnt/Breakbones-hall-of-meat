// Host collision report: loads the level packages, builds the collision world
// and validates it with the PlayerStart/PathNode probes.
//
//   amr_collision <packages-dir> [Level...] [--obj DIR]
//
// The level packages are read whole (Package::Mode::kWhole) so the cooked
// native tails (BSP, kDOP, UPolys, collection matrices) are available. The
// engine packages are loaded with their default loader for linking and for the
// instance properties the level actors need.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

#if defined(__APPLE__)
#include <sys/resource.h>
#endif

#include "core/collision.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/package.h"
#include "core/props.h"

using namespace amr;

namespace {

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};

bool file_exists(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool class_named(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}

Vec3 object_vec(Object* o, const char* name, const Vec3& def) {
    if (!o || !o->cls || !o->props) return def;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Struct || p->size() < 12) return def;
    const uint8_t* v = o->props + p->offset;
    return Vec3{*(const float*)v, *(const float*)(v + 4), *(const float*)(v + 8)};
}

std::string object_name(const Object* o) { return o ? o->path() : std::string("None"); }

double peak_rss_mb() {
#if defined(__APPLE__)
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) return double(ru.ru_maxrss) / (1024.0 * 1024.0);
#endif
    return 0.0;
}

void print_hit(const CollisionHit& h, const Vec3& start, const Vec3& dir) {
    (void)dir;
    if (!h.hit) {
        std::printf("miss");
        return;
    }
    const float dist = std::sqrt((h.location.x - start.x) * (h.location.x - start.x) +
                                 (h.location.y - start.y) * (h.location.y - start.y) +
                                 (h.location.z - start.z) * (h.location.z - start.z));
    std::printf("%.2f units (t %.4f, at %.2f %.2f %.2f, n %.2f %.2f %.2f, %s %s)", double(dist),
                double(h.time), double(h.location.x), double(h.location.y),
                double(h.location.z), double(h.normal.x), double(h.normal.y),
                double(h.normal.z), collision_source_name(h.source),
                object_name(h.component ? h.component : h.actor).c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <packages-dir> [Level...] [--obj DIR]\n", argv[0]);
        return 2;
    }
    const std::string dir = argv[1];
    std::vector<std::string> levels;
    std::string obj_dir;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--obj") && i + 1 < argc) obj_dir = argv[++i];
        else levels.emplace_back(argv[i]);
    }
    if (levels.empty()) {
        levels = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    }

    const auto t_load0 = std::chrono::steady_clock::now();
    Linker lk;
    int packages = 0;
    for (const char* name : kBasePackages) {
        const std::string path = dir + "/" + name + ".upk";
        if (!file_exists(path)) continue;
        std::string err;
        auto p = Package::load_file(path, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
        ++packages;
    }
    std::unordered_set<std::string> level_set(levels.begin(), levels.end());
    for (const std::string& name : levels) {
        std::string err;
        auto p = Package::load_file(dir + "/" + name + ".upk", Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
        ++packages;
    }
    const auto t_load1 = std::chrono::steady_clock::now();
    lk.link();
    const auto t_link1 = std::chrono::steady_clock::now();
    InstanceStats inst;
    instantiate_all(lk, &inst);
    const auto t_inst1 = std::chrono::steady_clock::now();

    std::printf("packages %d (levels %zu, base %d); load %.1f ms, link %.1f ms, instantiate %.1f ms\n",
                packages, levels.size(), packages - int(levels.size()),
                std::chrono::duration<double, std::milli>(t_load1 - t_load0).count(),
                std::chrono::duration<double, std::milli>(t_link1 - t_load1).count(),
                std::chrono::duration<double, std::milli>(t_inst1 - t_link1).count());

    CollisionGeometry geometry;
    std::string build_error;
    const auto t_build0 = std::chrono::steady_clock::now();
    if (!geometry.build(lk, levels, &build_error)) {
        std::fprintf(stderr, "build: %s\n", build_error.c_str());
        return 1;
    }
    const auto t_build1 = std::chrono::steady_clock::now();
    const CollisionStats& s = geometry.stats();
    std::printf("collision: %zu triangles (%zu bsp, %zu brush, %zu mesh, %zu convex, %zu box, "
                "%zu sphere); %zu bsp models, %zu brush models, %zu mesh instances, %zu hulls; "
                "%zu BVH nodes\n",
                s.triangles, s.bsp_triangles, s.brush_triangles, s.mesh_triangles,
                s.convex_triangles, s.box_triangles, s.sphere_triangles, s.bsp_models,
                s.brush_models, s.mesh_instances, s.convex_hulls, s.bvh_nodes);
    std::printf("build %.1f ms; structure %.2f MB; peak RSS %.1f MB; %zu bad exports, %zu missing meshes\n",
                std::chrono::duration<double, std::milli>(t_build1 - t_build0).count(),
                double(s.bytes) / (1024.0 * 1024.0), peak_rss_mb(), s.bad_exports,
                s.missing_meshes);
    std::printf("  vertices %zu (%.2f MB), triangles %zu (%.2f MB), order %.2f MB, "
                "BVH %zu nodes/%zu leaves (%.2f MB), groups %zu (%.2f MB)\n",
                s.vertices, double(s.vertex_bytes) / (1024.0 * 1024.0), s.triangles,
                double(s.triangle_bytes) / (1024.0 * 1024.0),
                double(s.order_bytes) / (1024.0 * 1024.0), s.bvh_nodes, s.bvh_leaves,
                double(s.bvh_bytes) / (1024.0 * 1024.0), s.groups,
                double(s.group_bytes) / (1024.0 * 1024.0));
    if (!geometry.notes().empty()) {
        std::printf("notes:\n");
        for (const std::string& n : geometry.notes()) std::printf("  | %s\n", n.c_str());
    }

    // Find the PlayerStart and all navigation points.
    Object* player_start = nullptr;
    std::vector<Object*> nav;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !level_set.count(o->package->name())) continue;
        if (class_named(o, "PlayerStart")) {
            if (!player_start || names().str(o->name) == "PlayerStart_0") player_start = o;
            nav.push_back(o);
        } else if (class_named(o, "PathNode")) {
            nav.push_back(o);
        } else if (class_named(o, "NavigationPoint")) {
            nav.push_back(o);
        }
    }
    std::sort(nav.begin(), nav.end(), [](Object* a, Object* b) { return a->path() < b->path(); });
    nav.erase(std::unique(nav.begin(), nav.end()), nav.end());
    if (!player_start) {
        std::fprintf(stderr, "no PlayerStart in the level packages\n");
        return 1;
    }
    const Vec3 start = object_vec(player_start, "Location", Vec3{36633.0f, 2159.0f, 116785.54f});
    std::printf("\nPlayerStart %s at (%.2f %.2f %.2f)\n", object_name(player_start).c_str(),
                double(start.x), double(start.y), double(start.z));

    const Vec3 down{0, 0, -1};
    const Vec3 down_end{start.x, start.y, start.z - 4000.0f};
    const CollisionHit floor = geometry.line_trace(start, down_end, Vec3{0, 0, 0});
    std::printf("downward ray: ");
    print_hit(floor, start, down);
    if (floor.hit)
        std::printf("; floor gap %.2f\n", double(start.z - floor.location.z));
    else
        std::printf("\n");

    std::printf("\nnavigation points (%zu):\n", nav.size());
    int nav_hits = 0;
    for (Object* o : nav) {
        const Vec3 p = object_vec(o, "Location", Vec3{0, 0, 0});
        const Vec3 end{p.x, p.y, p.z - 20000.0f};
        const CollisionHit h = geometry.line_trace(p, end, Vec3{0, 0, 0});
        if (h.hit) ++nav_hits;
        std::printf("  %-52s at (%10.1f %10.1f %10.1f): ", object_name(o).c_str(), double(p.x),
                    double(p.y), double(p.z));
        if (h.hit)
            std::printf("floor %.2f below (%s)\n", double(p.z - h.location.z),
                        object_name(h.component ? h.component : h.actor).c_str());
        else
            std::printf("no floor within 20000\n");
    }
    std::printf("navigation points with a floor: %d/%zu (%.0f%%)\n", nav_hits, nav.size(),
                nav.empty() ? 0.0 : 100.0 * double(nav_hits) / double(nav.size()));

    std::printf("\nhorizontal rays from PlayerStart_0 (2000 units):\n");
    static const char* const kNames[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    for (int i = 0; i < 8; ++i) {
        const double angle = 2.0 * 3.1415926535897932 * double(i) / 8.0;
        const Vec3 dir{float(std::cos(angle)), float(std::sin(angle)), 0.0f};
        const Vec3 end{start.x + dir.x * 2000.0f, start.y + dir.y * 2000.0f, start.z};
        const CollisionHit h = geometry.line_trace(start, end, Vec3{0, 0, 0});
        std::printf("  %-2s ", kNames[i]);
        print_hit(h, start, dir);
        std::printf("\n");
    }

    if (!obj_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(obj_dir, ec);
        const std::string path = obj_dir + "/collision.obj";
        if (geometry.write_obj(path))
            std::printf("\nwrote %s (%zu triangles)\n", path.c_str(), geometry.triangle_count());
        else
            std::printf("\ncould not write %s\n", path.c_str());
    }
    return 0;
}
