// Host tool: resolve the scene colour grade the cooked packages apply, from
// the packages themselves. It links the level set, instantiates it, and prints
//
//   * every WorldInfo DefaultPostProcessSettings that can apply on the way,
//   * every PostProcessVolume in the loaded levels: settings, priority, world
//     box (cooked BSP brush model placed at the actor's Location) and whether
//     it contains the route,
//   * the resolved grade (highest-priority volume that contains the camera,
//     else the WorldInfo default) with the fragment programs' constants.
//
//   amr_post_grade <packages dir> [--level Pkg]... [--point X Y Z]...
//
// The default level set is the checkpoint's: Chapter1_L1_P (persistent),
// Chapter1_L1_Doctor_Ins and the volumes' Chapter1_L1_Minge_World, which the
// streaming graph loads at the checkpoint (docs/STREAMING.md).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/mesh.h"
#include "core/package.h"
#include "core/post_grade.h"
#include "core/props.h"

using namespace amr;

namespace {

const float kRoute[][3] = {
    {35915.65f, 1735.99f, 116783.00f},  // checkpoint pawn (BK 01 start)
    {35553.54f, 1739.68f, 116783.00f},  // frame 50
    {35293.42f, 1746.17f, 116783.00f},  // frame 100
    {35308.47f, 2010.48f, 116783.00f},  // frame 150
    {35113.88f, 2026.13f, 116783.00f},  // frame 200
    {34890.35f, 2052.90f, 116783.00f},  // frame 250
    {34856.17f, 2144.45f, 116783.00f},  // frame 300
    {34986.20f, 2008.56f, 116783.00f},  // frame 350
    {35262.55f, 2016.61f, 116783.00f},  // frame 400
    {35242.94f, 1629.37f, 116783.00f},  // frame 450
    {34997.95f, 1454.26f, 116783.00f},  // frame 500, stationary to 900
    {34870.0f, 2150.0f, 116880.0f},     // BK viewpoint v1 (beds)
    {35406.0f, 1700.0f, 116860.0f},     // BK viewpoint v2 (top bunk)
    {35250.0f, 2000.0f, 116830.0f},     // BK viewpoint v3 (room wide)
    {34872.0f, 1900.0f, 116800.0f},     // BK viewpoint v4 (wardrobe)
};

struct Volume {
    std::string path;
    int priority = 0;
    bool enabled = false;
    grade::SceneGrade settings;
    bool has_box = false;
    float bmin[3] = {0, 0, 0};
    float bmax[3] = {0, 0, 0};
};

bool struct_prop(Object* o, const char* name, const uint8_t** value, const Struct** type) {
    if (!o || !o->cls || !o->props) return false;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Struct || !p->ref) return false;
    *value = o->props + p->offset;
    *type = static_cast<const Struct*>(p->ref);
    return true;
}

void read_setting(const Struct* s, const uint8_t* base, const char* name, float* out, int n) {
    Property* p = s->find_prop(names().make(name));
    if (!p) return;
    const uint8_t* v = base + p->offset;
    if (p->pk == PropKind::Float) {
        std::memcpy(out, v, 4);
    } else if (p->pk == PropKind::Struct) {
        std::memcpy(out, v, size_t(4 * std::min(3, std::max(1, n))));
    }
}

void read_bool(const Struct* s, const uint8_t* base, const char* name, bool* out) {
    Property* p = s->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Bool) return;
    uint32_t w;
    std::memcpy(&w, base + p->offset, 4);
    *out = (w & p->bool_mask) != 0;
}

void read_float_prop(Object* o, const char* name, float* out) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Float) return;
    std::memcpy(out, o->props + p->offset, 4);
}

void read_int_prop(Object* o, const char* name, int* out) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p) return;
    if (p->pk == PropKind::Int) {
        std::memcpy(out, o->props + p->offset, 4);
    } else if (p->pk == PropKind::Float) {
        // APostProcessVolume::Priority is a float in this cook.
        float f;
        std::memcpy(&f, o->props + p->offset, 4);
        *out = int(f + 0.5f);
    }
}

void read_grade(const Struct* s, const uint8_t* base, grade::SceneGrade* out) {
    read_setting(s, base, "Scene_Desaturation", &out->desaturation, 1);
    read_setting(s, base, "Scene_MidTones", out->midtones, 3);
    read_setting(s, base, "Scene_HighLights", out->highlights, 3);
    read_setting(s, base, "Scene_Shadows", out->shadows, 3);
    read_setting(s, base, "Scene_InterpolationDuration", &out->interpolation, 1);
}

bool is_neutral(const grade::SceneGrade& g) {
    const float eps = 1e-6f;
    return std::fabs(g.desaturation) < eps && std::fabs(g.midtones[0] - 1) < eps &&
           std::fabs(g.midtones[1] - 1) < eps && std::fabs(g.midtones[2] - 1) < eps &&
           std::fabs(g.highlights[0] - 1) < eps && std::fabs(g.highlights[1] - 1) < eps &&
           std::fabs(g.highlights[2] - 1) < eps && std::fabs(g.shadows[0]) < eps &&
           std::fabs(g.shadows[1]) < eps && std::fabs(g.shadows[2]) < eps;
}

void print_grade(const char* label, const grade::SceneGrade& g) {
    std::printf("%s desat %.2f  mid %.2f %.2f %.2f  high %.2f %.2f %.2f  "
                "shadow %.4f %.4f %.5f  interp %.1f s%s\n",
                label, g.desaturation, g.midtones[0], g.midtones[1], g.midtones[2],
                g.highlights[0], g.highlights[1], g.highlights[2], g.shadows[0], g.shadows[1],
                g.shadows[2], g.interpolation, is_neutral(g) ? "  (neutral)" : "");
}

}  // namespace

int main(int argc, char** argv) {
    std::string dir = argc > 1 ? argv[1] : "../amr-data/packages";
    std::vector<std::string> pkgs = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI",
                                     "Kynapse", "AliceGame", "Chapter1_L1_P",
                                     "Chapter1_L1_Doctor_Ins", "Chapter1_L1_Minge_World"};
    std::vector<std::array<float, 3>> points;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--level") && i + 1 < argc) {
            pkgs.push_back(argv[++i]);
        } else if (!std::strcmp(argv[i], "--point") && i + 3 < argc) {
            points.push_back({std::stof(argv[i + 1]), std::stof(argv[i + 2]),
                              std::stof(argv[i + 3])});
            i += 3;
        } else {
            std::fprintf(stderr, "usage: %s <dir> [--level Pkg]... [--point X Y Z]...\n",
                         argv[0]);
            return 2;
        }
    }
    if (points.empty())
        for (const auto& p : kRoute) points.push_back({p[0], p[1], p[2]});

    Linker lk;
    for (const auto& name : pkgs) {
        std::string err;
        auto p = Package::load_file(dir + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    if (!lk.link()) {
        std::fprintf(stderr, "link failed\n");
        return 1;
    }
    InstanceStats st;
    if (!instantiate_all(lk, &st)) {
        std::fprintf(stderr, "instantiate failed\n");
        return 1;
    }

    std::vector<grade::SceneGrade> defaults;
    std::vector<Volume> volumes;
    for (Object* o : lk.objects()) {
        if (!o || !o->cls || !o->props) continue;
        if ((o->flags & RF_ClassDefaultObject) != 0) continue;
        const std::string cls = names().str(o->cls->name);
        if (cls == "WorldInfo") {
            const uint8_t* v = nullptr;
            const Struct* s = nullptr;
            if (!struct_prop(o, "DefaultPostProcessSettings", &v, &s)) continue;
            grade::SceneGrade g;
            read_grade(s, v, &g);
            std::printf("WorldInfo %s\n", o->path().c_str());
            print_grade("  default", g);
            if (!is_neutral(g)) defaults.push_back(g);
        } else if (cls == "PostProcessVolume") {
            Volume vol;
            vol.path = o->path();
            read_int_prop(o, "Priority", &vol.priority);
            Property* en = o->cls->find_prop(names().make("bEnabled"));
            if (en) {
                uint32_t w;
                std::memcpy(&w, o->props + en->offset, 4);
                vol.enabled = (w & en->bool_mask) != 0;
            }
            const uint8_t* v = nullptr;
            const Struct* s = nullptr;
            if (struct_prop(o, "Settings", &v, &s)) read_grade(s, v, &vol.settings);
            // The cooked brush model is local to the actor; the world box is
            // the model's vertex box placed at Location (no rotation/scale is
            // cooked for these volumes).
            float loc[3] = {0, 0, 0};
            if (o->cls->find_prop(names().make("Location"))) {
                Property* lp = o->cls->find_prop(names().make("Location"));
                if (lp && lp->pk == PropKind::Struct)
                    std::memcpy(loc, o->props + lp->offset, 12);
            }
            Property* bp = o->cls->find_prop(names().make("Brush"));
            Object* brush = bp ? *reinterpret_cast<Object* const*>(o->props + bp->offset) : nullptr;
            if (brush) {
                BspMesh mesh;
                std::string err;
                if (load_bsp(lk, brush, &mesh, &err) && !mesh.vertices.empty()) {
                    Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
                    for (const auto& vert : mesh.vertices) {
                        mn.x = std::min(mn.x, vert.pos.x);
                        mn.y = std::min(mn.y, vert.pos.y);
                        mn.z = std::min(mn.z, vert.pos.z);
                        mx.x = std::max(mx.x, vert.pos.x);
                        mx.y = std::max(mx.y, vert.pos.y);
                        mx.z = std::max(mx.z, vert.pos.z);
                    }
                    vol.has_box = true;
                    for (int k = 0; k < 3; ++k) {
                        vol.bmin[k] = mn.component(k) + loc[k];
                        vol.bmax[k] = mx.component(k) + loc[k];
                    }
                    std::printf("box %zu verts %zu tris\n", mesh.vertices.size(), mesh.triangles);
                }
            }
            volumes.push_back(std::move(vol));
        }
    }

    std::printf("\nvolumes (cooked level packages):\n");
    for (const auto& v : volumes) {
        std::printf("%s  enabled %d priority %d\n", v.path.c_str(), int(v.enabled), v.priority);
        print_grade("  settings", v.settings);
        if (v.has_box)
            std::printf("  world box %.1f %.1f %.1f .. %.1f %.1f %.1f\n", v.bmin[0], v.bmin[1],
                        v.bmin[2], v.bmax[0], v.bmax[1], v.bmax[2]);
        int inside = 0, total = 0;
        for (const auto& p : points) {
            ++total;
            if (!v.has_box) continue;
            grade::Box b;
            for (int k = 0; k < 3; ++k) {
                b.min[k] = v.bmin[k];
                b.max[k] = v.bmax[k];
            }
            if (grade::box_contains(b, p.data())) ++inside;
        }
        std::printf("  contains %d/%d route points%s\n", inside, total,
                    v.has_box ? "" : " (no cooked brush)");
    }

    // Resolve: the enabled, highest-priority volume that contains the camera,
    // else the WorldInfo default (neutral unless one of them overrides).
    grade::SceneGrade route_grade;
    const char* source = "WorldInfo default (neutral)";
    std::vector<std::string> resolved;
    for (const auto& p : points) {
        const Volume* best = nullptr;
        for (const auto& v : volumes) {
            if (!v.enabled || !v.has_box) continue;
            grade::Box b;
            for (int k = 0; k < 3; ++k) {
                b.min[k] = v.bmin[k];
                b.max[k] = v.bmax[k];
            }
            if (!grade::box_contains(b, p.data())) continue;
            if (!best || v.priority > best->priority) best = &v;
        }
        const std::string path = best ? best->path : std::string("<none>");
        if (resolved.empty() || resolved.back() != path) resolved.push_back(path);
        if (best && !resolved.empty()) {
            route_grade = best->settings;
            source = "highest-priority volume";
        }
    }
    std::printf("\nresolved along the route: %zu distinct state(s)\n", resolved.size());
    for (const auto& r : resolved) std::printf("  %s\n", r.c_str());
    print_grade(source, route_grade);

    // Fragment constants the shaders carry: gain = 1 + l*A + l^2*B with
    // A = 2*(MT-1), B = 1-2*MT+HL.
    std::printf("\nfragment constants: lw 0.2126 0.7152 0.0722, desat %.2f\n",
                route_grade.desaturation);
    for (int i = 0; i < 3; ++i) {
        const float a = 2.0f * (route_grade.midtones[i] - 1.0f);
        const float b = 1.0f - 2.0f * route_grade.midtones[i] + route_grade.highlights[i];
        std::printf("  A%d %.2f  B%d %.2f  shadow %.4f\n", i, a, i, b, route_grade.shadows[i]);
    }
    return 0;
}
