// The engine world: live actors, WorldInfo, game time, the per-tick update
// and actor lifetime (spawn, destroy). Behaviour follows UE3's UWorld/AActor
// as observed (docs/KNOWN_DIVERGENCES.md lists what is still missing:
// collision, physics, components, networking roles).
#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "actor_collision.h"
#include "departures.h"
#include "vm.h"
#include "ui_bridge.h"

namespace amr {

class Kismet;
class CheckpointRuntime;
struct CheckpointSnapshot;
class LocalPlayer;
class ParticleLife;
class DecalMarks;
class TemplateCopies;
struct ParticleLifeConfig;
class AnimTreeRuntime;
class Linker;
struct ConfigDb;
namespace sphinx { class WorldService; }

// True when `cls` is `base` or derives from it, with the walk bound per
// (class, base) pair. Classes are immutable after linking, so the answer is a
// property of the two pointers; the binding is dropped when the linker
// generation changes.
bool class_is_a(const Class* cls, const Class* base);

// A/B control: search every Kismet event for those of a destroyed actor. events_slow.flag
extern bool events_slow;
// A/B control: read every actor list from end to end for a destroyed actor. leave_slow.flag
extern bool leave_slow;
// A/B control: read everything that script made at each collection of destroyed actors. collect_slow.flag
extern bool collect_slow;
// A/B control: every animation tree has its own copy of the aim poses of its template, as before. aim_copies.flag
extern bool aim_copies;
// Host check (ME_CHECK_DESTROY): read the whole lists as well, and stop at the first difference.
extern bool destroy_check;
// Test hook: what the end of actors has read so far.
struct DestroyReads { uint64_t actors = 0, events = 0, slots = 0, created = 0; };
extern DestroyReads destroy_reads;

// DW_HOST_TRACE, read once: begin-play rows for tools/dw_compare_routes.py.
extern const bool host_trace;

// The actor loop visits every actor that is not static, as before.
// awake_slow.flag on the console, ME_AWAKE_SLOW on the host.
extern bool awake_slow;

class World {
public:
    World(Linker& lk, Vm& vm);
    ~World();
    uint32_t generation() const { return generation_; }
    sphinx::WorldService* sphinx_service() { return sphinx_.get(); }
    Object* new_subobject(Class* cls, Object* owner, Object* model = nullptr, Name name = {});
    Object* new_subobject_at(Object* model, Object* owner, int32_t outer_at, int32_t owner_at);
    void instance_template_children(Object* instance, Object* model, const Class* child_class = nullptr);
    // UAnimNodeAimOffset::PostAnimNodeInstance (0x00cfe210): the copy of a node names the node that it was made from
    // and leaves the aim poses there. Null for a class that has none.
    struct AimPoses { const Class* node = nullptr; const Property* profiles = nullptr; const Property* source = nullptr; };
    const AimPoses* aim_poses(const Class* cls) const;
    TemplateCopies* template_copies() const { return template_copies_.get(); }
    ObjectSet level_unload_candidates(ObjectSet exports) const;
    void associate_spawned_controller(Object* pawn, Object* controller);

    void set_game_config(const ConfigDb& config) { game_config_ = &config; }
    const ConfigDb* game_config() const { return game_config_; }

    struct ChapterTravel {
        std::string map;
        std::string chapter;
        uint8_t index = 0;
    };
    // Stage a chapter request for the world owner, outside the VM call stack.
    bool load_chapter(Object* manager, uint8_t index);
    bool load_chapter(Object* manager, const std::string& map, const std::string& chapter);
    const ChapterTravel& chapter_travel() const { return chapter_travel_; }
    void set_chapter_arrival(uint8_t index) { chapter_arrival_ = index; }
    int chapter_arrival() const { return chapter_arrival_; } // -1 for an ordinary map load

    // Observes the submission to the speed controller, not an accepted
    // effect. The shared controller's arbitration is not simulated.
    struct SlomoSubmission {
        float min_scale = 1.f, decrease = 0.f, freeze = 0.f, increase = 0.f;
        int32_t priority = 0;
    };
    bool submit_slomo(SlomoSubmission request);
    SlomoSubmission last_slomo_submission() const { return last_slomo_submission_; }
    uint64_t slomo_submissions() const { return slomo_submissions_; }
    struct MeleeActivation { float override_damage = 0.f; bool allow_npc_targets = false; int32_t npc_damage = -1; };
    MeleeActivation melee_activation(Object* weapon) const;
    void set_melee_activation(Object* weapon, MeleeActivation activation) { melee_activations_[weapon] = activation; }
    // Alice2DTurret has two retail-native, unreflected latch bits.
    struct TurretFireState { bool shooting = false, keep_firing = false; };
    void set_turret_fire_state(Object* turret, TurretFireState state) { turret_fire_states_[turret] = state; }
    TurretFireState turret_fire_state(Object* turret) const {
        auto it = turret_fire_states_.find(turret);
        return it == turret_fire_states_.end() ? TurretFireState{} : it->second;
    }
    // Retail pawn +0x898 has no identified reflected property.
    void set_weapon_hit_rumble_damage(Object* pawn, float value) { weapon_hit_rumble_damage_[pawn] = value; }
    float weapon_hit_rumble_damage(Object* pawn) const;

    // The skeletal mesh a component is attached to (AttachedToSkelComponent)
    // and its socket, kept on both builds.
    struct SkeletalAttachment { Object* parent = nullptr; Name socket; };
    SkeletalAttachment skeletal_attachment(Object* component) const;
    void set_skeletal_attachment(Object* component, Object* parent, Name socket = {});
    void detach_skeletal_attachment(Object* parent, Object* component);
    void detach_component(Object* actor, Object* component);

    // Adopts the instantiated actors of the given level packages (export
    // order) and picks WorldInfo from the first package that has one (the
    // persistent level). Sets each actor's WorldInfo property.
    // Snapshot validated cooked owner/count/refs before any package byte release.
    void capture_level_actor_arrays(const std::vector<Object*>& objects, bool prepare_native = true);
    void capture_volume_model_bounds(const std::vector<Object*>& objects);
    bool adopt_levels(const std::vector<std::string>& packages, std::string* err);
    // ULevel::RouteBeginPlay: per-level live Pre pass, native Begin pass,
    // then that level's sequence initialization and LevelLoaded.
    void begin_play();
    // LoadMap enables spawned-actor lifecycle before GameInfo.InitGame, after
    // creating GameInfo itself (sub_8277E9D8 / spawn caller 8277EE00).
    void prepare_begin_play();
    // Select before adoption. Legacy retains export order and old callback batching.
    bool original_begin_route = true;
    void route_level(Object* level);
    // Adds the actors of a streamed ULevel to the world and gives the level and
    // its actors the persistent WorldInfo. Before BeginPlay they join the
    // pending per-level list; afterwards the complete level uses route_level.
    size_t adopt_streamed_level(Object* level, const std::vector<Object*>& actors);
    void set_streamed_level_visible(Object* level, bool visible);
    bool level_associated(const Object* level) const;
    // One frame: WorldInfo time, then for every live actor in list order
    // TickAuthoritative: Tick event, state code, timers, LifeSpan. Actors
    // with bTickIsDisabled are skipped whole, as UE3's tickable list does.
    // Returns whether the gameplay phase ran. UI input and its clock run even
    // on a paused frame. The callback receives gameplay eligibility and may
    // change the delta or cancel the frame before the simulation starts.
    bool tick(float dt, const std::function<bool(bool, float&)>& prepare = {});

    // UWorld::SpawnActor. Returns nullptr and sets *why on refusal. The caller
    // looks for free space; one who would stand in another actor is refused
    // here, unless `anywhere` (bNoCollisionFail) is set.
    Object* spawn(Class* cls, Object* owner, Name tag, const Vec3& loc, const Rot3& rot,
                  Object* actor_template, std::string* why, Object* instigator = nullptr, Object* level = nullptr,
                  bool anywhere = false);
    // The two halves of spawn(). Nothing lists the actor in between: no tick,
    // no search and no script finds him. His maker enters or discards him.
    Object* make_actor(Class* cls, Object* owner, Name tag, Object* actor_template, std::string* why, Object* level = nullptr);
    Object* enter_actor(Object* actor, Object* owner, const Vec3& loc, const Rot3& rot, std::string* why,
                        Object* instigator = nullptr, bool anywhere = false);
    void discard_actor(Object* actor);
    // UWorld::DestroyActor. Returns false for bStatic/bNoDelete actors.
    bool destroy(Object* actor);
    ObjectSet detach_level_objects(const ObjectSet& exports,
                                                     DepartureTimes* times = nullptr);
    // Kismet, the collision and every table here let go of a level. The objects
    // go with Vm::unload_objects in the same tick.
    void release_level(const ObjectSet& removed, DepartureTimes& times);
    void remove_level(const ObjectSet& removed);
    // The collection of the original for destroyed actors: each reference to
    // one becomes None, then it is freed with the objects it owns. An actor
    // stays while one of its parts, or native code, is still in use. Reads
    // the whole object graph: call it where the game stands still, never
    // inside script. `used` lists what the caller's own code points to.
    struct DeadActors { size_t actors = 0, objects = 0, kept = 0, cleared = 0; };
    // Sees each use that keeps an actor. `from` is null for native code.
    using DeadHolder = std::function<void(const Object* from, const Object* to)>;
    DeadActors collect_dead_actors(const std::vector<Object*>& used = {}, const DeadHolder& holder = {});
    bool is_live(const Object* actor) const;
    // Read-only visibility/lifetime for render observers. A script-disabled
    // actor or a visible dying pawn can still be drawn.
    bool actor_render_visible(const Object* actor) const;
    const AnimTreeRuntime* find_animtree_runtime(const Object* component) const;
    // The actor loop's filters: live, not bStatic, not in a visibility-pending
    // streamed level and not tick-disabled. Components tick with their actor.
    bool ticks_actor(const Object* actor) const;
    // A bot of Mirror's Edge in the deferred setup of its factory.
    bool bot_in_setup(Object* pawn);
    // An actor in stasis without a move of its own, that nobody has seen for five seconds: the PC skips its whole tick.
    bool rests_in_stasis(Object* actor);
    void filter_static_ticks(bool enabled) { filter_static_ = enabled; tick_dirty_ = true; }
    // An actor whose tick does nothing leaves the actor loop: no script state,
    // no timer, no LifeSpan, an empty Tick and no engine role, or a disabled
    // tick. Every write that can end this calls wake(). The actor is then
    // tested in full at its place in the order, in this tick if that is still to come.
    void wake(Object* actor) { if (actor && (actor->lifetime & kAsleep)) rouse(actor); }
    // A store of the engine into field `p` of `owner`. Those of scripts come from Vm::wrote.
    void stored(Object* owner, const Property* p) { if (p->watched) field_stored(owner, p); }
    void field_stored(Object* owner, const Property* p, bool lent = false);
    // Counts the stores into bSkipTickWhenZeroWeight of any animation node.
    uint32_t skip_zero_stores() const { return skip_zero_stores_; }
    size_t watched_stores() const { return watched_stores_; }
    bool tick_idle(const Object* actor);

    // The authoritative particle lifecycle (particle_life 1). Null when off.
    ParticleLife* particle_life() const { return particle_life_.get(); }
    void enable_particle_life(const ParticleLifeConfig& config);
    // The marks of bullets on the walls, me_decal_marks.h. Null in another game.
    DecalMarks* decal_marks() const { return decal_marks_.get(); }
    // Calls `function` on `target` with `arg` in its first object parameter;
    // script errors are counted like event errors. False when not found.
    bool call_with_object(Object* target, Name function, Object* arg, const char* label);

    // AActor timers, stored in the actor's script-visible Timers array.
    void set_timer(Object* actor, float rate, bool loop, Name func, Object* obj);
    void clear_timer(Object* actor, Name func, Object* obj);
    void clear_all_timers(Object* actor, Object* obj);
    void pause_timer(Object* actor, bool pause, Name func, Object* obj);
    bool is_timer_active(Object* actor, Name func, Object* obj);
    float timer_count(Object* actor, Name func, Object* obj);  // -1 when not set
    float timer_rate(Object* actor, Name func, Object* obj);   // 0 when not set

    // Natives of this file: timers, Spawn, Destroy, Sleep, WorldInfo access.
    void register_natives();

    // This world's Kismet instance, created by register_kismet_natives and
    // destroyed with the world. Everything that touches sequence state goes
    // through here rather than through a process-wide pointer, so two live
    // worlds never share one instance. Null in a world that never registered
    // the natives (the host tools that only measure script).
    UiBridge& ui() { return ui_; }
    const UiBridge& ui() const { return ui_; }
    Kismet* kismet() const { return kismet_.get(); }

    // The local player whose PlayerTick runs after the actor ticks. It is owned
    // by the host (player.h); a null pointer keeps the world actor-only.
    void set_local_player(LocalPlayer* player) {
        if (player && player == pending_unload_player_) pending_unload_player_ = nullptr;
        local_player_ = player;
    }
    void detach_local_player(LocalPlayer* player) {
        if (local_player_ == player) local_player_ = nullptr;
        if (pending_unload_player_ == player) pending_unload_player_ = nullptr;
    }
    LocalPlayer* local_player() const { return local_player_; }
    void require_live_key_rearm(uint32_t mask) { live_rearm_mask_ |= mask; }
    uint32_t take_live_key_rearm() { const uint32_t m = live_rearm_mask_; live_rearm_mask_ = 0; return m; }

    const std::vector<Object*>& actors() const { return actors_; }
    uint64_t actor_list_revision() const { return actor_list_revision_; }
    // Actors whose StaticMeshComponent has got another mesh since their level came in (SetStaticMesh of the PC,
    // 0x00be5380). The picture of a level is cooked with the first mesh, so the renderer needs to know.
    struct MeshSwap { Object *actor, *component, *placed, *mesh; };
    const std::vector<MeshSwap>& mesh_swaps() const { return mesh_swaps_; }
    uint64_t mesh_swap_revision() const { return mesh_swap_revision_; }
    void mesh_swapped(Object* actor, Object* component, Object* before, Object* now);
    // The controllers among actors(), in the same order.
    const std::vector<Object*>& controllers();
    // WorldInfo.ControllerList and PawnList as they stand now. Each newcomer goes in front (0x00b83040,
    // 0x00b85420), so the newest comes first, and what joins during a walk is not met.
    std::vector<Object*> controller_list();
    std::vector<Object*> pawn_list() const;
    void configure_touch_broadphase(TouchBroadphaseMode mode);
    uint64_t touch_broadphase_checks() const;
    const std::vector<Object*>& motion_candidates(bool pawn_sweep = false);
    // The class of each actor, parallel to actors(). The actor iterators test
    // this compact array before touching an actor, so a scan of the level does
    // not read every actor's property block. Rebuilt from actors() if the two
    // ever disagree; classes never change, so that only costs one pass.
    const std::vector<Class*>& actor_classes() const;
    // Ordered class index, with a cursor in the original actor list. Rebuilt
    // lazily after membership changes; live flags/properties remain uncached.
    // Keeping the full-list cursor preserves erase/append semantics of natives
    // whose foreach body mutates the world between yields.
    Object* next_actor_of_class(const Class* base, size_t* next) const;
    Object* world_info() const { return world_info_; }
    // The cooked object graph (the checkpoint restore picks the archetype
    // component by path); the runtime otherwise only holds the reference.
    Linker& linker() { return lk_; }
    bool begun_play() const { return begun_play_; }
    const Vm& vm() const { return vm_; }
    // For hosts that keep their own object pointers (the Vita NPC rows): see
    // Vm::add_unload_listener. The listener stays until the Vm goes.
    uint32_t add_unload_listener(Vm::UnloadListener listener) {
        return vm_.add_unload_listener(std::move(listener));
    }
    CheckpointRuntime* checkpoint_runtime = nullptr; // owned by the scenario
    const CheckpointSnapshot* checkpoint_boot = nullptr; // startup only
    bool checkpoint_available = false;
    void restore_checkpoint_clock(int frame, double seconds);
    // A map that opens starts at zero: the PC clears the three clocks in UWorld::BeginPlay (0x00b885d0).
    void restart_clock() { restore_checkpoint_clock(frame_, 0.); }
    double time() const { return time_; }
    // WorldInfo.AudioTimeSeconds: goes at the rate of the clock on the wall, whatever the dilation.
    float audio_time() const { return audio_time_; }
    void add_audio_time(float dt);
    int frame() const { return frame_; }
    const StateFrame* script_state(const Object* o) const { return vm_.current_state_frame(o); }
    Class* actor_class() const { return actor_class_; }
    Class* pawn_class() const { return pawn_class_; }
    // The game engine singleton script asks for (GameInfo.GetGameEngine,
    // AliceGameInfo.getAliceGameEngine). Built lazily from AliceGameEngine's
    // CDO; it is not an actor and receives no BeginPlay.
    Object* game_engine();

    // Script errors raised while running events are logged and counted
    // instead of stopping the world.
    const std::map<std::string, int>& event_errors() const { return event_errors_; }
    // Every distinct script error so far, and every native that a script asked for and that is not here.
    std::vector<std::string> script_errors() const;
    // Those that no earlier call has given: one line of a log for each.
    std::vector<std::string> take_script_errors();

    // One log line per distinct text, for the parts of a subsystem this
    // runtime does not simulate (the same wording as the natives' log_once).
    void note_once(const std::string& text);
    const auto& notes() const { return notes_; }

    // Native behaviour of the PC game that is missing here (me_native_gaps.cpp), once per function.
    // The sink gets every later line, and first the ones that are already known.
    void note_native_gap(const std::string& function, const std::string& what, const std::string& seen);
    void report_native_gaps(std::function<void(const std::string&)> sink);
    const std::map<std::string, std::string>& native_gaps() const { return native_gaps_; }

    // Property access by name on actors (cached per name).
    Property* prop(const char* name);
    // Same, on the object's own class (subclass properties such as
    // Pawn.GroundSpeed are not on Engine.Actor).
    Property* prop_of(Object* o, const char* name);
    bool get_bool(Object* o, const char* name);
    void set_bool(Object* o, const char* name, bool v);
    uint8_t get_byte(Object* o, const char* name);
    void set_byte(Object* o, const char* name, uint8_t v);
    float get_float(Object* o, const char* name);
    void set_float(Object* o, const char* name, float v);
    Object* get_object(Object* o, const char* name);
    void set_object(Object* o, const char* name, Object* v);
    Name get_name(Object* o, const char* name);
    void set_name(Object* o, const char* name, Name v);
    Vec3 get_vec(Object* o, const char* name);
    void set_vec(Object* o, const char* name, const Vec3& v);
    Rot3 get_rot(Object* o, const char* name);
    void set_rot(Object* o, const char* name, const Rot3& v);

    // Calls an event by name on an object with up to one argument already
    // written by `fill` into the parameter buffer; missing events are not an
    // error, script errors are logged.
    // False when the state of the actor turned this event off. `bit` is its place in the probe mask.
    bool lifecycle_probe(Object* actor, unsigned bit) const;
    bool event(Object* o, const char* name, void (*fill)(Function*, uint8_t*, const void*) = nullptr,
               const void* arg = nullptr);
    // General form for host-driven engine events: `fill` writes every parameter
    // (including optional ones, since a host call bypasses the compiled default
    // prologue), `read` sees the return and out values before they are
    // released. Missing events are not an error.
    bool event_parms(Object* o, const char* name,
                     const std::function<void(Function*, uint8_t*)>& fill,
                     const std::function<void(Function*, const uint8_t*)>& read = {},
                     bool native_buffer = false);

    // One tick of the timers of an actor.
    void update_timers(Object* actor, float dt);

private:
    uint32_t generation_;
    friend void me_place_flash(World&, Object*);
    struct DummyMuzzle {
        Object* asset;
        Name socket;
        Vec3 origin, at;
        Rot3 import, turn;
    };
    std::unordered_map<Object*, DummyMuzzle> dummy_muzzles_;
    friend AnimTreeRuntime* animtree_runtime(World&, Object*);
    friend AnimTreeRuntime* animtree_runtime_for_object(World&, Object*);
    friend void animtree_reset_component(World&, Object*);
    friend void animtree_release_world(World&);
    friend void animtree_world_tick(World&, float, Object*);
    friend void animtree_remove_level(World&, const ObjectSet&);
    friend size_t animtree_runtime_count(const World&);
    friend bool animtree_visual_socket(World&, const Object*, Name, Vec3*, Rot3*);
    std::map<Object*, std::unique_ptr<AnimTreeRuntime>> animtree_runtimes_;
    std::unordered_map<Object*, SkeletalAttachment> skeletal_attachments_;

    void detach_actor_components(Object* actor);
    std::vector<Object*> cooked_actors(Object* level, const std::vector<Object*>& fallback);
    void pre_begin(Object* actor);
    void sphinx_begin(Object* actor);
    std::unordered_map<Object*, Object*> spawned_controllers_;
    std::vector<Object*> controllers_;
    const Class* controller_class_ = nullptr;
    uint64_t controllers_revision_ = UINT64_MAX;  // of the actor list they were read from
    void note_controller(Object* actor, bool joins);
    const ConfigDb* game_config_ = nullptr;
    ChapterTravel chapter_travel_;
    int chapter_arrival_ = -1;
    std::unordered_map<Object*, MeleeActivation> melee_activations_;
    std::unordered_map<Object*, TurretFireState> turret_fire_states_;
    std::unordered_map<Object*, float> weapon_hit_rumble_damage_;
    Class* kynapse_world_class_ = nullptr;
    std::unique_ptr<sphinx::WorldService> sphinx_;
    void native_begin(Object* actor);
    void set_world_time(float dt);
    uint8_t* field(Object* o, const char* name, PropKind kind);

    friend void register_kismet_natives(Vm&, World&, bool);
    std::unique_ptr<Kismet> kismet_;
    std::unique_ptr<ParticleLife> particle_life_;
    std::unique_ptr<DecalMarks> decal_marks_;
    std::unique_ptr<TemplateCopies> template_copies_;
    mutable AimPoses aim_poses_;
    mutable bool aim_poses_known_ = false;
    Object* new_tree_part(Object* model, Object* owner);
    Object* aim_source(Object* model, const AimPoses* poses) const;
    void forget_unloaded_objects(const ObjectSet& removed);
    void prune_level_objects(const ObjectSet& removed);
    size_t released_ = 0;  // objects of the release_level that the collection has yet to follow
    void forget_streamed_levels(const ObjectSet& removed);
    // Undoes what ties a survivor to an actor or a component that leaves.
    // True when there was something.
    bool let_go(Object* survivor, const ObjectSet& removed);
    uint32_t unload_listener_ = 0;
    UiBridge ui_;
    Linker& lk_;
    Vm& vm_;
    Class* actor_class_ = nullptr;
    Class* pawn_class_ = nullptr;
    Class* camera_class_ = nullptr;
    Object* world_info_ = nullptr;
    Object* game_engine_ = nullptr;
    LocalPlayer* local_player_ = nullptr;
    LocalPlayer* pending_unload_player_ = nullptr;
    uint32_t live_rearm_mask_ = 0;
    struct LevelRoute { Object* level; std::vector<Object*> actors; };
    std::vector<LevelRoute> level_routes_;
    std::vector<Object*> ended_;  // made by script, destroyed, waiting for collect_dead_actors
    void leave_routes(Object* actor);
    size_t actor_slot(const Object* actor) const;  // actors_.size() when it is not listed
    std::unordered_set<const Object*> invisible_streamed_levels_;
    std::unordered_map<Object*, std::vector<int32_t>> cooked_actor_refs_;
    friend ActorShape actor_shape(World&, Object*);
    std::unordered_map<Object*, VolumeModelBounds> volume_model_bounds_;
    friend void tick_actor_collision(World&, Object*);
    friend class TouchBroadphase;
    bool iterating_me_actors_ = false;
    std::unique_ptr<TouchBroadphase, DeleteTouchBroadphase> touch_broadphase_;
    uint64_t actor_list_revision_ = 0;
    std::vector<MeshSwap> mesh_swaps_;
    uint64_t mesh_swap_revision_ = 0;  // 0 until the first swap
    uint64_t fight_binding_revision_ = uint64_t(-1);
    Class* clock_bomb_class_ = nullptr;
    Class* npc_projectile_class_ = nullptr;
    Class* alice_projectile_class_ = nullptr;
    Class* melee_weapon_class_ = nullptr;
    Class* pepper_projectile_class_ = nullptr;
    Class* kynapse_pawn_class_ = nullptr;
    Class* td_ai_controller_class_ = nullptr;
    Class* helicopter_class_ = nullptr;
    Class* pilot_class_ = nullptr;
    Class* heli_sniper_class_ = nullptr;
    Class* dynamic_anchor_class_ = nullptr;
    Class* crowd_agent_class_ = nullptr;
    Class* decal_manager_class_ = nullptr;
    Class* td_ai_manager_class_ = nullptr;
    Class* td_hud_class_ = nullptr;
    Class* td_weapon_class_ = nullptr;
    Class* td_voice_manager_class_ = nullptr;
    Class* flare_class_ = nullptr;
    Class* dummy_pawn_class_ = nullptr;
    std::vector<Object*> actors_;
    mutable std::unordered_map<const Class*, std::vector<size_t>> actor_class_slots_;
    mutable std::vector<Class*> actor_classes_;  // parallel to actors_, kept in step
    // Property lookups by literal name: the map is keyed by the caller's
    // pointer and re-checks the text, like NameTable's literal memo, so every
    // per-actor lookup costs a hash and a strcmp instead of a lower-case
    // conversion and a scan of the class's properties.
    struct PropMemo {
        std::string text;
        Property* prop = nullptr;
    };
    std::unordered_map<const char*, PropMemo> props_;
    // Intern a hot spelling once across classes. A caller can also pass a
    // mutable buffer, so check the spelling even on a pointer hit.
    struct PropOfEntry {
        const char* name = nullptr;
        std::string text;
        Name interned;
        struct Binding { const Class* cls = nullptr; Property* prop = nullptr; };
        Binding classes[4]{};
        unsigned next = 0;
    };
    struct PropSet {
        PropOfEntry ways[2];
        unsigned victim = 0;
    };
    std::vector<PropSet> prop_of_cache_ = std::vector<PropSet>(512);
    // In front of both: a literal on a class it was looked up on before.
    // Holds what a typed access needs, so that a hit does not read the Property.
    struct FieldSlot {
        const char* name = nullptr;
        const Class* cls = nullptr;
        Property* prop = nullptr;
        // Offset, bit number of a Bool, kind. Kind None: ask the Property.
        uint32_t offset : 20, bit : 5, kind : 6, watched : 1;
        FieldSlot() : offset(0), bit(0), kind(0), watched(0) {}
    };
    FieldSlot& field_slot(const Class* cls, const char* name) {
        return fields_[address_slot(name, cls, kFieldBits)];
    }
    const FieldSlot* known_field(const Object* o, const char* name, PropKind kind);
    template<class T> T read_field(Object* o, const char* name, PropKind kind);
    template<class T> T read_slow(Object* o, const char* name, PropKind kind);
    template<class T> void write_field(Object* o, const char* name, PropKind kind, const T& value);
    bool slow_bool(Object* o, const char* name);
    void check_slot(const Object* o, const char* name, const Property* found);
    void fill_slot(FieldSlot& slot, const Object* o, const char* name, Property* p);
    static constexpr unsigned kFieldBits = 11;
    std::vector<FieldSlot> fields_ = std::vector<FieldSlot>(size_t(1) << kFieldBits);
    Property* lookup_prop_of(const Class* cls, const char* name);
    uint64_t prop_generation_ = 0, prop_revision_ = 0;
    bool property_cache_stale() const {
        return prop_generation_ != linker_generation() || prop_revision_ != lk_.binding_revision();
    }
    void refresh_property_cache() {
        if (property_cache_stale()) clear_property_cache();
    }
    void clear_property_cache();
    bool dispatch_event(Object* o, Function* fn, const char* name,
                        void (*fill)(Function*, uint8_t*, const void*), const void* arg);
    std::vector<Object*> tick_list_;  // full snapshot for the current iteration
    std::vector<uint64_t> tick_awake_;  // a bit for each slot of it to visit: neither static nor asleep
    std::vector<std::pair<Object*, bool>> tick_moves_;  // what joined or left since, for the next tick
    std::vector<size_t> tick_late_;  // the slots of the actors that tick after the walk
    size_t tick_holes_ = 0;
    size_t watched_stores_ = 0;
    void rouse(Object* actor);
    void sleep_tick(size_t slot);
    void note_tick_list(Object* actor, bool joins);
    void refresh_tick_list();
    size_t next_awake(size_t slot) const;
    uint64_t tick_revision_ = 0;
    bool tick_dirty_ = true, filter_static_ = false;
    uint32_t skip_zero_stores_ = 0;
    struct TickClassBinding { const Class* cls = nullptr; uint32_t roles = 0; };
    std::array<TickClassBinding, 128> tick_class_bindings_{};
    uint32_t tick_class_roles(const Class* cls);
    // The Engine.Actor properties the tick loop and lifetime checks read.
    Property* delete_me_ = nullptr;
    Property* tick_disabled_ = nullptr;
    Property* stasis_prop_ = nullptr;
    Property* life_span_ = nullptr;
    Property* timers_prop_ = nullptr;
    Property* static_prop_ = nullptr;
    // What says that an actor cannot be touched: bCollideActors, bWorldGeometry and CollisionComponent.
    std::array<const Property*, 3> collision_props_{};
    Property* no_delete_prop_ = nullptr;
    SlomoSubmission last_slomo_submission_;
    uint64_t slomo_submissions_ = 0;
    std::map<std::string, int> event_errors_;
    std::set<std::string> told_errors_;
    std::set<std::string, std::less<>> notes_;
    std::map<std::string, std::string> native_gaps_;
    std::function<void(const std::string&)> native_gap_sink_;
    std::unordered_set<const Class*> gap_classes_;  // classes whose first tick has been examined
    double time_ = 0.0;
    float audio_time_ = 0.f;
    int frame_ = 0;
    bool begun_play_ = false;
    int spawn_count_ = 0;  // generated names for spawned actors (ClassName_N)
    // TimerData layout, read from the packages.
    Struct* timer_struct_ = nullptr;
    Property *t_loop_ = nullptr, *t_paused_ = nullptr, *t_func_ = nullptr, *t_rate_ = nullptr,
             *t_count_ = nullptr, *t_dilation_ = nullptr, *t_obj_ = nullptr;
};

}  // namespace amr
