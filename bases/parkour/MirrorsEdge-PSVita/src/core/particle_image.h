#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "stream.h"

namespace amr {
class Package;

namespace apt {

// APT1 uses little-endian records with section-local, one-based IDs (zero
// means absent). Each section is an indexed array of byte spans. Export IDs
// are one-based package indices. See docs/PARTICLE_COOK.md for record layouts.
enum Section {
    Omitted, Strings, Assets, Tables, Parameters, Operations, Materials,
    Textures, Lods, Slots, Templates, SectionCount
};

enum class Completion : uint32_t {
    TimeBound, LifetimeScalar, FullScalar, NeverUnlessDeactivated, Unclassified
};

enum CompletionDraw : uint32_t {
    DrawDuration = 1u << 0, DrawDelay = 1u << 1, DrawRate = 1u << 2,
    DrawRateScale = 1u << 3, DrawBurstCount = 1u << 4, DrawLifetime = 1u << 5
};
constexpr uint32_t kCompletionDrawMask = (1u << 6) - 1;

struct Trail2 {
    bool render_as_blade = false;
    bool use_min_particle_distance = false;
    bool loop_spawn = false;
    std::array<std::array<float, 3>, 2> local_base_points{};
    float min_particle_distance = 0, min_tessellation_distance = 0;
    uint32_t max_trails = 0, max_particles_per_trail = 0;
};

constexpr size_t mesh_triangle_limit = 64;
struct MeshVertex {
    std::array<float, 3> position;
    float u, v;
};
using MeshTriangles = std::vector<MeshVertex>; // sequential triples, bounded at cook time

const char* completion_name(Completion completion);

using Bytes = std::vector<uint8_t>;
using Records = std::array<std::vector<Bytes>, SectionCount>;

struct Writer {
    Bytes bytes;
    void u8(uint8_t value) { bytes.push_back(value); }
    void u32(uint32_t value);
    void f32(float value);
    void append(const Bytes& data) { bytes.insert(bytes.end(), data.begin(), data.end()); }
};

uint64_t source_key(const Package& package);
Bytes encode(uint64_t source, const Records& sections);

class Image {
public:
    bool open(const std::string& path, const Package& package, std::string* error);
    bool decode(Bytes bytes, uint64_t expected_source, std::string* error);
    uint32_t count(Section section) const { return sections_[section].count; }
    Reader record(Section section, uint32_t id) const;
    std::string string(uint32_t id) const;
    // One encoded value list (including its dimension), with the class
    // default block searched when the override block omits this field.
    Reader parameter(uint32_t block, const std::string& field) const;
    size_t resident() const { return bytes_.capacity(); }
    bool omits(uint32_t export_id) const;
    bool trail2(uint32_t lod, Trail2* out) const;
    MeshTriangles mesh_triangles(uint32_t lod) const;

private:
    struct Span { uint32_t index = 0, count = 0; };
    std::array<Span, SectionCount> sections_{};
    Bytes bytes_;
};

} // namespace apt
} // namespace amr
