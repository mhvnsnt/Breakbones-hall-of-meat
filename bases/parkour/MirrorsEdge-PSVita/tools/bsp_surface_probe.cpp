// Host diagnostic: print the cooked BSP surface texture basis.
//
// The scene converter turns a surface into UVs as
//   u = dot(P - Base, TextureU) / 128
// where 128 is a guessed divisor. This tool prints, per used surface, the
// material, the raw vectors and the world-space size of one texture tile that
// the current code produces, so the scale can be compared with the art.
//
//   amr_bsp_surface_probe <package-dir> <Pkg>... [--material SUBSTR]
//
// Nothing here renders; it only decodes the cooked data.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/package.h"
#include "core/props.h"

using namespace amr;

namespace {

inline bool in_range(size_t pos, size_t need, size_t size) {
    return pos <= size && need <= size - pos;
}
inline uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline int32_t bei32(const uint8_t* p) { return int32_t(be32(p)); }
inline float bef32(const uint8_t* p) {
    const uint32_t v = be32(p);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

struct Bulk {
    int32_t elem_size = 0;
    int32_t count = 0;
    size_t data = 0;
    size_t end = 0;
};

bool read_bulk(const uint8_t* d, size_t n, size_t pos, Bulk* b) {
    if (!in_range(pos, 8, n)) return false;
    b->elem_size = bei32(d + pos);
    b->count = bei32(d + pos + 4);
    b->data = pos + 8;
    if (b->elem_size <= 0 || b->count < 0) return false;
    const uint64_t bytes = uint64_t(b->elem_size) * uint64_t(b->count);
    if (b->data > n || bytes > size_t(n - b->data)) return false;
    b->end = b->data + size_t(bytes);
    return true;
}

bool native_tail(const Package& pkg, size_t export_index, std::vector<uint8_t>* owned,
                 size_t* tail, const uint8_t** data, size_t* size) {
    const auto& ex = pkg.exports()[export_index];
    Reader r = pkg.export_reader(export_index);
    if (!r.ok() || r.size() == 0) return false;
    if (r.loaded() < r.size()) {
        owned->resize(r.size());
        if (!pkg.read_range(uint64_t(ex.serial_offset), owned->data(), owned->size())) return false;
        r = Reader(owned->data(), owned->size(), true);
    }
    const uint8_t* d = r.data();
    const size_t n = r.size();
    size_t base = 0;
    if (ex.object_flags & RF_HasStack) {
        if (!in_range(0, 22, n)) return false;
        const int32_t node = bei32(d);
        const int32_t count = bei32(d + 18);
        base = 22;
        if (count < 0 || count > 4096 || !in_range(base, size_t(count) * 12, n)) return false;
        base += size_t(count) * 12;
        if (node != 0) base += 4;
    }
    if (!in_range(base, 4, n)) return false;
    base += 4;
    const size_t offsets[] = {0, 4, 8, 12, 16};
    const size_t tries = ex.outer > 0 ? 5 : 1;
    size_t best_end = 0;
    size_t best_score = 0;
    for (size_t k = 0; k < tries; ++k) {
        size_t start = base + offsets[k];
        if (start > n) continue;
        Reader tr(d, n, true);
        tr.seek(start);
        size_t tags = 0;
        bool ended = false;
        for (int guard = 0; guard < 65536; ++guard) {
            const Name name = pkg.read_name(tr);
            if (!tr.ok()) break;
            if (name.none() && name.number == 0) {
                ended = true;
                break;
            }
            const Name type = pkg.read_name(tr);
            if (!tr.ok()) break;
            const int32_t tsize = tr.i32();
            tr.i32();
            if (!tr.ok()) break;
            if (type == names().make("StructProperty")) {
                pkg.read_name(tr);
            } else if (type == names().make("BoolProperty")) {
                tr.u8();
            } else if (type == names().make("ByteProperty")) {
                pkg.read_name(tr);
            }
            if (!tr.ok() || tsize < 0) break;
            tr.skip(size_t(tsize));
            if (!tr.ok()) break;
            ++tags;
        }
        const size_t score = tags + (ended ? 1 : 0);
        if (ended && score > best_score) {
            best_score = score;
            best_end = tr.pos();
        }
    }
    if (!best_score) return false;
    *tail = best_end;
    *data = d;
    *size = n;
    return true;
}

bool class_is(const Object* o, const char* cls) {
    if (!o || !o->cls) return false;
    const Name want = names().make(cls);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}

float len3(float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "usage: %s <package-dir> <Pkg>... [--material SUBSTR]\n",
                     argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    std::vector<std::string> pkgs;
    std::string filter;
    std::string list_filter;
    std::string graph_filter;
    bool list_materials = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--material") && i + 1 < argc)
            filter = argv[++i];
        else if (!std::strcmp(argv[i], "--materials") && i + 1 < argc) {
            list_materials = true;
            list_filter = argv[++i];
        } else if (!std::strcmp(argv[i], "--graph") && i + 1 < argc)
            graph_filter = argv[++i];
        else
            pkgs.push_back(argv[i]);
    }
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
    lk.link();
    if (list_materials) {
        InstanceStats st;
        instantiate_all(lk, &st);
        for (Object* o : lk.objects()) {
            if (!o || !o->cls || !o->props) continue;
            const std::string n = names().str(o->name);
            if (n.find(list_filter) == std::string::npos) continue;
            std::printf("%s (%s)\n", n.c_str(), names().str(o->cls->name).c_str());
            Property* parent = o->cls->find_prop(names().make("Parent"));
            if (parent && parent->pk == PropKind::Object) {
                Object* par = nullptr;
                std::memcpy(&par, o->props + parent->offset, sizeof par);
                std::printf("  Parent %s\n", par ? names().str(par->name).c_str() : "None");
            }
            Property* p = o->cls->find_prop(names().make("ScalarParameterValues"));
            if (!p || p->pk != PropKind::Array) { std::printf("  (no scalar array)\n"); continue; }
            Property* inner = prop_inner(p);
            Struct* ss = inner ? prop_struct_type(inner) : nullptr;
            const int32_t stride = inner ? prop_element_stride(inner) : 0;
            ScriptArray* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
            if (!ss || stride <= 0 || !a || !a->data) { std::printf("  (empty)\n"); continue; }
            Property* np = nullptr;
            Property* vp = nullptr;
            for (Property* q : ss->all_props) {
                if (q->name == names().make("ParameterName")) np = q;
                if (q->name == names().make("ParameterValue")) vp = q;
            }
            for (int32_t i = 0; i < a->num && np && vp; ++i) {
                const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
                Name pn;
                std::memcpy(&pn, e + np->offset, sizeof pn);
                float v = 0;
                std::memcpy(&v, e + vp->offset, 4);
                std::printf("  %-24s %g\n", names().str(pn).c_str(), double(v));
            }
        }
        return 0;
    }
    InstanceStats ist;
    instantiate_all(lk, &ist);
    if (!graph_filter.empty()) {
        for (Object* m : lk.objects()) {
            if (!m || !m->cls || !m->props) continue;
            const std::string mn = names().str(m->name);
            if (mn.find(graph_filter) == std::string::npos) continue;
            Property* ep = m->cls->find_prop(names().make("Expressions"));
            if (!ep || ep->pk != PropKind::Array) continue;
            ScriptArray* ea = reinterpret_cast<ScriptArray*>(m->props + ep->offset);
            if (!ea || !ea->data) continue;
            Object* const* ex = reinterpret_cast<Object* const*>(ea->data);
            std::printf("== %s: %d expressions\n", m->path().c_str(), ea->num);
            for (int i = 0; i < ea->num; ++i) {
                Object* e = ex[i];
                if (!e) continue;
                std::string cls = e->cls ? names().str(e->cls->name) : "?";
                std::printf("  %3d %-46s", i, cls.c_str());
                for (const char* in : {"A", "B", "C"}) {
                    Property* q = e->cls->find_prop(names().make(in));
                    if (q && q->pk == PropKind::Int && e->props) {
                        int32_t v = 0;
                        std::memcpy(&v, e->props + q->offset, 4);
                        std::printf(" %s=%d", in, v);
                    }
                }
                Property* np = e->cls->find_prop(names().make("ParameterName"));
                if (np && np->pk == PropKind::Name && e->props) {
                    Name n;
                    std::memcpy(&n, e->props + np->offset, sizeof n);
                    std::printf(" [%s]", names().str(n).c_str());
                }
                std::printf("\n");
            }
        }
        return 0;
    }
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !class_is(o, "Model") || !o->outer ||
            !class_is(o->outer, "Level"))
            continue;
        std::vector<uint8_t> owned;
        const uint8_t* d = nullptr;
        size_t n = 0;
        size_t pos = 0;
        if (!native_tail(*o->package, size_t(o->export_index), &owned, &pos, &d, &n)) {
            std::fprintf(stderr, "%s: no native tail\n", names().str(o->name).c_str());
            continue;
        }
        size_t p = pos + 28;
        Bulk vectors, points, nodes;
        if (!read_bulk(d, n, p, &vectors) || !read_bulk(d, n, vectors.end, &points) ||
            !read_bulk(d, n, points.end, &nodes)) {
            std::fprintf(stderr, "bad bulk data\n");
            continue;
        }
        p = nodes.end + 4;  // Polys object ref
        const int32_t surface_count = bei32(d + p);
        p += 4;
        std::printf("model %s: %d surfaces, %d vectors, %d points\n",
                    names().str(o->name).c_str(), surface_count, vectors.count, points.count);
        Bulk verts{};
        const size_t verts_pos = p + size_t(surface_count) * 60;
        read_bulk(d, n, verts_pos, &verts);
        std::vector<int> used(size_t(surface_count > 0 ? surface_count : 0), 0);
        std::vector<float> cx(size_t(surface_count > 0 ? surface_count : 0), 0), cy(cx.size(), 0),
            cz(cx.size(), 0);
        std::vector<float> sx(cx.size(), 0), sy(cx.size(), 0), sz(cx.size(), 0);
        for (int32_t ni = 0; ni < nodes.count; ++ni) {
            const uint8_t* node = d + nodes.data + size_t(ni) * 64;
            const int32_t is = bei32(node + 20);
            if (is >= 0 && is < surface_count) {
                ++used[size_t(is)];
                const int32_t ivp = bei32(node + 16);
                const int nv = node[54];
                if (verts.data && ivp >= 0 && size_t(ivp) + size_t(nv) <= size_t(verts.count) &&
                    nv > 0) {
                    float mnx = 1e30f, mny = 1e30f, mnz = 1e30f;
                    float mxx = -1e30f, mxy = -1e30f, mxz = -1e30f;
                    for (int k = 0; k < nv; ++k) {
                        const uint8_t* vp = d + verts.data +
                                            size_t(ivp + k) * size_t(verts.elem_size);
                        const int32_t pi = bei32(vp);
                        if (pi < 0 || pi >= points.count) continue;
                        const uint8_t* bp = d + points.data + size_t(pi) * 12;
                        const float x = bef32(bp), y = bef32(bp + 4), z = bef32(bp + 8);
                        mnx = std::min(mnx, x); mny = std::min(mny, y); mnz = std::min(mnz, z);
                        mxx = std::max(mxx, x); mxy = std::max(mxy, y); mxz = std::max(mxz, z);
                    }
                    if (mnx < 1e29f) {
                        cx[size_t(is)] = 0.5f * (mnx + mxx);
                        cy[size_t(is)] = 0.5f * (mny + mxy);
                        cz[size_t(is)] = 0.5f * (mnz + mxz);
                        sx[size_t(is)] = mxx - mnx;
                        sy[size_t(is)] = mxy - mny;
                        sz[size_t(is)] = mxz - mnz;
                    }
                }
            }
        }
        for (int32_t vi = 0; vi < vectors.count; ++vi) {
            const uint8_t* v = d + vectors.data + size_t(vi) * 12;
            std::printf("vec %2d = (%9.5f %9.5f %9.5f)\n", vi, double(bef32(v)),
                        double(bef32(v + 4)), double(bef32(v + 8)));
        }
        std::printf("%-5s %-40s %-7s %-9s %-9s %-9s %-9s %-5s\n", "surf",
                    "material", "polyflag", "|texU|", "|texV|", "tileU@128", "tileV@128",
                    "nodes");
        if (surface_count < 0 || surface_count > 100000) continue;
        for (int32_t s = 0; s < surface_count; ++s) {
            const uint8_t* sp = d + p + size_t(s) * 60;
            int32_t mat_ref = bei32(sp);
            Object* mat = lk.resolve(o->package, mat_ref);
            std::string mat_name = mat ? mat->path() : std::string("<none>");
            float basic = -1.0f;
            if (mat && mat->cls && mat->props) {
                Property* p = mat->cls->find_prop(names().make("ScalarParameterValues"));
                Property* inner = p ? prop_inner(p) : nullptr;
                Struct* ss = inner ? prop_struct_type(inner) : nullptr;
                const int32_t stride = inner ? prop_element_stride(inner) : 0;
                ScriptArray* a = p ? reinterpret_cast<ScriptArray*>(mat->props + p->offset) : nullptr;
                Property* np = nullptr;
                Property* vp = nullptr;
                if (ss)
                    for (Property* q : ss->all_props) {
                        if (q->name == names().make("ParameterName")) np = q;
                        if (q->name == names().make("ParameterValue")) vp = q;
                    }
                if (a && a->data && np && vp && stride > 0) {
                    for (int32_t i = 0; i < a->num; ++i) {
                        const uint8_t* e =
                            static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
                        Name pn;
                        std::memcpy(&pn, e + np->offset, sizeof pn);
                        if (names().str(pn) == "BasicTexCoord") {
                            std::memcpy(&basic, e + vp->offset, 4);
                        }
                    }
                }
            }
            if (!filter.empty() && mat_name.find(filter) == std::string::npos) continue;
            const uint32_t flags = be32(sp + 4);
            const int32_t base_i = bei32(sp + 8);
            const int32_t tu = bei32(sp + 16);
            const int32_t tv = bei32(sp + 20);
            auto vec = [&](int32_t idx, float* x, float* y, float* z) {
                if (idx < 0 || idx >= vectors.count) {
                    *x = *y = *z = 0;
                    return false;
                }
                const uint8_t* v = d + vectors.data + size_t(idx) * 12;
                *x = bef32(v);
                *y = bef32(v + 4);
                *z = bef32(v + 8);
                return true;
            };
            float ux = 0, uy = 0, uz = 0, vx = 0, vy = 0, vz = 0;
            vec(tu, &ux, &uy, &uz);
            vec(tv, &vx, &vy, &vz);
            const float lu = len3(ux, uy, uz), lv = len3(vx, vy, vz);
            float bx = 0, by = 0, bz = 0;
            if (base_i >= 0 && base_i < points.count) {
                const uint8_t* bp = d + points.data + size_t(base_i) * 12;
                bx = bef32(bp);
                by = bef32(bp + 4);
                bz = bef32(bp + 8);
            }
            std::printf("%-5d %-46s 0x%05x %-9.5f %-9.5f %-10.1f %-10.1f btc=%-5.2f n=%d "
                        "p=(%.0f %.0f %.0f) ext=(%.0f %.0f %.0f)\n",
                        s, mat_name.c_str(), flags, lu, lv, lu > 1e-9f ? 128.0f / lu : 0.0f,
                        lv > 1e-9f ? 128.0f / lv : 0.0f, double(basic), used[size_t(s)],
                        double(cx[size_t(s)]), double(cy[size_t(s)]), double(cz[size_t(s)]),
                        double(sx[size_t(s)]), double(sy[size_t(s)]), double(sz[size_t(s)]));
        }
    }
    return 0;
}
