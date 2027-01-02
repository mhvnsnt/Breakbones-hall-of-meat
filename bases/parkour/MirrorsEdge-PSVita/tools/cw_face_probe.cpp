// Read-only probe for the Alice face materials discussed in BRIEF-CW.
// It links the cooked packages, then prints
//   * every cooked property of the named objects (material instances, their
//     parents and the Material expression graphs), and
//   * the mesh sections of SK_AliceL: indices, vertex UV bounds and, for every
//     section, the decoded diffuse texels its UVs actually reach.
// No rendering here; the rasteriser is tools/cw_face_render.cpp.
//
//   amr_cw_probe --packages DIR --tfc DIR [--dump Path]... [--mesh Path]
//                [--vtex DIR]
#include <sys/wait.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/package.h"
#include "core/props.h"
#include "core/skelmesh.h"
#include "core/texture.h"

using namespace amr;

namespace {

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};

struct Field {
    Property* prop = nullptr;
    int offset = 0;
};

std::string kind_of(const Property* p) { return prop_kind_name(p->pk); }

void print_value(const Property* p, const uint8_t* v, int indent, int depth, size_t limit);

// Prints one struct instance (all fields) with a name prefix. `limit` is the
// bytes available at `v`; a cooked struct whose linked layout disagrees with
// the array element stride is printed as out of bounds instead of read.
void print_struct(const Struct* s, const uint8_t* v, int indent, int depth, size_t limit) {
    if (!s || depth > 5) return;
    for (const Property* q : s->all_props) {
        if (!q) continue;
        std::printf("%*s%s [%s] = ", indent, "", names().str(q->name).c_str(),
                    kind_of(q).c_str());
        if (q->offset < 0 || size_t(q->offset) + size_t(q->size()) > limit) {
            std::printf("<beyond %zu B>", limit);
        } else {
            print_value(q, v + q->offset, indent, depth + 1, limit - size_t(q->offset));
        }
        std::printf("\n");
    }
}

std::string obj_desc(Object* o) {
    if (!o) return "None";
    std::string s = o->path();
    if (o->cls) s += "  <" + names().str(o->cls->name) + ">";
    return s;
}

void print_value(const Property* p, const uint8_t* v, int indent, int depth, size_t limit) {
    switch (p->pk) {
        case PropKind::Byte: std::printf("%u", unsigned(*v)); break;
        case PropKind::Int: {
            int32_t x;
            std::memcpy(&x, v, 4);
            std::printf("%d", x);
            break;
        }
        case PropKind::Float: {
            float f;
            std::memcpy(&f, v, 4);
            std::printf("%.6g", double(f));
            break;
        }
        case PropKind::Bool: std::printf("%d", bool_get(p, v) ? 1 : 0); break;
        case PropKind::Object:
        case PropKind::Class:
        case PropKind::Component: {
            Object* o = nullptr;
            std::memcpy(&o, v, sizeof o);
            std::printf("%s", obj_desc(o).c_str());
            break;
        }
        case PropKind::Name: {
            Name n;
            std::memcpy(&n, v, sizeof n);
            std::printf("%s", names().str(n).c_str());
            break;
        }
        case PropKind::Str: {
            ScriptArray a;
            std::memcpy(&a, v, sizeof a);
            std::printf("\"%s\"", str_get(a).c_str());
            break;
        }
        case PropKind::Struct: {
            Struct* s = prop_struct_type(p);
            std::printf("{");
            print_struct(s, v, indent + 2, depth, std::min(limit, size_t(prop_element_stride(p))));
            break;
        }
        case PropKind::Array: {
            ScriptArray a;
            std::memcpy(&a, v, sizeof a);
            Property* inner = prop_inner(p);
            const int32_t stride = prop_element_stride(p);
            std::printf("[%d/%d]", a.num, a.max);
            if (!inner || !a.data || stride <= 0 || a.num < 0) break;
            const int cap = depth <= 2 ? 24 : 4;
            // A stripped instance can carry a corrupt ScriptArray; never read
            // past its own capacity, and stop at the first element that would.
            int32_t count = a.num;
            if (a.max >= 0 && a.max < count) count = a.max;
            if (count < 0) count = 0;
            for (int32_t i = 0; i < count && i < cap; ++i) {
                const uint8_t* e = static_cast<const uint8_t*>(a.data) + size_t(i) * size_t(stride);
                std::printf("\n%*s  (%d) ", indent, "", i);
                if (inner->pk == PropKind::Struct) {
                    print_struct(prop_struct_type(inner), e, indent + 6, depth + 1,
                                 size_t(stride));
                } else {
                    print_value(inner, e, indent + 4, depth + 1, size_t(stride));
                }
            }
            if (a.num > cap) std::printf("\n%*s  ... %d more", indent, "", a.num - cap);
            break;
        }
        default: std::printf("<%s>", kind_of(p).c_str()); break;
    }
}

void dump_object(Object* o, const char* title) {
    std::printf("\n== %s ==\n%s", title, obj_desc(o).c_str());
    std::printf("\n");
    if (!o || !o->cls) return;
    std::printf("props_size %d\n", o->cls->props_size);
    if (!o->props) {
        std::printf("  (no property storage)\n");
        return;
    }
    for (const Property* p : o->cls->all_props) {
        if (!p) continue;
        std::printf("  %-34s [%s] = ", names().str(p->name).c_str(), kind_of(p).c_str());
        print_value(p, o->props + p->offset, 0, 0, size_t(o->cls->props_size));
        std::printf("\n");
    }
}

// Walks a material object's chain: the object, its parent, and every
// expression object a Material references (plus each expression's referenced
// objects), so a stripped or non-texture graph is still visible.
void dump_material_chain(Object* o, int max_depth) {
    for (Object* m = o; m && max_depth-- > 0;) {
        dump_object(m, "material");
        Property* parent = m->cls ? m->cls->find_prop(names().make("Parent")) : nullptr;
        if (parent) {
            Object* p = nullptr;
            std::memcpy(&p, m->props + parent->offset, sizeof p);
            if (p) {
                m = p;
                continue;
            }
        }
        // Material: print the expression objects.
        Property* expr = m->cls ? m->cls->find_prop(names().make("Expressions")) : nullptr;
        if (expr && expr->pk == PropKind::Array) {
            ScriptArray a;
            std::memcpy(&a, m->props + expr->offset, sizeof a);
            const int32_t stride = prop_element_stride(expr);
            if (a.data && stride > 0) {
                for (int32_t i = 0; i < a.num; ++i) {
                    Object* e = nullptr;
                    std::memcpy(&e, static_cast<const uint8_t*>(a.data) + size_t(i) * size_t(stride),
                                sizeof e);
                    if (!e) continue;
                    char title[64];
                    std::snprintf(title, sizeof title, "expression %d", i);
                    dump_object(e, title);
                }
            }
        }
        break;
    }
}

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

bool load_image(Object* texture, TextureCacheSet& caches, int max_dim, Image* out,
                std::string* error) {
    TextureData data;
    if (!load_texture(texture, caches, max_dim, &data, error)) return false;
    for (const TextureMip& mip : data.mips) {
        std::vector<uint8_t> rgba;
        if (!decode_texture_mip(mip, data.format, &rgba, error)) continue;
        out->w = mip.width;
        out->h = mip.height;
        out->rgba = std::move(rgba);
        return true;
    }
    return false;
}

void sample(const Image& img, float u, float v, uint8_t out[4]) {
    const float fu = u - std::floor(u);
    const float fv = v - std::floor(v);
    int x = int(fu * float(img.w));
    int y = int(fv * float(img.h));
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= img.w) x = img.w - 1;
    if (y >= img.h) y = img.h - 1;
    const uint8_t* p = &img.rgba[(size_t(y) * size_t(img.w) + size_t(x)) * 4];
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
    out[3] = p[3];
}

void dump_vtex(const std::string& path) {
    TextureData tex;
    std::string err;
    if (!read_vita_texture(path, &tex, &err)) {
        std::printf("vtex %s: %s\n", path.c_str(), err.c_str());
        return;
    }
    std::printf("\n== vtex %s ==\n", path.c_str());
    std::printf("  format %s %dx%d srgb %d mips %zu\n", texture_format_name(tex.format), tex.width,
                tex.height, tex.srgb ? 1 : 0, tex.mips.size());
    size_t bytes = 0;
    for (size_t i = 0; i < tex.mips.size(); ++i) {
        std::printf("    mip %zu %dx%d %zu B\n", i, tex.mips[i].width, tex.mips[i].height,
                    tex.mips[i].data.size());
        bytes += tex.mips[i].data.size();
    }
    std::printf("  level bytes %zu\n", bytes);
    if (!tex.mips.empty()) {
        std::vector<uint8_t> rgba;
        if (decode_texture_mip(tex.mips[0], tex.format, &rgba, &err)) {
            size_t n = size_t(tex.mips[0].width) * size_t(tex.mips[0].height);
            size_t opaque = 0, zero_alpha = 0;
            unsigned long long r = 0, g = 0, b = 0, a = 0;
            for (size_t i = 0; i < n; ++i) {
                const uint8_t* p = &rgba[i * 4];
                if (p[3] == 0) ++zero_alpha;
                if (p[3] >= 128) ++opaque;
                r += p[0];
                g += p[1];
                b += p[2];
                a += p[3];
            }
            std::printf("  base rgba mean %.1f %.1f %.1f a %.1f; alpha0 %.2f%% alpha>=128 %.2f%%\n",
                        double(r) / double(n), double(g) / double(n), double(b) / double(n),
                        double(a) / double(n), 100.0 * double(zero_alpha) / double(n),
                        100.0 * double(opaque) / double(n));
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string packages = "../amr-data/packages";
    std::string tfc = "../mac-run/game/AliceGame/CookedXenon";
    std::string mesh_path;
    std::string vtex_dir;
    std::vector<std::string> dumps;
    std::vector<std::string> exports;
    std::string find;
    std::vector<std::string> texdumps;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") packages = next();
        else if (a == "--tfc") tfc = next();
        else if (a == "--dump") dumps.push_back(next());
        else if (a == "--mesh") mesh_path = next();
        else if (a == "--vtex") vtex_dir = next();
        else if (a == "--find") find = next();
        else if (a == "--export-info") exports.push_back(next());
        else if (a == "--tex") texdumps.push_back(next());
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    Linker lk;
    for (const char* name : kBasePackages) {
        const std::string path = packages + "/" + name + ".upk";
        std::string err;
        auto p = Package::load_file(path, Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);

    // A cooked instance whose tagged layout disagrees with the linked struct can
    // hold a corrupt array; dump each object in a child so one bad object ends
    // that dump instead of the tool.
    for (const std::string& path : dumps) {
        std::fflush(stdout);
        const pid_t pid = fork();
        if (pid == 0) {
            dump_material_chain(lk.find(path), 4);
            std::fflush(stdout);
            _exit(0);
        }
        int status = 0;
        if (pid > 0 && waitpid(pid, &status, 0) == pid && !WIFEXITED(status))
            std::printf("  (dump of %s stopped by signal %d)\n", path.c_str(),
                        WIFSIGNALED(status) ? WTERMSIG(status) : -1);
    }

    for (const std::string& path : texdumps) {
        Object* o = lk.find(path);
        std::printf("\n== texture %s ==\n", path.c_str());
        if (!o) {
            std::printf("  not found\n");
            continue;
        }
        TextureCacheSet caches(tfc);
        TextureData td;
        std::string terr;
        if (!load_texture(o, caches, 0, &td, &terr)) {
            std::printf("  load failed: %s\n", terr.c_str());
            continue;
        }
        std::printf("  class %s format %s %dx%d srgb %d stored mips %zu first_mip %d "
                    "tail_base %d\n",
                    td.class_name.c_str(), texture_format_name(td.format), td.width, td.height,
                    td.srgb ? 1 : 0, td.mips.size(), td.first_mip, td.mip_tail_base_idx);
        for (size_t i = 0; i < td.mips.size(); ++i) {
            std::vector<uint8_t> rgba;
            std::string derr;
            const TextureMip& m = td.mips[i];
            if (!decode_texture_mip(m, td.format, &rgba, &derr)) {
                std::printf("    mip %zu %dx%d %zu B decode failed: %s\n", i, m.width, m.height,
                            m.data.size(), derr.c_str());
                continue;
            }
            const size_t n = size_t(m.width) * size_t(m.height);
            unsigned long long r = 0, g = 0, b = 0, a = 0;
            size_t zero_alpha = 0;
            for (size_t k = 0; k < n; ++k) {
                const uint8_t* px = &rgba[k * 4];
                r += px[0]; g += px[1]; b += px[2]; a += px[3];
                if (px[3] == 0) ++zero_alpha;
            }
            std::printf("    mip %zu %dx%d %zu B mean %.1f %.1f %.1f a %.1f alpha0 %.2f%%\n", i,
                        m.width, m.height, m.data.size(), double(r) / double(n),
                        double(g) / double(n), double(b) / double(n), double(a) / double(n),
                        100.0 * double(zero_alpha) / double(n));
        }
    }

    for (const std::string& path : exports) {
        Object* o = lk.find(path);
        if (!o || !o->package || o->export_index < 0) {
            std::printf("\n== export %s: not an export ==\n", path.c_str());
            continue;
        }
        const Package& pkg = *o->package;
        const ExportEntry& e = pkg.exports()[size_t(o->export_index)];
        std::printf("\n== export %s ==\n  class %s serial_offset %d serial_size %d "
                    "object_flags 0x%llx\n",
                    path.c_str(),
                    pkg.class_name_of_export(size_t(o->export_index)).c_str(), e.serial_offset,
                    e.serial_size, (unsigned long long)e.object_flags);
    }
    for (const std::string& path : texdumps) {
        Object* o = lk.find(path);
        std::printf("\n== texture %s ==\n", path.c_str());
        if (!o) {
            std::printf("  not found\n");
            continue;
        }
        TextureCacheSet caches(tfc);
        TextureData td;
        std::string terr;
        if (!load_texture(o, caches, 0, &td, &terr)) {
            std::printf("  load failed: %s\n", terr.c_str());
            continue;
        }
        std::printf("  class %s format %s %dx%d srgb %d stored mips %zu first_mip %d "
                    "tail_base %d\n",
                    td.class_name.c_str(), texture_format_name(td.format), td.width, td.height,
                    td.srgb ? 1 : 0, td.mips.size(), td.first_mip, td.mip_tail_base_idx);
        for (size_t i = 0; i < td.mips.size(); ++i) {
            std::vector<uint8_t> rgba;
            std::string derr;
            const TextureMip& m = td.mips[i];
            if (!decode_texture_mip(m, td.format, &rgba, &derr)) {
                std::printf("    mip %zu %dx%d %zu B decode failed: %s\n", i, m.width, m.height,
                            m.data.size(), derr.c_str());
                continue;
            }
            const size_t n = size_t(m.width) * size_t(m.height);
            unsigned long long r = 0, g = 0, b = 0, a = 0;
            size_t zero_alpha = 0;
            for (size_t k = 0; k < n; ++k) {
                const uint8_t* px = &rgba[k * 4];
                r += px[0]; g += px[1]; b += px[2]; a += px[3];
                if (px[3] == 0) ++zero_alpha;
            }
            std::printf("    mip %zu %dx%d %zu B mean %.1f %.1f %.1f a %.1f alpha0 %.2f%%\n", i,
                        m.width, m.height, m.data.size(), double(r) / double(n),
                        double(g) / double(n), double(b) / double(n), double(a) / double(n),
                        100.0 * double(zero_alpha) / double(n));
        }
    }

    for (const std::string& path : exports) {
        Object* o = lk.find(path);
        if (!o || !o->package || o->export_index < 0) continue;
        const Package& pkg = *o->package;
        const ExportEntry& e = pkg.exports()[size_t(o->export_index)];
        std::vector<uint8_t> body(size_t(std::max(0, e.serial_size)));
        if (body.empty() || !pkg.read_range(uint64_t(e.serial_offset), body.data(), body.size()))
            continue;
        int tokens = 0;
        for (size_t i = 0; i + 3 < body.size(); ++i) {
            const uint32_t v = uint32_t(body[i]) | (uint32_t(body[i + 1]) << 8) |
                               (uint32_t(body[i + 2]) << 16) | (uint32_t(body[i + 3]) << 24);
            if (v == 0xFFFF0300u || v == 0xFFFE0300u || v == 0xFFFF0200u || v == 0xFFFE0200u) {
                if (tokens < 12) std::printf("  shader token 0x%08x at +%zu\n", v, i);
                ++tokens;
            }
        }
        std::printf("  %s body bytes %zu, shader token hits %d\n", path.c_str(), body.size(),
                    tokens);
    }

    if (!find.empty()) {
        std::printf("\n== objects matching \"%s\" ==\n", find.c_str());
        int shown = 0;
        for (Object* o : lk.objects()) {
            if (!o) continue;
            const std::string path = o->path();
            if (path.find(find) == std::string::npos) continue;
            std::printf("  %s\n", obj_desc(o).c_str());
            if (++shown > 400) {
                std::printf("  ... truncated\n");
                break;
            }
        }
    }

    if (!mesh_path.empty()) {
        Object* mesh_object = lk.find(mesh_path);
        SkelMesh mesh;
        std::string err;
        if (!mesh_object || !load_skeletal_mesh(lk, mesh_object, &mesh, &err)) {
            std::fprintf(stderr, "mesh %s: %s\n", mesh_path.c_str(), err.c_str());
            return 1;
        }
        TextureCacheSet caches(tfc);
        std::vector<Image> images(mesh.materials.size());
        for (size_t i = 0; i < mesh.materials.size(); ++i) {
            MaterialInfo info = resolve_material(lk, mesh.materials[i]);
            std::printf("\n== section material %zu ==\n  %s\n  blend %s -> %s, two_sided %d, "
                        "uv %.3f %.3f, rule %s\n",
                        i, info.name.c_str(), material_blend_name(info.blend),
                        info.texture_name.empty() ? "no texture" : info.texture_name.c_str(),
                        info.two_sided ? 1 : 0, double(info.uv_scale[0]),
                        double(info.uv_scale[1]), info.rule.c_str());
            if (info.texture) {
                std::string terr;
                if (load_image(info.texture, caches, 0, &images[i], &terr)) {
                    std::printf("  texture %dx%d\n", images[i].w, images[i].h);
                } else {
                    std::printf("  texture decode failed: %s\n", terr.c_str());
                }
                TextureData td;
                if (load_texture(info.texture, caches, 0, &td, &terr)) {
                    std::printf("  format %s srgb %d stored mips %zu first_mip %d\n",
                                texture_format_name(td.format), td.srgb ? 1 : 0, td.mips.size(),
                                td.first_mip);
                    size_t bytes = 0;
                    for (const TextureMip& m : td.mips) bytes += m.data.size();
                    std::printf("  stored bytes %zu\n", bytes);
                }
            }
        }
        for (size_t si = 0; si < mesh.sections.size(); ++si) {
            const SkelSection& sec = mesh.sections[si];
            if (sec.material_index < 0 || size_t(sec.material_index) >= mesh.materials.size())
                continue;
            const Image& img = images[size_t(sec.material_index)];
            float umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f;
            unsigned long long r = 0, g = 0, b = 0, a = 0;
            size_t n = 0, below = 0, visited = 0;
            std::vector<char> seen;
            for (uint32_t i = 0; i + 2 < sec.index_count; i += 3) {
                for (int k = 0; k < 3; ++k) {
                    const uint32_t vi = mesh.indices[sec.first_index + i + uint32_t(k)];
                    if (vi >= mesh.vertices.size()) continue;
                    const SkelVertex& sv = mesh.vertices[vi];
                    umin = std::min(umin, sv.u); umax = std::max(umax, sv.u);
                    vmin = std::min(vmin, sv.v); vmax = std::max(vmax, sv.v);
                    ++visited;
                    if (img.w <= 0) continue;
                    uint8_t t[4];
                    sample(img, sv.u, sv.v, t);
                    r += t[0]; g += t[1]; b += t[2]; a += t[3];
                    if (t[3] < 128) ++below;
                    ++n;
                }
            }
            std::printf("\n== section %zu (material %d %s) ==\n", si, sec.material_index,
                        mesh.materials[size_t(sec.material_index)]
                            ? names().str(mesh.materials[size_t(sec.material_index)]->name).c_str()
                            : "?");
            std::printf("  first_index %u indices %u triangles %u, uv u %.4f..%.4f v %.4f..%.4f\n",
                        sec.first_index, sec.index_count, sec.index_count / 3, double(umin),
                        double(umax), double(vmin), double(vmax));
            if (n) {
                std::printf("  corner texels %zu: mean %.1f %.1f %.1f a %.1f; a<128 %.2f%%\n",
                            n, double(r) / double(n), double(g) / double(n), double(b) / double(n),
                            double(a) / double(n), 100.0 * double(below) / double(n));
            }
            // Bind-space geometry along the bind facing axis (+Y, docs/SKELETAL).
            double cx = 0, cy = 0, cz = 0, ymin = 1e30, ymax = -1e30;
            size_t vn = 0;
            for (uint32_t i = 0; i + 2 < sec.index_count; i += 3) {
                for (int k = 0; k < 3; ++k) {
                    const uint32_t vi = mesh.indices[sec.first_index + i + uint32_t(k)];
                    if (vi >= mesh.vertices.size()) continue;
                    const Vec3& p = mesh.vertices[vi].pos;
                    cx += p.x; cy += p.y; cz += p.z;
                    ymin = std::min(ymin, double(p.y));
                    ymax = std::max(ymax, double(p.y));
                    ++vn;
                }
            }
            if (vn)
                std::printf("  bind centroid (%.2f %.2f %.2f), y %.2f..%.2f\n", cx / double(vn),
                            cy / double(vn), cz / double(vn), ymin, ymax);
            (void)seen;
        }
    }

    if (!vtex_dir.empty()) {
        for (const char* name : {"AliceW_Eye_DM", "AliceL_Skin_DM", "AliceL_Cloth_DM"}) {
            dump_vtex(vtex_dir + "/" + name + ".vtex");
        }
    }
    return 0;
}
