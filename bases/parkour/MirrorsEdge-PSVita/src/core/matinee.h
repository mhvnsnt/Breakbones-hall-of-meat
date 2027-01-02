// Matinee: the SeqAct_Interp actions and the InterpData tracks they play.
// Behaviour follows UE3's USeqAct_Interp / UInterpData / UInterpGroup /
// UInterpTrack* as the game's cooked classes expose them (docs/MATINEE.md
// records the evidence, the supported tracks and the divergences).
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "vm.h"

namespace amr {

uint8_t me_colour_byte(float light);

class Kismet;
struct CheckpointWriter;
struct CheckpointReader;
class World;

// The general cooker does not retain AnimControl dependencies. SP00 registers
// its placed skeletal actor explicitly while its own package streams are open.
inline constexpr bool kMatineeConsumesAnimControl = false;

// The index of attached actors is built from all the actors after each change,
// as before. base_list_slow.flag on the console, ME_BASE_LIST_SLOW on the host.
extern bool base_list_slow;

// The keys of a track are searched from the first one and its turn is made again at each update, as before.
// matinee_keys_slow.flag on the console, ME_MATINEE_KEYS_SLOW on the host.
extern bool matinee_keys_slow;

// The inputs, the clock and the end of a SeqAct_Interp of Mirror's Edge. `act` does what a change of
// position asks for: Rebase starts the relative moves again from where the actors stand, Jump and Run
// move the tracks to `to`; `position` is still the old one during the call.
struct MatineeClock {
    enum Input : unsigned { Play = 1, Reverse = 2, Stop = 4, Pause = 8, ChangeDir = 16 };
    enum class Act { Rebase, Jump, Run };
    struct Rules {
        bool looping = false, rewind = false, rebase = false, rewind_if_playing = false, force_start = false;
        float start = 0.f, length = 0.f, rate = 1.f;
    };
    float position = 0.f;
    bool playing = false, paused = false, reverse = false;

    // 0x00e52070, before the first update of an action that was not active.
    template <class F> void activated(unsigned pulses, const Rules& r, F&& act) {
        if (playing) return;
        if (pulses & Play) play(r, act);
        else if (pulses & Reverse) back();
        else if (pulses & ChangeDir) turn();
    }
    // 0x00e522e0: the first of the pulses counts. False when there is none.
    template <class F> bool input(unsigned pulses, const Rules& r, F&& act) {
        if (pulses & Play) play(r, act);
        else if (pulses & Reverse) back();
        else if (pulses & Stop) playing = paused = false;
        else if (pulses & Pause) paused = playing ? !paused : paused;  // 0x00e39c90
        else if (pulses & ChangeDir) turn();
        else return false;
        return true;
    }
    // 0x00e51dd0. True when the tracks went round.
    template <class F> bool step(float dt, const Rules& r, F&& act) {
        if (!playing || paused) return false;
        const float moved = r.rate * dt;
        float next = reverse ? position - moved : moved + position;
        const float end = reverse ? 0.f : r.length;
        bool round = false;
        if (reverse ? next < 0.f : next > r.length) {
            if (!r.looping) {
                playing = false;
                next = end;
            } else {
                go(Act::Run, end, r, act);
                if (r.rebase && !reverse) act(Act::Rebase, 0.f);
                go(Act::Jump, reverse ? r.length : 0.f, r, act);
                round = true;
                if (r.length <= 0.f) next = 0.f;  // the PC never comes back from this one
                else if (reverse) do next = r.length + next; while (next < 0.f);
                else do next -= r.length; while (next > r.length);
            }
        }
        go(Act::Run, next, r, act);
        return round;
    }
    // 0x00e44f80: the output that the place of the end gives, 0 Completed, 1 Reversed, or none.
    int output(float length) const {
        if (double(position) < 1e-4) return 1;
        return double(position) > double(length) - 1e-4 ? 0 : -1;
    }
    // 0x00e3c340, the limits of a position.
    template <class F> void go(Act how, float to, const Rules& r, F&& act) {
        to = to >= 0.f ? to : 0.f;
        if (!(r.length >= to)) to = r.length;
        act(how, to);
        position = to;
    }

private:
    template <class F> void play(const Rules& r, F&& act) {  // 0x00e51d70
        if (r.force_start && !playing) go(Act::Jump, r.start, r, act);
        else if (r.rewind && (!playing || r.rewind_if_playing)) {
            if (r.rebase) act(Act::Rebase, 0.f);
            go(Act::Jump, 0.f, r, act);
        }
        playing = true;
        paused = reverse = false;
    }
    void back() { playing = reverse = true, paused = false; }                 // 0x00e52308
    void turn() { reverse = !reverse, playing = true, paused = false; }       // 0x00e39cb0
};

// A key of a sound track plays at the first update that goes past it (0x00e4ed20): a key on the new position waits.
inline bool matinee_sound_due(float key, float last, float now) { return key >= last && key < now; }

struct MatineeSoundLevel {
    float volume, pitch;
};
// The curve of the track, X for the volume and Y for the pitch, multiplies its keys. A track without one leaves them.
// The PC reads the curve again at each update. In the game each of the 105 curves has one key, so the start is enough.
inline MatineeSoundLevel matinee_sound_level(MatineeSoundLevel key, bool curve, Vec3 at) {
    return curve ? MatineeSoundLevel{key.volume * at.x, key.pitch * at.y} : key;
}

// The last key before the time, or -1 (0x00e41922). A key on the time itself waits. `at(i)` reads the time of one key.
template <class At>
int32_t matinee_key_before(int32_t count, float time, const At& at) {
    while (--count >= 0 && !(time > at(count))) {}
    return count;
}

// Where a move track puts its actor.
struct MatineePlace {
    Vec3 loc;
    Rot3 rot;
};
// One key of the rotations of a move track: roll, pitch and yaw in degrees.
struct MatineeTurnKey {
    float time;
    Vec3 euler;
};
// FRotator::MakeFromEuler (0x0116f040). The PC cuts, it does not round.
inline Rot3 euler_rotation(Vec3 euler) {
    constexpr float units = 65536.f / 360.f;
    return {int32_t(euler.y * units), int32_t(euler.z * units), int32_t(euler.x * units)};
}
Rot3 matinee_look_at(Vec3 from, Vec3 to);
Rot3 matinee_turn_between(Rot3 a, Rot3 b, float alpha);
// What the turn between two rotations has at every place of the way. A track asks for the same two until its next key.
struct MatineeTurn {
    bool made = false;
    Rot3 a{}, b{};
    float from[4]{}, to[4]{};  // the quaternions
    float dot = 0.f, angle = 0.f, over = 0.f;
};
Rot3 matinee_turn_between(MatineeTurn& kept, Rot3 a, Rot3 b, float alpha);

// Where the last search among the keys of a track ended. A search passes each key that is not after the time, up to
// the first one that is. While the time is not before the latest key that it passed, those keys are passed again, in
// order or not, so the next search goes on from there. Another array or an earlier time starts from the first key.
struct MatineeKeyPlace {
    const void* keys = nullptr;
    int32_t count = 0;
    int32_t passed = 0;
    float latest = 0.f;
    // The key before the time, or -1 for a time that is not after the first key. `at(i)` reads the time of one key.
    // A curve ends at the time of its last key, whatever the others say. A turn (0x00e41080) does not ask that.
    template <class At>
    int32_t find(const void* data, int32_t n, float time, bool curve, const At& at) {
        if (time <= at(0)) return -1;
        if (curve && time >= at(n - 1)) return n - 1;
        if (data != keys || n != count || !(time >= latest)) keys = data, count = n, passed = 0;
        while (passed + 1 < n) {
            const float next = at(passed + 1);
            if (curve ? !(next <= time) : time < next) break;
            latest = passed && !(next > latest) ? latest : next;
            ++passed;
        }
        return passed;
    }
};
MatineePlace matinee_place_from_start(const MatineePlace& key, const MatineePlace& start, const MatineePlace& first);

// The rotation of a move track with bUseQuatInterpolation (0x00e41080): no curve and no tangents, a turn
// between the two keys around the time. `key(i)` reads one key.
template <class Key>
Rot3 matinee_rotation_by_quat(int32_t count, float time, const Key& key) {
    if (count <= 0) return {};
    MatineeTurnKey before = key(0);
    if (count < 2 || time <= before.time) return euler_rotation(before.euler);
    for (int32_t i = 1; i < count; ++i) {
        const MatineeTurnKey after = key(i);
        if (time < after.time) {
            const float alpha = (time - before.time) / (after.time - before.time);
            return matinee_turn_between(euler_rotation(before.euler), euler_rotation(after.euler), std::min(std::max(alpha, 0.f), 1.f));
        }
        before = after;
    }
    return euler_rotation(before.euler);
}

bool matinee_event_due(float key, float last, float now, float length, bool reverse, bool jump,
                       bool forwards, bool backwards, bool jumping);

// Where a skip puts a cutscene, TdPlayerController 0x011c3910: a hundredth of a second before its end, unless it is past that.
bool matinee_skip_place(float position, float length, float* place);

class Matinee {
public:
    Matinee(Linker& lk, Vm& vm, World& world, Kismet& kismet);
    ~Matinee();

    // Kismet activation hook. `input` is the SeqAct_Interp input link index:
    // 0 Play, 1 Reverse, 2 Stop, 3 Pause, 4 Change Dir, 5 BlendOut, 6 BlendIn.
    void activate(Object* op, int input);
    // Mirror's Edge: all the inputs of one update, as MatineeClock::Input.
    void activate_all(Object* op, unsigned pulses);
    // One world tick. Returns true when the action has completed or stopped
    // (the completion output, if any, has been fired before returning).
    bool update(Object* op, float dt);
    // After the actions of a tick: an actor that no track has moved in it has no speed.
    void rest_movers();
    // True while the action is in a state that should stay on the sequence's
    // latent list (playing or paused).
    bool wants_update(Object* op) const;
    // Kismet removed the op from its latent list (FinishSequence, abort).
    void detach(Object* op);
    // The level of the action leaves while it may play.
    void clean_up(Object* op);
    void abort_for(Object* actor);
    void remove_actor(Object* actor);
    void remove_level(const ObjectSet& removed);
    void visit_objects(const std::function<void(Object*)>& visit) const;

    // Engine.SeqAct_Interp natives.
    void checkpoint_capture(Object* op, CheckpointWriter& w) const;
    void checkpoint_clear() { for (auto& p : plays_) end_fades(p.second); directors_.clear(); plays_.clear(); invalidate_base_cache(); }
    void invalidate_base_cache() { base_cache_valid_ = false; }
    // One actor whose Base changes, or that joins or leaves World::actors(). `from` is
    // the Base it had. The next reader moves this actor alone and reads no other.
    void base_changes(Object* actor, Object* from);
    // The same with the revision of the list that this actor made. Any other
    // change of the list builds the index again.
    void actor_listed(Object* actor, uint64_t revision);
    void actor_unlisted(Object* actor, uint64_t revision);
    void checkpoint_restore(Object* op, CheckpointReader& r);
    void advance_for_skip(Object* op, float threshold);
    // Single-player TdPlayerController queries and executes the same set of plays.
    // *seeked tells whether a cutscene was moved to its end.
    bool skippable_cutscenes(bool skip, bool* seeked = nullptr);
    void set_position(Object* op, float position, bool jump);
    void stop_input(Object* op);
    void halt(Object* op);
    void add_player_to_director_tracks(Object* op, Object* pc);

    // A missing InterpData drops the action; the caller logs and completes it.
    bool has_data(Object* op) const;

    // Opt in to a skeletal actor's unblended AnimControl channel. Returns the
    // bound tracks so the owner can load just their sequences before release.
    struct SkeletalTarget {
        Object* op = nullptr;
        Object* group = nullptr;
        Object* actor = nullptr;
        Object* track = nullptr;
        bool movement = false;
    };
    // One pass over a level for both offline cooking and live admission.
    std::vector<SkeletalTarget> skeletal_targets(const std::string& level) const;
    void skeletal_targets(Object* op, std::vector<SkeletalTarget>& targets) const;  // of one action
    void register_anim_channel(Object* actor) { if (actor) anim_channels_.try_emplace(actor); }
    std::vector<Object*> bind_anim_controls(Object* actor);
    Object* anim_control(Object* actor, float& position) const;

    // Streaming needs the location, the live camera needs the actor as well.
    // A handoff covers the completion output and its linked Kismet actions.
    enum class DirectorView { None, Active, Handoff };
    // Sampled together with the cut. The data belongs to the streamed level
    // and may only be inspected on the game thread during this tick.
    struct DirectorSample {
        Object* data = nullptr;
        float position = 0.f;
    };
    DirectorView director_view(Vec3& location, Object** target = nullptr,
                               DirectorSample* sample = nullptr) const;
    // The controller whose view the director tracks move, as the PC does for every player. Null: they leave the view alone.
    Object* directed_player = nullptr;

    // Curve evaluation over the real InterpCurve structs. Public for the unit
    // tests (docs/MATINEE.md describes the point modes).
    float eval_float_curve(Object* owner, const char* struct_prop, float in_val) const;
    Vec3 eval_vector_curve(Object* owner, const char* struct_prop, float in_val) const;

    // Inventory/report counters.
    size_t tracked() const { return plays_.size(); }
    int starts() const { return starts_; }
    int completions() const { return completions_; }
    int reversals() const { return reversals_; }
    int matinee_events() const { return events_fired_; }
    int playing() const;
    size_t latent_count() const;
    void print_summary() const;
    // One line for the host and Vita logs (no size_t z-modifier formats; newlib
    // prints those literally on the Vita).
    std::string summary_line() const;
    const std::map<std::string, int>& track_classes() const { return track_classes_; }
    const std::vector<std::string>& log() const { return log_; }

private:
    struct CurveRef {
        uint8_t* base = nullptr;      // first byte of the InterpCurve struct
        Property* points = nullptr;   // ArrayProperty of InterpCurvePoint*
        Property* inner = nullptr;    // element property
        Struct* point = nullptr;      // element struct
        Property* in = nullptr;
        Property* out = nullptr;
        Property* arrive = nullptr;
        Property* leave = nullptr;
        Property* mode = nullptr;
        Property* out_x = nullptr;
        Property* out_y = nullptr;
        Property* out_z = nullptr;
        Property* out_w = nullptr;
        int32_t stride = 0;
        mutable MatineeKeyPlace place;  // of the keys that `points` holds
        bool valid() const { return points && point && in && out && stride > 0; }
    };

    // Everything a track evaluation resolves by name, bound once per track.
    // Only immutable layout is stored here: the curve point arrays, key arrays
    // and the flag/value properties are read live on every tick.
    struct TrackMeta {
        CurveRef pos;             // PosTrack, FloatTrack, VectorTrack, LinearColorTrack
        CurveRef euler;           // EulerTrack (InterpTrackMove)
        mutable MatineeTurn turn; // between the two keys of EulerTrack around the time
        Property* disable = nullptr;       // bDisableTrack
        // InterpTrackMove
        Property* move_frame = nullptr;
        Property* raw_actor_frame = nullptr;
        Property* rot_mode = nullptr;
        Property* lin_tension = nullptr;
        Property* ang_tension = nullptr;
        Property* look_at_group = nullptr;  // LookAtGroupName
        Property* by_quat = nullptr;        // bUseQuatInterpolation
        Property* no_move = nullptr;        // bDisableMovement
        Property* lookup = nullptr;         // LookupTrack (struct)
        Property* lookup_points = nullptr;  // LookupTrack.Points (array)
        Property* lookup_time = nullptr;    // point Time
        Property* lookup_group = nullptr;   // point GroupName
        int32_t lookup_stride = 0;
        // Property tracks (the destination actor property's components).
        Property* curve_tension = nullptr;
        Property* dest_x = nullptr, *dest_y = nullptr, *dest_z = nullptr;
        // Event and visibility key arrays.
        Property* keys = nullptr;           // EventTrack / VisibilityTrack
        Property* key_time = nullptr;
        Property* key_name = nullptr;       // EventName
        Property* key_action = nullptr;     // Action
        int32_t key_stride = 0;
        Property* fire_fwd = nullptr;
        Property* fire_back = nullptr;
        Property* fire_jump_fwd = nullptr;
        // Properties of the actor the track was bound to.
        Property* actor_hidden = nullptr;
        Property* actor_physics = nullptr;
    };

    struct TrackInst {
        Object* track = nullptr;
        Object* actor = nullptr;
        std::string cls;
        std::string prop_name;
        Object* holder = nullptr;  // has `prop`: the actor or one of its components
        Property* prop = nullptr;
        uint8_t kind = 0;  // track kind, resolved once from cls
        TrackMeta meta;    // immutable track metadata, bound in init_play
        // Saved actor state (restored on Stop; physics always restored).
        bool saved = false;
        Vec3 saved_loc{};
        Rot3 saved_rot{};
        Object* saved_base = nullptr;  // compared with the base of the actor, never read alone
        Vec3 saved_base_loc{};
        Rot3 saved_base_rot{};
        Vec3 move_reference_pos{};
        Rot3 move_reference_rot{};
        uint8_t saved_physics = 0;
        bool saved_hidden = false;
        // Per-track property backup.
        bool prop_saved = false;
        float saved_float = 0.f;
        Vec3 saved_vec{};
        // Of a track of a face: its last update, and whether a key has played.
        float face_last = 0.f;
        bool face_first = true;
    };

    struct GroupInst {
        Object* group = nullptr;
        std::string name;
        bool director = false;
        bool secondary = false;
        Object* actor = nullptr;
        Object* anim_control = nullptr;
        std::vector<TrackInst> tracks;
    };

    struct SoundTrack {
        Object* track = nullptr;
        bool dialogue = false;
        uint32_t instance = 0; // mixer handle, never serialized
        size_t group = 0;
    };

    struct Play : MatineeClock {
        Object* op = nullptr;
        Object* data = nullptr;
        // A cut only selects an existing group. Unlike actor tracks it has
        // no per-track state to serialize in a checkpoint.
        Object* director = nullptr;
        int director_finished = -1;
        Object* view_before = nullptr;  // what the player looked at before this director
        float length = 0.f;
        float prev_position = 0.f;
        bool looping = false;
        bool initialized = false;
        bool finished = false;
        bool ended = false;   // reached its end, sends its output with the next update
        bool active = false;  // Mirror's Edge: from the first input until its last update
        bool given = false;   // Mirror's Edge: an input came since the last update
        // Mirror's Edge: Stop or Pause woke the action. It has no scene until its end (0x00e520e0 passes over
        // 0x00e4f380, which finds the InterpData): nothing moves and no output is sent.
        bool no_scene = false;
        // Include the initial event position once when playback first advances.
        bool include_initial_position = false;
        std::vector<GroupInst> groups;
        std::vector<SoundTrack> sounds;
        std::map<std::string, size_t> group_index;
        // Name-key index of the same groups: lookup_actor resolves a track's
        // GroupName every tick, and building a lower-case std::string for the
        // map above was a heap allocation per call.
        std::unordered_map<uint64_t, int32_t> group_by_name;
    };

    // Data, groups and track discovery.
    Object* resolve_data(Object* op) const;
    void bind_group_actors(Object* op, Object* data, Play* play) const;
    void init_play(Object* op, Play* play);
    void start_director(Play& play);
    void direct_view(Play& play, float time);
    void end_direct_view(Play& play);
    void look_at(Object* target, float blend, bool directed, bool turn);
    float compute_length(Object* data) const;
    void save_actor(GroupInst* gi, TrackInst* ti);
    Object* player_display() const;
    void animate_focus(TrackInst* ti, bool on);
    void end_fades(Play& play);
    Rot3 track_rotation(Object* track, const TrackMeta& m, float time) const;
    void save_move_reference(TrackInst* ti, float time) const;
    void bind_track_property(TrackInst* ti);
    void save_track_property(TrackInst* ti);

    // Playback.
    void stop_play(Play* play, bool restore);
    void terminate(Play* play, bool restore);
    void give_body_back(const GroupInst& group);
    void stop_face(const TrackInst& track);
    void fire_output(Play* play, int index);
    // Mirror's Edge.
    MatineeClock::Rules rules(const Play& play) const;
    void act(Play& play, MatineeClock::Act how, float to, float dt);
    void store(const Play& play);
    void give_input(Object* op, Play& play, unsigned pulse);
    bool step(Object* op, Play& play, float dt);
    void bind_cast(Object* op, Play& play);
    void update_tracks(Play* play, float time, float prev, bool jump, bool include_prev = false,
                       float simulation_dt = 0.f);
    void update_track(Play* play, GroupInst* gi, TrackInst* ti, float time, float prev, bool jump,
                      bool include_prev, float simulation_dt);
    void update_face(TrackInst& ti, float time, bool jump);
    void fire_events(Play* play, GroupInst* gi, TrackInst* ti, float time, float prev, bool jump,
                     bool include_prev);
    void notify_event(Play* play, const std::string& name);
    void stop_sounds(Play* play, bool finishing);
    void play_sounds(Play* play, float time, float prev, bool include_prev);

    // Track helpers.
    CurveRef curve(Object* owner, const char* struct_prop) const;
    // Binds a track's metadata once (init_play); values stay live.
    void bind_track_meta(TrackInst* ti) const;
    float eval_curve(const CurveRef& c, float in_val, float tension) const;
    Vec3 eval_curve_vec(const CurveRef& c, float in_val, float tension) const;
    Object* lookup_actor(const Play& play, const TrackInst& ti, float time, Object* fallback) const;
    void set_actor_transform(Object* actor, const Vec3& loc, const Rot3& rot);
    void call_actor_event(Object* actor, const char* name);

    // Cached Engine.Actor field offsets and a reverse Base index so
    // TrackMove updates do not rescan world.actors() for every moving actor.
    void ensure_actor_fields();
    void ensure_base_cache();
    bool actor_base(Object* actor, Object** base);
    void rebuild_base_children();
    void move_base_children();
    // Script or an event runs next. Where World reports each change, nothing is lost.
    void bases_may_change() { if (!base_followed_) invalidate_base_cache(); }
    Vec3 actor_loc(Object* actor);
    Rot3 actor_rot(Object* actor);
    void set_actor_loc(Object* actor, const Vec3& v);
    void set_actor_rot(Object* actor, const Rot3& r);
    Vec3 adjust_rail_move(Object* actor, Vec3 base, Rot3 rotation, float dt);
    struct MovedChild { Object* actor; Vec3 location; Rot3 rotation; };
    bool move_based_actors(Object* base, Vec3 old_location, Rot3 old_rotation, bool push, bool* alone = nullptr);
    bool move_children(Object* parent, Vec3 old_location, Rot3 old_rotation, bool push,
                       std::vector<Object*>& visited, std::vector<MovedChild>& moved, bool asked = false);
    void place(Object* actor, const Vec3& location, const Rot3& rotation);
    void set_mover_velocity(Object* actor, const Vec3& from, const Vec3& to, float dt);
    Object* rigid_base(Object* actor);
    void save_relative_pose(Object* actor);
    void follow_base(const TrackInst& ti, Vec3& location, Rot3& rotation);
    void check_speed(Object* target, const Vec3& old, float dt);
    void set_move_pose(Object* target, const Vec3* loc, const Rot3* rot, bool push, float dt);

    void note(const std::string& key, const std::string& text);
    void trace(const std::string& text);
    void count_track(const std::string& cls);

    Linker& lk_;
    Vm& vm_;
    World& world_;
    Kismet& kismet_;

    Class* interp_class_ = nullptr;
    Class* data_class_ = nullptr;
    Class* group_class_ = nullptr;
    Class* group_director_class_ = nullptr;
    Class* actor_class_ = nullptr;
    Class* rail_ride_class_ = nullptr;
    Class* alice_pc_class_ = nullptr;
    bool actor_fields_bound_ = false;
    Property* p_location_ = nullptr;
    Property* p_rotation_ = nullptr;
    Property* p_base_ = nullptr;
    Property* p_attached_ = nullptr;
    int32_t p_attached_stride_ = 0;
    Property* p_base_skel_ = nullptr;
    Property* p_physics_ = nullptr;
    Property* p_hard_attach_ = nullptr;
    Property* p_block_actors_ = nullptr;
    Property* p_rel_location_ = nullptr;
    Property* p_rel_rotation_ = nullptr;
    Property* p_ignore_base_rot_ = nullptr;
    Property* p_velocity_ = nullptr;
    // The actors that a track has moved, in the order of the tick, with the place they had before it.
    struct Mover { Object* actor; Vec3 from; int frame; };
    std::vector<Mover> movers_;
    size_t mover_at_ = 0;
    bool base_cache_valid_ = false;
    int base_cache_frame_ = -1;
    uint64_t base_cache_rev_ = 0;
    uint64_t base_cache_vm_ops_ = 0;
    std::unordered_map<Object*, std::vector<Object*>> base_children_;  // in the order of World::actors()
    bool base_followed_ = false;  // World reports each change (ME, where script cannot write Base)
    std::vector<std::pair<Object*, Object*>> base_moves_;  // actor, and the Base it is listed under

    std::map<Object*, Play> plays_;
    std::vector<Object*> ordered_plays() const;
    struct AnimChannel { Object* op = nullptr; Object* track = nullptr; };
    std::map<Object*, AnimChannel> anim_channels_;
    std::vector<Play*> directors_; // stable map nodes, most recent start last
    std::map<std::string, int> log_once_;
    std::map<std::string, int> divergences_;
    std::map<std::string, int> track_classes_;
    std::vector<std::string> log_;
    int starts_ = 0;
    int completions_ = 0;
    int reversals_ = 0;
    int events_fired_ = 0;
    int loops_ = 0;
};

}  // namespace amr
