// The tape-side view of one ParticleSystem template: the fields the
// authoritative lifecycle reads (emitter clocks, spawn rate and bursts,
// lifetime and the modules a FULL_SCALAR completion depends on). Built from
// the APT1 image when the particle cook is loaded, otherwise from the
// original object graph. Nothing here is visual.
#pragma once

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "particle_collision.h"
#include "particle_image.h"
#include "vm.h"

namespace amr::particles {

// FRandomStream: the retail linear congruential step and mantissa fill.
struct Random {
    uint32_t seed = 0;
    float draw();
};

// The parameters a distribution can read: the component's ordered
// InstanceParameters (first match by name and kind).
struct VisualParameter {
    std::string key;
    uint8_t type = 0;
    Vec3 vector{};
    float scalar = 0;
    uint32_t color = 0;
};

struct Parameters {
    const Object* component = nullptr;
    const std::vector<VisualParameter>* visual = nullptr;
    bool scalar(Name name, float* out) const;
    bool scalar(const std::string& key, float* out) const;
    bool vector(Name name, Vec3* out) const;
    bool vector(const std::string& key, Vec3* out) const;
};

struct CurvePoint {
    float in = 0, out = 0, arrive = 0, leave = 0;
    uint8_t mode = 0;  // EInterpCurveMode
};

// FRawDistributionFloat/Vector. On the console a distribution object that
// survived the cook wins over the baked lookup table.
struct Distribution {
    enum class Source : uint8_t { Missing, Table, Constant, Uniform, ConstantCurve, UniformCurve, Parameter };
    Source source = Source::Missing;
    bool vector = false;
    // Baked lookup table (header pair, then chunks).
    std::vector<float> lookup;
    uint8_t op = 0, chunk = 0, type = 0;
    float time_scale = 0, start_time = 0;
    // Constant (a) or Uniform (a..b).
    Vec3 a{}, b{};
    std::vector<CurvePoint> curve[3]; // UniformCurve: the points of one end, then those of the other end
    // EDistributionVectorLockFlags: 1 y=x, 2 z=x, 3 z=y, 4 y=z=x. A locked axis draws nothing.
    uint8_t locked = 0;
    bool extremes = false; // Uniform: one draw chooses an end
    // DistributionFloatParticleParameter.
    Name parameter;
    std::string parameter_key;  // visual programs use the spelling without interning
    uint8_t parameter_mode = 0;
    float input_min = 0, input_max = 1, output_min = 0, output_max = 1;
    // DistributionVectorParticleParameter: a range and a mode for each axis, `a` when nobody sets the parameter.
    struct VectorRange { Vec3 input_min, input_max{1,1,1}, output_min, output_max{1,1,1}; std::array<uint8_t,3> mode{}; };
    std::shared_ptr<const VectorRange> range;

    bool valid() const { return source != Source::Missing; }
    // True when an evaluation consumes the random stream.
    bool draws() const;
    bool visual_table = false;
    float scalar(float time, Random& rng, const Parameters& params) const;
    Vec3 value(float time, Random& rng, const Parameters& params) const;
};

// The lookup table that the PC makes of a distribution object. Source::Parameter and Missing have none.
Distribution baked_distribution(const Object* object, bool vector);
// What a module of a package reads for the picture.
Distribution raw_distribution(const Object* module, const char* field);

enum class Kind : uint8_t {
    Lifetime, Location, Sphere, Cylinder, Velocity, Acceleration,
    AccelerationOverLife, VelocityOverLife, AttractorPoint, AttractorLine, KillHeight, KillBox, Sibling,
    Color, ColorLife, ColorScale, ColorParameter, Size, SizeLife, SizeScale, SizeTime, SizeSpeed,
    Rotation, RotationRate, RotationRateLife, SubUV, Orbit, Dynamic, MeshRotation, MeshRotationRate, MeshRotationRateLife,
    Collision
};

struct DynamicParameter {
    Distribution value;
    uint8_t method = 0;
    bool emitter_time = false, spawn_only = false, scale_velocity = false;
};

struct VisualModule {
    std::string source_key, seed_key;
    Distribution cylinder_velocity;
    std::array<uint8_t, 3> orbit_options{};
    std::vector<DynamicParameter> dynamic;
};

// ParticleModuleCollision, and what TdParticleModuleCollision adds: the sound.
struct CollisionModule {
    CollisionRules rules;
    Distribution damping, damping_rotation, max, delay, mass;
    bool push = false, drop_detail = false, sound = false;
    uint8_t sound_kind = 0;        // ParticleType
    std::string default_material;  // path of DefaultImpactMaterial
};

struct Module {
    Kind kind = Kind::Lifetime;
    Distribution value, extra, third;
    Name source;                 // LocationEmitter.EmitterName
    bool flag1 = false, flag2 = false, flag3 = false;
    uint8_t mode = 0, axes = 0;
    float scale = 1;             // InheritSourceVelocityScale
    // _Seeded variants: the module owns an FRandomStream.
    bool seeded = false, reset_seed = false, seed_from_instance = false,
         seed_is_index = false, random_seed = false;
    Name seed_parameter;
    std::vector<int32_t> seeds;
    std::shared_ptr<VisualModule> visual;
    std::shared_ptr<CollisionModule> collision;
};

struct Burst {
    float time = 0;
    int32_t count = 0, low = -1;
};

enum class VisualBlend : uint8_t { Translucent, Additive, Modulate };

struct Look;

struct VisualMaterial {
    std::string key, texture;
    VisualBlend blend = VisualBlend::Translucent;
    bool distortion = false;
    std::shared_ptr<const Look> look;  // ME: how the picture is drawn, null in the other game
};

constexpr unsigned geometry_uv_grid = 16;
struct GeometryUv { uint8_t cell, corner; };
GeometryUv geometry_uv(float u, float v);
struct VisualMeshVertex {
    Vec3 position;
    GeometryUv uv;
    uint8_t u = 0, v = 0;  // with a look: the place in the picture, 255 at its far edge
    Vec3 normal{};         // with a look
};

struct VisualLod {
    bool sprite = true;
    uint8_t subuv = 0, alignment = 0;
    uint8_t render_mode = 0;  // EmitterRenderMode: only 0 draws a sprite, 3 is a helper for the others
    // ParticleModuleSubUVDirect names the part of the picture. In all of the game that part has no size, so the whole sprite
    // is one texel from the edge of its picture.
    bool no_part = false;
    bool one_texel() const { return no_part && subuv; }
    uint8_t lock_axis = 0;    // ParticleModuleOrientationAxisLock: 0 faces the camera, 1 to 6 lie on X, Y, Z, -X, -Y, -Z
    uint16_t columns = 1, rows = 1;
    int32_t random_changes = 0;
    VisualMaterial material;
    std::vector<VisualMeshVertex> mesh_triangles;
};

// The PhysX fluid that moves the particles of the two PhysX kinds, on the PC also with PhysX off.
struct Fluid {
    Vec3 pull{0,0,-800};  // gravity and ExternalAcceleration of the PhysXParticleSystem
    float damping = 0;
    float limit = 0;      // MaxMotionDistance: the longest way of one step, 0 = none
    // `push` is the sum of the force fields at this place, in units a second and second.
    void move(Vec3& place, Vec3& speed, float dt, Vec3 push = {}) const {
        place = {place.x+speed.x*dt,place.y+speed.y*dt,place.z+speed.z*dt};
        const float keep = 1-damping*dt > 0 ? 1-damping*dt : 0;
        speed = {(speed.x+(pull.x+push.x)*dt)*keep,(speed.y+(pull.y+push.y)*dt)*keep,(speed.z+(pull.z+push.z)*dt)*keep};
        // The PC cuts the speed at the end of a step (0x00e86690), so the first step after the birth is never cut. Steps of the catch-up
        // are longer than .02 s: there the speed counts.
        const float way = std::sqrt(speed.x*speed.x+speed.y*speed.y+speed.z*speed.z)*(dt < .02f ? dt : .02f);
        if (limit > 0 && way > limit) speed = {speed.x*limit/way,speed.y*limit/way,speed.z*limit/way};
    }
};
// WorldInfo.PhysicsTimings.CompartmentTimingFluid: one step of at most .02 s in a tick. At 30 ticks a second this smoke
// has 60 % of the speed that it has at 60. fluid_steps is the number to change if that is ever too slow.
extern int fluid_steps;
// Each off: ME_FLUID_OFF="clock move push limit" on the host, no_fluid_clock.flag, no_fluid_move.flag, no_fluid_push.flag
// and no_fluid_limit.flag on the console, read when a program is decoded. Without its motion a particle takes no push.
extern bool fluid_clock_off, fluid_move_off, fluid_push_off, fluid_limit_off;
inline float fluid_time(float dt) { return fluid_clock_off ? dt : std::min(dt,.02f*float(fluid_steps)); }

struct Lod {
    bool enabled = false, legacy = false, local = false;
    bool duration_range = false, delay_range = false, delay_first = false, recalc = false;
    bool kill_on_deactivate = false, kill_on_completed = false;
    bool mesh = false, anim_trail = false, has_spawn = false, collides = false;
    float duration = 0, duration_low = 0, delay = 0, delay_low = 0;
    int32_t loops = 0;
    Distribution rate, rate_scale;
    std::vector<Burst> bursts;
    std::vector<Module> modules;  // enabled modules the tape needs, in order
    apt::Trail2 trail;
    std::shared_ptr<VisualLod> visual;
    std::optional<Fluid> fluid;
    bool spatial() const;         // a module or Trail2 blade needs positions
};

struct Slot {
    Name name;
    std::string visual_name;
    bool present = false;         // null and cooked-out slots keep their ordinal
    std::vector<Lod> lods;
};

struct Program {
    std::string path;
    apt::Completion completion = apt::Completion::LifetimeScalar;
    std::string diagnostic;
    float deadline = 0, warmup = 0, warmup_rate = 0;
    float delay = 0, delay_low = 0;
    bool delay_range = false;
    uint8_t lod_method = 0, update_mode = 0;
    float lod_interval = 0.25f, update_delta = 0;
    std::vector<float> distances;
    std::vector<Slot> slots;
    size_t lod_count() const;
    std::shared_ptr<const Program> visual; // uncooked diagnostic fallback
    std::shared_ptr<const apt::Image> visual_image;
    uint32_t visual_id = 0;
};

Program decode(const apt::Image& image, uint32_t template_id, bool visual = false);
Program decode(const Object* system, bool visual = false);

// Both programs from one reading of the objects, the picture side in `visual`.
Program decode_with_visual(const Object* system);

// The same from the objects of a template, one emitter at a time: a template takes longer than a tick has left.
class Decoder {
public:
    Decoder(const Object* system, bool clock, bool visual);
    bool step();  // true once the last emitter is read
    Program take();

private:
    struct Side {
        bool visual = false;
        Program program;
        bool full = false, unknown = false;
        std::string why{};
    };
    void emitter(const Object* emitter);
    static void level(Side& s, Lod& lod, const Object* level);
    static void finish(Side& s, Lod& lod);
    void find_pictures();

    const Object* system_;
    int next_ = 0;
    std::vector<Side> sides_;  // the clock first
    std::vector<uint8_t> pictures_;  // with a list of looks: the emitters that the picture side needs. Empty: all
};

} // namespace amr::particles
