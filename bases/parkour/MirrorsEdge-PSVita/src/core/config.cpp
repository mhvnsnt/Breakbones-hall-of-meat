#include "core/vfs.h"
// Coalesced ini loading and config/localized CDO application (config.h).
//
// Everything about the container's shape below was checked against the game's
// own files (docs/CONFIG.md): the counts are big-endian int32, strings are
// FStrings whose length is a big-endian int32 and whose UTF-16 code units are
// little-endian, and the last byte of every file is the end of its last value.
#include "config.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <set>
#include <string>
#include <vector>

#include "activation_timing.h"
#include "props.h"

namespace amr {

namespace {

// ---------------------------------------------------------------------------
// Coalesced container parsing.
// ---------------------------------------------------------------------------

constexpr int32_t kMaxFiles = 100000;
constexpr int32_t kMaxEntries = 1000000;

std::string lower_copy(const std::string& s) { return NameTable::lower(s); }

bool ends_with(const std::string& s, const std::string& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

std::string basename_of(const std::string& path) {
    size_t p = path.find_last_of("\\/");
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string stem_of(const std::string& name) {
    size_t p = name.find_last_of('.');
    return p == std::string::npos ? name : name.substr(0, p);
}

// Big-endian int32 plus FString, mirroring the archive byte order of the data:
// ints are swapped, UTF-16 code units are not.
class IniReader {
public:
    IniReader(const uint8_t* d, size_t n) : d_(d), n_(n) {}

    bool ok() const { return ok_; }
    size_t pos() const { return p_; }
    size_t size() const { return n_; }

    bool i32(int32_t* out) {
        if (!need(4)) return false;
        *out = int32_t((uint32_t(d_[p_]) << 24) | (uint32_t(d_[p_ + 1]) << 16) |
                       (uint32_t(d_[p_ + 2]) << 8) | uint32_t(d_[p_ + 3]));
        p_ += 4;
        return true;
    }

    bool text(std::string* out) {
        out->clear();
        int32_t len = 0;
        if (!i32(&len)) return false;
        if (len == 0) return true;
        if (len > 0) {
            if (!need(size_t(len))) return false;
            out->assign(reinterpret_cast<const char*>(d_ + p_), size_t(len));
            p_ += size_t(len);
        } else {
            if (len == INT32_MIN || size_t(-int64_t(len)) > size_t(-1) / 2) return false;
            const size_t n = size_t(-int64_t(len));
            if (!need(n * 2)) return false;
            out->reserve(n);
            for (size_t i = 0; i < n; ++i) {
                uint32_t cp = utf16_unit();
                if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < n) {
                    const uint16_t low = uint16_t(d_[p_] | uint16_t(d_[p_ + 1]) << 8);
                    if (low >= 0xdc00 && low <= 0xdfff) {
                        utf16_unit();
                        ++i;
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                    }
                }
                if (cp >= 0xd800 && cp <= 0xdfff) cp = 0xfffd;
                append_utf8(*out, cp);
            }
        }
        while (!out->empty() && out->back() == '\0') out->pop_back();
        return true;
    }

private:
    uint16_t utf16_unit() {
        const uint16_t unit = uint16_t(d_[p_] | uint16_t(d_[p_ + 1]) << 8);
        p_ += 2;
        return unit;
    }

public:
    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) {
            out.push_back(char(cp));
            return;
        }
        if (cp < 0x800) {
            out.push_back(char(0xc0 | (cp >> 6)));
        } else {
            if (cp < 0x10000) {
                out.push_back(char(0xe0 | (cp >> 12)));
            } else {
                out.push_back(char(0xf0 | (cp >> 18)));
                out.push_back(char(0x80 | ((cp >> 12) & 0x3f)));
            }
            out.push_back(char(0x80 | ((cp >> 6) & 0x3f)));
        }
        out.push_back(char(0x80 | (cp & 0x3f)));
    }

private:
    bool need(size_t k) {
        if (!ok_ || k > n_ || p_ > n_ - k) {
            ok_ = false;
            return false;
        }
        return true;
    }

    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    size_t p_ = 0;
    bool ok_ = true;
};

// Splits a leading UE3 config operator off an ini key.
char key_operator(const std::string& key, std::string* name) {
    if (!key.empty() && (key[0] == '+' || key[0] == '-' || key[0] == '.' || key[0] == '!')) {
        *name = key.substr(1);
        return key[0];
    }
    *name = key;
    return 0;
}

// ---------------------------------------------------------------------------
// Text helpers.
// ---------------------------------------------------------------------------

std::string trim_copy(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = char(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = char(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

// One quoted UE3 string literal, with \" \\ \n \t \r escapes.
bool unquote(const std::string& in, std::string* out) {
    if (in.size() < 2 || in.front() != '"' || in.back() != '"') return false;
    out->clear();
    for (size_t i = 1; i + 1 < in.size(); ++i) {
        const char c = in[i];
        if (c == '\\' && i + 2 < in.size()) {
            const char e = in[++i];
            switch (e) {
            case 'n': out->push_back('\n'); break;
            case 't': out->push_back('\t'); break;
            case 'r': out->push_back('\r'); break;
            default: out->push_back(e); break;
            }
        } else {
            out->push_back(c);
        }
    }
    return true;
}

// Splits on `sep` at nesting depth 0, ignoring separators inside quotes.
bool split_top_level(const std::string& s, char sep, std::vector<std::string>* out) {
    int depth = 0;
    bool quoted = false;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (quoted) {
            if (c == '\\') ++i;
            else if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') quoted = true;
        else if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') {
            if (--depth < 0) return false;
        } else if (c == sep && depth == 0) {
            out->push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    if (quoted || depth != 0) return false;
    out->push_back(s.substr(start));
    return true;
}

bool split_assignment(const std::string& part, std::string* key, std::string* value) {
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < part.size(); ++i) {
        const char c = part[i];
        if (quoted) {
            if (c == '\\') ++i;
            else if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') quoted = true;
        else if (c == '(' || c == '[') ++depth;
        else if (c == ')' || c == ']') --depth;
        else if (c == '=' && depth == 0) {
            *key = part.substr(0, i);
            *value = part.substr(i + 1);
            return true;
        }
    }
    return false;
}

// "Key[3]" -> name "Key", index 3. Index is -1 when absent.
bool split_key_index(const std::string& key, std::string* name, int* index) {
    *index = -1;
    if (key.empty() || key.back() != ']') {
        *name = key;
        return true;
    }
    const size_t open = key.rfind('[');
    if (open == std::string::npos || open == 0) return false;
    const std::string digits = key.substr(open + 1, key.size() - open - 2);
    if (digits.empty() || digits.size() > 9) return false;
    int v = 0;
    for (char c : digits) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    *name = key.substr(0, open);
    *index = v;
    return true;
}

bool parse_int_text(const std::string& text, int32_t* out) {
    const std::string s = trim_copy(text);
    if (s.empty()) return false;
    // Base 10, except an explicit 0x prefix: UE3 writes decimal ints and a
    // leading zero must stay decimal ("08" is not octal).
    const size_t first = (s[0] == '+' || s[0] == '-') ? 1 : 0;
    const bool hex = s.size() > first + 1 && s[first] == '0' &&
                     (s[first + 1] == 'x' || s[first + 1] == 'X');
    errno = 0;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, hex ? 16 : 10);
    // GOG 41238 uses integral float literals for some reflected IntProperties.
    if (!hex && end != s.c_str() && *end == '.') {
        ++end;
        while (*end == '0') ++end;
        if (*end == 'f' || *end == 'F') ++end;
    }
    if (end == s.c_str() || *end != '\0' || errno == ERANGE) return false;
    if (v < INT32_MIN || v > INT32_MAX) return false;
    *out = int32_t(v);
    return true;
}

bool parse_float_text(const std::string& text, float* out, bool pc_import = false) {
    const std::string s = trim_copy(text);
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    // GOG 41238 VA 0x0115a950: _wtof reads the numeric prefix, then a
    // separate cursor consumes signs, digits and dots (e.g. "33.5.0f").
    if (pc_import && end != s.c_str())
        while (*end == '+' || *end == '-' || *end == '.' || (*end >= '0' && *end <= '9')) ++end;
    if (end != s.c_str() && (*end == 'f' || *end == 'F')) ++end;
    if (end == s.c_str() || *end != '\0' || errno == ERANGE) return false;
    *out = float(v);
    return true;
}

bool parse_bool_text(const std::string& text, bool* out) {
    const std::string s = lower_copy(trim_copy(text));
    if (s == "true" || s == "1" || s == "yes" || s == "on") {
        *out = true;
        return true;
    }
    if (s == "false" || s == "0" || s == "no" || s == "off") {
        *out = false;
        return true;
    }
    return false;
}

std::string text_value(const std::string& text) {
    std::string out, line = trim_copy(text);
    if (unquote(line, &out)) return out;
    // The PC takes a line whose last quote is missing. DefaultEngine.ini of Mirror's Edge has one: the class of
    // the store with the buttons of the menus.
    if (!line.empty() && line.front() == '"' && unquote(line + '"', &out)) return out;
    return line;
}

// UE3 object text: "Path", Path, Class'Path' or Object'Path'.
std::string object_path_text(const std::string& text) {
    const std::string t = trim_copy(text);
    const size_t q = t.find('\'');
    if (q != std::string::npos) {
        const size_t e = t.rfind('\'');
        if (e > q) return t.substr(q + 1, e - q - 1);
    }
    std::string out;
    if (unquote(t, &out)) return out;
    return t;
}

int32_t prop_bytes(const Property* p) {
    const int32_t es = prop_element_stride(p);
    if (es <= 0) return 0;
    return es * std::max(p->array_dim, 1);
}

// ---------------------------------------------------------------------------
// Value snapshots, used for the config inheritance rule.
// ---------------------------------------------------------------------------

// An owned snapshot of one property value (deep: strings, arrays and structs
// keep their own storage), used for the inheritance records.
struct Value {
    const Property* prop = nullptr;
    std::vector<uint8_t> bytes;
    bool valid = false;

    Value() = default;
    ~Value() { clear(); }
    Value(const Value& o) { assign(o); }
    Value& operator=(const Value& o) {
        if (this != &o) {
            clear();
            assign(o);
        }
        return *this;
    }
    Value(Value&& o) noexcept : prop(o.prop), bytes(std::move(o.bytes)), valid(o.valid) {
        o.prop = nullptr;
        o.bytes.clear();
        o.valid = false;
    }
    Value& operator=(Value&& o) noexcept {
        if (this != &o) {
            clear();
            prop = o.prop;
            bytes = std::move(o.bytes);
            valid = o.valid;
            o.prop = nullptr;
            o.bytes.clear();
            o.valid = false;
        }
        return *this;
    }

    void clear() {
        if (prop && valid && !bytes.empty()) prop_destroy(prop, bytes.data());
        bytes.clear();
        prop = nullptr;
        valid = false;
    }
    void assign(const Value& o) {
        if (!o.valid || !o.prop) return;
        prop = o.prop;
        bytes.assign(o.bytes.size(), 0);
        valid = true;
        prop_copy(prop, bytes.data(), o.bytes.data());
    }
};

void value_capture(const Property* p, const uint8_t* src, Value* v) {
    const int32_t n = prop_bytes(p);
    v->clear();
    if (n <= 0 || !src) return;
    v->prop = p;
    v->bytes.assign(size_t(n), 0);
    v->valid = true;
    prop_copy(p, v->bytes.data(), src);
}

bool value_equal(const Property* p, const uint8_t* a, const Value& v) {
    if (!v.valid || a == nullptr || v.bytes.size() != size_t(prop_bytes(p))) return false;
    const int32_t es = prop_element_stride(p);
    if (es <= 0) return true;
    const int32_t dim = std::max(p->array_dim, 1);
    for (int32_t i = 0; i < dim; ++i)
        if (!prop_identical_elem(p, a + size_t(i) * size_t(es), v.bytes.data() + size_t(i) * size_t(es)))
            return false;
    return true;
}

void value_assign(const Property* p, uint8_t* dst, const Value& v) {
    if (!v.valid || dst == nullptr) return;
    prop_copy(p, dst, v.bytes.data());
}

// A struct value starts from its type's cooked defaults; the config text then
// overrides the members it names.
void struct_reset_to_defaults(Struct* s, uint8_t* dst) {
    if (!s || !dst) return;
    struct_destroy(s, dst);
    if (s->kind == ObjKind::ScriptStruct) {
        auto* ss = static_cast<ScriptStruct*>(s);
        if (s->props_size > 0 && int32_t(ss->defaults.size()) >= s->props_size)
            struct_copy(s, dst, ss->defaults.data());
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// ConfigDb lookups.
// ---------------------------------------------------------------------------

namespace {
std::string config_member(const ConfigKey& entry, const std::string& member) {
    if (member.empty()) return entry.value;
    const auto value = trim_copy(entry.value);
    if (value.size() < 2 || value.front() != '(' || value.back() != ')') return {};
    std::vector<std::string> assignments;
    if (!split_top_level(value.substr(1, value.size() - 2), ',', &assignments)) return {};
    for (const auto& assignment : assignments) {
        std::string key, text;
        if (split_assignment(assignment, &key, &text) && iequals(trim_copy(key), member)) return text;
    }
    return {};
}
}

bool ConfigKey::read_int(int32_t* out, const std::string& member) const {
    return parse_int_text(config_member(*this, member), out);
}

bool ConfigKey::read_float(float* out, const std::string& member) const {
    return parse_float_text(config_member(*this, member), out);
}

const ConfigKey* ConfigSection::find(const std::string& key) const {
    for (const ConfigKey& kv : keys)
        if (kv.op != '!' && iequals(kv.key, key)) return &kv;
    return nullptr;
}

int ConfigSection::count(const std::string& key) const {
    int n = 0;
    for (const ConfigKey& kv : keys)
        if (kv.op != '!' && iequals(kv.key, key)) ++n;
    return n;
}

const ConfigSection* ConfigFile::section(const std::string& want) const {
    for (const ConfigSection& s : sections)
        if (iequals(s.name, want)) return &s;
    return nullptr;
}

const ConfigFile* ConfigDb::file(const std::string& want) const {
    for (const ConfigFile& f : files)
        if (iequals(f.name, want) || iequals(f.stem, want)) return &f;
    return nullptr;
}

const ConfigFile* ConfigDb::file_for_config(const std::string& config_name) const {
    std::string want = lower_copy(trim_copy(config_name));
    // A config name can be a dotted path ("Kynapse.KynapsePawn"); only the last
    // part names a file. A trailing ".ini" is tolerated.
    if (ends_with(want, ".ini")) want = want.substr(0, want.size() - 4);
    const size_t dot = want.rfind('.');
    if (dot != std::string::npos) want = want.substr(dot + 1);
    if (want.empty() || want == "none") return nullptr;
    const ConfigFile* best = nullptr;
    for (const ConfigFile& f : files) {
        // Only ini files can hold config values; a ".int" file with the same
        // stem is the localization file of a package.
        if (!ends_with(lower_copy(f.name), ".ini")) continue;
        const std::string stem = lower_copy(f.stem);
        if (stem != want && !ends_with(stem, want)) continue;
        // Exact name beats a suffix; among suffixes the shortest stem is the
        // most specific ("Game" -> "Xe-AliceGame" over "AliceGame").
        if (!best || stem.size() < best->stem.size()) best = &f;
    }
    return best;
}

const ConfigFile* ConfigDb::localization_file(const std::string& package_name) const {
    const ConfigFile* first = nullptr;
    for (const ConfigFile& f : files) {
        if (!iequals(f.stem, package_name)) continue;
        if (ends_with(lower_copy(f.name), ".ini")) continue;  // not a localization file
        const bool int_file = ends_with(lower_copy(f.name), ".int");
        if (int_file) return &f;
        if (!first) first = &f;
    }
    return first;
}

const ConfigSection* ConfigDb::section(const std::string& file_name,
                                       const std::string& section_name) const {
    const ConfigFile* f = file(file_name);
    return f ? f->section(section_name) : nullptr;
}

// ---------------------------------------------------------------------------
// Parsing.
// ---------------------------------------------------------------------------

namespace {

bool pc_text(const std::string& bytes, std::string& text) {
    if (bytes.compare(0, 3, "\xef\xbb\xbf") == 0) {
        text = bytes.substr(3);
    } else if (bytes.compare(0, 2, "\xff\xfe") == 0) {
        if (bytes.size() % 2) return false;
        auto unit = [&](size_t i) {
            return uint32_t(uint8_t(bytes[i])) | uint32_t(uint8_t(bytes[i + 1])) << 8;
        };
        for (size_t i = 2; i < bytes.size(); i += 2) {
            uint32_t c = unit(i);
            if (c >= 0xd800 && c <= 0xdbff) {
                if (i + 4 > bytes.size()) return false;
                const auto low = unit(i + 2);
                if (low < 0xdc00 || low > 0xdfff) return false;
                c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
                i += 2;
            } else if (c >= 0xdc00 && c <= 0xdfff) return false;
            IniReader::append_utf8(text, c);
        }
    } else {
        // Unmarked Western-language files in 41238 are Windows ANSI.
        static constexpr uint16_t high[] = {
            0x20ac,0xfffd,0x201a,0x0192,0x201e,0x2026,0x2020,0x2021,
            0x02c6,0x2030,0x0160,0x2039,0x0152,0xfffd,0x017d,0xfffd,
            0xfffd,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,
            0x02dc,0x2122,0x0161,0x203a,0x0153,0xfffd,0x017e,0x0178};
        for (unsigned char c : bytes)
            IniReader::append_utf8(text, c >= 128 && c < 160 ? high[c - 128] : c);
    }
    while (!text.empty() && !text.back()) text.pop_back();
    // A line ends at either sign: Launch.int has carriage returns alone (0113ab20).
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\r' && (i + 1 == text.size() || text[i + 1] != '\n')) text[i] = '\n';
    return text.find('\0') == std::string::npos;
}

// Per-source index. Defer erasure until the end of the source so replacing
// a translated key never shifts later slots or changes source order.
struct KeySlots {
    bool seen = false;
    std::vector<size_t> rows;
};
struct SectionIndex {
    size_t number;
    std::unordered_map<std::string, KeySlots> slots;
};

void merge_key(ConfigSection& section, KeySlots& slots, ConfigKey kv) {
    auto& keys = section.keys;
    auto& rows = slots.rows;
    const bool replace = !slots.seen && !kv.op;
    slots.seen = true;
    if (kv.op == '-' || kv.op == '+') {
        auto it = std::find_if(rows.begin(), rows.end(), [&](size_t i) {
            return keys[i].op != '!' && keys[i].value == kv.value;
        });
        if (kv.op == '-') {
            if (it == rows.end()) return;
            keys[*it].key.clear();
            rows.erase(it);
            if (!rows.empty()) return;
            kv.value.clear();
            kv.op = '!'; // explicit empty array clears the CDO
        } else if (it != rows.end()) return;
    }
    if (replace || kv.op == '!') {
        for (auto i : rows) keys[i].key.clear();
        rows.clear();
    }
    if (kv.op != '!') kv.op = 0;
    rows.push_back(keys.size());
    keys.push_back(std::move(kv));
}

struct PcSnapshot {
    std::string root;
    uint32_t revision;
    ConfigDb db;
};
std::mutex snapshot_lock;
std::unique_ptr<PcSnapshot> snapshot;

}  // namespace

bool merge_pc_config(const std::string& path, const std::string& bytes,
                     ConfigDb* db, std::string* err) {
    std::string text;
    if (!pc_text(bytes, text)) {
        if (err) *err = "invalid text encoding: " + path;
        return false;
    }
    const auto name = basename_of(path);
    auto stem = stem_of(name);
    const auto ext = lower_copy(name.substr(stem.size()));
    const bool ini = ext == ".ini";
    if (ini && iequals(stem.substr(0, 4), "base")) stem.erase(0, 4);
    else if (ini && iequals(stem.substr(0, 7), "default")) stem.erase(0, 7);
    ConfigFile* file = nullptr;
    for (auto& f : db->files)
        if (iequals(f.stem, stem) && ends_with(f.name, ".ini") == ini) file = &f;
    if (!file) {
        db->files.emplace_back();
        file = &db->files.back();
        file->stem = stem;
    }
    file->name = file->stem + ext;
    file->path = path;
    ++db->sources;
    ConfigSection* section = nullptr;
    std::unordered_map<std::string, SectionIndex> sections;
    for (size_t i = 0; i < file->sections.size(); ++i)
        sections.emplace(lower_copy(file->sections[i].name), SectionIndex{i, {}});
    SectionIndex* index = nullptr;
    for (size_t pos = 0; pos < text.size();) {
        const auto end = text.find('\n', pos);
        auto line = trim_copy(text.substr(pos, end - pos));
        pos = end == std::string::npos ? text.size() : end + 1;
        if (line.empty()) continue;
        if (line[0] == ';' || line[0] == '#' || line.compare(0, 2, "//") == 0) {
            ++db->comments;
            continue;
        }
        if (line[0] == '[' && line.find(']') != std::string::npos) {
            auto label = trim_copy(line.substr(1, line.find(']') - 1));
            auto entry = sections.emplace(lower_copy(label), SectionIndex{file->sections.size(), {}});
            index = &entry.first->second;
            if (entry.second) {
                file->sections.push_back({std::move(label), {}});
                ++db->sections;
            }
            section = &file->sections[index->number];
            if (index->slots.empty()) {
                for (size_t i = 0; i < section->keys.size(); ++i)
                    index->slots[lower_copy(section->keys[i].key)].rows.push_back(i);
            }
            continue;
        }
        const auto eq = line.find('=');
        if (!section || eq == std::string::npos) continue;
        ConfigKey kv;
        kv.op = key_operator(trim_copy(line.substr(0, eq)), &kv.key);
        kv.key = trim_copy(kv.key);
        if (kv.key.empty()) continue;
        kv.value = trim_copy(line.substr(eq + 1));
        if (ini) {
            bool quoted = false;
            for (size_t i = 0; i < kv.value.size(); ++i) {
                if (quoted && kv.value[i] == '\\') { ++i; continue; }
                if (kv.value[i] == '"') quoted = !quoted;
                const bool spaced = i && (kv.value[i - 1] == ' ' || kv.value[i - 1] == '\t');
                if (!quoted && ((kv.value[i] == ';' && i + 1 == kv.value.size()) ||
                                (spaced && (kv.value[i] == '#' || kv.value[i] == ';' ||
                                            kv.value.compare(i, 2, "//") == 0)))) {
                    kv.value = trim_copy(kv.value.substr(0, i));
                    break;
                }
            }
        }
        // A source may repeat plain array keys (e.g. BaseInput.Bindings).
        auto& slots = index->slots[lower_copy(kv.key)];
        merge_key(*section, slots, std::move(kv));
    }
    const int before = file->keys;
    file->keys = 0;
    for (auto& s : file->sections) {
        auto& keys = s.keys;
        keys.erase(std::remove_if(keys.begin(), keys.end(), [](const ConfigKey& k) {
            return k.key.empty();
        }), keys.end());
        file->keys += int(keys.size());
    }
    db->keys += file->keys - before;
    return true;
}

void invalidate_pc_config() {
    std::lock_guard<std::mutex> guard(snapshot_lock);
    snapshot.reset();
}

bool load_pc_config(const std::string& game_root, const std::string& language,
                    ConfigDb* db, std::string* err, bool keep_snapshot) {
    std::lock_guard<std::mutex> guard(snapshot_lock);
    const auto revision = vfs::config_generation();
    if (snapshot && snapshot->revision == revision && snapshot->root == game_root &&
        snapshot->db.language == language) {
        if (keep_snapshot) {
            *db = snapshot->db;
        } else {
            *db = std::move(snapshot->db);
            snapshot.reset();
        }
        return true;
    }
    snapshot.reset();
    ConfigDb merged;
    auto fail = [&](const std::string& msg) { if (err) *err = msg; return false; };
    auto load = [&](const std::string& folder, const std::string& prefix, const std::string& ext) {
        const auto path = game_root + "/" + folder;
        std::vector<std::string> entries, files;
        if (!vfs::list_dir(path,&entries)) return fail("cannot open " + path);
        for (const auto& entry : entries) {
            const auto name = lower_copy(entry);
            if (name.compare(0, prefix.size(), prefix) == 0 && ends_with(name, ext))
                files.push_back(entry);
        }
        if (files.empty()) return fail("no " + ext + " files in " + path);
        std::sort(files.begin(), files.end());
        for (const auto& name : files) {
            const auto source = path + "/" + name;
            std::unique_ptr<FILE, decltype(&std::fclose)> f(amr::vfs::open_stdio(source.c_str()), std::fclose);
            if (!f) return fail("cannot open " + source);
            std::string bytes;
            char block[8192];
            while (const auto n = std::fread(block, 1, sizeof block, f.get())) {
                bytes.append(block, n);
                if (bytes.size() > 16 * 1024 * 1024) return fail("oversize config: " + source);
            }
            if (std::ferror(f.get())) return fail("read failed: " + source);
            if (!merge_pc_config(source, bytes, &merged, err)) return false;
        }
        return true;
    };
    if (language.size() != 3 || language.find_first_not_of(
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != std::string::npos)
        return fail("not a PC language: " + language);
    if (!load("Engine/Config", "base", ".ini") || !load("TdGame/Config", "default", ".ini"))
        return false;
    for (std::string lang : {std::string("INT"), language}) {
        int folders = 0;  // Portuguese has the texts of the game and none of the engine: English ones stay
        for (std::string owner : {"Engine", "TdGame"}) {
            const auto folder = owner + "/Localization/" + lang;
            std::vector<std::string> entries;
            if (!vfs::list_dir(game_root + "/" + folder,&entries)) continue;
            if (!load(folder, "", "." + lower_copy(lang))) return false;
            ++folders;
        }
        if (folders != 2 && (!folders || iequals(lang, "INT"))) return fail("no texts for " + lang);
        if (iequals(lang, language)) break;
    }
    merged.language = language;
    if (keep_snapshot) snapshot.reset(new PcSnapshot{game_root, revision, merged});
    *db = std::move(merged);
    return true;
}

std::string localized_text(const std::string& value) {
    std::string text;
    for (size_t at = 0; at < value.size();) {
        if (value.compare(at, 6, "%GAME%") == 0) { text += "Td"; at += 6; }
        else text += value[at++];
    }
    std::string out;
    if (text.empty() || text[0] != '"') {  // without quotes three signs only, and only as small letters
        for (size_t at = 0; at < text.size(); ++at) {
            const char next = text[at] == '\\' && at + 1 < text.size() ? text[at + 1] : 0;
            const char sign = next == 'n' ? '\n' : next == 'r' ? '\r' : next == 't' ? '\t' : 0;
            out += sign ? sign : text[at];
            at += sign != 0;
        }
        return out;
    }
    text.erase(0, 1);
    if (!text.empty() && text.back() == '"') text.pop_back();
    auto digit = [&](size_t at) {
        const int c = at < text.size() ? uint8_t(text[at]) : 0;
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
             : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0;
    };
    auto step = [&](size_t at) {  // the next letter, however many bytes it has
        do ++at; while (at < text.size() && (uint8_t(text[at]) & 0xc0) == 0x80);
        return at;
    };
    for (size_t at = 0; at < text.size();) {
        if (text[at] != '\\') { out += text[at++]; continue; }
        const char next = at + 1 < text.size() ? text[at + 1] : 0;
        if (next == '\\' || next == '"') { out += next; at += 2; continue; }
        // Two hexadecimal digits; what is no digit counts as 0, so "\n" is lost with the letter after it.
        const size_t low = step(at + 1);
        if (const int c = digit(at + 1) * 16 + digit(low)) IniReader::append_utf8(out, uint32_t(c));
        at = step(low);
    }
    return out;
}

std::string localize(const ConfigDb& db, const std::string& section, const std::string& key,
                     const std::string& package) {
    const auto* file = db.localization_file(package);
    const auto* found = file ? file->section(section) : nullptr;
    if (!found) return {};
    // The PC finds the last of two lines with the same key.
    for (auto it = found->keys.rbegin(); it != found->keys.rend(); ++it)
        if (iequals(it->key, key)) {
            auto text = localized_text(it->value);
            const auto note = text.find("###");
            return note == std::string::npos ? text : text.substr(0, note);
        }
    return {};
}

bool parse_coalesced(const void* data, size_t size, ConfigDb* db, std::string* err) {
    auto fail = [&](const std::string& why, size_t at) {
        if (err) {
            *err = why + " at offset " + std::to_string(at);
            if (size == 0) *err += " (empty file)";
        }
        return false;
    };
    if (!db) return fail("no database", 0);
    *db = ConfigDb();
    if (!data || size < 4) return fail("empty coalesced file", 0);
    IniReader r(static_cast<const uint8_t*>(data), size);
    int32_t file_count = 0;
    if (!r.i32(&file_count)) return fail("cannot read the file count", 0);
    if (file_count < 0 || file_count > kMaxFiles)
        return fail("implausible file count " + std::to_string(file_count), 0);
    db->files.reserve(size_t(file_count));
    for (int32_t fi = 0; fi < file_count; ++fi) {
        ConfigFile f;
        if (!r.text(&f.path)) return fail("truncated file path", r.pos());
        f.name = basename_of(f.path);
        f.stem = stem_of(f.name);
        int32_t section_count = 0;
        if (!r.i32(&section_count)) return fail("truncated section count", r.pos());
        if (section_count < 0 || section_count > kMaxEntries)
            return fail("implausible section count " + std::to_string(section_count), r.pos());
        f.sections.reserve(size_t(section_count));
        for (int32_t si = 0; si < section_count; ++si) {
            ConfigSection s;
            if (!r.text(&s.name)) return fail("truncated section name", r.pos());
            int32_t key_count = 0;
            if (!r.i32(&key_count)) return fail("truncated key count", r.pos());
            if (key_count < 0 || key_count > kMaxEntries)
                return fail("implausible key count " + std::to_string(key_count), r.pos());
            s.keys.reserve(size_t(key_count));
            for (int32_t ki = 0; ki < key_count; ++ki) {
                ConfigKey kv;
                std::string raw;
                if (!r.text(&raw)) return fail("truncated key", r.pos());
                if (!r.text(&kv.value)) return fail("truncated value", r.pos());
                if (!raw.empty() && raw[0] == ';') {
                    ++db->comments;  // a source comment the cooker kept as data
                    continue;
                }
                kv.op = key_operator(raw, &kv.key);
                if (kv.key.empty()) continue;
                s.keys.push_back(std::move(kv));
                ++f.keys;
                ++db->keys;
            }
            ++db->sections;
            f.sections.push_back(std::move(s));
        }
        db->files.push_back(std::move(f));
    }
    if (!r.ok()) return fail("container ended early", r.pos());
    if (r.pos() != size)
        return fail("trailing bytes after the last value (" + std::to_string(size - r.pos()) + ")",
                    r.pos());
    return true;
}

bool load_coalesced(const std::string& path, ConfigDb* db, std::string* err, Sha256Digest* digest) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (err) *err = "cannot open " + path;
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n < 0) {
        std::fclose(f);
        if (err) *err = "cannot size " + path;
        return false;
    }
    std::vector<uint8_t> buf(size_t(n > 0 ? n : 0));
    const size_t got = n > 0 ? std::fread(buf.data(), 1, size_t(n), f) : 0;
    std::fclose(f);
    if (got != size_t(n)) {
        if (err) *err = "short read on " + path;
        return false;
    }
    if (digest) {
        Sha256 hash;
        hash.update(buf.data(), buf.size());
        *digest = hash.digest();
    }
    return parse_coalesced(buf.data(), buf.size(), db, err);
}

// ---------------------------------------------------------------------------
// Importing UE3 property text.
// ---------------------------------------------------------------------------

namespace {

constexpr int kMaxImportDepth = 32;

class Applier {
public:
    // `keep` is for one object: a text of a list goes into the element that the configuration made.
    Applier(Linker& lk, ConfigStats* st, bool localized, bool keep = false)
        : lk_(lk), st_(st), localized_(localized), keep_(keep) {}

    // Whether the pass owns this property: config skips localized properties,
    // the localization pass only takes them.
    bool imports(const Property* p) const {
        if (!p) return false;
        const bool loc = (p->prop_flags & CPF_Localized) != 0;
        if (localized_) return loc || (keep_ && holds_text(p));
        return (p->prop_flags & CPF_Config) != 0 && !loc;
    }

    // UProperty 168: a list or a struct with a localised member (01110260).
    static bool holds_text(const Property* p) {
        if (p->pk == PropKind::Array) p = prop_inner(p);
        const auto* type = p && p->pk == PropKind::Struct ? prop_struct_type(p) : nullptr;
        if (!type) return false;
        for (const Property* member : type->all_props)
            if ((member->prop_flags & CPF_Localized) != 0 || holds_text(member)) return true;
        return false;
    }

    bool has_props(const Struct* cls) const {
        for (const Property* p : cls->all_props)
            if (imports(p)) return true;
        return false;
    }

    // Applies every key of `sec` that names an owned property of `cls`, writing
    // into `props` (a CDO value buffer). Fills `applied` with the properties
    // that received a value. `where` prefixes diagnostics.
    void section(const ConfigSection& sec, Struct* cls, uint8_t* props, const std::string& where,
                 std::set<const Property*>* applied);

private:
    bool apply_value(const Property* p, const std::string& text, uint8_t* dst, int depth);
    bool apply_array(const Property* p, const std::string& text, uint8_t* dst, int index,
                     bool first, int depth);
    bool apply_struct(Struct* s, const std::string& text, uint8_t* dst, int depth);
    void fail(const std::string& why);

    Linker& lk_;
    ConfigStats* st_;
    bool localized_ = false;
    bool keep_ = false;
    std::string where_;   // "Class.Property" of the value being imported
    std::string text_;    // ... and its text, for the grouped diagnostic
};

void Applier::fail(const std::string& why) {
    ++st_->import_failed;
    int& n = st_->failed[why];
    ++n;
    if (st_->failed_example.find(why) == st_->failed_example.end())
        st_->failed_example[why] = where_ + " = \"" + text_ + "\"";
}

bool Applier::apply_value(const Property* p, const std::string& text, uint8_t* dst, int depth) {
    if (!p || !dst || depth > kMaxImportDepth) return false;
    switch (p->pk) {
    case PropKind::Byte: {
        int32_t v = 0;
        const Enum* en =
            p->ref && p->ref->kind == ObjKind::Enum ? static_cast<const Enum*>(p->ref) : nullptr;
        if (en) {
            const std::string want = text_value(text);
            for (size_t i = 0; i < en->values.size(); ++i) {
                if (!iequals(names().str(en->values[i]), want)) continue;
                *dst = uint8_t(i);
                return true;
            }
        }
        if (!parse_int_text(text, &v) || v < 0 || v > 255) {
            fail("byte: not a number or enum value");
            return false;
        }
        *dst = uint8_t(v);
        return true;
    }
    case PropKind::Int: {
        int32_t v = 0;
        if (!parse_int_text(text, &v)) {
            fail("int: not a number");
            return false;
        }
        std::memcpy(dst, &v, 4);
        return true;
    }
    case PropKind::Float: {
        float v = 0;
        if (!parse_float_text(text, &v, lk_.profile() == GameProfile::MirrorsEdge)) {
            fail("float: not a number");
            return false;
        }
        std::memcpy(dst, &v, 4);
        return true;
    }
    case PropKind::Bool: {
        bool b = false;
        if (!parse_bool_text(text, &b)) {
            fail("bool: not true/false/1/0");
            return false;
        }
        bool_set(p, dst, b);
        return true;
    }
    case PropKind::Name: {
        const std::string s = text_value(text);
        const Name n = s.empty() ? Name() : names().make(s);
        std::memcpy(dst, &n, sizeof n);
        return true;
    }
    case PropKind::Str: {
        str_set(*reinterpret_cast<ScriptArray*>(dst), text_value(text));
        return true;
    }
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component: {
        const std::string path = object_path_text(text);
        Object* o = nullptr;
        if (!path.empty() && !iequals(path, "none")) {
            o = lk_.find(path);
            if (!o) {
                ++st_->objects_missing;
                int& n = st_->missing_objects[path];
                ++n;
            }
        }
        std::memcpy(dst, &o, sizeof o);
        return true;
    }
    case PropKind::Interface: {
        const std::string path = object_path_text(text);
        ScriptInterface si;
        if (!path.empty() && !iequals(path, "none")) {
            si.object = lk_.find(path);
            if (!si.object) {
                ++st_->objects_missing;
                ++st_->missing_objects[path];
            }
        }
        std::memcpy(dst, &si, sizeof si);
        return true;
    }
    case PropKind::Delegate: {
        // Config delegates are written either as "None" or as a parenthesised
        // (Object=Path,Function=Name) pair; a bare path leaves the function out.
        ScriptDelegate d;
        const std::string t = trim_copy(text);
        if (iequals(t, "none") || t.empty()) {
            std::memcpy(dst, &d, sizeof d);
            return true;
        }
        if (t.front() == '(') {
            std::string inner = t;
            if (inner.size() < 2 || inner.back() != ')') {
                fail("delegate: malformed text");
                return false;
            }
            std::vector<std::string> parts;
            if (!split_top_level(inner.substr(1, inner.size() - 2), ',', &parts)) {
                fail("delegate: malformed text");
                return false;
            }
            for (const std::string& part : parts) {
                std::string key, value;
                if (!split_assignment(part, &key, &value)) continue;
                key = trim_copy(key);
                if (iequals(key, "Object")) {
                    const std::string path = object_path_text(value);
                    d.object = path.empty() || iequals(path, "none") ? nullptr : lk_.find(path);
                    if (!d.object && !path.empty() && !iequals(path, "none")) {
                        ++st_->objects_missing;
                        ++st_->missing_objects[path];
                    }
                } else if (iequals(key, "Function")) {
                    const std::string fn = text_value(value);
                    if (!fn.empty() && !iequals(fn, "none")) d.function = names().make(fn);
                }
            }
        } else {
            const std::string path = object_path_text(t);
            d.object = iequals(path, "none") || path.empty() ? nullptr : lk_.find(path);
            if (!d.object && !path.empty() && !iequals(path, "none")) {
                ++st_->objects_missing;
                ++st_->missing_objects[path];
            }
        }
        std::memcpy(dst, &d, sizeof d);
        return true;
    }
    case PropKind::Struct: {
        Struct* s = prop_struct_type(p);
        if (!s) {
            fail("struct: no type");
            return false;
        }
        return apply_struct(s, text, dst, depth + 1);
    }
    case PropKind::Array:
        return apply_array(p, text, dst, /*index=*/-1, /*first=*/true, depth + 1);
    default:
        fail("property kind without a text importer");
        return false;
    }
}

bool Applier::apply_struct(Struct* s, const std::string& text, uint8_t* dst, int depth) {
    const std::string t = trim_copy(text);
    if (t.empty()) return true;
    if (t.size() < 2 || t.front() != '(' || t.back() != ')') {
        fail("struct: text is not parenthesised");
        return false;
    }
    const std::string inner = t.substr(1, t.size() - 2);
    if (trim_copy(inner).empty()) return true;
    std::vector<std::string> parts;
    if (!split_top_level(inner, ',', &parts)) {
        fail("struct: unbalanced text");
        return false;
    }
    // Group by member so a repeated member key appends to one array, and keep
    // the order the keys appeared in.
    std::vector<std::string> order;
    std::map<std::string, std::vector<std::pair<int, std::string>>> members;
    for (const std::string& part : parts) {
        std::string key, value;
        if (!split_assignment(part, &key, &value)) {
            fail("struct: member without '='");
            return false;
        }
        std::string pname;
        int index = -1;
        if (!split_key_index(trim_copy(key), &pname, &index)) {
            fail("struct: malformed member key");
            return false;
        }
        if (!members.count(pname)) order.push_back(pname);
        members[pname].emplace_back(index, value);
    }
    std::set<const Property*> cleared;
    bool ok = true;
    for (const std::string& pname : order) {
        Property* p = s->find_prop(names().make(pname));
        if (!p) {
            ++st_->unknown_keys[where_ + ": member " + pname];
            continue;
        }
        const int32_t es = prop_element_stride(p);
        const int32_t dim = std::max(p->array_dim, 1);
        for (const auto& item : members[pname]) {
            int index = item.first;
            if (index >= dim) {
                fail("struct: member index out of range");
                ok = false;
                break;
            }
            uint8_t* at = dst + p->offset + size_t(index < 0 ? 0 : index) * size_t(es);
            if (p->pk == PropKind::Array) {
                const bool first = cleared.insert(p).second;
                // For a static array of arrays the index picked the element
                // already; a dynamic array's index names its element.
                if (!apply_array(p, item.second, at, dim > 1 ? -1 : index, first, depth + 1)) {
                    ok = false;
                    break;
                }
            } else if (!apply_value(p, item.second, at, depth + 1)) {
                ok = false;
                break;
            }
        }
    }
    return ok;
}

bool Applier::apply_array(const Property* p, const std::string& text, uint8_t* dst, int index,
                          bool first, int depth) {
    Property* inner = prop_inner(p);
    if (!inner) {
        fail("array: no element property");
        return false;
    }
    const int32_t es = prop_element_stride(inner);
    if (es <= 0) {
        fail("array: element has no size");
        return false;
    }
    ScriptArray& a = *reinterpret_cast<ScriptArray*>(dst);
    if (index >= 0) {
        // "Key[n]": one named element of a dynamic array. Elements the ini does
        // not name keep whatever the class default object already has.
        if (a.num <= index) array_resize(a, index + 1, es);
        if (a.num <= index || !a.data) {
            fail("array: out of memory");
            return false;
        }
        uint8_t* d = static_cast<uint8_t*>(a.data) + size_t(index) * size_t(es);
        if (first && !keep_) prop_destroy_elem(inner, d);
        if (inner->pk == PropKind::Struct && first && !keep_)
            struct_reset_to_defaults(prop_struct_type(inner), d);
        return apply_value(inner, text, d, depth + 1);
    }
    if (first) prop_destroy_elem(p, dst);  // the section's values replace the array
    std::vector<std::string> elems;
    const std::string t = trim_copy(text);
    const bool parenthesised = t.size() >= 2 && t.front() == '(' && t.back() == ')';
    if (inner->pk == PropKind::Struct) {
        // "(Name=..,Command=..)" is one struct element; "((A=1),(A=2))" is a
        // list of them, which is how an array of structs is written when it
        // appears as a member of another struct.
        bool list = false;
        if (parenthesised) {
            const std::string in = trim_copy(t.substr(1, t.size() - 2));
            list = !in.empty() && in.front() == '(';
        }
        if (list) {
            if (!split_top_level(t.substr(1, t.size() - 2), ',', &elems)) {
                fail("array: unbalanced list");
                return false;
            }
        } else {
            elems.push_back(text);
        }
    } else if (parenthesised) {
        const std::string in = t.substr(1, t.size() - 2);
        if (!trim_copy(in).empty() && !split_top_level(in, ',', &elems)) {
            fail("array: unbalanced list");
            return false;
        }
    } else if (!t.empty()) {
        elems.push_back(t);
    }
    for (const std::string& e : elems) {
        const int32_t at = a.num;
        array_resize(a, at + 1, es);
        if (a.num <= at) {
            fail("array: out of memory");
            return false;
        }
        uint8_t* d = static_cast<uint8_t*>(a.data) + size_t(at) * size_t(es);
        if (inner->pk == PropKind::Struct) struct_reset_to_defaults(prop_struct_type(inner), d);
        if (!apply_value(inner, e, d, depth + 1)) return false;
    }
    return true;
}

void Applier::section(const ConfigSection& sec, Struct* cls, uint8_t* props,
                      const std::string& where, std::set<const Property*>* applied) {
    std::map<const Property*, std::set<int>> cleared;  // array elements already reset
    std::set<const Property*> cleared_all;
    for (const ConfigKey& kv : sec.keys) {
        std::string name;
        int index = -1;
        if (!split_key_index(kv.key, &name, &index)) continue;
        Property* p = cls->find_prop(names().make(name));
        if (!p) {
            ++st_->unknown_keys[where + " " + kv.key];
            continue;
        }
        if (!imports(p)) continue;  // the other pass owns it (localized property)
        where_ = where + "." + names().str(p->name);
        text_ = kv.value;
        if (kv.op == '-') continue;  // source "remove" line: cooked data is merged
        const int32_t es = prop_element_stride(p);
        const int32_t dim = std::max(p->array_dim, 1);
        if (p->pk == PropKind::Array) {
            if (dim > 1) {
                if (index >= dim) {
                    fail("key index out of range");
                    continue;
                }
                // A static array of arrays: the index picks the element array.
                const int slot = index < 0 ? 0 : index;
                uint8_t* at = props + p->offset + size_t(slot) * size_t(es);
                const bool first = cleared[p].insert(slot).second;
                if (kv.op == '!') {
                    prop_destroy_elem(p, at);
                    applied->insert(p);
                    continue;
                }
                if (apply_array(p, kv.value, at, -1, first, 0)) {
                    applied->insert(p);
                    ++st_->applied_by_kind[prop_kind_name(p->pk)];
                }
            } else if (index >= 0) {
                uint8_t* at = props + p->offset;
                const bool first = cleared[p].insert(index).second;
                if (kv.op == '!') {
                    prop_destroy_elem(p, at);
                    applied->insert(p);
                    continue;
                }
                if (apply_array(p, kv.value, at, index, first, 0)) {
                    applied->insert(p);
                    ++st_->applied_by_kind[prop_kind_name(p->pk)];
                }
            } else {
                uint8_t* at = props + p->offset;
                const bool first = cleared_all.insert(p).second;
                if (kv.op == '!') {
                    prop_destroy_elem(p, at);
                    applied->insert(p);
                    continue;
                }
                if (apply_array(p, kv.value, at, -1, first, 0)) {
                    applied->insert(p);
                    ++st_->applied_by_kind[prop_kind_name(p->pk)];
                }
            }
            continue;
        }
        if (index >= dim) {
            fail("key index out of range");
            continue;
        }
        uint8_t* at = props + p->offset + size_t(index < 0 ? 0 : index) * size_t(es);
        if (apply_value(p, kv.value, at, 0)) {
            applied->insert(p);
            ++st_->applied_by_kind[prop_kind_name(p->pk)];
        }
    }
}

// ---------------------------------------------------------------------------
// Application pass.
// ---------------------------------------------------------------------------

struct InheritedValue {
    const Property* prop = nullptr;
    Value from;  // the value a subclass inherits before its own config
    Value to;    // the value the superclass's config produced
};
using InheritMap = std::map<const Property*, std::shared_ptr<const InheritedValue>>;

std::string section_name_of(const Class* c) {
    const std::string pkg = c->package ? c->package->name() : std::string();
    return pkg.empty() ? names().str(c->name) : pkg + "." + names().str(c->name);
}

int class_depth(const Class* c) {
    int d = 0;
    for (const Class* k = c->super_class(); k && d < 256; k = k->super_class()) ++d;
    return d;
}

void apply_pass(Linker& lk, const ConfigDb& db, bool localized, const std::vector<Class*>& classes,
                ConfigStats* st) {
    Applier applier(lk, st, localized);
    std::map<const Class*, InheritMap> inherit;
    const InheritMap empty;
    for (Class* c : classes) {
        Object* cdo = c->cdo;
        if (!cdo || !cdo->props) continue;
        uint8_t* props = cdo->props;

        const ConfigSection* sec = nullptr;
        if (localized) {
            if (c->package) {
                const ConfigFile* f = db.localization_file(c->package->name());
                if (f) sec = f->section(names().str(c->name));
            }
        } else {
            const std::string cfg = names().str(c->config_name);
            const ConfigFile* f = db.file_for_config(cfg);
            if (f) sec = f->section(section_name_of(c));
            else if (applier.has_props(c)) ++st->classes_without_file;
        }
        // Properties the class's own section names.
        std::set<const Property*> own;
        if (sec) {
            for (const ConfigKey& kv : sec->keys) {
                if (kv.op == '-') continue;  // a remove line sets nothing
                std::string name;
                int index = -1;
                if (!split_key_index(kv.key, &name, &index)) continue;
                Property* p = c->find_prop(names().make(name));
                if (p && applier.imports(p)) own.insert(p);
            }
        }

        // Original values of the properties the own section will touch, so a
        // subclass that shares them can pick the config value up too.
        std::map<const Property*, Value> orig;
        for (const Property* p : own) value_capture(p, props + p->offset, &orig[p]);

        std::set<const Property*> applied;
        if (sec) applier.section(*sec, c, props, sec->name, &applied);
        for (const Property* p : applied) note_store(cdo, p, props + p->offset);

        // The superclass's config values this class inherits for everything its
        // own section did not set.
        const auto super = inherit.find(c->super_class());
        const auto& parent = super == inherit.end() ? empty : super->second;
        InheritMap next;
        std::set<const Property*> inherited;
        for (const auto& kv : parent) {
            const Property* p = kv.first;
            if (applied.count(p)) continue;  // the class's own value wins
            uint8_t* dst = props + p->offset;
            if (!value_equal(p, dst, kv.second->from)) continue;  // own package default
            value_assign(p, dst, kv.second->to);
            note_store(cdo, p, dst);
            inherited.insert(p);
            next[p] = kv.second;
        }
        for (const Property* p : applied) {
            Value now;
            value_capture(p, props + p->offset, &now);
            auto it = orig.find(p);
            if (it == orig.end()) continue;
            // Record the value for the subclasses even when it is unchanged: UE3
            // builds a subclass CDO from the superclass's post-config CDO, so
            // every applied key is part of what a subclass starts from.
            auto rec = std::make_shared<InheritedValue>();
            rec->prop = p;
            rec->from = it->second;
            rec->to = std::move(now);
            next[p] = rec;
        }
        inherit[c] = std::move(next);

        // Statistics.
        if (applier.has_props(c)) {
            if (localized) ++st->classes_with_localized;
            else ++st->classes_with_config;
        }
        if (sec && !localized) ++st->classes_with_section;
        for (const Property* p : c->all_props) {
            if (!applier.imports(p)) continue;
            if (applied.count(p)) {
                if (localized) ++st->localized_applied;
                else ++st->props_applied;
            } else if (inherited.count(p)) {
                if (localized) ++st->localized_inherited;
                else ++st->props_inherited;
            } else if (localized) {
                ++st->localized_no_value;
            } else {
                ++st->props_no_value;
            }
        }
    }
}

}  // namespace

bool apply_object_config(Linker& lk, const ConfigDb& db, Object* object, const std::string& name) {
    if (!object || !object->cls || !object->props) return false;
    Class* type = object->cls;
    const std::string section = name + " " + names().str(type->name);
    ConfigStats stats;
    std::set<const Property*> applied;
    const auto* values = db.file_for_config(names().str(type->config_name));
    const auto* found = values ? values->section(section) : nullptr;
    if (found) Applier(lk, &stats, false, true).section(*found, type, object->props, section, &applied);
    const auto* texts = type->package ? db.localization_file(type->package->name()) : nullptr;
    if (const auto* text = texts ? texts->section(section) : nullptr)
        Applier(lk, &stats, true, true).section(*text, type, object->props, section, &applied);
    return found != nullptr;
}

ConfigStats apply_config(Linker& lk, const ConfigDb& game_ini, const ConfigDb& loc) {
#ifndef __vita__
    ActivationCounter timer(lk.boot_timing.enabled ? &lk.boot_timing.apply_config_us : nullptr);
#endif
    ConfigStats st;
    std::vector<Class*> classes;
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Class) continue;
        auto* c = static_cast<Class*>(o);
        if (!c->cdo || !c->cdo->props) continue;
        classes.push_back(c);
    }
    st.classes = int(classes.size());
    // Super-first, so a class always sees the value its superclass's config
    // produced (UE3 constructs the CDO from the superclass's CDO).
    std::stable_sort(classes.begin(), classes.end(), [](const Class* a, const Class* b) {
        return class_depth(a) < class_depth(b);
    });

    apply_pass(lk, game_ini, /*localized=*/false, classes, &st);
    apply_pass(lk, loc, /*localized=*/true, classes, &st);

    // Ini sections that name no loaded class (engine ini sections, editor-only
    // classes, packages this build does not load). Localization files are
    // skipped: their section name is a class or a script Localize() group.
    const ConfigDb* dbs[2] = {&game_ini, &loc};
    for (int i = 0; i < 2; ++i) {
        if (i == 1 && dbs[1] == dbs[0]) break;
        for (const ConfigFile& f : dbs[i]->files) {
            if (!ends_with(lower_copy(f.name), ".ini")) continue;
            for (const ConfigSection& s : f.sections) {
                if (iequals(s.name, "IniVersion")) continue;  // cook metadata
                if (lk.find_class(s.name)) {
                    ++st.sections_matched;
                    continue;
                }
                ++st.sections_unmatched;
                if (st.unmatched_sections.size() < 200)
                    st.unmatched_sections.push_back(f.name + " [" + s.name + "]");
            }
        }
    }
    return st;
}

}  // namespace amr
