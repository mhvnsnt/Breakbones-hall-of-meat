// Kismet: the level's Sequence objects, their events, links and the per-tick
// update. Behaviour follows UE3's USequence/USequenceOp/USequenceEvent as the
// game's cooked classes and recompiled natives expose it
// (docs/KISMET.md records the evidence and the order).
#pragma once

#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ai_arrival.h"
#include "vm.h"
#include "checkpoint_reflection.h"

namespace amr {

// The queue of the running actions is built again at each tick, as before. kismet_queue_slow.flag on the console,
// ME_KISMET_QUEUE_SLOW on the host.
extern bool kismet_queue_slow;
// physx_gate_shots.flag on the console, ME_PHYSX_GATE_SHOTS on the host: a gate for the PhysX hardware also lets its
// input through when everything behind it is gunfire of invisible shooters. Off, every such gate stays shut.
extern bool physx_gate_shots;

class World;
class Matinee;

// Linker slots, in object table order. Names and property blocks stay live.
class MusicBankIndex {
public:
    void prepare(const std::vector<Object*>& objects, uint64_t revision, const FreedSlots& freed,
                 size_t budget = SIZE_MAX);
    Object* find(const std::vector<Object*>& objects, uint64_t revision, const FreedSlots& freed, Name wanted);
    uint64_t inspected() const { return inspected_; }  // objects read, over all calls
private:
    uint64_t revision_ = UINT64_MAX;
    uint64_t freed_ = 0;  // the next freed slot to see
    uint64_t inspected_ = 0;
    size_t slots_ = 0;
    size_t word_ = 0;
    std::vector<uint32_t> banks_;  // in slot order
    std::vector<uint32_t> holes_;  // one bit per empty or invalidated slot
};

// One full-screen Bink player per world. An accepted start is polled until
// playback ends or the action explicitly stops it. The owner must outlive
// Kismet and can raise the skip request on the game thread.
class BinkMovieBackend {
public:
    virtual ~BinkMovieBackend() = default;
    virtual bool start(const std::string& movie_name) = 0;
    // The same for a film that the player may stop with a button.
    virtual bool start_skippable(const std::string& movie_name) { return start(movie_name); }
    virtual bool playing() = 0;
    virtual void stop() = 0;
};

// SeqAct_TdSetTdTimeDilation, 01258d20. Only the speed blur reads WorldInfo.TdTimeDilation (012d4424). The clock of the game
// is TimeDilation.
void td_set_blur_time(World& world, Object* info, Object* op);

// The output of SeqCond_TdCaseLanguage for the extension of the language of the game: int, fra...
int td_language_output(const std::string& language);

class Kismet {
public:
    Kismet(Linker& lk, Vm& vm, World& world);
    ~Kismet();
    // The spawners of pedestrians that have started, in that order. Their SpawnedList holds the people.
    const std::vector<Object*>& crowds() const { return crowds_; }

    // Registers the Kismet natives (Engine.Sequence*, Engine.SeqAct_*,
    // Engine.SeqEvent_*, Engine.SeqVar_*) with this instance. Call again after
    // another registration pass if a native was replaced.
    void register_natives();

    // Finds the Engine.Sequence objects of the level packages and registers
    // every event of their nested sequences (USequence::Initialize). When
    // level_packages is empty the packages of the adopted actors are used.
    bool initialize(const std::vector<std::string>& level_packages, std::string* err);
    // Test entry: adopts a hand-built root sequence (its SequenceObjects are
    // already set) and registers its events.
    bool adopt_sequence(Object* seq, std::string* err);
    bool initialized() const { return initialized_; }
    bool owns_world(const World& world) const { return &world_ == &world; }

    // Fires the "Level Loaded" event of every root sequence with the
    // "Loaded and Visible" (and "Beginning of Level") outputs.
    void level_start();
    void start_level(Object* level, bool beginning);
    // WorldInfo.NotifyMatchStarted: the "Level Startup" and "Level Beginning" events of the levels that are in now, or of
    // the packages `only` of them.
    void match_started(bool startup, bool beginning, const std::vector<std::string>* only = nullptr);
    size_t match_sequences() const { return match_sequences_; }  // how many graphs the last call asked
    // Finish pending publications outside the current sequence walk.
    void flush_level_streaming();
    // One frame: output-link impulses, then the active latent ops.
    void tick(float dt);
    // Adds the Engine.Sequence objects of a level package loaded after
    // Initialize (streaming) and fires their "Loaded and Visible" events.
    // Returns the number of sequences added. A no-op before Initialize: its
    // package scan will find them.
    size_t add_level_package(const std::string& package, const std::vector<Object*>& objects);

    CheckpointBytes checkpoint_capture() const;
    static void checkpoint_validate(Linker& linker, const CheckpointBytes& data);
    void checkpoint_restore(const CheckpointBytes& data, const CheckpointResolve& resolve);
    void checkpoint_post_load();
    void set_checkpoint_boot(bool on) { checkpoint_boot_ = on; }

    // Current localized Kismet cue. Text is owned here so unloading a
    // streamed subtitle action cannot leave the presentation layer dangling.
    struct Subtitle {
        std::string text;
        float start = 0.f, duration = 0.f, priority = 0.f;
        bool manual_wrap = false;
        Object* source = nullptr;
        bool translation = false;  // shown with the subtitles off as well
    };
    const Subtitle* subtitle() const;
    bool subtitles_forced_off() const;
    void clear_subtitles() { subtitles_.clear(); subtitle_time_ = 0; }
    float subtitle_remaining(const Subtitle& cue) const { return cue.start + cue.duration - subtitle_time_; }

    void set_bink_backend(BinkMovieBackend* backend);
    void set_action_observer(std::function<void(Object*, int)> fn) { action_observer_ = std::move(fn); }
    // For the observer: the handler of the action that starts now is not called. The menus use it on the way to a checkpoint.
    void leave_handler_out() { handler_out_ = true; }
    void request_bink_skip() { bink_skip_requested_ = true; }

    void set_tutorial_standin(bool enabled) { tutorial_standin_ = enabled; }
    // GFx key-up on the W1 weapon announcement or VorpalBlade chalkboard
    // stand-in (SPEC-Chapter1-GFx), with GFx Key.getCode values. Returns
    // whether the key reached a listener.
    bool gfx_key_up(int code);
    // The open stand-in's movie, page and whether its listener is installed.
    Object* gfx_modal_movie() const { return modal_.movie; }
    int gfx_modal_page() const { return modal_.page; }
    bool gfx_modal_listening() const;
    void set_trace(bool on) { trace_on_ = on; }
    bool trace_enabled() const { return trace_on_; }
    void print_summary() const;

    // Test and host entry points.
    bool activate_event(Object* event, Object* originator, Object* instigator,
                        const std::vector<int>* output_indices = nullptr, bool test = false);
    bool check_activate(Object* event, Object* originator, Object* instigator,
                        const std::vector<int>* output_indices, bool test);
    // SeqEvent_Touch.CheckTouchActivate / CheckUnTouchActivate: validates
    // bPlayerOnly, ClassProximityTypes, the dead-pawn flag and the trigger
    // counters, then fires "Touched" (0) or "UnTouched" (1).
    bool touch_check(Object* event, Object* originator, Object* instigator, bool begin,
                     bool test = false);
    // SeqEvent_Used: bPlayerOnly, the proximity class arrays, InteractDistance
    // and the bAimToInteract facing test, then the "Used" output (0).
    bool used_check(Object* event, Object* originator, Object* instigator, bool test = false);
    // A contact of a rigid body, 0x00ea4670: the events of the actor that ask for a slower one than `speed`.
    void notify_rigid_collision(Object* actor, Object* other, float speed, Vec3 at);
    // The engine's touch notification: every registered SeqEvent_Touch whose
    // Originator is `originator` is checked against `instigator`.
    void notify_touch(Object* originator, Object* instigator, bool begin);
    // The pawn can enter one of these before the mover itself ever moves.
    const std::vector<Object*>& touch_movers() const { return touch_movers_; }
    // APawn::Died / AController death notification: fires every registered
    // SeqEvent_Death whose Originator is the pawn or its controller.
    // Returns the number of events fired.
    int notify_death(Object* pawn, Object* instigator);
    // AActor::Destroyed: fires every registered SeqEvent_Destroyed whose
    // Originator is the actor. Returns the number of events fired.
    int notify_destroyed(Object* actor);
    bool activate_input(Object* op, int input_index);
    // An operation of the interface in the sequence of a level (UIAction). The one who holds the scenes runs it and gives
    // the outputs that it raised, one bit for each.
    std::function<uint32_t(Object* op)> interface_action;
    void force_input(Object* op, int input_index);  // ForceActivateInput of the scripts
    bool ui_command(Object* movie, const std::string& command, const std::string& argument);
    // Restore a serialized DelayedActivatedOps entry without replaying its
    // activator or applying the authored input delay a second time. The level
    // may still be in the streaming load queue.
    void restore_delayed_activation(const std::string& op_path, int input, float remaining);
    // The player context button's engine step: the pawn's CurrentContextActor
    // end-of-action fires its SeqEvent_ContextActionActivated events. Used by
    // the route when the cooked ContextActor.StartContextAction returns early;
    // returns the number of events fired. ME uses TriggerInteracted instead.
    int player_use(Object* pawn, Object* instigator);
    void signal_scripted_move(Object* op, int output);
    bool activate_output_link(Object* op, int output_index);
    bool activate_named_output_link(Object* op, const std::string& link_desc);
    // Send a named Kismet remote from an authored non-Kismet action.
    bool send_remote(Name name, Object* instigator, Object* originator = nullptr);
    bool find_event(const std::string& event_name, Object** out);
    // Every remote event of this name in the loaded levels.
    std::vector<Object*> remote_events(const std::string& event_name) const {
        const auto it = remote_events_.find(event_name);
        return it == remote_events_.end() ? std::vector<Object*>() : it->second;
    }
    // Variables linked to a VariableLink (bWriteable or not), by link desc.
    std::vector<Object*> variables_matching(Object* op, Class* want, const std::string& desc);
    std::vector<Object*> linked_object_values(Object* op, const std::string& desc);
    std::vector<Object*> linked_ops(Object* op, Class* want, bool recurse);
    bool only_shots_behind(Object* gate);
    void populate_variables(Object* op);
    void delay_switch_activated(Object* op);
    void radial_damage(Object* op);
    bool delay_switch_update(Object* op, float dt, bool* produced_output);
    void publish_variables(Object* op);
    void return_variables(Object* op);
    void abort_for(Object* actor);
    // Before a level stops being visible: its actions end what they made. Runs script.
    void clean_up_level(Object* level);
    void level_shown(Object* level);
    void remove_level(const ObjectSet& removed);
    // A respawn took every man away, the ones that a factory had not made yet too.
    void end_arrivals();
    // Completes the men who are not, now.
    void finish_arrivals();
    // A checkpoint that stores actors must not see such a man.
    void checkpoint_comes();
    const std::vector<Arrival>& arrivals() const { return arrivals_.men(); }
    // What a running action, Matinee or subtitle uses, beyond its properties.
    void visit_objects(const std::function<void(Object*)>& visit) const;
    // A level that is loaded again after a death starts with fresh triggers.
    void forget_spent_touches(const std::vector<std::string>& packages);
    void update_players_list(Object* var);
    Object* root_sequence() const { return roots_.empty() ? nullptr : roots_.front(); }
    Object* game_sequence(const Object* world_info) const;
    std::vector<Object*> find_seq_objects_by_class(Object* seq, Class* cls, bool recursive) const;
    // Continue. The original opens a new map at the checkpoint and resets
    // nothing. While `out` is set, script finds no streamed level that has not
    // ticked since it arrived, so ResetLevel leaves it as authored.
    void leave_new_levels_out(bool out);
    // Ends the timers and level exchanges of the persistent level and takes
    // back the impulses that wait in it. Sequence.Reset does not.
    void end_persistent_work();
    Matinee* matinee() const { return matinee_.get(); }
    // One trace line (Matinee and the Kismet hooks share the --kismet-trace
    // buffer; the frame prefix is added by trace()).
    void trace_line(const std::string& text) { trace(text); }

    const std::vector<Object*>& sequences() const { return sequences_; }
    const std::vector<Object*>& events() const { return events_; }
    const std::vector<Object*>& ending_events() const { return ending_events_; }
    void prepare_music_banks(size_t budget = SIZE_MAX);
    // Ops of a tick that took this long by themselves, without the ops they started. Negative: not timed.
    struct SlowOp {
        std::string path;
        int input = -1;  // -1 is an update
        uint32_t own_us = 0;
    };
    int64_t slow_op_us = -1;
    std::vector<SlowOp> take_slow_ops() { return std::exchange(slow_ops_, {}); }
    const std::vector<Object*>& sequence_objects(Object* seq) const;
    size_t latent_count() const;
    int activations() const { return activations_; }
    int event_activations() const { return event_activations_; }
    const std::vector<std::string>& log() const { return log_; }
    // What the graph asked for and this runtime does not do: class, reason, times.
    const std::map<std::string, std::map<std::string, int>>& stops() const { return stops_; }
    int frame() const { return frame_; }
    // Touch firings (SeqEvent_Touch outputs) and the trace lines that mention
    // the touch path, for the route report host and Vita both print.
    int touch_activations() const { return touch_activations_; }
    std::vector<std::string> touch_trace() const;
    // The first kTraceLineLimit lines are kept. The W1 fight tape logs over
    // 4,000 before FinishSequence_14 at f3902 with per-frame logging on.
    static constexpr size_t kTraceLineLimit = 16000;
    const auto& trace_lines() const { return trace_lines_; }
    // Events and ops that fired, by class path, for the route report.
    const std::map<std::string, int>& event_class_counts() const { return event_class_counts_; }
    const std::map<std::string, int>& op_class_counts() const { return op_class_counts_; }
    // Actors a SeqAct_ActorFactory created, with their controller (null when
    // none), in spawn order; and one state line per pair (location, physics,
    // Health, hidden flags, the controller and both script states).
    struct Spawned {
        Object* pawn = nullptr;
        Object* controller = nullptr;
    };
    const std::vector<Spawned>& spawned() const { return spawned_; }
    std::vector<std::string> spawned_report(int frame);

    // The scan of the output links in the order of the objects, one link a tick.
    void use_scan_order(bool on) { scan_order_ = on; }
private:
    struct SavedActivation {
        std::string path;
        int input;
        float remaining;
    };
    std::vector<SavedActivation> saved_activations_;
    struct DelayedInput {
        Object* source;
        Object* target;
        int index;
        float remaining;
    };
    std::vector<DelayedInput> delayed_inputs_;
    struct StructRefs {
        Struct* s = nullptr;
        Property* n = nullptr;
    };
    struct OpNames {
        Struct* out_link = nullptr;
        Property *ol_links = nullptr, *ol_desc = nullptr, *ol_impulse = nullptr, *ol_disabled = nullptr,
                 *ol_delay = nullptr, *ol_linked_op = nullptr, *ol_disabled_pig = nullptr;
        Property* out_links_list = nullptr;  // the "Links" array inside an output link
        Struct* out_input = nullptr;
        Property *oi_op = nullptr, *oi_input = nullptr;
        Struct* in_link = nullptr;
        Property *il_desc = nullptr, *il_impulse = nullptr, *il_queued = nullptr,
                 *il_disabled = nullptr, *il_op = nullptr, *il_delay = nullptr;
        Struct* var_link = nullptr;
        Property *vl_type = nullptr, *vl_vars = nullptr, *vl_desc = nullptr, *vl_var = nullptr,
                 *vl_prop = nullptr, *vl_write = nullptr;
        Struct* ev_link = nullptr;  // an op's EventLinks array element
        Property *el_events = nullptr;  // its LinkedEvents array
        Struct* queued = nullptr;
        Property *q_event = nullptr, *q_originator = nullptr, *q_instigator = nullptr,
                 *q_indices = nullptr, *q_push = nullptr;
        Struct* activate = nullptr;
        Property *a_activator = nullptr, *a_op = nullptr, *a_input = nullptr, *a_delay = nullptr;
    };
    struct ActiveOp {
        Object* op = nullptr;
        int input = -1;
        float delay = 0.f;
        bool started = false;
        int activated_frame = 0;
        bool move_signalled = false;
        bool grenade_targeted = false;
        bool sound_again = false;  // played again by this step, which takes no time from the new sound
        // The writes of outputs that were done when the queue last took those of this action: none is left before the next write.
        uint64_t taken_native = 0, taken_script = 0;
    };

    void tick_sequences(float dt);
    // Mirror's Edge: the order of the PC (0x00e12300, 0x00e11ae0). An action
    // is started, updated and followed through its links in one step, and the
    // branch of a link runs whole before the next link.
    struct Queued {
        Object* op;
        uint64_t inputs;  // the inputs with an impulse; none for an event
    };
    struct Expired {
        Object* seq;
        Object* op;
        int input;
    };
    struct QueuedEvent {
        Object* event;
        Object* originator;
        Object* instigator;
        std::vector<int> outputs;
    };
    void rebuild_schedule();
    void expire_delays(float dt);
    void tick_chains(float dt);
    void run_chain(Object* seq, std::vector<Queued>& chain, float dt);
    void run_queued(Object* seq, const Queued& next, float dt, std::vector<ActiveOp>*& list);
    static bool all_wait(const std::vector<ActiveOp>& list, const std::vector<Queued>& chain);
    ActiveOp* running(Object* seq, Object* op, std::vector<ActiveOp>*& list);
    std::vector<Object*> kept_;  // the storage of run_chain, empty outside it
    void give_impulses(Object* op, uint64_t inputs);
    bool queue_op(Object* seq, Object* op, int input, bool top);
    void queue_impulses();
    bool sequence_runs(Object* seq) const;
    ActiveOp* running(Object* seq, Object* op);
    bool step_active(ActiveOp& a, float dt, bool* produced);
    void take_outputs(Object* op, int32_t offset, int32_t stride,
                      const std::function<void(Object*, int)>& direct);
    bool scan_order_ = std::getenv("ME_OLD_KISMET") != nullptr;  // to compare
    Object* executing_ = nullptr;
    std::unordered_map<Object*, std::vector<Queued>> chains_;  // the last one runs first
    std::vector<Expired> expired_;
    std::vector<QueuedEvent> queued_events_;  // fired again before their first activation ran
    void bind();
    void discover(const std::vector<std::string>& packages);
    struct CheckpointDescriptor {
        std::vector<std::pair<const char*, const Property*>> fields;
        Property* inputs = nullptr;
        Property* outputs = nullptr;
    };
    const CheckpointDescriptor& checkpoint_descriptor(Object* op) const;
    void checkpoint_baseline(Object* sequence);
    void checkpoint_encode_op(Object* op, CheckpointWriter& into, bool key = false) const;
    bool checkpoint_matches_baseline(Object* op, const CheckpointBytes& key) const;
    mutable std::unordered_map<const Class*, CheckpointDescriptor> checkpoint_descriptors_;
    struct CheckpointBaseline {
        CheckpointBytes key;
        uint64_t visited = 0;
    };
    mutable std::unordered_map<Object*, CheckpointBaseline> checkpoint_baselines_;
    mutable uint64_t checkpoint_epoch_ = 0;
    void collect_objects(Object* seq);
    void init_sequence(Object* seq);
    void register_event(Object* ev);
    // What holds the outermost sequence of a graph: a level, or a prefab.
    Object* graph_owner(const Object* seq) const;
    Object* sequence_of(Object* obj) const;
    void fire_match_started(Object* seq, Class* startup, Class* beginning);
    void fire_level_loaded(Object* seq, Object* wi, Object* game, bool beginning);
    void fire_chapter_loaded(Object* seq, Object* wi, Object* game);

    bool latent(Object* op) const;
    bool script_override(Object* op, const char* func) const;
    bool call_event(Object* op, const char* func);
    bool call_update(Object* op, float dt, bool* returned_true);

    bool fire_output(Object* op, int index);
    bool chained() const;  // the order of the PC, Mirror's Edge
    uint8_t* input_link(Object* op, int index) const;
    void append_event(Object* seq, Object* dup);
    struct SequenceObjects;
    const SequenceObjects* sequence_entries(Object* seq) const;
    void process_impulses(SequenceObjects& entries);
    bool activate_sequence(Object* seq, Object* entry);
    void run_native_activated(Object* op, int input_index);
    void dispatch_action_handlers(Object* op);
    void toggle_links(Object* op);
    friend class Matinee;
    std::vector<Object*> target_objs(Object* op);
    void set_client_camera_fade(Object* controller, Object* op, bool enabled);
    void run_native_update(Object* op, int input, float dt, bool* finished, bool* produced_output,
                           bool grenade_targeted = false);
    void deactivate(Object* op);
    void crowd_start(Object* op);
    bool crowd_update(Object* op, int input, float dt);
    void kill_agents(Object* op);
    void activate_dummy(Object* op);
    void release_dummy(Object* op);
    void own_streamed_actor(Object* op, Object* actor);
    std::vector<Object*> dummy_actions_; // first activation order
    void trigger_subtitle(Object* op);
    std::vector<Subtitle> subtitles_;
    float subtitle_time_ = 0.f;
    std::vector<Object*> crowds_; // first activation order
    std::vector<Object*> left_levels_;  // cleaned up, not unloaded yet
    ArrivalQueue arrivals_;
    bool has_man_to_recycle(Object* op);
    bool arrival_tick(Object* op, Object* factory);
    void drop_arrival(const Object* op);
    void release_man(const Arrival& man);
    void actor_factory_activated(Object* op, int input_index);
    bool actor_factory_update(Object* op, float dt, bool* produced_output);
    bool actor_factory_publish(Object* op, Object* factory, Object* spawned, int32_t index, bool recycled,
                               bool* produced_output);
    void td_defer_setup(Object* op, Object* pawn, Object* tmpl);
    bool td_defer_step(Object* op, Object* factory);
    void td_defer_forget(Object* op);
    bool td_setup_phase(Object* op, Object* actor, Object* tmpl, bool give_inventory);
    void td_set_ammo_drop(Object* op, Object* pawn);
    void actor_factory_ended(Object* op);
    bool find_cutscene_actors(Object* op);  // 01259da0
    bool level_left(Object* op);  // its level is cleaned up, not unloaded yet
    Object* td_factory_team(Object* op);
    Object* take_recycle_bot(Object* op, Class*& template_class);
    Object* factory_create_actor(Object* factory, const Vec3& loc, const Rot3& rot, Object* op,
                                 bool& recycled, Arrival* man = nullptr);
    void td_spawn_published(Object* op, Object* pawn, bool recycled);
    void ai_move_to_actor_activated(Object* op, int input_index);
    bool ai_move_to_actor_update(Object* op, float dt, bool* produced_output);
    void td_play_sound_activated(Object* op, int input_index, bool starts);
    const uint8_t* linked_music_track(Object* op, const char* link, Struct*& type);
    Object* music_bank(Object* op);
    const uint8_t* music_track(Object* op, bool custom, Name wanted, Struct*& type);
    void set_music_track_activated(Object* op);
    void crossfade_music_activated(Object* op, int input_index);
    bool crossfade_music_update(Object* op, bool* produced_output);

    void write_link_property(Object* op, Property* prop, const std::vector<Object*>& objs,
                             const std::vector<int>& ints, const std::vector<float>& floats,
                             const std::vector<std::string>& strings);
    std::vector<Object*> link_objects(Object* op, int link_index, int* link_desc_index = nullptr, bool retain_null = false);
    std::vector<Object*> var_objects(Object* op, const char* desc, bool retain_null = false);
    std::vector<int> var_ints(Object* op, const char* desc);
    std::vector<Object*> named_variables(Object* op, const char* desc);
    // The events linked to an op's EventLinks (SeqAct_AttachToEvent).
    std::vector<Object*> event_link_events(Object* op);
    Object* var_object(Object* var);
    void append_objects(Object* var, std::vector<Object*>& out, bool retain_null = false);
    bool var_bool(Object* var, bool* ok);
    bool set_var_bool(Object* var, bool value);
    int32_t var_int(Object* var, bool* ok);
    bool set_var_int(Object* var, int32_t value);
    Object* resolve_named(Object* var);
    // A SeqVar_External resolves through its parent sequence's VariableLinks
    // (LinkVar == the external's name), recursing through nested externals.
    std::vector<Object*> resolve_external(Object* var);

    void trace(const std::string& text);
    void stop(Object* op, const std::string& why);
    void log_once(const std::string& key, const std::string& text);
    bool is_a(Object* o, Class* c) const;

public:
    // Logs a message once per key (natives and tests).
    void note(const std::string& key, const std::string& text) { log_once(key, text); }

private:

    MusicBankIndex music_banks_;
    Linker& lk_;
    Vm& vm_;
    World& world_;
    struct BinkAction {
        std::string movie;
        bool play = false;
        bool stop = false;
        bool skipped = false;
    };
    std::unordered_map<Object*, BinkAction> bink_actions_;
    BinkMovieBackend* bink_backend_ = nullptr;
    Object* bink_owner_ = nullptr;
    bool bink_skip_requested_ = false;
    void update_bink(Object* op, bool* finished);
    void release_bink(Object* op);


    Class* seq_class_ = nullptr;
    Class* seq_op_class_ = nullptr;
    Class* seq_obj_class_ = nullptr;
    Class* seq_event_class_ = nullptr;
    Class* remote_event_class_ = nullptr;
    Class* sequence_activated_class_ = nullptr;
    Class* seq_var_class_ = nullptr;
    Class* seq_var_object_class_ = nullptr;
    Class* seq_var_external_class_ = nullptr;
    Class* seq_var_list_class_ = nullptr;
    Class* seq_action_class_ = nullptr;
    Class* ui_action_class_ = nullptr;
    Class* latent_class_ = nullptr;
    bool deliver_event(Object* event, Object* originator, Object* instigator,
                       const std::vector<int>* output_indices, bool again = false);
    Class* interp_class_ = nullptr;
    bool ticking_ = false;
    bool flush_requested_ = false;
    bool flushing_ = false;
    Class* td_used_class_ = nullptr;
    Class* into_cutscene_class_ = nullptr;
    Class* touch_class_ = nullptr;
    Class* controller_class_ = nullptr;
    Class* death_event_class_ = nullptr;
    Class* destroyed_event_class_ = nullptr;
    // The per-tick latent loop tests these two exact classes without building
    // a path string (an exact class test, not an ancestry test).
    Class* delay_class_ = nullptr;
    Class* checkpoint_class_ = nullptr;
    Class* gfx_open_class_ = nullptr;
    Class* gfx_event_class_ = nullptr;

    OpNames n_;
    std::unique_ptr<Matinee> matinee_;

    std::vector<Object*> sequences_;
    std::vector<Object*> roots_;
    std::vector<Object*> events_;
    std::vector<Object*> ending_events_;  // those of a death or a destroyed actor, in the order of events_
    void check_ending_events() const;
    struct SequenceObjects {
        // Keep vector teardown out of the dispatch loop and the map's tree walk.
        ~SequenceObjects();
        struct Output {
            Object* op;
            int32_t offset;
            int32_t stride;
        };
        std::vector<Object*> objects;
        // Same order as objects, including unnamed variables. Scripts can
        // change VarName without changing the sequence or the class.
        std::vector<Object*> variables;
        std::vector<Output> outputs;
        void append(Object* op, Class* variable_class);
    };
    std::map<Object*, SequenceObjects> objects_of_;
    std::map<Object*, std::vector<ActiveOp>> active_ops_;
    std::vector<ActiveOp>& active_list(Object* seq);
    // Map nodes stay stable on insertion. Rebuild this ordered view after
    // streaming or checkpoint replacement, before dereferencing any pointers.
    struct ScheduledSequence {
        Object* seq;
        SequenceObjects* entries;
        std::vector<ActiveOp>* active;
        std::vector<Queued>* chain;
        uint64_t seen_native = 0;
        uint64_t seen_script = 0;
    };
    std::vector<ScheduledSequence> schedule_;
    bool schedule_dirty_ = true;
    uint64_t output_epoch_ = 1;
    std::map<Object*, bool> initialized_seq_;
    std::map<std::string, std::vector<Object*>> remote_events_;
    std::map<Object*, std::vector<Object*>> touch_events_;
    std::vector<Object*> touch_movers_;
    // A one-shot movie can unload and reload while the pawn is still inside
    // its trigger. Retain the event path only for the life of this world.
    std::unordered_set<std::string> spent_movie_touches_;
    void list_streamed_root(Object* root);
    bool new_root(Object* root) const;
    std::unordered_map<Object*, int> root_arrival_;  // the tick a streamed root was listed at
    bool new_levels_out_ = false;
    std::unordered_map<Object*, std::vector<Object*>> ui_events_;
    std::map<std::string, int> log_once_;
    std::map<std::string, std::map<std::string, int>> stops_;

    bool checkpoint_boot_ = false;
    bool initialized_ = false;
    bool tutorial_standin_ = false;
    // The host stand-in for the open modal. The listener is installed at
    // listen_at (world seconds, infinity until the entrance tween starts).
    struct GfxModal {
        Object* movie = nullptr;
        Object* action = nullptr;
        double listen_at = 0;
        int page = 1, pages = 1;
    } modal_;
    std::vector<std::pair<Object*, double>> gfx_closing_;  // movie, close(1) time
    bool close_gfx_modal();
    void tick_gfx();
    class OpClock;
    std::vector<SlowOp> slow_ops_;
    uint64_t inner_ops_us_ = 0;  // spent in the ops that the running one started
    bool trace_on_ = false;
    bool level_started_ = false;
    size_t match_sequences_ = 0;
    int frame_ = 0;
    int activations_ = 0;
    int event_activations_ = 0;
    int touch_activations_ = 0;
    std::map<std::string, int> event_class_counts_;
    std::map<std::string, int> op_class_counts_;
    std::vector<std::pair<int, std::string>> trace_lines_;
    std::function<void(Object*, int)> action_observer_;
    bool handler_out_ = false;
    std::vector<Spawned> spawned_;
    std::vector<std::string> log_;
};

// The template of a fresh bot from a TdActorFactoryAI action, after the
// Default placeholder is resolved. Null when neither names a class.
Class* td_factory_template(Linker& lk, Object* op, Object* factory);

// The host registration line in amr_world.cpp: creates the Kismet instance of
// this world, registers its natives and installs the world hooks.
void register_kismet_natives(Vm& vm, World& world, bool trace = false);
// The hooks below all take the World that owns the instance instead of a
// process-wide pointer: more than one World can be alive at once (an async
// level reload builds the replacement before the old one goes away, and the
// tests below do the same), so "the Kismet of this process" is not a question
// with a single answer. World::kismet() is the only way in; a world without an
// instance makes every hook a no-op.
// Called by World::begin_play (one call line): initializes and fires the
// level's events on the first call.
void kismet_level_start(World& world);
// Called at the end of World::tick (one call line).
void kismet_tick(World& world, float dt);
void kismet_print_summary(const World& world);
// One-line Matinee counts for the shared scenario log (host and Vita).
std::string kismet_matinee_report(const World& world);

}  // namespace amr
