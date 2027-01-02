#pragma once
#include "vita/scene_file.h"
#include "vita/scene_qualification.h"

namespace amr::vita {

// Keep the first 64 unique fields in submission order, even when some
// draws are clipped. Removing entries beyond this limit could admit a field
// which the old pass would have skipped. Preserve the list in that case.
inline constexpr unsigned distortion_fields = 64;

// Two different materials may sample the very same distortion. Diffuse
// motion and colour belong to their regular pass, not to this field.
inline bool same_field(const SurfaceEffect* bound, const SurfaceEffect& next, size_t draws) {
    return bound == &next || (bound && draws <= distortion_fields &&
        bound->scale == next.scale && bound->tiles_u == next.tiles_u && bound->tiles_v == next.tiles_v &&
        bound->pan_u == next.pan_u && bound->pan_v == next.pan_v && bound->field == next.field);
}

// The field is immutable. A weak owner lets streamed levels retire without
// pinning their material data or confusing a reused address with a cache hit.
struct FieldUploads {
    std::weak_ptr<const SurfaceEffect> source[distortion_fields];
    bool upload(unsigned slot, const std::shared_ptr<const SurfaceEffect>& effect) {
        if (source[slot].lock() == effect) return false;
        source[slot] = effect;
        return true;
    }
};

template<class Draws, class Visible>
void trim_distortion(Draws& draws, Visible visible) {
    if (draws.size() > distortion_fields) return;
    draws.erase(std::remove_if(draws.begin(), draws.end(),
        [&](const auto& entry) { return !visible(entry); }), draws.end());
}

// Each writer owns the two intermediate colours and every field until its
// final fragment notification. Publication provides a spare if memory permits.
struct DistortionBanks {
    unsigned reader[2]{};
    bool spare = false;

    template<class Wait>
    unsigned acquire(unsigned serial, unsigned completed, Wait wait) {
        unsigned bank = 0;
        if (reader[0] > completed) {
            if (spare && reader[1] < reader[0]) bank = 1;
            if (reader[bank] > completed) wait(reader[bank]);
        }
        reader[bank] = serial;
        return bank;
    }
};

// Only immediately after a successful opaque reflection. A material fixes
// its culling, colour, sky, lighting mode and programs throughout this pass.
inline bool repeat_reflection(const SceneDraw& previous, const SceneDraw& draw, int mover, uint64_t key) {
    return previous.material_index == draw.material_index && previous.lightmap_index == draw.lightmap_index &&
           mover < 0 && !(draw.flags & kSceneDecal) && !(key >> 57);
}

// Local to one bucket, invalidated on program or projection changes.
struct MotionUniforms {
    const SurfaceMotion* motion = nullptr;
    int mover = -1;
    float emission = 0;
    bool matches(const SurfaceMotion& next, int pose, float light) const {
        return motion == &next && mover == pose && emission == light;
    }
};

struct SecondPrograms {
    const void *vp = nullptr, *fp = nullptr;
    bool vertex(const void* p) { return change(vp, p); }
    bool fragment(const void* p) { return change(fp, p); }
private:
    static bool change(const void*& last, const void* p) {
        if (last == p) return false;
        last = p;
        return true;
    }
};
} // namespace amr::vita
