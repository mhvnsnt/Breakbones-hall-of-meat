// Construct classes, structures and properties in synthetic v690 packages.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "core/objects.h"
#include "pkg_builder.h"

namespace amrtest {

constexpr uint64_t CDO_FLAG = 0x0000000000000200ull;

struct PropSpec {
    const char* name;
    int32_t cls;
    uint64_t flags = 0;
    int32_t ref = 0;
};

struct FnSpec {
    const char* name;
    std::vector<PropSpec> params;
};

inline void patch_i32(Bytes& c, size_t at, int32_t v) {
    c.b[at] = uint8_t(v >> 24);
    c.b[at + 1] = uint8_t(v >> 16);
    c.b[at + 2] = uint8_t(v >> 8);
    c.b[at + 3] = uint8_t(v);
}

struct Pkg {
    PkgBuilder b;
    int32_t class_cls, fn_cls, struct_cls, enum_cls;
    int32_t intp, floatp, boolp, namep, strp, objp, classp, structp, arrp, bytep, compp;
    std::map<std::string, int32_t> package_imports;

    int32_t package(const char* name) {
        auto it = package_imports.find(name);
        if (it != package_imports.end()) return it->second;
        int32_t i = b.import(name, "Package", 0, name);
        package_imports[name] = i;
        return i;
    }
    Pkg() {
        class_cls = b.import("Core", "Class", package("Core"), "Class");
        const int32_t core = package("Core");
        fn_cls = b.import("Core", "Class", core, "Function");
        struct_cls = b.import("Core", "Class", core, "ScriptStruct");
        enum_cls = b.import("Core", "Class", core, "Enum");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        strp = b.import("Core", "Class", core, "StrProperty");
        objp = b.import("Core", "Class", core, "ObjectProperty");
        classp = b.import("Core", "Class", core, "ClassProperty");
        structp = b.import("Core", "Class", core, "StructProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");
        bytep = b.import("Core", "Class", core, "ByteProperty");
        compp = b.import("Core", "Class", core, "ComponentProperty");
    }
    int ref_slots(int32_t cls) const {
        if (cls == classp) return 2;
        if (cls == objp || cls == structp || cls == arrp || cls == compp || cls == bytep) return 1;
        return 0;
    }
    int32_t imp(const char* pkg, const char* cls, const char* name) {
        return b.import(pkg, cls, package(pkg), name);
    }
    int32_t new_export(int32_t cls, int32_t outer, const char* name, uint64_t flags = 0) {
        return b.add_export(cls, 0, outer, name, flags);
    }
    int32_t write_prop(int32_t p, int32_t cls, uint64_t flags, int32_t ref = 0) {
        Bytes& c = b.body(p);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0).i32(1).u64(flags);
        if (ref_slots(cls) >= 1) c.i32(ref);
        if (ref_slots(cls) >= 2) c.i32(0);
        return p;
    }
    int32_t add_prop(int32_t outer, const char* name, int32_t cls, uint64_t flags = 0,
                     int32_t ref = 0) {
        return write_prop(new_export(cls, outer, name), cls, flags, ref);
    }
    void patch_next(int32_t p, int32_t next) { patch_i32(b.body(p), 16, next); }
    static int32_t read_i32(const Bytes& c, size_t at) {
        return int32_t((uint32_t(c.b[at]) << 24) | (uint32_t(c.b[at + 1]) << 16) |
                       (uint32_t(c.b[at + 2]) << 8) | uint32_t(c.b[at + 3]));
    }
    void append_field(int32_t cls, int32_t field) {
        Bytes& c = b.body(cls);
        int32_t head = read_i32(c, 12);
        if (!head) {
            patch_i32(c, 12, field);
            return;
        }
        for (int guard = 0; guard < 10000; ++guard) {
            Bytes& body = b.body(head);
            int32_t next = read_i32(body, 16);
            if (!next) {
                patch_i32(body, 16, field);
                return;
            }
            head = next;
        }
    }
    int32_t add_fn(int32_t outer, const FnSpec& f) {
        int32_t fn = new_export(fn_cls, outer, f.name);
        std::vector<int32_t> ps;
        for (const PropSpec& s : f.params)
            ps.push_back(add_prop(fn, s.name, s.cls, s.flags, s.ref));
        for (size_t i = 0; i + 1 < ps.size(); ++i) patch_next(ps[i], ps[i + 1]);
        Bytes& c = b.body(fn);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        c.i32(ps.empty() ? 0 : ps[0]);
        c.i32(0).i32(0);
        c.u16(0).u8(0).u32(amr::FUNC_Native | amr::FUNC_Final | amr::FUNC_Event);
        return fn;
    }
    int32_t add_struct(const char* name, const std::vector<int32_t>& field_classes) {
        int32_t s = new_export(struct_cls, 0, name);
        std::vector<int32_t> fields;
        for (size_t i = 0; i < field_classes.size(); ++i) {
            const std::string fn = "F" + std::to_string(i);
            fields.push_back(add_prop(s, fn.c_str(), field_classes[i]));
        }
        return write_struct(s, fields);
    }
    int32_t add_named_struct(const char* name, const std::vector<PropSpec>& props) {
        const int32_t s = new_export(struct_cls, 0, name);
        std::vector<int32_t> fields;
        for (const auto& p : props) fields.push_back(add_prop(s, p.name, p.cls, p.flags, p.ref));
        return write_struct(s, fields);
    }
    int32_t write_struct(int32_t s, const std::vector<int32_t>& fields) {
        for (size_t i = 0; i + 1 < fields.size(); ++i) patch_next(fields[i], fields[i + 1]);
        Bytes& c = b.body(s);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        c.i32(fields.empty() ? 0 : fields[0]);
        c.i32(0).i32(0);
        c.u32(0);
        b.put_name(c, "None");
        return s;
    }
    // A level actor: an ordinary export whose body is an empty tagged list.
    int32_t add_actor_export(int32_t cls, const char* name) {
        int32_t o = new_export(cls, 0, name);
        Bytes& c = b.body(o);
        b.put_name(c, "None");
        return o;
    }
    int32_t add_class(const char* name, int32_t super, const std::vector<PropSpec>& props,
                      const std::vector<FnSpec>& funcs) {
        int32_t cls = new_export(class_cls, 0, name);
        int32_t cdo = new_export(cls, 0, (std::string("Default__") + name).c_str(), CDO_FLAG);
        std::vector<int32_t> chain;
        for (const PropSpec& s : props) chain.push_back(add_prop(cls, s.name, s.cls, s.flags, s.ref));
        for (const FnSpec& f : funcs) chain.push_back(add_fn(cls, f));
        for (size_t i = 0; i + 1 < chain.size(); ++i) patch_next(chain[i], chain[i + 1]);
        Bytes& c = b.body(cls);
        c.i32(0).i32(super).i32(0).i32(chain.empty() ? 0 : chain[0]).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
        c.u32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        b.put_name(c, "None");
        c.i32(cdo);
        Bytes& d = b.body(cdo);
        d.i32(0);
        b.put_name(d, "None");
        return cls;
    }
};

}  // namespace amrtest
