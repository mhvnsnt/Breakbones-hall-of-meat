#pragma once

#include <cmath>
#include <functional>
#include "particle_look.h"
#include "particle_program.h"

namespace amr {
struct MeForceField;
}

namespace amr::particles {

struct VisualPose {
    Vec3 origin{};
    Vec3 axes[3]{{1,0,0}, {0,1,0}, {0,0,1}};
    Vec3 scale{1,1,1};
};

// Compose a socket attachment with an orthonormal rotation and independent scale.
VisualPose visual_socket_attachment(const VisualPose& mesh, const VisualPose& socket,
                                    const VisualPose& relative, VisualPose ordinary,
                                    bool absolute_translation, bool absolute_rotation,
                                    bool absolute_scale);

using TrailEdges = std::array<Vec3, 2>;
struct TrailSample {
    float time; // animation seconds relative to the notify start
    TrailEdges edges;
};
using TrailSamples = std::vector<TrailSample>;

enum class VisualAction : uint8_t {
    Activate, Deactivate, Kill, Remove, Parameters, Step, Rewind, Show, TrailWindow, TrailTick
};

struct VisualCommand {
    VisualAction action;
    uint32_t component = 0, generation = 0;
    std::shared_ptr<const Program> program; // Activate only, uncooked diagnostic fallback
    std::shared_ptr<const apt::Image> image; // Activate only, pinned across streaming unload
    uint32_t template_id = 0;
    std::vector<VisualParameter> parameters; // Parameters only
    VisualPose pose;
    Vec3 owner_scale{1,1,1}; // Step, mesh marker scale path
    struct Window {
        std::shared_ptr<const TrailSamples> samples;
        float from = 0, to = 0;
        bool starts = false;
    };
    Window window; // TrailWindow; component is the notify stream ID
    float dt = 0, fov = 0, world_dilation = 1;
    int lod = 0;
    bool by_distance = false; // the simulator takes the level from the distance to the eye, `lod` counts until it knows the eye
    bool suppress = false, just_attached = false, player_owned = false, mesh_marked = false;
    bool shown = true; // Show only
};

// The level of detail of the PC for an effect of the automatic method: the last one whose distance is reached.
inline int level_at(const std::vector<float>& distances, float distance) {
    int level = 0;
    for (size_t i = 1; i < distances.size() && distances[i] <= distance; ++i) level = int(i);
    return level;
}

struct ParticleVertex {
    Vec3 position;
    uint8_t rgba[4];
    uint8_t first, second, corner, blend; // corner in low 2 bits, RGB exponent above
    unsigned corner_index() const { return corner & 3u; }
    float rgb_scale() const { return float(1u << ((corner >> 2) & 15u)); }
};
static_assert(sizeof(ParticleVertex) == 20);

enum class VisualPriority : uint8_t { Ambient, Smoke, Effect, Death, Contact, Blade };

struct VisualBatch {
    const VisualMaterial* material = nullptr;
    uint32_t first = 0, count = 0; // quads
    uint16_t columns = 1, rows = 1;
    bool two_tap = false;
    VisualPriority priority = VisualPriority::Effect;
    float peak = 1;  // with a look: what an alpha byte of 255 stands for, a power of two
    bool mesh = false;  // with a look: `first` and `second` of a vertex are its place in the picture, `flip` says which picture
    Flip flip;
    float distance = 0;  // to the eye, squared, of the middle of the nearest emitter in it
    double pixels = 0;  // of the screen, every sprite counted
};

struct VisualView {
    VisualPose camera; // axes forward, right, up
    float tan_half_vertical = 1, aspect = 1;
    float near = 1, far = 20000;
    unsigned width = 960, height = 544;
    double seconds = 0;  // the clock of the materials
    float player_horizontal_fov = 0; // zero derives it from the view projection
};

struct VisualFrame {
    std::vector<ParticleVertex> vertices;
    std::vector<VisualBatch> batches;
    double pixels = 0;
    float distance = 0;  // of the emitter that build() draws, for its batch
    double batch_pixels = 0;   // the part of `pixels` that is in a batch already
    size_t unseen = 0;         // sprites left out because nobody can see them, and the pixels that they would have covered
    double unseen_pixels = 0;
    size_t too_large = 0;      // the same for the sprites over cover_limit
    double too_large_pixels = 0;
};
// A sprite that changes no colour by more than this, or covers less than this many pixels, is not drawn.
// Off: ME_PARTICLE_UNSEEN=1 on the host, draw_unseen_particles.flag on the console.
constexpr float unseen_change = 2.f/255, unseen_pixels = .5f;
extern bool draw_unseen;
// What is drawn when smoke at full size costs too much: a sprite that covers what is behind it thins out as it grows on the screen and
// is gone at this share of the height of the picture. Added light (sparks, flashes) and meshes (glass) are not touched. 0: all is drawn.
// ME_PARTICLE_COVER_LIMIT on the host, a 1 inside particles.flag on the console.
extern float cover_limit;
inline constexpr float small_cover = .25f;
inline float thinned(float share) {
    return cover_limit > 0 ? std::fmin(std::fmax(2-2*share/cover_limit,0.f),1.f) : 1.f;
}

// Equivalent to L * V * WP * inverse(PP) * inverse(V) for finite FOVs.
VisualPose mesh_fov_pose(const VisualPose& pose, const VisualView& view, float component_fov);
std::pair<size_t,size_t> anim_trail_window(const TrailSamples& samples, float from, float to,
                                          bool starts);

VisualPriority visual_priority(const std::string& path, const std::string& emitter);

struct VisualStats {
    size_t live = 0, requested = 0, shed = 0, swing_samples = 0;
    size_t effects = 0, away = 0;  // held, and of them not simulated because nobody can see them
};

class VisualSimulator {
public:
    static constexpr size_t budget = 1024;
    static constexpr size_t mesh_budget = 32;
    static constexpr size_t trail_budget = 1024; // quad segments, including the blade reserve
    static constexpr size_t quad_capacity = budget + trail_budget + mesh_budget * apt::mesh_triangle_limit;
    // The dispatcher runs both jobs and joins before returning. Component
    // siblings always run in the same job. Without a dispatcher both run serially.
    using Job = std::function<void()>;
    using Dispatch = std::function<void(const Job&, const Job&)>;
    VisualSimulator();
    ~VisualSimulator();
    void advance(const std::vector<VisualCommand>& commands, const Dispatch& dispatch = {});
    // From now on only the effects that this view can hold are simulated. The others keep their clock, and go through
    // the life of a particle in a few large steps when they come into sight.
    void look_from(const VisualView& view);
    // The force fields that are on. They push what a fluid moves, until the next call.
    void pushed_by(const std::vector<MeForceField>& fields);
    // Batch material pointers live until the next advance.
    void build(const VisualView& view, VisualFrame& frame) const;
    VisualStats stats() const;
    // Test/diagnostic access to a single live particle.
    struct Sample {
        Vec3 position{}, velocity{}, size{}, color{}, orbit{};
        float alpha = 1, age = 0, lifetime = 0, relative = 0, rotation = 0, rotation_rate = 0, blend = 0;
        uint8_t first = 0, second = 0;
        std::array<float, 4> dynamic{};
        Vec3 mesh_rotation{};
    };
    bool sample(uint32_t component, size_t slot, size_t particle, Sample* out) const;
    bool trail_sample(uint32_t component, size_t slot, size_t index, TrailEdges* out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// One module on one particle, from a state recorded on the PC (tests/unit/test_particle_tape.cpp).
struct ModuleCall {
    size_t slot = 0, lod = 0, module = 0;
    bool birth = false;
    float dt = 0, clock = 0;     // step, or age at birth; emitter time
    VisualPose pose;
    Random rng;
    VisualSimulator::Sample now; // before the call, then after it
    Vec3 base_velocity{}, base_size{}, base_color{}, acceleration{}, mesh_rotation{}, mesh_rate{};
    float base_alpha = 1, base_rotation_rate = 0, image_time = 0;
};
bool replay_module(const Program& program, ModuleCall& call); // false when the level is not simulated

// Calibrated layers over the center of the combat view, in the same sprite
// stream and blend path as ordinary particles. No world actors are involved.
void build_particle_probe(const VisualView& view, unsigned quads, VisualFrame& frame);

} // namespace amr::particles
