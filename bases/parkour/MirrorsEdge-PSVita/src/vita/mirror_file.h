// What a surface needs to show a real reflection, beside the level pack: levels.mirror.
//
// The PC reads a cube picture in the frame of the surface (its ReflectionVector is not turned to the world). So a flat
// surface only ever sees the half of the cube in front of it, and that half fits one square picture (an octahedron cut
// in two and turned by 45 degrees). The angle to the eye follows from the same direction. So each material has a picture
// of its own: not the light of the cube, but what the material makes of it, with its powers, its tint, its Fresnel term.
// The picture of the surface already holds the mean of the cube. A look says how to put the real light in its place:
//     colour + (at + by * colour) * (light - mean)
#pragma once

#include "core/cache_hash.h"
#include "core/vfs.h"
#include "vita/scene_file.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace amr { namespace vita {

// Without reflections.flag, surfaces keep the baked mean.
inline bool reflections = false;
inline bool reflections_strong = false;

struct MirrorLook {
    float at[3]{}, by[3]{}, mean[3]{}, opacity[3]{};
    uint32_t sky = 0;
};
// The optional cut uses the change across the normalized sky range, at black
// and at 18% grey. Keep glass even when only its opacity depends on the view.
inline bool strong_reflection(const MirrorLook& look, uint32_t flags) {
    if ((flags & kMaterialTranslucent) || look.opacity[2] > 0) return true;
    for (int k = 0; k < 3; ++k)
        if (std::abs(look.at[k]) >= .2f || std::abs(look.at[k] + .18f * look.by[k]) >= .2f) return true;
    return false;
}

inline const MirrorLook* reflection_for(bool enabled, const std::vector<const MirrorLook*>& materials,
                                        const SceneDraw& draw, int32_t mover) {
    if (!enabled || size_t(draw.material_index) >= materials.size() || mover >= 0 || (draw.flags & kSceneDecal))
        return nullptr;
    return materials[size_t(draw.material_index)];
}

struct MirrorRow { uint32_t material = 0, look = 0; };  // of a material of a level
// The frame of a vertex, as the turn (x, y, z, w) of the axes to tangent, normal x tangent and normal. The sign of w is the
// side of the second axis: a turn and its opposite are the same, so the sign is free. A separate stream follows the welded vertices.
// This preserves both the g21 float lightmap coordinates and per-vertex irradiance.
struct MirrorFrame { int8_t turn[4]{}; };
struct MirrorSky { uint32_t side = 0, levels = 0, at = 0, bytes = 0; };    // BC1, down to 4 by 4
static_assert(sizeof(MirrorLook) == 52 && sizeof(MirrorRow) == 8 && sizeof(MirrorFrame) == 4 && sizeof(MirrorSky) == 16, "VMR4");

// The place of a direction in front of a surface, 0 to 1 on both axes, and back. The pixel program does the first.
inline void mirror_place(const float d[3], float uv[2]) {
    const float sum = std::max(std::fabs(d[0]) + std::fabs(d[1]) + d[2], .00001f);
    const float x = d[0] / sum, y = d[1] / sum;
    for (int i = 0; i < 2; ++i) uv[i] = (x + y * (i ? -1.f : 1.f)) * .5f + .5f;
}
inline void mirror_direction(float u, float v, float d[3]) {
    const float a = u * 2 - 1, b = v * 2 - 1;
    d[0] = (a + b) * .5f;
    d[1] = (a - b) * .5f;
    d[2] = 1 - std::fabs(d[0]) - std::fabs(d[1]);
    const float size = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int k = 0; k < 3; ++k) d[k] /= size;
}

class MirrorFile {
public:
    struct Level { uint32_t materials = 0, vertices = 0; std::vector<MirrorRow> rows;
        std::vector<MirrorFrame> frames;  // writer only
        long offset = 0;                 // reader only
    };
    std::vector<Sha256Digest> sources;  // the scenes of the cook, as in the level pack
    std::vector<MirrorSky> skies;
    std::vector<MirrorLook> looks;
    std::map<std::string, Level, std::less<>> levels;
    uint32_t sky_bytes = 0;

    bool write(const std::string& path, const std::vector<uint8_t>& pictures) const {
        File f(std::fopen(path.c_str(), "wb"));
        const uint32_t counts[5] = {uint32_t(sources.size()), uint32_t(skies.size()), uint32_t(looks.size()),
                                    uint32_t(levels.size()), sky_bytes};
        if (!f || pictures.size() != sky_bytes || !valid()) return false;
        bool ok = put(f, "VMR4", 4) && put(f, counts, sizeof counts) && put(f, sources.data(), sources.size() * sizeof sources[0]) &&
                  put(f, skies.data(), skies.size() * sizeof skies[0]) && put(f, looks.data(), looks.size() * sizeof looks[0]);
        for (const auto& [name, level] : levels) {
            Head head;
            if (name.size() >= sizeof head.name) return false;
            std::memcpy(head.name, name.data(), name.size());
            const uint32_t numbers[3] = {level.materials, level.vertices, uint32_t(level.rows.size())};
            std::memcpy(head.numbers, numbers, sizeof numbers);
            ok = ok && put(f, &head, sizeof head) && put(f, level.rows.data(), level.rows.size() * sizeof(MirrorRow));
        }
        ok = ok && put(f, pictures.data(), pictures.size());
        for (const auto& [name, level] : levels)
            ok = ok && level.frames.size() == level.vertices && put(f, level.frames.data(), level.frames.size()*sizeof(MirrorFrame));
        return ok && !std::fclose(f.release());
    }

    // Pin the VFS entry from the first table byte through the last streamed level.
    bool open(const std::string& path) {
        *this = {};
        auto file = vfs::File::open(path);
        char magic[4];
        uint32_t counts[5];
        if (!file || !get(file, magic, 4) || std::memcmp(magic, "VMR4", 4) || !get(file, counts, sizeof counts) ||
            counts[0] > 256 || counts[1] > 4096 || counts[2] > 1u << 16 || counts[3] > 4096 || counts[4] > 1u << 24) return false;
        sources.resize(counts[0]);
        skies.resize(counts[1]);
        looks.resize(counts[2]);
        sky_bytes = counts[4];
        if (!get(file, sources.data(), sources.size() * sizeof sources[0]) || !get(file, skies.data(), skies.size() * sizeof skies[0]) ||
            !get(file, looks.data(), looks.size() * sizeof looks[0])) return false;
        for (uint32_t i = 0; i < counts[3]; ++i) {
            Head head;
            if (!get(file, &head, sizeof head) || head.name[sizeof head.name - 1] || head.numbers[2] > 1u << 16) return false;
            Level level{head.numbers[0], head.numbers[1], {}};
            level.rows.resize(head.numbers[2]);
            if (!get(file, level.rows.data(), level.rows.size() * sizeof(MirrorRow)) ||
                !levels.emplace(head.name, std::move(level)).second) return false;
        }
        if (!valid()) return false;
        pending_ = std::move(file);
        return true;
    }
    bool load(void* pictures) {
        auto file = std::move(pending_);
        if (!file || !get(file, pictures, sky_bytes)) return false;
        if (file->size() > INT32_MAX) return false;
        uint64_t next = file->tell();
        for (auto& [name, l] : levels) {
            l.offset = long(next);
            next += uint64_t(l.vertices) * sizeof(MirrorFrame);
            if (next > INT32_MAX) return false;
        }
        if (next != file->size()) return false;
        frames_ = std::move(file);
        return true;
    }
    // The resident directory supplies a char[96]. Even a long name needs no temporary string.
    bool read_frames(std::string_view name, MirrorFrame* dst, size_t count) const {
        const auto it = levels.find(name);
        if (!frames_ || it == levels.end() || !dst || count != it->second.vertices) return false;
        return frames_->read_at(it->second.offset, dst, count * sizeof(MirrorFrame));
    }

private:
    // Only a successful load publishes the reader. A short file cannot serve even its first level.
    std::unique_ptr<vfs::File> pending_, frames_;
    struct Head { char name[96]{}; uint32_t numbers[3]{}; };
    struct Close { void operator()(FILE* f) const { if (f) std::fclose(f); } };
    using File = std::unique_ptr<FILE, Close>;
    static bool put(File& f, const void* p, size_t n) { return !n || std::fwrite(p, 1, n, f.get()) == n; }
    static bool get(const std::unique_ptr<vfs::File>& f, void* p, size_t n) { return f->read(p, n) == n; }
    static uint32_t chain_bytes(uint32_t side, uint32_t levels) {
        uint32_t bytes = 0;
        for (; levels; --levels, side /= 2) bytes += side * side / 2;
        return bytes;
    }
    // Nothing in the file may lead the GPU out of its block.
    bool valid() const {
        for (const auto& s : skies)
            if (s.side < 4 || s.side > 1024 || (s.side & (s.side - 1)) || !s.levels || s.levels > 9 || (s.side >> (s.levels - 1)) < 4 ||
                s.bytes != chain_bytes(s.side, s.levels) || s.at % 16 || s.at > sky_bytes || s.bytes > sky_bytes - s.at) return false;
        for (const auto& l : looks) if (l.sky >= skies.size()) return false;
        for (const auto& [name, l] : levels) for (size_t i = 0; i < l.rows.size(); ++i)
            if (l.rows[i].material >= l.materials || l.rows[i].look >= looks.size() ||
                (i && l.rows[i].material <= l.rows[i - 1].material)) return false;
        return true;
    }
};

}} // namespace amr::vita
