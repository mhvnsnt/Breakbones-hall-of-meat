// Character lighting from the level's baked irradiance (docs/NPC.md).
//
// The original lights these actors with a per-actor DynamicLightEnvironment:
// it synthesizes a directional light plus SH ambient at the actor and lights the
// skeletal mesh per bone. This host/Vita approximation instead scatters the
// baked irradiance atlas onto a world-space probe grid at conversion time and
// samples it around each character's bounds: one ambient colour and one dominant
// direction, applied as a wrap-Lambert term on the vertex normal.
//
// Portable: no <psp2/...>, so the host preview and the Vita renderer share it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/character_light.h"
#include "vita/alice_file.h"

namespace amr {
namespace vita {

// One world-space irradiance grid ("AMRP1" file). Cells hold the mean baked
// irradiance of every level vertex that fell inside them; empty cells are
// crossed by the sampler's fallback.
struct LightProbeGrid {
    float bounds_min[3] = {0, 0, 0};
    float bounds_max[3] = {0, 0, 0};
    float cell = 0.0f;
    int dims[3] = {0, 0, 0};
    std::vector<float> rgb;       // 3 sums per cell, then means after finalize()
    std::vector<uint8_t> count;   // occupancy only, also on the device
    uint32_t samples = 0;

    bool empty() const { return count.empty() || samples == 0; }
    size_t occupied() const;
    size_t bytes() const { return rgb.size() * sizeof(float) + count.size(); }
    // Grid covering the level, with a cell no smaller than `cell_size` uu.
    void reset(const float bounds_min_in[3], const float bounds_max_in[3], float cell_size);
    // Accumulates one world position and its baked irradiance.
    void add(const float p[3], const float rgb_in[3]);
    // Divides each cell by its sample count. Call once after the last add().
    void finalize();
    // Trilinear over the occupied neighbours, then the nearest occupied cell,
    // then the grid mean. False only for an empty grid or a point outside it.
    bool sample(const float p[3], float out[3]) const;
    bool save(const std::string& path, std::string* error) const;
    bool load(const std::string& path, std::string* error);

private:
    // Only the offline scatter needs multiplicities. AMRP1 stores means.
    std::vector<uint32_t> sample_counts_;
};

// Per-instance character light. `ambient` is in the baked irradiance's units,
// `direction` is the world-space unit vector toward the brighter side and
// `strength` scales the wrap-Lambert term around the ambient.
struct CharacterLight {
    float ambient[3] = {1, 1, 1};
    float direction[3] = {0, 0, 1};
    float strength = 0.0f;
};

// The same light for the vertex program: a lamp that goes on around the body in a straight line.
CharacterShade character_shade(const CharacterLight& light);
// What the vertex program gets. Its varying ends at 1, so a brighter light goes through the fragment program as `scale`.
struct VertexShade { float ambient[4], direction[4], lamp[4], ground[4], sky[4], up[4], scale; };
VertexShade vertex_shade(const CharacterShade& shade, const MeSecondLight& surface = {});

// Samples the grid at the box centre and at the six axis offsets (half extent
// plus a fixed room-scale step). Returns an unlit white light when the grid is
// empty or contains no usable sample.
CharacterLight character_light_from_grid(const LightProbeGrid& grid, const float center[3],
                                         const float extent[3]);

// Smooth world-space normals for one already-skinned stream, 3 floats per
// vertex. Area-weighted triangle normals are oriented away from the mesh
// centre, so the winding order does not matter. The renderer no longer needs
// this (the skin path carries the normals); it stays as the reference rule the
// unit test compares the skinned normals against.
void character_world_normals(const AliceDrawVertex* vertices, size_t vertex_count,
                             const uint16_t* indices, const std::vector<AliceSection>& sections,
                             float* out);

// Packs one normalized component the way the 24-byte stream stores normals.
uint8_t pack_normal_byte(float c);

// Per-vertex wrap-Lambert light, as tex_char_v computes it: the ambient
// irradiance scaled by 1 + strength * (2 * halfLambert - 1).
void character_vertex_light(const float* normals, size_t vertex_count,
                            const CharacterLight& light, float* out_rgb);

}  // namespace vita
}  // namespace amr
