#include "core/vfs.h"
// How far each piece of scenery is drawn. The PC (InitViews, 0x00CE3070) leaves an object out when the distance from
// the eye to the centre of its bounds, times the field of view over the usual one, is above its CachedCullDistance.
// Its decals go with it: the decal draws (0x00DB4A70, 0x00DB6D80) run for a drawn object only.
//
// The scene file does not know the objects, so the cook writes them beside the level pack: levels.reach.
#pragma once

#include "core/cache_hash.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace amr { namespace vita {

// draw_distance_off.flag: scenery is drawn at any distance, as before.
inline bool draw_distance = true;

struct DrawReach {
    uint32_t draw = 0;        // in its level
    float centre[3]{};        // of the bounds of the object
    float distance = 0.f;     // above 0

    bool gone(const float* eye, float zoom) const {
        float d2 = 0.f;
        for (int k = 0; k < 3; ++k) d2 += (centre[k] - eye[k]) * (centre[k] - eye[k]);
        return d2 * zoom * zoom > distance * distance;
    }
};
static_assert(sizeof(DrawReach) == 20, "VDR1 row");

// The rows of each level, sorted by draw. A draw made of several objects has a row for each, and goes when all are
// gone. A draw with an object that is always drawn has no row.
class DrawReaches {
public:
    using Rows = std::vector<DrawReach>;
    struct Level { uint32_t draws = 0; Rows rows; };
    std::map<std::string, Level> levels;
    std::vector<Sha256Digest> sources;  // the scenes of the cook, as in the level pack

    static bool sorted(const Rows& rows, size_t draws) {
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i].draw >= draws || !(rows[i].distance > 0.f) || (i && rows[i].draw < rows[i-1].draw)) return false;
        return true;
    }

    bool write(const std::string& path) const {
        File f(std::fopen(path.c_str(), "wb"));
        const uint32_t counts[2] = {uint32_t(sources.size()), uint32_t(levels.size())};
        bool ok = f && put(f, "VDR1", 4) && put(f, counts, sizeof counts) &&
                  put(f, sources.data(), sources.size() * sizeof(Sha256Digest));
        for (const auto& [name, level] : levels) {
            Head head;
            if (name.size() >= sizeof head.name || !sorted(level.rows, level.draws)) return false;
            std::memcpy(head.name, name.data(), name.size());
            head.draws = level.draws;
            head.rows = uint32_t(level.rows.size());
            ok = ok && put(f, &head, sizeof head) && put(f, level.rows.data(), level.rows.size() * sizeof(DrawReach));
        }
        return ok && !std::fclose(f.release());
    }

    bool read(const std::string& path) {
        levels.clear();
        File f(amr::vfs::open_stdio(path.c_str()));
        char magic[4];
        uint32_t counts[2];
        if (!f || !get(f, magic, 4) || std::memcmp(magic, "VDR1", 4) || !get(f, counts, sizeof counts) ||
            counts[0] > 256 || counts[1] > 4096) return false;
        sources.resize(counts[0]);
        if (!get(f, sources.data(), sources.size() * sizeof(Sha256Digest))) return false;
        for (uint32_t i = 0; i < counts[1]; ++i) {
            Head head;
            if (!get(f, &head, sizeof head) || head.name[sizeof head.name - 1] || head.rows > 1u << 20) return false;
            Level level;
            level.draws = head.draws;
            level.rows.resize(head.rows);
            if (!get(f, level.rows.data(), level.rows.size() * sizeof(DrawReach)) || !sorted(level.rows, level.draws) ||
                !levels.emplace(head.name, std::move(level)).second) return false;
        }
        return std::fgetc(f.get()) == EOF;
    }

private:
    struct Head { char name[96]{}; uint32_t draws = 0, rows = 0; };
    struct Close { void operator()(FILE* f) const { if (f) std::fclose(f); } };
    using File = std::unique_ptr<FILE, Close>;
    static bool put(File& f, const void* p, size_t n) { return !n || std::fwrite(p, 1, n, f.get()) == n; }
    static bool get(File& f, void* p, size_t n) { return !n || std::fread(p, 1, n, f.get()) == n; }
};

}} // namespace amr::vita
