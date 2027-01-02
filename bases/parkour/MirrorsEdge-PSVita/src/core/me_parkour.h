#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "anim.h"
#include "me_swing.h"
#include "me_ladder.h"

namespace amr {
// A/B control: a ledge search casts for free room before it casts at the wall.
extern bool ledge_order_slow;
class MeWorld;
class Vm;
class World;
struct Object;
struct PadSample;

Object* me_current_move(World& world, Object* pawn);
Vec3 me_safe_normal(Vec3 v, bool planar = false);
Rot3 me_vector_rotation(Vec3 v);  // FVector::Rotation, 0x0116e670
// The same with the square of the length from the caller: the order of its sum decides the last bit.
Vec3 me_normal(Vec3 v, float square);
Vec3 me_normalized(Vec3 v);  // 0x004250e0: a very short one stays as it is
Vec3 me_safe_normal_zyx(Vec3 v);  // the length adds z, y, x
float me_inv_sqrt(float square);
// `batch` is the caller's group of sweeps. Its rays join the group, and it comes
// back as 0 when script ran.
Vec3 me_check_ledge(World& world, Object* pawn, Vec3 delta, uint64_t* batch = nullptr);
float me_pawn_gravity_z(World& world, Object* pawn);
Object* me_move_at(World& world, Object* pawn, uint8_t state);  // Pawn.Moves[state]
void me_fly(World& world, Object* pawn, float dt);  // APawn::physFlying (0x00f00c30), with what a wall does to her
void me_fly_by(World& world, Object* pawn, float dt, Vec3 step);  // the same with the speed of a step of a clip
double me_pawn_gravity_wide(World& world, Object* pawn);  // before the rounding to a float
bool me_precise_walk_velocity(World& w, Object* pawn, Vec3& velocity, Vec3 acc, float speed, float dt);
float me_slide_friction(World& world, Object* pawn);
void me_offset_mesh_xy(World& world, Object* pawn, Vec3 offset, bool world_space);
void me_tick_pawn_special(World& world, Object* pawn, float dt);
void me_tick_zipline(World& world, Object* pawn, Object* move, float dt);  // before the flight
void me_tick_player_move(World& world, Object* pawn, float dt);
// Longest step of the local player's fall, in seconds; 0 follows the frame.
// The console sets 1/60: ledge grabs then work as on a PC at 60 Hz. The
// default suits comparisons with recordings made at 30 Hz.
inline float me_fall_step = 0.f;
// How much of a step of her fall to take now. The last leg of a vault ends with its timer, and the way is as
// long as that timer: the step is cut there, as if the frame of a 60 Hz PC ended at that moment.
float me_fall_part(World& world, Object* pawn, float step);
// Off: the vault loses its speed when a frame leaves some of its time, as in the PC game at 30 Hz.
inline bool me_vault_keeps_speed = true;
// In less than 20 us she moves less than a float can hold beside a place in the level. No step is that short.
constexpr float kMeShortStep = 2.e-5f;
// The PC game refuses every ledge for 0.2 s after a falling pawn is pushed off
// an edge it cannot stand on. The console clears this: docs/ME_ORIGINAL_BUGS.md, 2.
inline bool me_edge_push_stops_grab = true;
// forward_hint.flag: a stick that the bindings of the PC read as "forward" is "forward" for her moves too. Read when the
// natives are registered. Off: docs/engine/rule-forward-hint-of-the-stick.md.
inline bool me_forward_hint = false;
// The word keep_ours in forward_hint.flag: where the cut of the PC takes something away, the answer of the port stays. These
// are the steering of a slide and the wall beside her in the first units after a jump.
inline bool me_forward_hint_keep_ours = false;
// auto_kick_glitch.flag, an assist, off in the game as it is: a jump button that is held through a wall kick is pressed once more
// in the one tick after the kick in which she stands on nothing. docs/engine/rule-auto-kick-glitch.md
inline bool me_auto_kick_glitch = false;
void me_advance_coil(World& world, Object* pawn, Object* move, float dt);
void me_tick_bot_move(World& world, Object* pawn, float dt);
void me_prepare_bot_path(World& world, Object* bot, Object* pawn, Object* spec, Object* goal);

// ME-only mask; L2 and R2 are logical triggers, not physical Vita key codes.
enum MeButton : uint32_t {
    MeCross = 1 << 0, MeSquare = 1 << 1, MeCircle = 1 << 2, MeTriangle = 1 << 3,
    MeL1 = 1 << 4, MeR1 = 1 << 5, MeL2 = 1 << 6, MeR2 = 1 << 7, MeStart = 1 << 8,
    MeUp = 1 << 9
};

// Velocity for TdMove's precise flying (0) and arcing (2) vault legs.
Vec3 me_vault_velocity(Vec3 remaining, float speed, float vertical, float gravity,
                       float dt, bool arc);

// TdMovementVolume uses segment units for projection, normalized time for slope.
float me_closest_spline_point(const Vec3* points, int count, Vec3 pos, Vec3& closest, int hint = -1);

// A box at rest against the world, the movers and the actors that block, never the pawns.
bool me_box_meets_world(World& w, Object* pawn, Vec3 center, Vec3 extent);

class MeParkourInput {
public:
    MeParkourInput() = default;
    // Retain the parkour root tracks before MeWorld::prepare releases package bytes.
    explicit MeParkourInput(Linker& linker);
    using Send = std::function<void(const char*)>;
    // `again`: keys of `buttons` that were let go and pressed again since the last update.
    void update(uint32_t buttons, const Send& send, uint32_t again = 0);
    // PlayerInput.ResetInput: release every key the player holds. A button that
    // is still down does nothing until it is pressed again.
    void flush(const Send& send) { release(~0u, send); }
    void flush(World& w, Object* controller);
    // Continue the presses of another input without sending them again.
    void take_keys(const MeParkourInput& other) {
        held_ = other.held_; down_ = other.down_;
        shoulders_swapped_ = other.shoulders_swapped_; sticks_swapped_ = other.sticks_swapped_;
        kicked_ = other.kicked_;
    }
    // The four controller types of the options, read from the Bindings that they write in the PlayerInput.
    // A, the game's own files: every button does what the table in me_parkour.cpp says. B: the sticks change
    // places. C: the game exchanges L1 with R1 and L2 with R2; the console has two shoulders, so Jump and Crouch
    // change places and the others stay (owner's choice, 24 Dec 2026). D: both.
    void bind(const Object* player_input);
    void bind(const std::function<bool(const char* key, std::string& command)>& command);
    uint32_t actions(uint32_t buttons) const;  // the buttons of that table that do the same
    bool shoulders_swapped() const { return shoulders_swapped_; }
    bool sticks_swapped() const { return sticks_swapped_; }
    bool tick(MeWorld& session, const PadSample& sample);
    // True when her clip has just let her go and she flies on with its speed.
    bool move_by_clip(World& w, Object* pawn, float dt);
    bool samples_clip() const { return last_clip_ != nullptr; }  // take_root_motion reads the clip of this move itself
    // The pawn whose checkpoint touches the next tick may still undo.
    Object* checkpoint_pawn() const { return checkpoint_pawn_; }

private:
    void release(uint32_t buttons, const Send& send);
    void press_after_kick(World& w, Object* pawn, uint32_t buttons, const Send& send);
    // The PC takes the step of a clip when the mesh ticks and moves the pawn by it in her next tick (00EFC460).
    void take_root_motion(World& w, Object* pawn);
    void check_checkpoints(MeWorld& session, Object* pawn);
    struct CheckpointBrush {
        Object* volume;
        Object* brush;
        bool inside;
        bool release_contact = false;
    };
    std::vector<CheckpointBrush> checkpoints_;
    Object* checkpoint_pawn_ = nullptr;
    uint8_t challenge_ = 0;
    MeLadders ladders_;
    struct Clip {
        AnimTrack root;
        float length;
    };
    std::unordered_map<Object*, Clip> roots_;
    Object* last_clip_ = nullptr;
    float last_time_ = 0;
    Vec3 step_{};             // of the clip in the last tick
    uint8_t step_state_ = 0;  // MovementState of that tick
    bool carried_ = false;    // the clip moved her in the last tick
    int body_yaw_ = 0;        // of the pawn at the end of the last tick
    uint32_t down_ = 0;  // buttons of the last sample
    uint32_t held_ = 0;  // those whose press was sent and whose release was not
    bool shoulders_swapped_ = false, sticks_swapped_ = false;
    bool kicked_ = false;  // in the wall kick when the last tick read the buttons
};

// The LocalToWorld of a pawn's body, which is renewed after the tick of the body and not when the pawn turns. It starts at the
// component: the turn of the rig (RotOrigin), which the PC has in it, is left out.
void me_place_body(World& world, Object* pawn, Object* mesh);
// The LocalToWorld of the muzzle flash of a gun, at its socket. TdDummyPawn.GetPawnViewLocation, where the shots of an
// invisible shooter start, is the one script that reads the place of a flash.
void me_place_flash(World& world, Object* gun);
void me_body_place(World& world, Object* pawn, Object* mesh, float (&out)[4][4]);
// What ATdPawn (012baa50) sets on a clip after a slot has started it.
void me_set_custom_anim_options(World& world, Object* slot, Object* sequence, bool root_motion, bool root_rotation);
void register_me_parkour_natives(World& world, Vm& vm);
}  // namespace amr
