// Animation tree: instantiates the component's AnimTreeTemplate, ticks it with
// the world and evaluates the active sequences into a local bone pose.
//
// The tree classes are the game's own (AnimNodeSequence, AnimNodeBlendBase and
// the AliceGame selectors: BlendByMovement, BlendByStance, BlendByAliceWeaponType,
// BlendBySlot_Alice, IsShrunk, IsInLondon, ...). Behaviour follows the UE3
// animation tick as observed in the recompiled game:
//   * the component's Animations object is the tree root; PostInitAnimTree asks
//     the owner to cache node handles;
//   * TickAnimNodes walks the tree top-down: every blend node picks its target
//     child and interpolates the child weights over its blend time, then a
//     sequence node with a non-zero weight advances CurrentTime;
//   * the pose pass blends the active sequences per bone (the tree's
//     BlendPerBone node supplies a per-bone Child2 weight);
//   * a non-looping sequence that reaches its length stops and reports
//     OnAnimEnd to the owner when bCauseActorAnimEnd is set.
// Selector inputs come from the pawn: BasicMovementState (EMovementState),
// PawnStance (EBasePawnStance), bInLondon, bShrinkingModeActive,
// bClockBombCountingDown and the current Weapon class.
//
// Skeleton controls (foot placement, look-at, hand placement, single-bone) are
// a separate IK/procedural pass; they are reported once as a divergence.
#pragma once

#include <bitset>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "skelmesh.h"
#include "vm.h"

namespace amr {
class MeRagdoll;
struct ScriptArray;

class Linker;
class World;

// Mirror's Edge: build each pose whole, not as a plan that gives the bones asked for.
extern bool pose_chain_slow;
extern bool defer_unseen;
inline bool defer_unseen_pose(float now, float rendered, bool always_update) {
    return !always_update && now - rendered > 1.f;
}
// The feet keep the pose of the clip on a slope, as before. feet_off.flag, ME_FEET_OFF.
extern bool feet_off;
// The tick of a tree visits each node, also those that have no weight and do nothing. idle_nodes_slow.flag
extern bool idle_nodes_slow;
// The first question about a socket or the import frame of a mesh decodes the whole mesh once its package
// is closed. mesh_frame_slow.flag on the console, ME_MESH_FRAME_SLOW on the host.
extern bool mesh_frame_slow;
// The first tree of a mesh decodes the whole mesh, though a pose needs only its skeleton.
// full_skel_mesh.flag on the console, ME_FULL_SKEL_MESH on the host.
extern bool full_skel_mesh;
struct BoneSet;
struct PosePlan;
struct HeadAim;
// The build of a tree resolves names for each node instead of each class. nodes_slow.flag
extern bool nodes_slow;
// The rows of the node classes are made again after each level that arrives or leaves, as before. node_rows_slow.flag
extern bool node_rows_slow;
// A/B control: bound a waiting pose along every path of its graph.
extern bool reach_walk_slow;
// Mirror's Edge, to compare: the bodies that keep the poses of before docs/engine/rule-faith-pose-nodes.md. 1 the arms
// and legs of the first person, 2 the outer body of Faith, 4 the policemen. faith_pose_old.flag puts all three.
extern int old_poses;
// A/B control: the head and the eyes of a policeman keep the pose of his clip. bot_heads_off.flag, ME_BOT_HEADS_OFF
extern bool bot_heads_off;

// --- pure state helpers (unit tested) --------------------------------------

Quat quat_from_rot(const Rot3& r);
Quat quat_from_sines(Vec3 sines, Vec3 cosines);  // of the pitch, the yaw and the roll
Rot3 rot_from_quat(const Quat& q);

// Per-child blend weights of an AnimNodeBlendBase/BlendList. A target switch
// starts a linear cross-fade from the current weights to the new target.
struct AnimBlendState {
    int child_count = 0;
    int target = 0;
    float blend_time = 0.0f;
    float blend_left = 0.0f;
    std::vector<float> weight;
    std::vector<float> from;

    void reset(int children, int active);
    // Starts a blend to `index` over `seconds` (0 snaps).
    void set_target(int index, float seconds);
    void tick(float dt);
    float weight_of(int index) const;
    bool blending() const { return blend_left > 0.0f; }
};

// AnimNodeSequence playback position. Loop wraps the time; a non-looping
// sequence clamps at the length and reports the end exactly once.
class World;
class ObjectSet;
struct Object;
// True when the pawn's mesh is in RMM_Accel and its AnimTree is ticked: its
// physics then runs right after root-motion extraction, not in the regular
// actor tick (reference APawn::performPhysics / ProcessRootMotion).
bool animtree_drives_pawn_physics(World& world, Object* pawn);
// Faith and a policeman of Mirror's Edge: the meshes tick right after the pawn, before the
// next actor, and the physics stay in the pawn's own tick.
bool animtree_ticks_with_actor(World& world, const Object* pawn);

// Whether an advance from `from` to `to` fires a notify keyed at `key`: keys
// in [from, to) fire, so a key at the advance start fires and one at its end
// waits for the next advance (TV-0032 instant-notify cases). A non-looping
// advance that reaches the clip end also takes a key exactly at the end; a
// looping advance that wraps takes [from, length] and [0, to).
bool anim_notify_fires(float key, float from, float to, float length, bool looping);

struct AnimSequenceState {
    float time = 0.0f;
    // Time before the last advance (UAnimNodeSequence::PreviousTime); a jump
    // or a new play sets it to `time`, so root motion sees no delta.
    float prev_time = 0.0f;
    float rate = 1.0f;
    float length = 0.0f;
    bool playing = false;
    bool looping = true;
    // A non-looping slot can reach zero pose weight on its final notify tick.
    bool finishing_slot = false;
    // Diagnostics of the last tick: the rate actually applied (node Rate *
    // AnimSequence.RateScale * speed scale), the clip's root travel speed at
    // rate 1 and whether the pawn-speed sync set it. `rate` keeps the authored
    // value until advance_sequences runs.
    float applied_rate = 1.0f;
    float clip_speed = 0.0f;
    bool speed_scaled = false;

    // Lazily-resolved property addresses for the per-tick sync reads. Class
    // layouts never change once linked, so the lookup result is stable; the
    // values themselves are re-read from the object every tick.
    Property* p_playing = nullptr;
    Property* p_looping = nullptr;
    Property* p_rate = nullptr;
    Property* p_time = nullptr;
    bool props_resolved = false;

    // Advances by dt * rate * global_rate. Returns true when a non-looping
    // sequence reached its end during this tick.
    bool tick(float dt, float global_rate);
    void play(bool loop, float in_rate, float start_time);
    void stop();
    // Sets the position, wrapping (looping) or clamping (not looping).
    void set_position(float t);
};

// Net horizontal root-bone travel of one loop (first key to last key, uu).
// A clip authored in place (or one without root position keys) returns 0.
float animtree_loop_travel(const std::vector<Vec3>& keys);

// Authored sequence rate (node Rate * AnimSequence.RateScale). The caller
// applies GlobalAnimRateScale and explicit cooked ScaleRateBySpeed nodes.
// Root travel/velocity never define cadence; retained arguments support old
// proof callers. `scaled` is false for this ordinary sequence path.
float animtree_sequence_rate(float node_rate, float rate_scale, float root_travel,
                             float length, float ground_speed, bool scale_by_speed,
                             bool* scaled);

// One active sequence in a trace frame.
struct AnimLeaf {
    std::string sequence;
    float weight = 0.0f;  // normalised over the leaves that contributed
    float time = 0.0f;
    float length = 0.0f;
    bool looping = false;
    // Rate actually applied this tick, the clip's root speed at rate 1 (uu/s)
    // and their product: how fast the planted foot would move with the baked
    // root translation discarded. `speed_scaled` marks the pawn-speed sync.
    float rate = 1.0f;
    float clip_speed = 0.0f;
    float foot_speed = 0.0f;
    bool speed_scaled = false;
};

struct AnimFrameTrace {
    int frame = 0;
    float time = 0.0f;
    int movement_state = 0;
    float speed = 0.0f;
    Object* component = nullptr;
    std::vector<AnimLeaf> leaves;
    // Component-space skinned vertices; filled only when the observer asks for
    // the pose (animtree_set_trace_options(..., want_pose=true, ...)).
    std::vector<SkelVertex> vertices;
};

// Host-side observer, installed by amr_world --anim-trace. The core never
// prints or writes files.
using AnimFrameObserver = std::function<void(const AnimFrameTrace&)>;
void animtree_set_frame_observer(AnimFrameObserver observer);
bool animtree_has_frame_observer();
// One line for the host/Vita log: integer milliseconds and per-mille weights so
// the two platforms print identical traces.
std::string animtree_trace_line(const AnimFrameTrace& trace);
void animtree_set_trace_options(bool want_pose, int every);
// Host preview control: sample the observer's pose with the baked Bip01
// forward travel suppressed, exactly like the Vita renderer's in-place draw.
void animtree_set_trace_in_place(bool in_place);
// Host A/B control for the slide proof: false restores the previous playback
// (node Rate only, no AnimSequence.RateScale and no pawn-speed sync).
void animtree_set_speed_rate(bool enabled);
bool animtree_speed_rate();

// Prepares the starting Alice trees, including their original mesh bindings.
// With defer_optional_clips, only the core locomotion and combat clips are
// decoded. The other tree clips keep their cooked export and bind to the
// starting mesh on first use.
// The blade probe also binds the combat AnimSet and prepares its three clips.
void animtree_preload(Linker& lk, bool defer_optional_clips = false, bool blade_probe = false,
                       bool retain_deferred_clips = true);
// Stages the native exports the level objects reference before their packages
// release. A reference into a package that was already released and holds
// neither a retained nor a decoded copy is reported at once as a counted
// native-asset diagnostic naming the package, export and referencing level.
void animtree_retain_level_assets(Linker& lk, const std::vector<Object*>& objects,
                                 const std::vector<std::string>& level_packages = {},
                                 const std::string& referencing_level = {},
                                 bool compress_sequences = false);
#ifndef __vita__
// Offline comparison and compatibility floor for the cooked dependency closure.
std::vector<Object*> animtree_legacy_level_selection(Linker& lk, const std::vector<std::string>& levels);
#endif
class NativeExportEncoder;
std::vector<Object*> animtree_level_assets(Linker& lk, const std::vector<Object*>& objects,
                                          const std::vector<std::string>& level_packages);
void animtree_retain_native_asset(Linker& lk, Object* asset, const std::string& by, NativeExportEncoder& encoder);
// The same staging for an explicit export list, such as a cooked manifest.
void animtree_retain_native_assets(Linker& lk, const std::vector<Object*>& assets,
                                  const std::string& referencing_level, bool compress_sequences = false);
struct AnimAssetClassMemory {
    size_t retained = 0;
    size_t cooked_bytes = 0;
    size_t retained_bytes = 0;
    size_t decoded = 0;
    size_t decoded_bytes = 0;
};
struct AnimAssetDecodeSample {
    std::string path;
    size_t cooked_bytes = 0;
    double milliseconds = 0;
};
struct AnimAssetMemory {
    AnimAssetClassMemory sequence;
    AnimAssetClassMemory mesh;
};
AnimAssetMemory animtree_asset_memory(const Linker& lk);
void animtree_measure_deferred_decodes(Linker& lk, bool enable);
const AnimAssetDecodeSample& animtree_largest_deferred_sequence(const Linker& lk);
const AnimAssetDecodeSample& animtree_largest_deferred_mesh(const Linker& lk);
inline constexpr const char* blade_probe_clips[] = {
    "AliceW_WP1_Mele_Attack_1_A","AliceW_WP1_Mele_Attack_2_A","AliceW_WP1_Mele_Attack_3_A"
};
void animtree_preload_particle_sockets(Linker& lk, const std::vector<Object*>& objects);
// Asks the reader thread for clips and meshes that this level or a later one will use. The first use takes the
// result, or decodes as before if it is not there. `soon`: a level waits for them, see animtree_decoded_ahead.
void animtree_decode_ahead(Linker& lk, const std::vector<Object*>& assets, bool soon);
// Nothing that was asked with `soon` is left to do. `wait`: come back only then.
bool animtree_decoded_ahead(Linker& lk, bool wait);
struct AheadWork;  // decode_ahead.h
AheadWork animtree_ahead_work(const Linker& lk);
// Decode once, sharing the tree cache even if no live component exists yet.
// The pointer expires when its level or the linker's cache is released.
// The box of a mesh, read while the bytes of its package are there. A crowd needs no more of a mesh that is not drawn.
struct MeshBox { Vec3 origin{}, extent{}; };
void animtree_keep_mesh_box(Linker& lk, Object* mesh);
const MeshBox* animtree_mesh_box(const Linker& lk, Object* mesh);
// In Mirror's Edge it has the skeleton, frame, bounds, materials and bone triangles. The vertices are there after
// skinned_vertices() of a tree while the package is open, or with full_skel_mesh.
const SkelMesh* animtree_cached_mesh(Linker& lk, Object* mesh);
// The same, or null without an error when the package has closed and nobody kept the mesh.
const SkelMesh* animtree_kept_mesh(Linker& lk, Object* mesh);
// The skeleton, frame and materials of a mesh, without its geometry. From the mesh that a tree has decoded, if
// any: it can have used up the bytes that a closed package kept. Else as load_skeletal_bind_pose.
bool animtree_bind_pose(Linker& lk, Object* mesh, SkelMesh* out, std::string* error);
// A class of the startup packages can name a mesh that only a later level
// exports. Its default then keeps an empty import. Returns the export once that
// level is in memory, and `mesh` itself in every other case.
Object* animtree_loaded_mesh(const Linker& lk, Object* mesh);
// The frame in which a mesh was imported (Origin and RotOrigin), without its vertices.
bool animtree_mesh_import(Linker& lk, Object* mesh, Vec3* origin, Rot3* rotation);
void animtree_bind_blade_probe(Linker& lk, Object* component);
// Diagnostics for the unit tests: the tree runtimes `world` owns, and the
// linker itself when it holds a decoded cache (null when it holds none).
size_t animtree_runtime_count(const World& world);
const Linker* animtree_cache_linker(const Linker& lk);
// One world frame: initialises the tree of every live Pawn's Mesh component and
// ticks it. Called from World::tick.
void animtree_world_tick(World& world, float dt, Object* only = nullptr);
// Releases every live world's runtimes and drops their linkers' decoded assets.
void animtree_teardown();
// World lifetime hooks. Each linker keeps its own decoded-asset cache, which
// the last live world on that linker drops when it detaches.
void animtree_attach_world(World& world);
void animtree_detach_world(World& world);
void animtree_remove_level(World& world, const ObjectSet& removed);
// Test hook: the waiting poses that departures had to build.
extern uint64_t animtree_departure_poses;
// Drops the runtimes `world` owns. animtree_release calls it.
void animtree_release_world(World& world);

// Registers the AnimNode/AnimTree/SkeletalMeshComponent natives. Called after
// the engine natives so these definitions win.
void register_anim_natives(Vm& vm, World& world);

// The tree of one component. Created on demand by animtree_runtime().
class AnimTreeRuntime {
public:
    ~AnimTreeRuntime();
    bool valid() const;
    bool graph_ready() const;
    size_t masks_in_body_space() const;  // for the tests
    Object* component() const;
    Object* owner() const;
    const SkelMesh* mesh() const;
    void place_attached();  // what hangs on its bones
    void tick(float dt);
    // The bodies of a dead policeman that his scripts hold in place. All of them, until a script lets some go.
    void hold_bodies(bool hold);
    void hold_bodies(bool hold, const std::vector<Name>& bones, bool others_opposite);
    // Pushes one body, as the PC only when no script holds it. It moves with the next tick of the tree.
    void push_body(Name bone, const Vec3& point, const Vec3& impulse, bool velocity_change);
    const MeRagdoll* ragdoll() const;
    MeRagdoll* ragdoll();
    void reset_trace_clock();
    void clear_trace_weights();

    const std::vector<Object*>& nodes() const;
    // The AnimNodeSlots among nodes(), in the same order.
    const std::vector<Object*>& slot_nodes() const;
    Object* find_node(Name node_name) const;
    Object* find_skel_control(Name control_name) const;
    // Placed meshes have a cooked skeleton and a graph owned by script.
    // Read its controls without starting a second animation clock.
    const std::string* placed_turn_bone(size_t index) const;
    void apply_placed_turn(size_t index, Rot3 import, Quat parent, BoneXform& local) const;
    Object* find_sequence(Name sequence_name) const;
    void update_animations();
    // Effective blend weight from the latest animation tick, zero for inactive or unknown nodes.
    float node_weight(Object* node) const;

    // AnimNodeSequence / AnimNode / AnimNodeBlendList / AnimNodeSlot natives.
    bool play_anim(Object* node, bool loop, float rate, bool rate_given, float start,
                   bool start_given);
    bool replay_anim(Object* node);
    bool stop_anim(Object* node);
    bool set_anim(Object* node, Name sequence_name);
    bool set_position(Object* node, float time, bool fire_notifies);
    float playback_length(Object* node) const;
    float normalized_position(Object* node) const;
    float time_left(Object* node) const;
    float global_play_rate(Object* node) const;
    bool set_active_child(Object* node, int child_index, float blend_time);
    // UAnimNodeBlend::SetBlendTarget (0x00cee1b0): the share of the second child, from 0 to 1.
    bool set_blend(Object* node, float target, float blend_time);
    // UTdAnimNodeBlendList::SetActiveMove. `force` starts the blend again for the child that is active already.
    bool set_active_move(Object* node, int child, bool force);
    float play_custom_anim(Object* node, Name anim_name, float rate, float blend_in,
                           float blend_out, bool looping, bool override_anim, float start);
    bool stop_custom_anim(Object* node, float blend_out);
    // A scene writes its clips and their weights in a slot of the player's own tree.
    void scene_clip(Object* slot, int channel, Name clip, float position, bool looping);
    void scene_weights(Object* slot, const std::vector<float>& channels);
    void scene_over();
    bool play_config_anim(Object* pawn, const Struct& type, const uint8_t* config, int config_type);
    Object* configured_sequence(Object* slot) const;
    bool stop_config_anim(Object* pawn, const ScriptArray* names, float blend_out, bool force_stop, bool force_end);
    bool play_weapon_slot(Object* slot, Name name, float rate, bool loop, float blend_in, float blend_out);
    bool stop_configured_slot(Object* slot, float blend_out, bool force_stop, bool force_end);
    Object* custom_sequence(Object* node) const;
    Name played_animation(Object* node) const;
    bool set_control_active(Object* control, bool active);
    bool set_control_strength(Object* control, float strength, float blend_time);
    void aim_head(const HeadAim& aim);
    const HeadAim& head_aim() const;
    // The bone the head is measured from. -1 on a skeleton without the controls of the head.
    int head_chest();

    struct Impl;

    // Pose queries.
    bool component_bones(std::vector<BoneXform>* out);
    bool find_bone_index(Name bone_name, int* index) const;
    Mat4 bone_matrix(int32_t index);
    // Borrow one current pose for a batch of physics body queries. Valid until
    // the next pose evaluation on this runtime.
    struct BoneMatrices {
        std::vector<BoneXform>* pose = nullptr;
        const SkelMesh* mesh = nullptr;  // the component's own, where `skeleton` is that of the pose
        // Physics asks for a small subset. Shared ancestors are valid only
        // inside this batch, while the evaluated local pose is borrowed.
        const SkelMesh* skeleton = nullptr;
        Impl* source = nullptr;
        mutable std::bitset<256> ready;
        const ScriptArray* remap = nullptr;
        Mat4 local_to_world;
        // Evaluates the bones of one batch together, before it reads them.
        void prepare(const int* bones, size_t count) const;
        void prepare(const std::vector<int>& bones) const { prepare(bones.data(), bones.size()); }
        bool get(int32_t index, Mat4& result) const;
    };
    // `still` also takes a mesh without an animation tree, in its reference pose.
    bool bone_matrices(BoneMatrices& out, bool sparse = false, bool still = false);
    // Component-space radius of bone origins, negative if unbounded.
    float trace_reach(Object* actor, Object* mesh);
    // The bodies of a physics asset on one skeleton. `reach` is how far the shape
    // of a body goes from its bone. The hub is the last bone above all of them,
    // and `limb` marks the bones between it and a body.
    struct Bodies {
        struct Body { int item, bone; float reach; Name name; };
        std::vector<Body> list;
        std::vector<uint8_t> limb;
        int hub = -1;
        uint32_t id = 0;
        void bind(const SkelMesh& mesh);
    };
    // A ball in the world that holds every body in the present pose, waiting or
    // not. It poses the bones down to the hub only, once per pose. False if there
    // is no such bound, or none yet when `known` asks for one without any work.
    bool body_ball(Object* actor, Object* mesh, const Bodies& bodies, float scale, bool known,
                   Vec3* centre, float* radius);
    // Main-thread snapshot for rendering; workers must never enter the runtime.
    // Like skinned_vertices(), builds a missing pose, without caching skin data.
    // in_place suppresses baked Bip01 forward travel for physics locomotion,
    // preserving sway/bob and leaving script bone queries unchanged.
    bool render_bones(std::vector<BoneXform>* out, bool in_place = false);
    // Observer-only variants. Never initialize a tree, take a new pose, or
    // change the script-facing transform. Socket is in the drawn mesh's space.
    bool live_render_bones(std::vector<BoneXform>* out, bool in_place = false) const;
    // The plan of the pose that render_bones would give, null when only the tree
    // can build it or when it is already built. `live`: as live_render_bones.
    const PosePlan* drawn_plan(bool live);
    // These bones and their ancestors, in the space of the component. The others keep their value.
    bool some_component_bones(const BoneSet& bones, std::vector<BoneXform>* out);
    bool render_socket_transform(Name socket, BoneXform* transform, Vec3* scale,
                                 bool in_place = false) const;
    bool bone_transform(Name bone_name, int space, Vec3* location, Quat* rotation) const;
    bool socket_transform(Name socket_name, int space, Vec3* location, Rot3* rotation,
                          Quat* orientation = nullptr, float* uniform_scale = nullptr) const;
    bool skinned_vertices(std::vector<SkelVertex>* out, Vec3* bounds_min, Vec3* bounds_max);

    Impl* impl() { return impl_; }
    const Impl* impl() const { return impl_; }

private:
    friend AnimTreeRuntime* animtree_runtime(World& world, Object* component);
    bool socket_transform(Name socket_name, int space, Vec3* location, Rot3* rotation,
                          Quat* orientation, float* uniform_scale, unsigned attachment_depth) const;
    AnimTreeRuntime(World& world, Object* component);
    Impl* impl_ = nullptr;
};

AnimTreeRuntime* animtree_runtime(World& world, Object* component);
// UAnimNodeSlot::MAT_SetAnimWeights (0x00cefc10): the last channel takes its share first, child 0 has what is left.
void me_scene_weights(const float* channels, int count, float* weights, int children);
// The runtime owning `object`: its component, a node (through SkelComponent or
// the registry), or a Pawn's Mesh.
AnimTreeRuntime* animtree_runtime_for_object(World& world, Object* object);
// Read the existing pose, or the bind pose for an unanimated weapon mesh.
// Does not create, initialize or tick a runtime.
// The bone is one of the skeleton of the mesh.
bool animtree_has_bone(World& world, const Object* component, Name bone);
bool animtree_visual_socket(World& world, const Object* component, Name socket, Vec3* location,
                            Rot3* rotation);
// Live socket pose including component scale, its attachment (if any), and the actor.
bool animtree_world_socket(World& world, Object* component, Object* owner, Name socket,
                           Vec3* location, Rot3* rotation);
// Transform a component-space point or direction through that same live hierarchy.
bool animtree_component_to_world(World& world, Object* component, Object* owner,
                                 Vec3* value, bool direction = false);
// Mesh origin/RotOrigin, skeletal component, attachments and actor in one frame.
bool animtree_mesh_matrix(World& world, Object* component, Vec3 origin, Rot3 angles, Mat4& out);
// Drops a component's tree instance (SetAnimTreeTemplate/SetSkeletalMesh).
void animtree_reset_component(World& world, Object* component);
const std::vector<Object*>& animtree_nodes(AnimTreeRuntime& tree);
Object* animtree_find_node(AnimTreeRuntime& tree, Name node_name);
Object* animtree_find_skel_control(AnimTreeRuntime& tree, Name control_name);
Object* animtree_find_sequence(AnimTreeRuntime& tree, Name sequence_name);
bool animtree_skinned_vertices(AnimTreeRuntime& tree, std::vector<SkelVertex>* out,
                               Vec3* bounds_min, Vec3* bounds_max);

}  // namespace amr
