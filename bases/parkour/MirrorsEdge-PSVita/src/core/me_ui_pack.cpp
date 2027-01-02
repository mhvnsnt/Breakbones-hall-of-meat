#include "core/vfs.h"
#include "me_ui_pack.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>

namespace amr {
namespace {

constexpr size_t kHeaderBytes = 48;
constexpr uint32_t kMaxEntries = 4096;
constexpr uint32_t kMaxString = 256;

void put16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(uint8_t(v));
    out.push_back(uint8_t(v >> 8));
}
void put32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v));
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v >> 16));
    out.push_back(uint8_t(v >> 24));
}
void put16s(std::vector<uint8_t>& out, int16_t v) { put16(out, uint16_t(v)); }
void put_bytes(std::vector<uint8_t>& out, const std::string& s) {
    out.insert(out.end(), s.begin(), s.end());
}

struct Reader {
    const uint8_t* p = nullptr;
    size_t n = 0;
    size_t at = 0;
    bool ok = true;
    uint16_t u16() {
        if (remaining() < 2) { ok = false; return 0; }
        const uint16_t v = uint16_t(p[at]) | uint16_t(p[at + 1] << 8);
        at += 2;
        return v;
    }
    int16_t i16() { return int16_t(u16()); }
    uint32_t u32() {
        if (remaining() < 4) { ok = false; return 0; }
        const uint32_t v = uint32_t(p[at]) | (uint32_t(p[at + 1]) << 8) |
                           (uint32_t(p[at + 2]) << 16) | (uint32_t(p[at + 3]) << 24);
        at += 4;
        return v;
    }
    bool bytes(std::string& out, size_t count) {
        if (count > remaining()) { ok = false; return false; }
        out.assign(reinterpret_cast<const char*>(p + at), count);
        at += count;
        return true;
    }
    size_t remaining() const { return at <= n ? n - at : 0; }
};

bool read_file(const std::string& path, std::vector<uint8_t>* out) {
    auto f = vfs::File::open(path);
    if (!f || f->size() > INT32_MAX) return false;
    out->resize(size_t(f->size()));
    return f->read_at(0,out->data(),out->size());
}

bool write_file(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    if (!bytes.empty())
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    return bool(out);
}

bool clean_string(const std::string& s) {
    return s.size() <= kMaxString && s.find('\0') == std::string::npos;
}

bool unique_ids(const MeUiPack& pack, std::string* error) {
    auto fail = [&](const char* what) {
        if (error) *error = what;
        return false;
    };
    std::vector<uint16_t> ids;
    for (const auto& t : pack.textures()) ids.push_back(t.id);
    std::sort(ids.begin(), ids.end());
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return fail("duplicate texture id");
    ids.clear();
    for (const auto& f : pack.fonts()) ids.push_back(f.id);
    std::sort(ids.begin(), ids.end());
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return fail("duplicate font id");
    ids.clear();
    for (const auto& s : pack.sprites()) ids.push_back(s.id);
    std::sort(ids.begin(), ids.end());
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return fail("duplicate sprite id");
    return true;
}

}  // namespace

uint32_t me_ui_crc32(const void* data, size_t size, uint32_t seed) {
    static uint32_t table[256];
    static bool built = false;
    if (!built) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit)
                c = (c & 1) ? (c >> 1) ^ 0xedb88320u : c >> 1;
            table[i] = c;
        }
        built = true;
    }
    uint32_t c = ~seed;
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) c = table[(c ^ bytes[i]) & 255] ^ (c >> 8);
    return ~c;
}

std::vector<uint32_t> me_ui_decode_utf8(const std::string& text) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = uint8_t(text[i]);
        if (lead < 0x80) {
            out.push_back(lead);
            ++i;
            continue;
        }
        int count = 0;
        uint32_t cp = 0;
        uint32_t minimum = 0;
        if (lead >= 0xc2 && lead < 0xe0) { count = 1; cp = lead & 0x1f; minimum = 0x80; }
        else if (lead >= 0xe0 && lead < 0xf0) { count = 2; cp = lead & 0x0f; minimum = 0x800; }
        else if (lead >= 0xf0 && lead < 0xf5) { count = 3; cp = lead & 0x07; minimum = 0x10000; }
        else {
            out.push_back(0xfffd);
            ++i;
            continue;
        }
        bool good = true;
        for (int j = 0; j < count; ++j) {
            if (i + 1 + size_t(j) >= text.size() || (uint8_t(text[i + 1 + j]) & 0xc0) != 0x80) {
                good = false;
                break;
            }
            cp = (cp << 6) | (uint8_t(text[i + 1 + j]) & 0x3f);
        }
        if (!good || cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
            out.push_back(0xfffd);
            ++i;
            continue;
        }
        out.push_back(cp);
        i += size_t(count) + 1;
    }
    return out;
}

std::string me_ui_utf8(uint32_t cp) {
    std::string out;
    if (cp < 0x80) out.push_back(char(cp));
    else if (cp < 0x800) {
        out.push_back(char(0xc0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xe0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(char(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(char(0xf0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(char(0x80 | (cp & 0x3f)));
    }
    return out;
}

void MeUiPack::clear() {
    textures_.clear();
    fonts_.clear();
    sprites_.clear();
    cdram_bytes = texture_file_bytes = 0;
    valid_ = false;
}

bool MeUiPack::save(const std::string& path, std::string* error) const {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (textures_.size() > kMaxEntries || fonts_.size() > kMaxEntries || sprites_.size() > kMaxEntries)
        return fail("too many MEUI entries");
    if (!unique_ids(*this, error)) return false;
    std::vector<uint8_t> payload;
    for (const auto& t : textures_) {
        if (!clean_string(t.name) || !clean_string(t.file)) return fail("texture name too long");
        put16(payload, t.id);
        payload.push_back(t.container_format);
        payload.push_back(0);
        put16(payload, t.width);
        put16(payload, t.height);
        put32(payload, t.file_bytes);
        put32(payload, t.cdram_bytes);
        put16(payload, uint16_t(t.name.size()));
        put16(payload, uint16_t(t.file.size()));
        put_bytes(payload, t.name);
        put_bytes(payload, t.file);
    }
    for (const auto& f : fonts_) {
        if (!clean_string(f.name) || f.glyphs.size() > 1024) return fail("font metadata too long");
        put16(payload, f.id);
        put16(payload, uint16_t(f.role));
        put16(payload, f.resolution);
        put16s(payload, f.kerning);
        put16(payload, f.line_height);
        put16(payload, 0);
        put32(payload, uint32_t(f.glyphs.size()));
        put16(payload, uint16_t(f.name.size()));
        put16(payload, 0);
        put_bytes(payload, f.name);
        for (const auto& g : f.glyphs) {
            put16(payload, g.codepoint);
            put16(payload, g.texture);
            put16s(payload, g.u);
            put16s(payload, g.v);
            put16s(payload, g.w);
            put16s(payload, g.h);
            put16s(payload, g.vertical_offset);
        }
    }
    for (const auto& s : sprites_) {
        if (!clean_string(s.name)) return fail("sprite name too long");
        put16(payload, s.id);
        put16(payload, s.texture);
        put16(payload, s.u);
        put16(payload, s.v);
        put16(payload, s.w);
        put16(payload, s.h);
        put16(payload, uint16_t(s.name.size()));
        put_bytes(payload, s.name);
    }

    std::vector<uint8_t> out;
    out.reserve(kHeaderBytes + payload.size());
    put_bytes(out, "MEUI1");
    out.push_back(uint8_t(kMeUiPackVersion));
    out.push_back(0);
    put16(out, uint16_t(kHeaderBytes));
    put32(out, me_ui_crc32(payload.data(), payload.size()));
    put32(out, uint32_t(payload.size()));
    put32(out, uint32_t(fonts_.size()));
    put32(out, uint32_t(sprites_.size()));
    put32(out, uint32_t(textures_.size()));
    put32(out, cdram_bytes);
    put32(out, texture_file_bytes);
    put32(out, 0);
    put32(out, 0);
    put16(out, 0);
    out.push_back(0);
    out.insert(out.end(), payload.begin(), payload.end());
    if (!write_file(path, out)) return fail("cannot write " + path);
    return true;
}

bool MeUiPack::load(const std::string& path, std::string* error) {
    clear();
    auto fail = [&](const std::string& why) {
        clear();
        if (error) *error = why;
        return false;
    };
    std::vector<uint8_t> bytes;
    if (!read_file(path, &bytes)) return fail("cannot open " + path);
    if (bytes.size() < kHeaderBytes) return fail("truncated MEUI1 header");
    Reader h{bytes.data(), bytes.size(), 0, true};
    if (std::memcmp(bytes.data(), "MEUI1", 5) != 0) return fail("bad MEUI1 magic");
    h.at = 5;
    const uint8_t version = bytes[h.at++];
    const uint8_t flags = bytes[h.at++];
    const uint16_t header_bytes = h.u16();
    const uint32_t crc = h.u32();
    const uint32_t payload_bytes = h.u32();
    const uint32_t font_count = h.u32();
    const uint32_t sprite_count = h.u32();
    const uint32_t texture_count = h.u32();
    cdram_bytes = h.u32();
    texture_file_bytes = h.u32();
    h.u32();
    h.u32();
    if (version != kMeUiPackVersion || flags != 0 || header_bytes != kHeaderBytes)
        return fail("unsupported MEUI1 version");
    if (font_count > kMaxEntries || sprite_count > kMaxEntries || texture_count > kMaxEntries)
        return fail("unreasonable MEUI1 entry count");
    if (uint64_t(header_bytes) + payload_bytes != bytes.size()) return fail("MEUI1 size mismatch");
    if (!payload_bytes || me_ui_crc32(bytes.data() + header_bytes, payload_bytes) != crc)
        return fail("MEUI1 CRC mismatch");

    Reader r{bytes.data() + header_bytes, payload_bytes, 0, true};
    textures_.resize(texture_count);
    for (auto& t : textures_) {
        t.id = r.u16();
        t.container_format = uint8_t(r.u16() & 255);
        t.width = r.u16();
        t.height = r.u16();
        t.file_bytes = r.u32();
        t.cdram_bytes = r.u32();
        const uint16_t name_len = r.u16();
        const uint16_t file_len = r.u16();
        if (name_len > kMaxString || file_len > kMaxString ||
            !r.bytes(t.name, name_len) || !r.bytes(t.file, file_len)) return fail("bad texture record");
    }
    fonts_.resize(font_count);
    for (auto& f : fonts_) {
        f.id = r.u16();
        f.role = MeUiFontRole(r.u16());
        f.resolution = r.u16();
        f.kerning = r.i16();
        f.line_height = r.u16();
        r.u16();
        const uint32_t glyph_count = r.u32();
        const uint16_t name_len = r.u16();
        r.u16();
        if (glyph_count > 1024 || name_len > kMaxString || !r.bytes(f.name, name_len))
            return fail("bad font record");
        f.glyphs.resize(glyph_count);
        for (auto& g : f.glyphs) {
            g.codepoint = r.u16();
            g.texture = r.u16();
            g.u = r.i16();
            g.v = r.i16();
            g.w = r.i16();
            g.h = r.i16();
            g.vertical_offset = r.i16();
        }
        if (!std::is_sorted(f.glyphs.begin(), f.glyphs.end(),
                            [](const MeUiGlyph& a, const MeUiGlyph& b) { return a.codepoint < b.codepoint; }))
            return fail("unsorted glyph table");
    }
    sprites_.resize(sprite_count);
    for (auto& s : sprites_) {
        s.id = r.u16();
        s.texture = r.u16();
        s.u = r.u16();
        s.v = r.u16();
        s.w = r.u16();
        s.h = r.u16();
        const uint16_t name_len = r.u16();
        if (name_len > kMaxString || !r.bytes(s.name, name_len)) return fail("bad sprite record");
    }
    if (!r.ok || r.remaining() != 0) return fail("trailing or truncated MEUI1 payload");
    if (!unique_ids(*this, error)) return false;
    valid_ = true;
    return true;
}

const MeUiFont* MeUiPack::font(MeUiFontRole role) const {
    for (const auto& f : fonts_)
        if (f.role == role) return &f;
    return nullptr;
}

const MeUiTextureDesc* MeUiPack::texture(uint16_t id) const {
    for (const auto& t : textures_)
        if (t.id == id) return &t;
    return nullptr;
}

const MeUiSprite* MeUiPack::sprite(MeUiSpriteId id) const {
    const uint16_t wanted = uint16_t(id);
    for (const auto& s : sprites_)
        if (s.id == wanted) return &s;
    return nullptr;
}

const MeUiSprite* MeUiPack::sprite(const std::string& name) const {
    for (const auto& s : sprites_)
        if (s.name == name) return &s;
    return nullptr;
}

const MeUiGlyph* MeUiPack::glyph(const MeUiFont& font, uint32_t codepoint) const {
    if (codepoint > 0xffff) return nullptr;
    const uint16_t cp = uint16_t(codepoint);
    auto it = std::lower_bound(font.glyphs.begin(), font.glyphs.end(), cp,
                               [](const MeUiGlyph& g, uint16_t v) { return g.codepoint < v; });
    if (it != font.glyphs.end() && it->codepoint == cp) return &*it;
    if (cp != '?') return glyph(font, '?');
    return nullptr;
}

float MeUiPack::measure_text(const MeUiFont& font, const std::string& utf8, float scale) const {
    float width = 0;
    for (const uint32_t cp : me_ui_decode_utf8(utf8)) {
        const MeUiGlyph* g = glyph(font, cp);
        if (!g) {
            g = glyph(font, ' ');
            if (!g) continue;
        }
        width += (g->w + font.kerning) * scale;
    }
    return width;
}

}  // namespace amr
