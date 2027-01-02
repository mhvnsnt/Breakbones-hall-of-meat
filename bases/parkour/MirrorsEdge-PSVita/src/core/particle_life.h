// The authoritative particle lifecycle on the game thread (ARCH7 step 2).
//
// One record per ParticleSystemComponent holds what the retail component and
// its emitter instances decide on: activation flags, the template, instance
// slots (null for null and cooked-out emitters), the LOD index, warm-up and
// completion. Completion is computed per template class from the APT1 image
// (or from the object graph without the cook): emitter clocks, spawn rate,
// bursts, loops, delays and per-particle birth/lifetime, plus the particle
// positions KillHeight and LocationEmitter read. All random draws use a
// tape-side stream seeded by the world seed, the activation serial and the
// emitter slot. The optional visual stream is excluded from all authoritative state.
//
// OnSystemFinished is dispatched synchronously from the component tick, once
// per activation generation, with the retail continuation (reset or detach,
// then deactivate) applied after the callback returns.
#pragma once

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "particle_visual.h"

namespace amr {
class CacheHash;
class World;
namespace particles { struct Program; }

struct ParticleLifeConfig {
    int lod_bias = 0;           // GSystemSettings.ParticleLODBias
    bool strict = false;        // throw when an UNCLASSIFIED template activates
    uint32_t seed = 0x41505431u;
    bool visual = false;
    // The picture side takes the level of detail of an automatic effect from its distance. The game side stays at level 0.
    bool level_by_distance = false;
};

// Read a template at once and look at the clock after 16 objects, as before, not after each emitter:
// ME_TEMPLATES_TOGETHER=1 on the host, templates_together.flag on the console.
extern bool templates_together;
extern bool begin_slow;  // trial switch: read the templates and the class fields while the actors start

// Build the order of the tick from the whole actor list whenever it changes, as before:
// ME_PARTICLE_ORDER_SLOW=1 on the host, particle_order_slow.flag on the console.
extern bool particle_order_slow;

// UEmitterPool::TickSpecial (PC 0x00b542b0): an effect that was given a base moves with it, and is let go with it.
void pool_follow_bases(World& w, Object* pool);

// Trial switch: no particle meets the world. Read with the templates, so only at the start:
// ME_NO_PARTICLE_HITS=1 on the host, no_particle_hits.flag on the console.
extern bool particle_hits_off;

class ParticleLife {
public:
    ParticleLife(World& world, Vm& vm, ParticleLifeConfig config = {});
    ~ParticleLife();
    ParticleLife(const ParticleLife&) = delete;
    ParticleLife& operator=(const ParticleLife&) = delete;

    // Components that belong to a class default object or an archetype stay on
    // the legacy flag writes: retail returns early for them (IsTemplate).
    bool owns(const Object* component) const;

    // The script natives.
    void activate(Object* component, bool just_attached);
    void deactivate(Object* component);
    void set_active(Object* component, bool active);
    void set_template(Object* component, Object* system);
    void rewind_emitters(Object* component);
    void kill_forced(Object* component);
    void set_lod(Object* component, int32_t lod);
    // ParamType 1 Float, 2 Vector, 3 Color, 4 Actor; value points at the raw
    // script value (float, Vector, Color bytes or Object*).
    void set_parameter(Object* component, Name name, uint8_t type, const void* value);
    void set_fov(Object* component, float fov);
    void emitter_set_template(Object* emitter, Object* system, bool destroy_on_finish);
    Object* checkout(Object* pool, Object* system);
    void give_back(Object* pool, Object* component);
    void set_particles_lighting(Object* breakable, Object* emitter);

    // Engine hooks.
    // `offset`: where it hangs from the socket or bone.
    void attached(Object* component, Object* owner, Object* mesh = nullptr,
                  Name socket = {}, const particles::VisualPose& offset = {});
    bool visuals_enabled() const { return config_.visual; }
    void anim_trail(Object* notify, Object* node, Object* owner, Object* mesh,
                    float start, float from, float to);
    void detached(Object* component);
    void begin_actor(Object* actor);
    // Decode the templates of the placed components in a list, from `cursor` on, before their actors start. Nothing else
    // happens: no record, no random number, no script. Stops when `over` says that the time is up: true once all is done.
    bool prepare(const std::vector<Object*>& objects, size_t& cursor, const std::function<bool()>& over);
    size_t templates() const;  // decoded and still held
    void actor_destroyed(Object* actor);
    // The actor joined the end of the actor list, or left it. Null for the actors of a level that
    // leaves, after remove() has taken their records.
    void actor_moved(Object* actor, uint64_t revision);
    void remove(const ObjectSet& removed);
    // The component tick phase (TG_DuringAsyncWork): every attached component
    // of every ticking actor, in actor order.
    void tick(float dt);
    // UParticleSystemComponent::HasCompleted, including its release of
    // finished bKillOnCompleted instances.
    bool has_completed(Object* component);

    void hash(CacheHash& hash) const;
    void set_trace(std::FILE* file) { trace_ = file; }
    void take_visual_commands(std::vector<particles::VisualCommand>& out) {
        out.clear();
        out.swap(visual_commands_);
    }
    // The pictures of the effects of this world. It belongs to the thread that draws, the commands go to it.
    particles::VisualSimulator& pictures();
    // The files of the pictures that the templates read until now can show, each once.
    std::vector<std::string> picture_files() const;
    uint64_t events() const { return events_; }

    // The tape view of a template: APT1 when the cook is loaded, else the
    // object graph. Cached per template object.
    std::shared_ptr<const particles::Program> program(Object* system);
    bool read_step(Object* system);  // one emitter of a template that no one read yet; true once program() has it

    // Test hooks.
    uint64_t late_templates() const { return late_templates_; }  // decoded while an actor started
    uint64_t collision_rays() const { return collision_rays_; }  // since the start
    uint64_t collision_sounds() const { return collision_sounds_; }
    void set_program(const Object* system, particles::Program program);
    size_t live_particles(const Object* component) const;
    uint32_t generation(const Object* component) const;
    uint32_t finished_generation(const Object* component) const;
    uint32_t finish_dispatches(const Object* component) const;
    int instance_lod(const Object* component, size_t slot) const;  // -1 for a null slot
    size_t instance_slots(const Object* component) const;
    bool fov_marker(const Object* component, size_t slot) const;
    const std::vector<float>& warmup_steps(const Object* component) const;
    const std::vector<size_t>& kill_calls(const Object* component) const;

    // Pure retail rules, exposed for the test vectors.
    static int distance_lod(const std::vector<float>& thresholds, float distance);
    static int clamp_lod(int requested, int bias, int count);
    static bool killed_by_height(float z, float threshold, bool floor);
    static bool blade_motion(float edge0, float edge1, float min_distance);
    static int blade_requests(float distance, float interval);
    // Trail2 blade admission: loop-spawn expires the oldest samples, and one
    // slot stays reserved. Returns the admitted count.
    static size_t blade_admit(size_t live, int requests, size_t cap, bool loop, size_t* removed);

private:
    struct Instance;
    struct Record;
    Object* loaded(Object* system) const;
    void bind_template(Record& r, Object* system);
    void meet_world(Record& r, size_t slot, const particles::Module& m, float dt);
    Record* record(Object* component, bool create = true);
    const Record* find(const Object* component) const;
    uint32_t stream_seed(const Record& r, uint32_t slot) const;

    particles::VisualCommand& visual_command(const Record& r, particles::VisualAction action);
    void visual_parameters(const Record& r);
    void visual_activate(Record& r);
    void visual_remove(Record& r);
    void reset_particles(Record& r, bool empty_instances);
    void initialize_system(Record& r);
    void init_particles(Record& r);
    void create_instance(Record& r, size_t slot);
    void setup_duration(Record& r, Instance& e, size_t slot);
    void init_instance(Record& r, Instance& e, size_t slot);
    void set_instance_lod(Record& r, Instance& e, size_t slot, int lod);
    void tick_component(Record& r, float dt);
    void tick_instance(Record& r, size_t slot, float dt, bool suppress, bool just_attached);
    float spawn(Record& r, size_t slot, float dt);
    void birth(Record& r, size_t slot, float spawn_time, float interpolation);
    void spatial_update(Record& r, size_t slot, float dt);
    struct TickProperties;
    bool completed(Record& r, const TickProperties& cp);
    void finish(Record& r);
    void dispatch_finished(Object* component);
    void detach_record(Record& r);
    void ensure_tick_order();
    enum class TickRole { Component, Owner, Mesh };
    void refresh_bindings() const;
    const std::vector<int32_t>& component_fields(const Class* cls);
    const TickProperties& tick_properties(const Object* object, TickRole role);
    void event(const Record* r, const char* what, const std::string& detail = {});

    World& world_;
    Vm& vm_;
    ParticleLifeConfig config_;
    std::vector<std::unique_ptr<Record>> records_;  // index = registration serial
    struct TrailNotifies;
    std::unique_ptr<TrailNotifies> trail_notifies_;
    struct Programs;
    std::unique_ptr<Programs> programs_;
    std::vector<Object*> pools_;
    std::vector<particles::VisualCommand> visual_commands_;
    std::unique_ptr<particles::VisualSimulator> pictures_;
    float visual_world_dilation_ = 1;
    uint64_t activations_ = 0;
    uint32_t pool_created_ = 0;
    uint64_t events_ = 0, late_templates_ = 0, collision_rays_ = 0, collision_sounds_ = 0;
    std::FILE* trace_ = nullptr;
    struct TickCache;
    std::unique_ptr<TickCache> tick_cache_;
    mutable Class* component_class_ = nullptr;
    // Per world, not a function static: a second run builds a new Linker.
    mutable Class* actor_component_class_ = nullptr;
};

// Read the immutable component-space geometry already baked into the notify.
particles::TrailSamples load_anim_trail_samples(const Object* notify, float duration);

// What SetActive asks of a particle component (0x00d5d320): 1 to activate it, 2 to deactivate it, 0 nothing.
inline int particle_change(bool wanted, bool active, bool deactivated, bool completed) {
    const bool runs = active && !deactivated && !completed;
    return wanted == runs ? 0 : wanted ? 1 : 2;
}
void particle_set_active(Vm& vm, Object* component, bool active);

// Binds the particle natives to this world's ParticleLife. Call after
// register_engine_actor_natives and before the VM fast paths are configured.
void register_particle_natives(Vm& vm, World& world);

} // namespace amr
