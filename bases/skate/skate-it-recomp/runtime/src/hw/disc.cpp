// Game partition served from an extracted file tree (nodtool / Dolphin
// "Extract Entire Disc" layout: sys/{boot.bin,bi2.bin,apploader.img,main.dol,fst.bin}
// and files/...). Partition offsets are mapped back onto files using the FST.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../cpu.h"
#include "../log.h"
#include "ipc.h"
#include "stategraph.h"
#include "../memory.h"
#include "../config.h"

namespace disc {

struct Region {
    uint64_t start;
    uint64_t size;
    std::string path;
    std::shared_ptr<std::vector<uint8_t>> data = nullptr;  // instead of the file's contents
};

static std::string g_root;
static std::vector<Region> g_regions;

struct OpenFile {
    std::string path;
    FILE* f;
};
static std::list<OpenFile> g_open;  // small LRU

const std::string& root() { return g_root; }

static std::vector<uint8_t> slurp(const std::string& p) {
    std::vector<uint8_t> v;
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return v;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    v.resize((size_t)n);
    if (n > 0 && fread(v.data(), 1, (size_t)n, f) != (size_t)n) v.clear();
    fclose(f);
    return v;
}

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static uint64_t fsize(const std::string& p) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    uint64_t n = (uint64_t)ftell(f);
    fclose(f);
    return n;
}

static bool ends_with(const std::string& s, const char* suf);

// The changed state graphs are longer than the originals: they are placed
// behind the end of the disc, and the game's file table (already in memory,
// boot.cpp) points there.
static void patch_state_graphs(std::vector<uint8_t>& fst) {
    stategraph::Options opt{config::s.late_flips, !config::s.landing_trick_delay, config::s.falling > 0};
    if (!opt.late_flips && !opt.responsive && !opt.flip_falls) return;
    uint64_t end = 0;
    for (const Region& r : g_regions) end = std::max(end, r.start + r.size);
    std::vector<Region> added;
    for (const Region& r : g_regions) {
        if (!ends_with(r.path, "_OnBoard.stategraph")) continue;
        auto data = std::make_shared<std::vector<uint8_t>>(slurp(r.path));
        if (!stategraph::patch(r.path, *data, opt)) return;  // both or none
        end = (end + 0x7FFF) & ~0x7FFFull;
        added.push_back({end, data->size(), r.path, data});
        end += data->size();
    }
    if (added.size() != 2) return;
    uint32_t table = mem::r32(0x80000038), count = be32(&fst[8]);
    for (const Region& n : added)
        for (Region& r : g_regions) {
            if (r.path != n.path) continue;
            for (uint32_t i = 1; i < count; i++) {
                const uint8_t* e = &fst[i * 12];
                if (e[0] || (uint64_t)be32(e + 4) << 2 != r.start || be32(e + 8) != r.size) continue;
                mem::w32(table + i * 12 + 4, (uint32_t)(n.start >> 2));
                mem::w32(table + i * 12 + 8, (uint32_t)n.size);
            }
        }
    g_regions.insert(g_regions.end(), added.begin(), added.end());
    LOG_INFO("disc: skater state graphs changed (late flips %d, tricks and manuals from any riding state %d)", opt.late_flips, opt.responsive);
}

bool open(const std::string& root) {
    g_root = root;
    g_regions.clear();
    std::string sys = root + "/sys/";
    auto boot = slurp(sys + "boot.bin");
    auto fst = slurp(sys + "fst.bin");
    if (boot.size() < 0x440 || fst.size() < 12) {
        LOG_ERR("disc: %s does not look like an extracted Wii partition", root.c_str());
        return false;
    }
    uint64_t dol_ofs = (uint64_t)be32(&boot[0x420]) << 2;
    uint64_t fst_ofs = (uint64_t)be32(&boot[0x424]) << 2;
    g_regions.push_back({0, 0x440, sys + "boot.bin"});
    g_regions.push_back({0x440, 0x2000, sys + "bi2.bin"});
    g_regions.push_back({0x2440, fsize(sys + "apploader.img"), sys + "apploader.img"});
    g_regions.push_back({dol_ofs, fsize(sys + "main.dol"), sys + "main.dol"});
    g_regions.push_back({fst_ofs, fst.size(), sys + "fst.bin"});

    // Walk the FST.
    uint32_t count = be32(&fst[8]);
    const uint8_t* strings = &fst[count * 12];
    std::vector<std::pair<uint32_t, std::string>> dir_stack;  // (end index, path)
    dir_stack.push_back({count, root + "/files"});
    for (uint32_t i = 1; i < count; i++) {
        while (dir_stack.size() > 1 && i >= dir_stack.back().first) dir_stack.pop_back();
        const uint8_t* e = &fst[i * 12];
        bool is_dir = e[0] != 0;
        uint32_t name_ofs = be32(e) & 0x00FFFFFF;
        std::string name = (const char*)strings + name_ofs;
        std::string path = dir_stack.back().second + "/" + name;
        if (is_dir) {
            dir_stack.push_back({be32(e + 8), path});
        } else {
            uint64_t ofs = (uint64_t)be32(e + 4) << 2;
            g_regions.push_back({ofs, be32(e + 8), path});
        }
    }
    patch_state_graphs(fst);
    std::sort(g_regions.begin(), g_regions.end(), [](const Region& a, const Region& b) { return a.start < b.start; });
    LOG_INFO("disc: %zu regions mapped from %s", g_regions.size(), root.c_str());
    return true;
}

static FILE* get_file(const std::string& path) {
    for (auto it = g_open.begin(); it != g_open.end(); ++it) {
        if (it->path == path) {
            g_open.splice(g_open.begin(), g_open, it);
            return it->f;
        }
    }
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        LOG_ERR("disc: cannot open %s", path.c_str());
        return nullptr;
    }
    g_open.push_front({path, f});
    if (g_open.size() > 16) {
        fclose(g_open.back().f);
        g_open.pop_back();
    }
    return f;
}

// Read-time data patches (nothing on disk changes).
//
// The control-scheme screen (Remote+Nunchuk / Remote / Balance Board) is
// skipped: the profile screens go straight to the main menu instead of to
// fe/main/F44_ControllerScheme, and the scheme is set from the detected
// controller (game_hooks.cpp keeps it in sync).
struct Patch {
    const char* file_suffix;
    const char* from;
    const char* to;  // must not be longer than `from`; padded with NULs
    long at = -1;    // only the occurrence at this file offset (-1: all)
};
const Patch kPatches[] = {
    {"/fe/main/F05_Profile.const", "fe/main/F44_ControllerScheme", "fe/main/F01_MainMenu"},
    {"/fe/main/F06_Avatar.const", "fe/main/F44_ControllerScheme", "fe/main/F01_MainMenu"},
    // In-game Game Settings > Controls opened the same scheme picker (and the
    // Balance Board setup after it); it now just stays on Game Settings.
    {"/fe/options/G56_GameSettings.const", "fe/main/G44_ControllerScheme", "fe/options/G56_GameSettings"},
    // Same for the main menu's Game Settings > Controls, and the memory card
    // screen that opened the picker after loading a profile.
    {"/fe/options/F56_GameSettings.const", "fe/main/F44_ControllerScheme", "fe/options/F56_GameSettings"},
    {"/fe/main/MemcardInfo.const", "fe/main/F44_ControllerScheme", "fe/main/F01_MainMenu"},
    // The Controls buttons themselves do nothing. (Opening Game Settings
    // again on top of itself left two copies on the screen stack, so saving
    // with OK "went back" to the first copy and stayed on Game Settings.)
    // Main menu: the screen's goToControlsScreen method (constant 206) is
    // renamed, so the pane's call to it finds no method.
    {"/fe/options/F56_GameSettings.const", "goToControlsScreen", "noControlsScreen", 0x2FDC},
    // In game: the only gotoScreen call on this screen is the Controls one.
    {"/fe/options/G56_GameSettings.const", "gotoScreen", "noScreen"},
};

static bool ends_with(const std::string& s, const char* suf) {
    size_t n = strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

// Byte patches in front-end bytecode (pattern must match exactly once).
struct BytePatch {
    const char* file_suffix;
    std::vector<uint8_t> pattern;
    size_t at;      // offset of the patched byte within the pattern
    uint8_t value;
    const char* what;
};
// Loading screens: main.apt picks fe/loadingscreen/Loading<1 + floor(random * 12)>.
// Loading6-12 are Wii Balance Board pages (trick zones, steering/manual
// leaning, Balance Board + Remote); no Balance Board is ever connected here,
// so the pick is limited to Loading1-5 (tips, Basic / Navigation Controls).
//   push 12; store r4; pop; push 0; push Math; push "random"; call ...
const BytePatch kBytePatches[] = {
    {"/sk8/main.apt", {0x25, 0xB5, 0x0C, 0x87, 0x00, 0x00, 0x00, 0x00, 0x04, 0x17, 0x59, 0xAE, 0xD7, 0xA3, 0x01, 0x77},
     2, 0x05, "loading screens limited to the non-Balance Board ones"},
};

static void apply_byte_patches(const std::string& path, uint8_t* buf, size_t len) {
    for (const BytePatch& p : kBytePatches) {
        if (!ends_with(path, p.file_suffix) || len < p.pattern.size()) continue;
        for (size_t i = 0; i + p.pattern.size() <= len; i++) {
            if (memcmp(buf + i, p.pattern.data(), p.pattern.size()) != 0) continue;
            buf[i + p.at] = p.value;
            LOG_INFO("disc: %s (%s)", p.what, path.c_str());
        }
    }
}

static void apply_patches(const std::string& path, uint64_t file_ofs, uint8_t* buf, size_t len) {
    apply_byte_patches(path, buf, len);
    for (const Patch& p : kPatches) {
        if (!ends_with(path, p.file_suffix)) continue;
        size_t fl = strlen(p.from), tl = strlen(p.to);
        for (size_t i = 0; i + fl < len; i++) {
            if (p.at >= 0 && file_ofs + i != (uint64_t)p.at) continue;
            if (memcmp(buf + i, p.from, fl) != 0 || buf[i + fl] != 0) continue;
            if (i > 0 && buf[i - 1] != 0) continue;  // whole string only
            memset(buf + i, 0, fl);
            memcpy(buf + i, p.to, tl);
            LOG_INFO("disc: patched %s -> %s in %s", p.from, p.to, path.c_str());
        }
    }
}

// Front-end screens the game has started loading (game_hooks.cpp uses this
// to know which screen is up).
static std::vector<std::string> g_seen;
static std::mutex g_mutex;  // reads come from the disc thread and the game thread

static void note_read(const std::string& path) {
    if (path.find("/fe/") == std::string::npos || !ends_with(path, ".apt")) return;
    for (auto& s : g_seen)
        if (s == path) return;
    g_seen.push_back(path);
    LOG_DBG("disc: screen %s", path.c_str());
}

bool was_read(const char* suffix) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto& s : g_seen)
        if (ends_with(s, suffix)) return true;
    return false;
}

bool read(uint64_t offset, uint8_t* dst, uint32_t len) {
    cpu::ScopedTime st(cpu::T_DISC);
    std::lock_guard<std::mutex> lk(g_mutex);
    memset(dst, 0, len);
    uint64_t end = offset + len;
    // first region whose end > offset
    auto it = std::upper_bound(g_regions.begin(), g_regions.end(), offset,
                               [](uint64_t o, const Region& r) { return o < r.start; });
    if (it != g_regions.begin()) --it;
    for (; it != g_regions.end() && it->start < end; ++it) {
        uint64_t rs = it->start, re = it->start + it->size;
        if (re <= offset) continue;
        uint64_t a = std::max(rs, offset), b = std::min(re, end);
        if (a >= b) continue;
        if (it->data) {
            memcpy(dst + (a - offset), it->data->data() + (a - rs), (size_t)(b - a));
            continue;
        }
        FILE* f = get_file(it->path);
        if (!f) continue;
#ifdef _WIN32
        _fseeki64(f, (long long)(a - rs), SEEK_SET);
#else
        fseeko(f, (off_t)(a - rs), SEEK_SET);
#endif
        size_t got = fread(dst + (a - offset), 1, (size_t)(b - a), f);
        (void)got;
        apply_patches(it->path, a - rs, dst + (a - offset), (size_t)(b - a));
        note_read(it->path);
    }
    return true;
}

}  // namespace disc
