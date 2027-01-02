// Builds small synthetic v690 big-endian packages in memory, so the unit tests
// exercise the loader and VM without any game data.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace amrtest {

struct Bytes {
    std::vector<uint8_t> b;
    Bytes& u8(uint8_t v) { b.push_back(v); return *this; }
    Bytes& u16(uint16_t v) { u8(uint8_t(v >> 8)); return u8(uint8_t(v)); }
    Bytes& u32(uint32_t v) { u16(uint16_t(v >> 16)); return u16(uint16_t(v)); }
    Bytes& i32(int32_t v) { return u32(uint32_t(v)); }
    Bytes& u64(uint64_t v) { u32(uint32_t(v >> 32)); return u32(uint32_t(v)); }
    Bytes& f32(float f) { uint32_t v; std::memcpy(&v, &f, 4); return u32(v); }
    Bytes& raw(const Bytes& o) { b.insert(b.end(), o.b.begin(), o.b.end()); return *this; }
    Bytes& str(const std::string& s) {
        i32(int32_t(s.size() + 1));
        for (char c : s) u8(uint8_t(c));
        return u8(0);
    }
    size_t size() const { return b.size(); }
};

class PkgBuilder {
public:
    struct Imp { int cp, cn, outer, name; };
    struct Exp { int32_t cls, super, outer; int name; uint64_t flags; Bytes body; uint32_t export_flags = 0; };

    int name(const std::string& s) {
        for (size_t i = 0; i < names_.size(); ++i)
            if (names_[i] == s) return int(i);
        names_.push_back(s);
        return int(names_.size() - 1);
    }
    // Returns the package index (-1, -2, ...).
    int32_t import(const std::string& cls_pkg, const std::string& cls, int32_t outer,
                   const std::string& n) {
        imports_.push_back({name(cls_pkg), name(cls), outer, name(n)});
        return -int32_t(imports_.size());
    }
    // Returns the package index (1, 2, ...). The body can be filled later.
    int32_t add_export(int32_t cls, int32_t super, int32_t outer, const std::string& n,
                       uint64_t flags = 0) {
        exports_.push_back({cls, super, outer, name(n), flags, {}});
        return int32_t(exports_.size());
    }
    Bytes& body(int32_t export_index) { return exports_[size_t(export_index - 1)].body; }
    void set_export_flags(int32_t export_index, uint32_t ef) {
        exports_[size_t(export_index - 1)].export_flags = ef;
    }
    // An FName as stored on disk (index into this package's name map, number).
    void put_name(Bytes& b, const std::string& n, int32_t number = 0) {
        b.i32(name(n)).i32(number);
    }

    std::vector<uint8_t> build() {
        name("None");
        Bytes h;
        // Summary with placeholder offsets, patched below.
        h.u32(0x9E2A83C1u).u32(690).i32(0).str("None").u32(0x8);
        const size_t counts_at = h.size();
        for (int i = 0; i < 7; ++i) h.i32(0);
        h.i32(0).i32(0).i32(0).i32(0);  // guid table, thumbnails
        for (int i = 0; i < 4; ++i) h.u32(0);  // package guid
        h.i32(1).i32(int32_t(exports_.size())).i32(int32_t(names_.size())).i32(0);
        h.i32(6759).i32(107).u32(0).i32(0);  // engine, cooker, compression, chunks
        h.u32(0).i32(0);                      // package source, additional packages
        const int32_t name_off = int32_t(h.size());
        for (const auto& n : names_) h.str(n).u64(0);
        const int32_t import_off = int32_t(h.size());
        for (const auto& im : imports_)
            h.i32(im.cp).i32(0).i32(im.cn).i32(0).i32(im.outer).i32(im.name).i32(0);
        const int32_t export_off = int32_t(h.size());
        const size_t export_table_size = exports_.size() * size_t(6 * 4 + 8 + 8 + 4 + 4 + 16 + 4);
        int32_t body_off = int32_t(h.size() + export_table_size);
        for (const auto& ex : exports_) {
            h.i32(ex.cls).i32(ex.super).i32(ex.outer).i32(ex.name).i32(0).i32(0);
            h.u64(ex.flags).i32(int32_t(ex.body.size())).i32(body_off).u32(ex.export_flags).i32(0);
            for (int i = 0; i < 4; ++i) h.u32(0);
            h.u32(0);
            body_off += int32_t(ex.body.size());
        }
        for (const auto& ex : exports_) h.raw(ex.body);
        auto patch = [&](size_t at, int32_t v) {
            h.b[at] = uint8_t(v >> 24); h.b[at + 1] = uint8_t(v >> 16);
            h.b[at + 2] = uint8_t(v >> 8); h.b[at + 3] = uint8_t(v);
        };
        patch(8, export_off);  // header size: not used by the loader
        patch(counts_at + 0, int32_t(names_.size()));
        patch(counts_at + 4, name_off);
        patch(counts_at + 8, int32_t(exports_.size()));
        patch(counts_at + 12, export_off);
        patch(counts_at + 16, int32_t(imports_.size()));
        patch(counts_at + 20, import_off);
        patch(counts_at + 24, 0);
        return h.b;
    }

private:
    std::vector<std::string> names_;
    std::vector<Imp> imports_;
    std::vector<Exp> exports_;
};

}  // namespace amrtest
