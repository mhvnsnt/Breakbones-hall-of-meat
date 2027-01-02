// Host report tool: links a set of unpacked packages, gives every object its
// tagged property values and prints what the parser met. Usage:
//   amr_instances <dir> <Pkg>...                   link, instantiate, report
//   amr_instances <dir> <Pkg>... --dump <path>     also print one object's properties
//   amr_instances <dir> <Pkg>... --errors N        number of diagnostics to print (default 20)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/props.h"

using namespace amr;

namespace {

std::string value_text(const Property* p, const uint8_t* v, int depth) {
    char b[64];
    switch (p->pk) {
    case PropKind::Byte:
        return std::to_string(int(*v));
    case PropKind::Int: {
        int32_t i = 0;
        std::memcpy(&i, v, 4);
        return std::to_string(i);
    }
    case PropKind::Float: {
        float f = 0;
        std::memcpy(&f, v, 4);
        std::snprintf(b, sizeof b, "%.6g", double(f));
        return b;
    }
    case PropKind::Bool:
        return bool_get(p, v) ? "true" : "false";
    case PropKind::Name: {
        Name n;
        std::memcpy(&n, v, sizeof n);
        return names().str(n);
    }
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component: {
        Object* o = nullptr;
        std::memcpy(&o, v, sizeof o);
        return o ? o->path() : "None";
    }
    case PropKind::Interface: {
        auto* si = reinterpret_cast<const ScriptInterface*>(v);
        return si->object ? si->object->path() : "None";
    }
    case PropKind::Delegate: {
        auto* d = reinterpret_cast<const ScriptDelegate*>(v);
        return (d->object ? d->object->path() : std::string("None")) + "." +
               names().str(d->function);
    }
    case PropKind::Str:
        return str_get(*reinterpret_cast<const ScriptArray*>(v));
    case PropKind::Array: {
        auto* a = reinterpret_cast<const ScriptArray*>(v);
        return "[" + std::to_string(a->num) + "]";
    }
    case PropKind::Struct: {
        Struct* s = prop_struct_type(p);
        if (!s || depth > 3) return "struct";
        std::string out;
        for (Property* f : s->all_props) {
            if (!out.empty()) out += ", ";
            out += names().str(f->name) + "=" + value_text(f, v + f->offset, depth + 1);
        }
        return "{" + out + "}";
    }
    default:
        return "?";
    }
}

void dump_object(Object* o) {
    if (!o) {
        std::printf("  (no such object)\n");
        return;
    }
    std::printf("== %s (%s) props %s\n", o->path().c_str(),
                o->cls ? names().str(o->cls->name).c_str() : "?",
                o->props ? "yes" : "none");
    if (!o->props || !o->cls) return;
    for (Property* p : o->cls->all_props) {
        if (!p) continue;
        std::printf("%-32s %-14s %s\n", names().str(p->name).c_str(), prop_kind_name(p->pk),
                    value_text(p, o->props + p->offset, 0).c_str());
    }
}

// One line per instantiated object: its property buffer size and a digest of
// its property values, rendered the way dump_object renders them (object
// references as paths, names as text), so the digest does not depend on where
// the objects were allocated. Two runs that differ only in where the bodies
// came from (the package file or the cooked AMB1 blob) must print the same
// census: that is the per-object half of the "same world" proof.
void print_census(const Linker& lk) {
    struct Row {
        std::string path;
        uint32_t id;
        uint32_t bytes;
        uint64_t hash;
    };
    std::vector<Row> rows;
    uint64_t total = 0;
    uint64_t digest = 1469598103934665603ull;
    for (const Object* o : lk.objects()) {
        if (!o || !o->props || !o->cls) continue;
        const uint32_t n = uint32_t(o->cls->props_size > 0 ? o->cls->props_size : 1);
        uint64_t h = 1469598103934665603ull;
        for (Property* p : o->cls->all_props) {
            if (!p) continue;
            const std::string text =
                names().str(p->name) + "=" + value_text(p, o->props + p->offset, 0);
            for (char c : text) {
                h ^= uint8_t(c);
                h *= 1099511628211ull;
            }
            h ^= 0xff;
            h *= 1099511628211ull;
        }
        Row row;
        row.path = o->path();
        row.id = o->id;
        row.bytes = n;
        row.hash = h;
        total += n;
        digest = (digest ^ h) * 1099511628211ull;
        rows.push_back(std::move(row));
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.path != b.path) return a.path < b.path;
        return a.id < b.id;
    });
    for (const Row& r : rows)
        std::printf("census %8u %016llx %s\n", r.bytes, static_cast<unsigned long long>(r.hash),
                    r.path.c_str());
    std::printf("census objects %zu, property buffer bytes %llu, digest %016llx\n", rows.size(),
                static_cast<unsigned long long>(total),
                static_cast<unsigned long long>(digest));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <dir> <Pkg>... [--dump Path] [--errors N]\n", argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    std::vector<std::string> pkgs, dumps;
    size_t max_errors = 20;
    bool census = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) dumps.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc) max_errors = std::stoul(argv[++i]);
        else if (!std::strcmp(argv[i], "--census")) census = true;
        else pkgs.push_back(argv[i]);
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
    InstanceStats st;
    instantiate_all(lk, &st);

    std::printf("objects %d (cdos %d, archetypes %d) struct defaults %d\n", st.objects, st.cdos,
                st.archetypes, st.struct_defaults);
    std::printf("skipped: intrinsic/unlinked class %d, no body %d\n", st.skipped_class,
                st.skipped_other);
    std::printf("tags parsed %d failed %d\n", st.tags_parsed, st.tags_failed);
    std::printf("size mismatches %d, type mismatches %d, unknown props %d, bad ArrayIndex %d, "
                "unsupported %d, enum values missing %d\n",
                st.size_mismatch, st.type_mismatch, st.unknown_props, st.bad_array_index,
                st.unsupported_props, st.enum_value_missing);
    std::printf("subobject template records %d\n", st.subobject_preludes);
    std::printf("native trailing data %lld bytes, failures %d\n", (long long)st.native_bytes,
                st.failures);
    std::printf("\nper package:\n");
    for (const auto& kv : st.packages) {
        std::printf("  %-24s objects %6d tags %7d native %10lld B failures %d\n", kv.first.c_str(),
                    kv.second.objects, kv.second.tags, (long long)kv.second.native_bytes,
                    kv.second.failures);
    }
    if (!st.unknown.empty()) {
        std::vector<std::pair<int, std::string>> top;
        for (const auto& kv : st.unknown) top.emplace_back(kv.second, kv.first);
        std::sort(top.begin(), top.end(), [](auto& a, auto& b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
        std::printf("\nunknown properties (top 20 of %zu):\n", st.unknown.size());
        for (size_t i = 0; i < top.size() && i < 20; ++i)
            std::printf("  %6d  %s\n", top[i].first, top[i].second.c_str());
    }
    if (!st.mismatch.empty()) {
        std::vector<std::pair<int, std::string>> top;
        for (const auto& kv : st.mismatch) top.emplace_back(kv.second, kv.first);
        std::sort(top.begin(), top.end(), [](auto& a, auto& b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
        std::printf("\nsize mismatches (top 20 of %zu):\n", st.mismatch.size());
        for (size_t i = 0; i < top.size() && i < 20; ++i)
            std::printf("  %6d  %s\n", top[i].first, top[i].second.c_str());
    }
    if (!st.type_mismatch_pairs.empty()) {
        std::vector<std::pair<int, std::string>> top;
        for (const auto& kv : st.type_mismatch_pairs) top.emplace_back(kv.second, kv.first);
        std::sort(top.begin(), top.end(), [](auto& a, auto& b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
        std::printf("\ntag type vs property kind (top 10 of %zu):\n", st.type_mismatch_pairs.size());
        for (size_t i = 0; i < top.size() && i < 10; ++i)
            std::printf("  %6d  %s\n", top[i].first, top[i].second.c_str());
    }
    if (!st.errors.empty()) {
        std::printf("\ndiagnostics:\n");
        for (size_t i = 0; i < st.errors.size() && i < max_errors; ++i)
            std::printf("  ! %s\n", st.errors[i].c_str());
        if (st.errors.size() > max_errors)
            std::printf("  ... %zu more\n", st.errors.size() - max_errors);
    }
    if (census) print_census(lk);
    for (const auto& path : dumps) {
        std::printf("\n");
        dump_object(lk.find(path));
    }
    return st.failures ? 3 : 0;
}
