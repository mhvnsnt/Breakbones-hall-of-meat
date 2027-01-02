#include "core/vfs.h"
#include "vita/npc_file.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace amr {
namespace vita {
namespace {

std::vector<std::string> split(const std::string& text) {
    std::vector<std::string> fields;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t bar = text.find('|', at);
        if (bar == std::string::npos) {
            fields.push_back(text.substr(at));
            break;
        }
        fields.push_back(text.substr(at, bar - at));
        at = bar + 1;
    }
    return fields;
}

std::string trim(const std::string& s) {
    size_t begin = 0, end = s.size();
    while (begin < end && (s[begin] == ' ' || s[begin] == '\t')) ++begin;
    while (end > begin && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r'))
        --end;
    return s.substr(begin, end - begin);
}

bool parse_float(const std::string& text, float* out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0') return false;
    *out = float(v);
    return true;
}

bool parse_int(const std::string& text, int* out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const long v = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') return false;
    *out = int(v);
    return true;
}

}  // namespace

std::string npc_level_of(const std::string& actor_path) {
    const size_t dot = actor_path.find('.');
    return dot == std::string::npos ? actor_path : actor_path.substr(0, dot);
}

std::string npc_object_name(const std::string& object_path) {
    const size_t dot = object_path.rfind('.');
    return dot == std::string::npos ? object_path : object_path.substr(dot + 1);
}

bool parse_npc_manifest(const std::string& text, std::vector<NpcEntry>* out,
                        std::string* error, int* skipped) {
    out->clear();
    int bad = 0;
    bool header = false;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t nl = text.find('\n', at);
        const std::string line = trim(text.substr(at, nl == std::string::npos ? std::string::npos
                                                                             : nl - at));
        at = nl == std::string::npos ? text.size() + 1 : nl + 1;
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (line.find("amr npc manifest") != std::string::npos) header = true;
            continue;
        }
        const std::vector<std::string> f = split(line);
        NpcEntry e;
        if (f[0] == "mesh" || f[0] == "weapon") {
            if ((f.size() != 3 && f.size() != 6) || f[1].empty() || f[2].empty() ||
                (f.size() == 6 && (!parse_int(f[3], &e.rot_origin.pitch) ||
                                  !parse_int(f[4], &e.rot_origin.yaw) ||
                                  !parse_int(f[5], &e.rot_origin.roll)))) {
                ++bad;
                continue;
            }
            e.kind = f[0] == "mesh" ? NpcEntry::Kind::Mesh : NpcEntry::Kind::Weapon;
            e.mesh_file = f[1];
            e.mesh_path = f[2];
            out->push_back(std::move(e));
            continue;
        }
        if (f.size() < 12 || f[0] != "npc" || f[1].empty() || f[10].empty() || f[11].empty() ||
            !parse_float(f[3], &e.phase) || !parse_float(f[4], &e.rate) ||
            !parse_float(f[5], &e.scale) || !parse_float(f[6], &e.location.x) ||
            !parse_float(f[7], &e.location.y) || !parse_float(f[8], &e.location.z) ||
            !parse_int(f[9], &e.yaw)) {
            ++bad;
            continue;
        }
        e.mesh_file = f[1];
        e.anim_file = (f[2] == "-") ? std::string() : f[2];
        e.actor_path = f[10];
        e.mesh_path = f[11];
        if (e.phase < 0.0f || e.phase >= 1.0f || !(e.rate > 0.0f) || !(e.scale > 0.0f)) {
            ++bad;
            continue;
        }
        out->push_back(std::move(e));
    }
    if (!header) {
        if (error) *error = "missing '# amr npc manifest' header";
        out->clear();
        return false;
    }
    if (skipped) *skipped = bad;
    if (out->empty()) {
        if (error) *error = "no npc rows";
        return false;
    }
    return true;
}

bool read_npc_manifest(const std::string& path, std::vector<NpcEntry>* out, std::string* error,
                       int* skipped) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (error) *error = "cannot read " + path;
        return false;
    }
    std::string text;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    std::fclose(f);
    return parse_npc_manifest(text, out, error, skipped);
}

}  // namespace vita
}  // namespace amr
