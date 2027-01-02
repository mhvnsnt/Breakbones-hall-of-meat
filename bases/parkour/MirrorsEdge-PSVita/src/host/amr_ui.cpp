// Host tool: the game's Scaleform UI. Inventories every GFxMovieInfo asset in
// the packages, extracts the raw payloads, reads their tag tables and
// ActionScript version, lists the GFxMoviePlayer subclasses/instances that
// reference them and the calls the UnrealScript side makes. See docs/UI.md.
//
//   amr_ui [--packages DIR] [--out DIR] [--list] [--no-extract]
//          [--classes PATH] [--functions PATH] [--script-calls]
//          [--levels] [--refs PATH]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/props.h"
#include "core/script.h"
#include "core/natives_gfx.h"
#include "core/scenario.h"

using namespace amr;

namespace {

struct Options {
    std::string packages = "../amr-data/packages";
    std::string out = "../amr-data/ui";
    bool list_only = false;
    bool extract = true;
    bool levels = false;
    bool script_calls = false;
    bool as_calls = false;
    bool full = false;
    std::string natives;
    std::string classes;
    std::string functions;
    std::string refs;
    std::string detail;
    std::string find;
    std::string calls_to;
    std::string route;
    int ticks = 900;
};

class HostPlatform : public ScenarioHost {
public:
    double now_ms() override {
        using clock = std::chrono::steady_clock;
        static const clock::time_point origin = clock::now();
        return std::chrono::duration<double, std::milli>(clock::now() - origin).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        return stream ? Package::load_file(path, Package::Mode::kStream, error)
                      : Package::load_file(path, error);
    }
    bool file_exists(const std::string& path) override {
        if (std::FILE* f = std::fopen(path.c_str(), "rb")) {
            std::fclose(f);
            return true;
        }
        return false;
    }
    void log(const std::string& line) override { std::printf("%s\n", line.c_str()); }
    void error(const std::string& text) override { std::fprintf(stderr, "%s\n", text.c_str()); }
};

void print_gfx_stats() {
    const GfxStats& s = gfx_stats();
    std::printf("\nGFx native calls: %llu\n",
                static_cast<unsigned long long>(s.total_native_calls));
    std::printf("by native:\n");
    for (auto& kv : s.native_calls)
        std::printf("  %6llu %s\n", static_cast<unsigned long long>(kv.second),
                    kv.first.c_str());
    std::printf("by movie and UnrealScript caller:\n");
    for (auto& kv : s.movie_callers)
        std::printf("  %6llu %s\n", static_cast<unsigned long long>(kv.second),
                    kv.first.c_str());
    std::printf("movie starts:\n");
    for (auto& kv : s.starts)
        std::printf("  %6llu %s\n", static_cast<unsigned long long>(kv.second),
                    kv.first.c_str());
    std::printf("ActionScript calls (movie|path):\n");
    for (auto& kv : s.action_script)
        std::printf("  %6llu %s\n", static_cast<unsigned long long>(kv.second),
                    kv.first.c_str());
    std::printf("Invoke calls (movie|method|args):\n");
    for (auto& kv : s.invokes)
        std::printf("  %6llu %s\n", static_cast<unsigned long long>(kv.second),
                    kv.first.c_str());
    std::printf("FSCommand callbacks (cmd|arg):\n");
    for (auto& kv : s.fscommands)
        std::printf("  %6llu %s\n", static_cast<unsigned long long>(kv.second),
                    kv.first.c_str());
}

const char* kPackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI",
                           "Kynapse", "AliceGame"};
const char* kLevels[] = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};

Property* find_prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

std::string prop_str(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props || p->pk != PropKind::Str) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset));
}

bool prop_bool(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}

int32_t prop_int(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return 0;
    if (p->pk == PropKind::Int) {
        int32_t v = 0;
        std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
    if (p->pk == PropKind::Byte) return int32_t(*(o->props + p->offset));
    return 0;
}

ScriptArray* prop_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props || p->pk != PropKind::Array) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}

std::string sanitize(const std::string& s) {
    std::string r;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-' || c == '.')
            r.push_back(c);
        else
            r.push_back('_');
    }
    return r;
}

float pixel_bytes(int format) {
    switch (format) {
        case 1: return 16.f;   // A32B32G32R32F
        case 2: return 4.f;    // A8R8G8B8
        case 3: return 1.f;    // G8
        case 4: return 2.f;    // G16
        case 5: return 0.5f;   // DXT1
        case 6: return 1.f;    // DXT3
        case 7: return 1.f;    // DXT5
        case 10: return 8.f;   // FloatRGBA
        case 12: return 4.f;   // ShadowDepth
        case 14: return 4.f;   // R32F
        case 15: return 4.f;   // G16R16
        case 16: return 4.f;   // G16R16F
        case 18: return 8.f;   // G32R32F
        case 19: return 4.f;   // A2B10G10R10
        case 20: return 8.f;   // A16B16G16R16
        case 22: return 2.f;   // R16F
        case 24: return 1.f;   // BC5
        case 25: return 2.f;   // V8U8
        case 27: return 4.f;   // FloatR11G11B10
        case 28: return 1.f;   // A8
        case 31: return 1.f;   // PVRTC2 (2 bits + 2-bit alpha)
        case 32: return 0.5f;  // PVRTC4
        default: return 4.f;
    }
}

std::string class_name(Object* o) {
    return o && o->cls ? names().str(o->cls->name) : std::string("?");
}

// ---------------------------------------------------------------- SWF reader

struct SwfHeader {
    bool ok = false;
    std::string signature;
    int version = 0;
    uint32_t file_length = 0;
    float frame_rate = 0.f;
    int frame_count = 0;
    int width = 0, height = 0;
    bool compressed = false;
};

SwfHeader parse_swf_header(const uint8_t* d, size_t n) {
    SwfHeader h;
    if (n < 8) return h;
    h.signature.assign(reinterpret_cast<const char*>(d), 3);
    if (h.signature != "FWS" && h.signature != "CWS" && h.signature != "GFX" &&
        h.signature != "CFX")
        return h;
    h.compressed = h.signature == "CWS" || h.signature == "CFX";
    h.version = d[3];
    h.file_length = uint32_t(d[4]) | (uint32_t(d[5]) << 8) | (uint32_t(d[6]) << 16) |
                    (uint32_t(d[7]) << 24);
    if (h.compressed) {
        h.ok = true;
        return h;
    }
    size_t p = 8;
    if (p >= n) return h;
    uint32_t bits = d[p] >> 3;
    if (bits == 0 || bits > 24) return h;
    size_t rect_bytes = (5 + 4 * size_t(bits) + 7) / 8;
    size_t bit_pos = 8 * p + 5;
    auto bits_at = [&](int off, int count) -> int32_t {
        int32_t v = 0;
        for (int i = 0; i < count; ++i) {
            size_t bp = bit_pos + size_t(off + i);
            size_t byte = bp / 8;
            if (byte >= n) return v;
            v = (v << 1) | ((d[byte] >> (7 - (bp % 8))) & 1);
        }
        return v;
    };
    int32_t xmin = bits_at(0, int(bits));
    int32_t xmax = bits_at(int(bits), int(bits));
    int32_t ymin = bits_at(int(bits) * 2, int(bits));
    int32_t ymax = bits_at(int(bits) * 3, int(bits));
    h.width = (xmax - xmin) / 20;
    h.height = (ymax - ymin) / 20;
    p += rect_bytes;
    if (p + 4 > n) return h;
    uint16_t rate = uint16_t(d[p]) | (uint16_t(d[p + 1]) << 8);
    h.frame_rate = float(rate) / 256.f;
    h.frame_count = int(d[p + 2]) | (int(d[p + 3]) << 8);
    h.ok = true;
    return h;
}

const char* tag_name(int code) {
    switch (code) {
        case 0: return "End";
        case 1: return "ShowFrame";
        case 2: return "DefineShape";
        case 4: return "PlaceObject";
        case 5: return "RemoveObject";
        case 6: return "DefineBits";
        case 7: return "DefineButton";
        case 8: return "JPEGTables";
        case 9: return "SetBackgroundColor";
        case 10: return "DefineFont";
        case 11: return "DefineText";
        case 12: return "DoAction";
        case 13: return "DefineFontInfo";
        case 14: return "DefineSound";
        case 15: return "StartSound";
        case 17: return "DefineButtonSound";
        case 18: return "SoundStreamHead";
        case 19: return "SoundStreamBlock";
        case 20: return "DefineBitsLossless";
        case 21: return "DefineBitsJPEG2";
        case 22: return "DefineShape2";
        case 23: return "DefineButtonCxform";
        case 24: return "Protect";
        case 26: return "PlaceObject2";
        case 28: return "RemoveObject2";
        case 32: return "DefineShape3";
        case 33: return "DefineText2";
        case 34: return "DefineButton2";
        case 35: return "DefineBitsJPEG3";
        case 36: return "DefineBitsLossless2";
        case 37: return "DefineEditText";
        case 39: return "DefineSprite";
        case 43: return "FrameLabel";
        case 45: return "SoundStreamHead2";
        case 46: return "DefineMorphShape";
        case 48: return "DefineFont2";
        case 56: return "ExportAssets";
        case 57: return "ImportAssets";
        case 58: return "EnableDebugger";
        case 59: return "DoInitAction";
        case 60: return "DefineVideoStream";
        case 61: return "VideoFrame";
        case 62: return "DefineFontInfo2";
        case 64: return "EnableDebugger2";
        case 65: return "ScriptLimits";
        case 66: return "SetTabIndex";
        case 69: return "FileAttributes";
        case 70: return "PlaceObject3";
        case 71: return "ImportAssets2";
        case 72: return "DoABC";
        case 73: return "DefineFontAlignZones";
        case 74: return "CSMTextSettings";
        case 75: return "DefineFont3";
        case 76: return "SymbolClass";
        case 77: return "Metadata";
        case 78: return "DefineScalingGrid";
        case 82: return "DoABC2";
        case 83: return "DefineShape4";
        case 84: return "DefineMorphShape2";
        case 86: return "DefineSceneAndFrameLabelData";
        case 87: return "DefineBinaryData";
        case 88: return "DefineFontName";
        case 89: return "StartSound2";
        case 90: return "DefineBitsJPEG4";
        case 91: return "DefineFont4";
        case 1000: return "GFxExporterInfo";
        case 1001: return "GFxDefineExternalImage";
        case 1002: return "GFxFontTextureInfo";
        case 1003: return "GFxDefineExternalGradient";
        case 1004: return "GFxDefineGradientMap";
        case 1005: return "GFxDefineSubImage";
        case 1006: return "GFxDefineExternalSound";
        case 1007: return "GFxDefineExternalStreamSound";
        case 1008: return "GFxDefineExternalImage2";
        case 1009: return "GFxDefineExternalImage2";
        default: return "?";
    }
}

struct SwfTags {
    int frames = 0;
    int sprites = 0;
    int sprite_frames = 0;
    int shapes = 0;
    int morph_shapes = 0;
    int bitmaps = 0;
    int jpeg_tables = 0;
    int fonts = 0;
    int font_infos = 0;
    int text = 0;
    int edit_text = 0;
    int buttons = 0;
    int sounds = 0;
    int video = 0;
    int do_action = 0;
    int do_init_action = 0;
    int do_abc = 0;
    int export_assets = 0;
    int import_assets = 0;
    int symbol_class = 0;
    int frame_labels = 0;
    int binary_data = 0;
    int metadata = 0;
    int external_images = 0;
    int unknown = 0;
    uint64_t action_bytes = 0;
    uint64_t abc_bytes = 0;
    std::vector<std::string> labels;
    std::vector<std::string> as_functions;
    std::vector<std::string> as_strings;
    std::vector<std::string> import_urls;
    std::vector<std::string> as_fscommands;
    std::vector<std::string> edit_vars;
    std::vector<std::string> edit_texts;
    std::map<int, int> tag_histogram;
    bool has_as3 = false;
    bool has_as2 = false;

    int count(int code) const {
        auto it = tag_histogram.find(code);
        return it == tag_histogram.end() ? 0 : it->second;
    }
};

void count_tag(int code, SwfTags* t) {
    t->tag_histogram[code]++;
    switch (code) {
        case 1: t->frames++; break;
        case 2: case 22: case 32: case 83: t->shapes++; break;
        case 46: case 84: t->morph_shapes++; break;
        case 6: case 20: case 21: case 35: case 36: case 90: t->bitmaps++; break;
        case 8: t->jpeg_tables++; break;
        case 10: case 48: case 75: case 91: t->fonts++; break;
        case 13: case 62: case 88: t->font_infos++; break;
        case 11: case 33: t->text++; break;
        case 37: t->edit_text++; break;
        case 7: case 34: t->buttons++; break;
        case 14: case 15: case 17: case 18: case 19: case 45: case 89: t->sounds++; break;
        case 60: case 61: t->video++; break;
        case 12: t->do_action++; t->has_as2 = true; break;
        case 59: t->do_init_action++; t->has_as2 = true; break;
        case 72: case 82: t->do_abc++; t->has_as3 = true; break;
        case 56: t->export_assets++; break;
        case 57: case 71: t->import_assets++; break;
        case 76: t->symbol_class++; break;
        case 43: t->frame_labels++; break;
        case 87: t->binary_data++; break;
        case 77: t->metadata++; break;
        case 39: t->sprites++; break;
        case 1001: case 1003: case 1005: case 1008: case 1009: t->external_images++; break;
        default:
            if (code != 0 && code != 9 && code != 69 && code != 1000 && code != 1002 &&
                code != 1004 && code != 1006 && code != 1007)
                t->unknown++;
            break;
    }
}

// Reads the null-terminated or length-prefixed strings of ExportAssets (56)
// and SymbolClass (76). Returns the parsed count.
int read_import_urls(const uint8_t* p, uint32_t len, std::vector<std::string>* out) {
    size_t i = 0;
    std::string url;
    while (i < len && p[i]) url.push_back(char(p[i++]));
    if (!url.empty()) out->push_back(url);
    (void)i;
    return int(!url.empty());
}

int read_asset_names(const uint8_t* p, uint32_t len, std::vector<std::string>* out) {
    if (len < 2) return 0;
    int count = int(p[0]) | (int(p[1]) << 8);
    size_t i = 2;
    for (int k = 0; k < count && i + 2 <= len; ++k) {
        i += 2;  // character id
        std::string s;
        while (i < len && p[i]) s.push_back(char(p[i++]));
        ++i;
        if (!s.empty()) out->push_back(s);
    }
    return count;
}

void scan_action_strings(const uint8_t* p, uint32_t len, SwfTags* t) {
    size_t i = 0;
    while (i < len) {
        uint8_t code = p[i++];
        if (code == 0) break;
        uint32_t alen = 0;
        if (code >= 0x80) {
            if (i + 2 > len) break;
            alen = uint32_t(p[i]) | (uint32_t(p[i + 1]) << 8);
            i += 2;
        }
        if (i + alen > len) break;
        const uint8_t* a = p + i;
        if (code == 0x88 && alen >= 2) {  // ActionConstantPool
            int count = int(a[0]) | (int(a[1]) << 8);
            size_t j = 2;
            for (int k = 0; k < count && j < alen; ++k) {
                std::string s;
                while (j < alen && a[j]) s.push_back(char(a[j++]));
                ++j;
                if (!s.empty()) t->as_strings.push_back(s);
            }
        } else if (code == 0x96) {  // ActionPush
            size_t j = 0;
            while (j < alen) {
                uint8_t type = a[j++];
                if (type == 0) {
                    std::string s;
                    while (j < alen && a[j]) s.push_back(char(a[j++]));
                    ++j;
                    if (!s.empty()) t->as_strings.push_back(s);
                } else if (type == 1) {
                    j += 4;
                } else if (type == 4 || type == 5 || type == 8) {
                    j += 1;
                } else if (type == 9) {
                    j += 2;
                } else if (type == 6) {
                    j += 8;
                } else if (type == 7) {
                    j += 4;
                } else if (type == 2 || type == 3) {
                    // null/undefined, no payload
                } else {
                    break;
                }
            }
        } else if (code == 0x83) {  // ActionGetURL: url, target
            size_t j = 0;
            std::string url;
            while (j < alen && a[j]) url.push_back(char(a[j++]));
            if (url.rfind("FSCommand:", 0) == 0)
                t->as_fscommands.push_back(url.substr(10));
        } else if (code == 0x9A && alen >= 1) {  // ActionGetURL2: flags, url, target
            size_t j = 1;
            std::string url;
            while (j < alen && a[j]) url.push_back(char(a[j++]));
            if (url.rfind("FSCommand:", 0) == 0)
                t->as_fscommands.push_back(url.substr(10));
        } else if (code == 0x9B || code == 0x8E) {  // DefineFunction / DefineFunction2
            size_t j = 0;
            std::string name;
            while (j < alen && a[j]) name.push_back(char(a[j++]));
            if (!name.empty()) t->as_functions.push_back(name);
        }
        i += alen;
    }
}

// DefineButton (7) and DefineButton2 (34) carry per-state action records after
// their character list; the action names the AS side sends live there.
void scan_button_actions(const uint8_t* p, uint32_t len, int code, SwfTags* t) {
    size_t i = 0;
    if (code == 34) {
        if (len < 3) return;
        i = 3;
        uint16_t action_offset = uint16_t(p[i]) | (uint16_t(p[i + 1]) << 8);
        i += 2;
        if (action_offset == 0 || action_offset >= len) return;
        i = action_offset;
        while (i + 4 <= len) {
            uint16_t next = uint16_t(p[i]) | (uint16_t(p[i + 1]) << 8);
            uint16_t cond = uint16_t(p[i + 2]) | (uint16_t(p[i + 3]) << 8);
            i += 4;
            size_t start = i;
            while (i < len && p[i]) ++i;
            scan_action_strings(p + start, uint32_t(i - start), t);
            ++i;  // action byte 0
            if (next == 0) break;
            i = next;
            (void)cond;
        }
    } else if (code == 7) {
        i = 2;  // button id
        while (i + 2 <= len) {
            uint16_t off = uint16_t(p[i]) | (uint16_t(p[i + 1]) << 8);
            if (off == 0) break;
            size_t rec = i;
            i += 2;
            // character record: id u16, depth u16, matrix (skip), cxform
            i += 4;
            // skip matrix and cxform by scanning for the next record offset:
            // the record ends where the next offset equals the record length.
            (void)rec;
            break;  // full record parsing is not needed for the action strings
        }
        // Button actions in SWF 3 follow the character list at the end.
        for (size_t j = 0; j + 2 < len; ++j) {
            uint16_t off = uint16_t(p[j]) | (uint16_t(p[j + 1]) << 8);
            if (off == 0 || j + off + 1 >= len) continue;
            if (p[j + 2] >= 0x80) {  // condition flags with key press bits
                size_t a = j + 3;
                size_t end = j + off;
                if (end > len) end = len;
                scan_action_strings(p + a, uint32_t(end - a), t);
            }
        }
    }
}

// DefineEditText: the variable name is the path the movie exposes to
// ActionScript (and thus the text a widget runtime must draw).
void read_edit_text(const uint8_t* p, uint32_t len, SwfTags* t) {
    size_t i = 0;
    if (len < 3) return;
    i = 2;  // character id
    uint32_t bits = p[i] >> 3;
    if (bits == 0 || bits > 24) return;
    i += (5 + 4 * size_t(bits) + 7) / 8;
    if (i + 2 > len) return;
    uint16_t flags = uint16_t(p[i]) | (uint16_t(p[i + 1]) << 8);
    i += 2;
    auto read_str = [&](std::string* out) {
        while (i < len && p[i]) out->push_back(char(p[i++]));
        ++i;
    };
    if (flags & 0x0080) i += 2;  // HasFont: FontID
    if (flags & 0x0100) { std::string dummy; read_str(&dummy); }  // HasFontClass
    if (flags & 0x0001) { std::string text; read_str(&text); t->edit_texts.push_back(text); }
    if (flags & 0x0020) i += 4;  // HasTextColor RGBA
    if (flags & 0x0040) i += 2;  // HasMaxLength
    if (flags & 0x0400) i += 9;  // HasLayout: align u8 + 4 x u16
    if (i < len) {
        std::string var;
        read_str(&var);
        if (!var.empty()) t->edit_vars.push_back(var);
    }
}

void parse_tag_stream(const uint8_t* d, size_t n, size_t p, SwfTags* t, int depth) {
    while (p + 2 <= n) {
        uint16_t code_len = uint16_t(d[p]) | (uint16_t(d[p + 1]) << 8);
        p += 2;
        int code = code_len >> 6;
        uint32_t len = code_len & 0x3F;
        if (len == 0x3F) {
            if (p + 4 > n) break;
            len = uint32_t(d[p]) | (uint32_t(d[p + 1]) << 8) | (uint32_t(d[p + 2]) << 16) |
                  (uint32_t(d[p + 3]) << 24);
            p += 4;
        }
        if (p + len > n) break;
        if (code == 0) break;
        count_tag(code, t);
        if (code == 72 || code == 82) t->abc_bytes += len;
        if (code == 12 || code == 59) {
            t->action_bytes += len;
            scan_action_strings(d + p, len, t);
        }
        if (code == 39 && len >= 4 && depth < 8) {
            int frames = int(d[p + 2]) | (int(d[p + 3]) << 8);
            t->sprite_frames += frames;
            SwfTags inner;
            parse_tag_stream(d + p + 4, len - 4, 0, &inner, depth + 1);
            t->frames += inner.frames;
            t->shapes += inner.shapes;
            t->morph_shapes += inner.morph_shapes;
            t->bitmaps += inner.bitmaps;
            t->fonts += inner.fonts;
            t->text += inner.text;
            t->edit_text += inner.edit_text;
            t->buttons += inner.buttons;
            t->do_action += inner.do_action;
            t->do_init_action += inner.do_init_action;
            t->do_abc += inner.do_abc;
            t->action_bytes += inner.action_bytes;
            t->abc_bytes += inner.abc_bytes;
            t->has_as2 = t->has_as2 || inner.has_as2;
            t->has_as3 = t->has_as3 || inner.has_as3;
            t->external_images += inner.external_images;
            t->as_functions.insert(t->as_functions.end(), inner.as_functions.begin(),
                                   inner.as_functions.end());
            t->as_strings.insert(t->as_strings.end(), inner.as_strings.begin(),
                                 inner.as_strings.end());
            t->import_urls.insert(t->import_urls.end(), inner.import_urls.begin(),
                                  inner.import_urls.end());
            t->as_fscommands.insert(t->as_fscommands.end(), inner.as_fscommands.begin(),
                                    inner.as_fscommands.end());
            t->edit_vars.insert(t->edit_vars.end(), inner.edit_vars.begin(), inner.edit_vars.end());
            t->edit_texts.insert(t->edit_texts.end(), inner.edit_texts.begin(),
                                  inner.edit_texts.end());
            for (auto& kv : inner.tag_histogram) t->tag_histogram[kv.first] += kv.second;
        }
        if (code == 43 && len > 0) {
            std::string label;
            for (uint32_t i = 0; i < len && d[p + i]; ++i) label.push_back(char(d[p + i]));
            if (!label.empty()) t->labels.push_back(label);
        }
        if (code == 56 || code == 76) read_asset_names(d + p, len, &t->labels);
        if (code == 57 || code == 71) read_import_urls(d + p, len, &t->import_urls);
        if (code == 7 || code == 34) scan_button_actions(d + p, len, code, t);
        if (code == 37) read_edit_text(d + p, len, t);
        p += len;
    }
}

SwfTags parse_swf_tags(const uint8_t* d, size_t n, bool nested = false) {
    SwfTags t;
    if (n < 8) return t;
    if (std::memcmp(d, "FWS", 3) != 0 && std::memcmp(d, "GFX", 3) != 0) {
        t.unknown = -1;
        return t;
    }
    size_t p = 8;
    uint32_t bits = d[p] >> 3;
    if (bits == 0 || bits > 24) return t;
    p += (5 + 4 * size_t(bits) + 7) / 8;
    p += 4;
    parse_tag_stream(d, n, p, &t, 0);
    (void)nested;
    return t;
}

// ------------------------------------------------------------- script scan

void scan_function(Linker& lk, Function* fn, std::map<std::string, int>* refs,
                   std::map<std::string, int>* strings, std::map<std::string, int>* calls) {
    if (!fn || fn->script.empty()) return;
    ScriptVisitor v;
    v.on_token = [&](int32_t at, uint8_t tok) {
        const std::vector<uint8_t>& b = fn->script;
        if (tok == EX_ObjectConst && at + 9 <= int32_t(b.size())) {  // EX_ObjectConst
            uint64_t id = 0;
            std::memcpy(&id, b.data() + at + 1, 8);
            Object* o = lk.object(uint32_t(id));
            if (o && o->cls) {
                std::string cn = names().str(o->cls->name);
                if (cn == "GFxMovieInfo" || cn == "SwfMovie") (*refs)[o->path()]++;
            }
        }
        if (tok == EX_VirtualFunction && at + 9 <= int32_t(b.size())) {  // EX_VirtualFunction
            Name nm = mem_name(b.data() + at + 1);
            (*calls)[names().str(nm)]++;
        }
        if (tok == EX_FinalFunction && at + 9 <= int32_t(b.size())) {  // EX_FinalFunction
            uint32_t id = mem_u32(b.data() + at + 1);
            Object* o = lk.object(id);
            if (o && o->kind == ObjKind::Function)
                (*calls)[static_cast<Function*>(o)->path()]++;
        }
    };
    v.on_function_ref = [&](int32_t, uint32_t id) {
        Object* o = lk.object(id);
        if (o && o->kind == ObjKind::Function) (*calls)[static_cast<Function*>(o)->path()]++;
    };
    v.on_virtual_call = [&](int32_t, Name nm) { (*calls)[names().str(nm)]++; };
    std::string err;
    walk_script(fn->script, v, &err);
    // String constants: walk_script reports each token's offset, so reading
    // the bytes there cannot confuse operand data with a token.
    ScriptVisitor s;
    s.on_token = [&](int32_t at, uint8_t tok) {
        const std::vector<uint8_t>& b = fn->script;
        if (tok != EX_StringConst || at + 1 >= int32_t(b.size())) return;  // EX_StringConst
        size_t e = size_t(at) + 1;
        while (e < b.size() && b[e]) ++e;
        if (e >= b.size()) return;
        std::string s(reinterpret_cast<const char*>(b.data() + at + 1), e - size_t(at) - 1);
        if (s.size() > 4 && s.compare(s.size() - 4, 4, ".swf") == 0) (*strings)[s]++;
    };
    walk_script(fn->script, s, &err);
}

void detail_function(Linker& lk, Function* fn) {
    std::printf("\n== %s (%zu B)\n", fn->path().c_str(), fn->script.size());
    const std::vector<uint8_t>& b = fn->script;
    ScriptVisitor v;
    v.on_token = [&](int32_t at, uint8_t tok) {
        if (tok == EX_StringConst && at + 1 < int32_t(b.size())) {
            size_t e = size_t(at) + 1;
            while (e < b.size() && b[e]) ++e;
            std::printf("  @%-4d StringConst \"%s\"\n", at,
                        std::string(reinterpret_cast<const char*>(b.data() + at + 1),
                                    e - size_t(at) - 1)
                            .c_str());
        }
        if (tok == EX_ObjectConst && at + 9 <= int32_t(b.size())) {
            uint64_t id = 0;
            std::memcpy(&id, b.data() + at + 1, 8);
            Object* o = lk.object(uint32_t(id));
            std::printf("  @%-4d ObjectConst %s\n", at, o ? o->path().c_str() : "None");
        }
    };
    v.on_function_ref = [&](int32_t at, uint32_t id) {
        Object* o = lk.object(id);
        if (o && o->kind == ObjKind::Function)
            std::printf("  @%-4d FinalCall %s\n", at, o->path().c_str());
    };
    v.on_virtual_call = [&](int32_t at, Name n) {
        std::printf("  @%-4d VirtualCall %s\n", at, names().str(n).c_str());
    };
    v.on_native = [&](int32_t at, int idx) {
        auto it = lk.natives_by_index().find(idx);
        std::printf("  @%-4d Native[%d] %s\n", at, idx,
                    it == lk.natives_by_index().end() ? "?" : it->second->path().c_str());
    };
    std::string err;
    if (!walk_script(b, v, &err)) std::printf("  ! walk: %s\n", err.c_str());
}

void dump_class(Linker& lk, Class* c, const char* what) {
    std::printf("\n== %s %s (super %s, %zu props, %s)\n", what, c->path().c_str(),
                c->super ? c->super->path().c_str() : "none", c->all_props.size(),
                c->script.empty() ? "no class bytecode" : "has class bytecode");
    for (Field* f = c->children; f; f = f->next) {
        if (f->kind != ObjKind::Function) continue;
        Function* fn = static_cast<Function*>(f);
        std::printf("  %-38s %s%s%s", names().str(fn->name).c_str(),
                    (fn->func_flags & FUNC_Native) ? "native " : "",
                    (fn->func_flags & FUNC_Event) ? "event " : "",
                    (fn->func_flags & FUNC_Latent) ? "latent " : "");
        if (fn->num_parms) {
            std::printf("(");
            bool first = true;
            for (Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->prop_flags & CPF_ReturnParm) continue;
                if (!first) std::printf(", ");
                first = false;
                std::printf("%s %s", prop_kind_name(p->pk), names().str(p->name).c_str());
            }
            std::printf(")");
        }
        if (fn->return_prop) std::printf(" -> %s", prop_kind_name(fn->return_prop->pk));
        std::printf("  [%zu B]\n", fn->script.size());
    }
    for (Field* f = c->children; f; f = f->next) {
        if (f->kind == ObjKind::State) {
            State* st = static_cast<State*>(f);
            std::printf("  state %s [%zu B]\n", names().str(st->name).c_str(), st->script.size());
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--packages" && i + 1 < argc) opt.packages = argv[++i];
        else if (a == "--out" && i + 1 < argc) opt.out = argv[++i];
        else if (a == "--list") opt.list_only = true;
        else if (a == "--no-extract") opt.extract = false;
        else if (a == "--levels") opt.levels = true;
        else if (a == "--script-calls") opt.script_calls = true;
        else if (a == "--as-calls") opt.as_calls = true;
        else if (a == "--full") opt.full = true;
        else if (a == "--natives" && i + 1 < argc) opt.natives = argv[++i];
        else if (a == "--classes" && i + 1 < argc) opt.classes = argv[++i];
        else if (a == "--functions" && i + 1 < argc) opt.functions = argv[++i];
        else if (a == "--refs" && i + 1 < argc) opt.refs = argv[++i];
        else if (a == "--detail" && i + 1 < argc) opt.detail = argv[++i];
        else if (a == "--find" && i + 1 < argc) opt.find = argv[++i];
        else if (a == "--calls-to" && i + 1 < argc) opt.calls_to = argv[++i];
        else if (a == "--route" && i + 1 < argc) opt.route = argv[++i];
        else if (a == "--ticks" && i + 1 < argc) opt.ticks = std::stoi(argv[++i]);
    }

    if (!opt.route.empty()) {
        HostPlatform host;
        ScenarioOptions so;
        so.package_dir = opt.packages;
        so.route = opt.route == "default" ? std::string() : opt.route;
        so.ticks = opt.ticks;
        gfx_reset();
        ScenarioStats stats;
        const int rc = run_scenario(host, so, &stats);
        std::printf("\nscenario: exit %d, %d ticks, %zu actors, %zu script error groups; "
                    "%d GFx natives registered\n",
                    rc, stats.ticks_done, stats.actors_live, stats.script_error_groups,
                    gfx_registered_count());
        print_gfx_stats();
        std::printf("\nGFxMovie state after the run:\n");
        for (auto& kv : gfx_movies()) {
            const GfxMovieState& m = kv.second;
            std::printf("  %-46s open %d paused %d focused %d capture %d clock %.2f "
                        "stage %dx%d viewport %d,%d %dx%d vars %zu\n",
                        kv.first.c_str(), m.open ? 1 : 0, m.paused ? 1 : 0,
                        m.focused ? 1 : 0, m.capture_input ? 1 : 0, double(m.clock), m.stage_w,
                        m.stage_h, m.viewport_x, m.viewport_y, m.viewport_w, m.viewport_h,
                        m.strings.size());
        }
        return rc;
    }

    Linker lk;
    auto load = [&](const char* name) {
        std::string err;
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return false;
        }
        lk.add_package(std::move(p));
        return true;
    };
    for (const char* name : kPackages)
        if (!load(name)) return 1;
    if (opt.levels) {
        for (const char* name : kLevels)
            if (!load(name)) return 1;
    }
    if (!lk.link()) {
        std::fprintf(stderr, "link failed\n");
        return 1;
    }
    InstanceStats st;
    instantiate_all(lk, &st);

    Class* swf_class = lk.find_class("GFxUI.GFxMovieInfo");
    if (!swf_class) swf_class = lk.find_class("GFxUI.SwfMovie");
    if (!swf_class) swf_class = lk.find_class("Engine.SwfMovie");

    std::vector<Object*> movies;
    if (swf_class) {
        for (Object* o : lk.objects())
            if (o && o->cls && o->is_a(swf_class) && o->props && !(o->flags & RF_ClassDefaultObject))
                movies.push_back(o);
    }
    std::sort(movies.begin(), movies.end(),
              [](Object* a, Object* b) { return a->path() < b->path(); });

    std::map<Object*, std::vector<std::string>> referenced_by;
    for (Object* o : lk.objects()) {
        if (!o || !o->props || !o->cls) continue;
        for (Property* p : o->cls->all_props) {
            if (!p || p->pk != PropKind::Object) continue;
            Object* v = nullptr;
            std::memcpy(&v, o->props + p->offset, sizeof v);
            if (v && v->cls && swf_class && v->is_a(swf_class))
                referenced_by[v].push_back(o->path());
        }
    }

    auto class_is = [](Class* c, Class* root) {
        for (Class* k = c; k; k = k->super_class())
            if (k == root) return true;
        return false;
    };
    Class* movie_root = lk.find_class("GFxUI.GFxMovie");
    Class* action_root = lk.find_class("GFxUI.GFxAction");
    std::printf("\nGFxMovie instances (movie players):\n");
    for (Object* o : lk.objects()) {
        if (!o || !o->props || !o->cls || (o->flags & RF_ClassDefaultObject)) continue;
        if (!movie_root || !class_is(o->cls, movie_root)) continue;
        Object* mi = nullptr;
        if (Property* p = find_prop(o, "MovieInfo"))
            if (p->pk == PropKind::Object) std::memcpy(&mi, o->props + p->offset, sizeof mi);
        std::printf("  %-46s class %-34s MovieInfo %s\n", o->path().c_str(),
                    names().str(o->cls->name).c_str(), mi ? mi->path().c_str() : "None");
    }
    if (action_root) {
        std::printf("\nGFx Kismet actions:\n");
        for (Object* o : lk.objects()) {
            if (!o || !o->props || !o->cls || (o->flags & RF_ClassDefaultObject)) continue;
            if (!class_is(o->cls, action_root)) continue;
            Object* movie = nullptr;
            if (Property* p = find_prop(o, "Movie"))
                if (p->pk == PropKind::Object) std::memcpy(&movie, o->props + p->offset, sizeof movie);
            std::printf("  %-58s %-30s Movie %s\n", o->path().c_str(),
                        names().str(o->cls->name).c_str(),
                        movie ? movie->path().c_str() : "None");
        }
    }

    std::printf("GFxMovieInfo assets: %zu\n", movies.size());
    std::printf("%-46s %8s %4s %4s %5s %5s %5s %5s %5s %5s %5s\n", "path", "bytes", "ver",
                "AS", "frame", "shape", "bmp", "font", "text", "snd", "out");
    for (Object* o : movies) {
        ScriptArray* raw = prop_array(o, "RawData");
        size_t n = raw && raw->data && raw->num > 0 ? size_t(raw->num) : 0;
        const uint8_t* d = raw && raw->data ? static_cast<const uint8_t*>(raw->data) : nullptr;
        SwfHeader h = parse_swf_header(d, n);
        SwfTags t = parse_swf_tags(d, n);
        std::string as = t.has_as3 ? "AS3" : (t.has_as2 ? "AS2" : "none");
        std::printf("%-46s %8zu %4d %4s %5d %5d %5d %5d %5d %5d %5d\n", o->path().c_str(), n,
                    h.version, as.c_str(), h.frame_count, t.shapes, t.bitmaps, t.fonts,
                    t.text, t.sounds, t.external_images);
        if (h.ok)
            std::printf("    header: %s v%d %dx%d px %.1f fps %d frames, %u B declared\n",
                        h.signature.c_str(), h.version, h.width, h.height,
                        double(h.frame_rate), h.frame_count, h.file_length);
        if (!referenced_by[o].empty()) {
            std::printf("    referenced by:");
            size_t shown = 0;
            for (const auto& r : referenced_by[o]) {
                if (shown++ == 8) {
                    std::printf(" ...");
                    break;
                }
                std::printf(" %s", r.c_str());
            }
            std::printf("\n");
        }
        std::printf("    AS2 code: %zu B in %d DoAction tags, %zu functions; %zu frames "
                    "(main timeline)\n",
                    size_t(t.action_bytes), t.do_action, t.as_functions.size(), size_t(h.frame_count));
        std::printf("    tags:");
        for (auto& kv : t.tag_histogram)
            std::printf(" %s=%d", tag_name(kv.first), kv.second);
        std::printf("\n");
        if (!t.labels.empty()) {
            std::printf("    names:");
            for (size_t i = 0; i < t.labels.size() && i < 40; ++i)
                std::printf(" %s", t.labels[i].c_str());
            std::printf("\n");
        }
        {
            std::set<std::string> fns(t.as_functions.begin(), t.as_functions.end());
            std::set<std::string> strs(t.as_strings.begin(), t.as_strings.end());
            if (!fns.empty()) {
                std::printf("    AS functions (%zu):", fns.size());
                size_t n = 0;
                for (auto& s : fns) {
                    if (!opt.full && n++ == 30) {
                        std::printf(" ...");
                        break;
                    }
                    std::printf(" %s", s.c_str());
                }
                std::printf("\n");
            }
            std::printf("    AS strings (%zu):", strs.size());
            size_t n = 0;
            for (auto& s : strs) {
                if (!opt.full && n++ == 40) {
                    std::printf(" ...");
                    break;
                }
                std::printf(" %s", s.c_str());
            }
            std::printf("\n");
        }
        {
            ScriptArray* refs = prop_array(o, "References");
            if (refs && refs->num > 0) {
                Property* ip = find_prop(o, "References")->ref
                                   ? static_cast<Property*>(find_prop(o, "References")->ref)
                                   : nullptr;
                int count = 0;
                double bytes = 0;
                std::map<std::string, int> sizes;
                std::map<int, int> formats;
                for (int i = 0; i < refs->num; ++i) {
                    Object* tex = nullptr;
                    size_t stride = ip ? size_t(prop_element_stride(ip)) : sizeof(Object*);
                    std::memcpy(&tex, static_cast<uint8_t*>(refs->data) + size_t(i) * stride,
                                sizeof tex);
                    if (!tex) continue;
                    ++count;
                    int w = prop_int(tex, "SizeX");
                    int h = prop_int(tex, "SizeY");
                    int fmt = prop_int(tex, "Format");
                    formats[fmt]++;
                    if (w > 0 && h > 0) {
                        sizes[std::to_string(w) + "x" + std::to_string(h)]++;
                        bytes += double(w) * double(h) * double(pixel_bytes(fmt));
                    }
                }
                if (count) {
                    std::printf("    refs: %d textures, %.1f KiB at mip0 (", count, bytes / 1024.0);
                    size_t n = 0;
                    for (auto& kv : sizes) {
                        if (n++) std::printf(", ");
                        std::printf("%s x%d", kv.first.c_str(), kv.second);
                    }
                    std::printf("; formats");
                    for (auto& f : formats) std::printf(" %d x%d", f.first, f.second);
                    std::printf(")\n");
                }
            }
        }
        if (!t.import_urls.empty()) {
            std::set<std::string> urls(t.import_urls.begin(), t.import_urls.end());
            std::printf("    imports:");
            for (auto& u : urls) std::printf(" %s", u.c_str());
            std::printf("\n");
        }
        if (!t.as_fscommands.empty()) {
            std::set<std::string> cmds(t.as_fscommands.begin(), t.as_fscommands.end());
            std::printf("    FSCommands sent by AS:");
            for (auto& c : cmds) std::printf(" %s", c.c_str());
            std::printf("\n");
        }

    }

    if (opt.extract && !opt.list_only) {
        for (Object* o : movies) {
            ScriptArray* raw = prop_array(o, "RawData");
            if (!raw || !raw->data || raw->num <= 0) continue;
            std::string path = opt.out + "/" + sanitize(o->path()) + ".gfx";
            std::FILE* f = std::fopen(path.c_str(), "wb");
            if (!f) {
                std::fprintf(stderr, "cannot write %s\n", path.c_str());
                continue;
            }
            std::fwrite(raw->data, 1, size_t(raw->num), f);
            std::fclose(f);
            std::printf("wrote %s (%d B)\n", path.c_str(), raw->num);
        }
    }

    if (!opt.refs.empty()) {
        Object* o = lk.find(opt.refs);
        if (!o) {
            std::printf("(no such object %s)\n", opt.refs.c_str());
        } else {
            std::printf("\n== %s (%s)\n", o->path().c_str(), class_name(o).c_str());
            if (o->props && o->cls) {
                for (Property* p : o->cls->all_props) {
                    if (p->pk != PropKind::Array) continue;
                    ScriptArray* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
                    std::printf("  %s: %d elements, inner %s\n", names().str(p->name).c_str(),
                                a->num,
                                p->ref ? (names().str(p->ref->name) + " (" +
                                          prop_kind_name(static_cast<Property*>(p->ref)->pk) + ")")
                                             .c_str()
                                       : "?");
                    Property* inner = static_cast<Property*>(p->ref);
                    for (int i = 0; i < a->num && i < 100; ++i) {
                        const uint8_t* v = static_cast<const uint8_t*>(a->data) +
                                           size_t(i) * size_t(prop_element_stride(inner));
                        if (!inner) break;
                        if (inner->pk == PropKind::Object || inner->pk == PropKind::Class ||
                            inner->pk == PropKind::Component) {
                            Object* e = nullptr;
                            std::memcpy(&e, v, sizeof e);
                            std::printf("    [%d] %s\n", i, e ? e->path().c_str() : "None");
                        } else if (inner->pk == PropKind::Str) {
                            std::printf("    [%d] %s\n", i,
                                        str_get(*reinterpret_cast<const ScriptArray*>(v)).c_str());
                        } else if (inner->pk == PropKind::Int) {
                            int32_t x = 0;
                            std::memcpy(&x, v, 4);
                            std::printf("    [%d] %d\n", i, x);
                        } else if (inner->pk == PropKind::Struct) {
                            Struct* s = prop_struct_type(inner);
                            std::printf("    [%d] %s {", i, s ? names().str(s->name).c_str() : "?");
                            if (s)
                                for (Property* f : s->all_props) {
                                    int32_t x = 0;
                                    if (f->pk == PropKind::Int) std::memcpy(&x, v + f->offset, 4);
                                    std::printf(" %s=%d", names().str(f->name).c_str(), x);
                                }
                            std::printf(" }\n");
                        }
                    }
                }
            }
        }
    }

    if (!opt.classes.empty()) {
        Class* root = lk.find_class(opt.classes);
        if (!root) std::printf("(no class %s)\n", opt.classes.c_str());
        else {
            std::vector<Class*> found;
            for (Object* o : lk.objects()) {
                if (!o || o->kind != ObjKind::Class) continue;
                Class* c = static_cast<Class*>(o);
                for (Class* k = c; k; k = k->super_class()) {
                    if (k == root) {
                        found.push_back(c);
                        break;
                    }
                }
            }
            std::sort(found.begin(), found.end(),
                      [](Class* a, Class* b) { return a->path() < b->path(); });
            for (Class* c : found) dump_class(lk, c, "class");
        }
    }
    if (!opt.functions.empty()) {
        Class* c = lk.find_class(opt.functions);
        if (!c) std::printf("(no class %s)\n", opt.functions.c_str());
        else dump_class(lk, c, "class");
    }
    if (!opt.natives.empty()) {
        std::printf("\nnative functions of %s:\n", opt.natives.c_str());
        for (Object* o : lk.objects()) {
            if (!o || o->kind != ObjKind::Function) continue;
            Function* fn = static_cast<Function*>(o);
            if (!(fn->func_flags & FUNC_Native)) continue;
            if (fn->path().rfind(opt.natives, 0) != 0) continue;
            std::printf("  %-64s native=%u\n", fn->path().c_str(), unsigned(fn->inative));
        }
    }
    if (!opt.calls_to.empty()) {
        std::printf("\ncallers of %s:\n", opt.calls_to.c_str());
        int total = 0;
        for (Object* o : lk.objects()) {
            if (!o || o->kind != ObjKind::Function) continue;
            Function* fn = static_cast<Function*>(o);
            if (fn->script.empty()) continue;
            int hits = 0;
            ScriptVisitor v;
            v.on_token = [&](int32_t at, uint8_t tok) {
                if (tok != EX_FinalFunction || at + 9 > int32_t(fn->script.size())) return;
                Object* t = lk.object(mem_u32(fn->script.data() + at + 1));
                if (t && t->kind == ObjKind::Function && t->path() == opt.calls_to) ++hits;
            };
            v.on_virtual_call = [&](int32_t, Name n) {
                if (opt.calls_to.rfind(names().str(n), 0) != std::string::npos) ++hits;
            };
            std::string err;
            walk_script(fn->script, v, &err);
            if (hits) {
                std::printf("  %4d %s\n", hits, fn->path().c_str());
                total += hits;
            }
        }
        std::printf("  total %d\n", total);
    }
    if (!opt.find.empty()) {
        std::printf("\nobjects matching %s:\n", opt.find.c_str());
        for (Object* o : lk.objects()) {
            if (!o) continue;
            std::string n = names().str(o->name);
            if (n.find(opt.find) == std::string::npos) continue;
            std::printf("  %-58s %-16s %s\n", o->path().c_str(),
                        o->kind == ObjKind::Class ? "class" : (o->kind == ObjKind::Function ? "function" : "object"),
                        class_name(o).c_str());
        }
    }
    if (!opt.detail.empty()) {
        Object* o = lk.find(opt.detail);
        if (!o) std::printf("(no object %s)\n", opt.detail.c_str());
        else if (o->kind == ObjKind::Function) detail_function(lk, static_cast<Function*>(o));
        else if (o->kind == ObjKind::Class) dump_class(lk, static_cast<Class*>(o), "class");
        else std::printf("%s is not a function or class\n", o->path().c_str());
    }

    if (opt.script_calls) {
        std::map<std::string, int> refs, strings, calls;
        std::map<std::string, std::map<std::string, int>> swf_by_fn;
        for (Object* o : lk.objects()) {
            if (!o || o->kind != ObjKind::Function) continue;
            Function* fn = static_cast<Function*>(o);
            std::map<std::string, int> r, s, c;
            scan_function(lk, fn, &r, &s, &c);
            for (auto& kv : r) {
                refs[kv.first] += kv.second;
                swf_by_fn[fn->path()][kv.first] += kv.second;
            }
            for (auto& kv : s) strings[kv.first] += kv.second;
            for (auto& kv : c)
                if (names().str(fn->name).find("GFx") != std::string::npos ||
                    kv.first.find("GFx") != std::string::npos)
                    calls[kv.first] += kv.second;
        }
        std::printf("\nbytecode references to GFxMovieInfo objects:\n");
        for (auto& kv : refs) std::printf("  %5d %s\n", kv.second, kv.first.c_str());
        std::printf("\nstring constants ending .swf:\n");
        for (auto& kv : strings) std::printf("  %5d %s\n", kv.second, kv.first.c_str());
        std::printf("\nfunctions holding a GFxMovieInfo reference:\n");
        for (auto& kv : swf_by_fn) {
            std::printf("  %s:", kv.first.c_str());
            for (auto& r : kv.second) std::printf(" %s x%d", r.first.c_str(), r.second);
            std::printf("\n");
        }
        std::printf("\nGFx calls (count, callee):\n");
        for (auto& kv : calls) std::printf("  %5d %s\n", kv.second, kv.first.c_str());
    }
    if (opt.as_calls) {
        std::map<std::string, int> paths;
        std::map<std::string, std::set<std::string>> callers;
        for (Object* o : lk.objects()) {
            if (!o || o->kind != ObjKind::Function) continue;
            Function* fn = static_cast<Function*>(o);
            if (fn->script.empty()) continue;
            std::string pending;
            bool expect_path = false;
            std::string callee_name;
            ScriptVisitor v;
            v.on_token = [&](int32_t at, uint8_t tok) {
                if (tok == EX_EndFunctionParms) expect_path = false;
                if (tok != EX_StringConst || at + 1 >= int32_t(fn->script.size())) return;
                if (!expect_path) return;
                size_t e = size_t(at) + 1;
                while (e < fn->script.size() && fn->script[e]) ++e;
                pending.assign(reinterpret_cast<const char*>(fn->script.data() + at + 1),
                               e - size_t(at) - 1);
                std::string key = callee_name + " \"" + pending + "\"";
                paths[key]++;
                callers[key].insert(fn->path());
                expect_path = false;
            };
            auto record = [&](const std::string& callee) {
                expect_path = true;
                callee_name = callee;
            };
            v.on_function_ref = [&](int32_t, uint32_t id) {
                Object* t = lk.object(id);
                if (!t || t->kind != ObjKind::Function) return;
                Function* cf = static_cast<Function*>(t);
                std::string n = names().str(cf->name);
                if (n.find("ActionScript") != std::string::npos || n == "Invoke" ||
                    n.find("SetVariable") != std::string::npos)
                    record(cf->path());
            };
            v.on_virtual_call = [&](int32_t, Name n) {
                std::string s = names().str(n);
                if (s.find("ActionScript") != std::string::npos || s == "Invoke" ||
                    s.find("SetVariable") != std::string::npos)
                    record(s);
            };
            std::string err;
            walk_script(fn->script, v, &err);
        }
        std::printf("\nActionScript paths passed by UnrealScript (calls, path):\n");
        for (auto& kv : paths) {
            std::printf("  %5d %s\n", kv.second, kv.first.c_str());
            if (kv.second <= 4)
                for (auto& c : callers[kv.first]) std::printf("        %s\n", c.c_str());
        }
    }
    (void)st;
    (void)prop_int;
    (void)prop_bool;
    (void)class_name;
    return 0;
}
