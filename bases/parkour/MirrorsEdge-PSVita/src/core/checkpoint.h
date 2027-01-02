// The chapter 1 checkpoint: the engine state a new game restores after the
// intro. The real game saves an AliceGame.AliceCheckpoint object
// (`CheckpointLocation`, `LevelRecords`, `ActorRecords`, `KismetData`) through
// the native `AliceGameEngine.SaveCheckpoint` path; on the title menu's
// Continue, `AliceGameInfo.LoadLastCheckpointFromTitleMenu` and the engine's
// `LoadCheckpoint` apply the actor records and the per-level streaming flags.
//
// The measured record is in docs/GROUND_TRUTH.md; the raw file is
// ../amr-data/ground-truth/run2/userdata/.../Alice2Checkpoint.sav. This file
// holds the measured projection: the player pose, visible streaming levels
// and pending audio activations from KismetData. It is data: the save
// stores bShouldBeLoaded/bShouldBeVisible for all 34 streaming levels, and the
// 15 true entries are listed below.
//
// The checkpoint action in the cooked script is a thin caller:
// AliceGame.SeqAct_Checkpoint.Activated calls WorldInfo.Game.SaveCheckpoint or
// LoadCheckpoint; the native side does the teleport (the action's
// TeleportTargetPlayer/ShouldTeleport fields select a target). The saved actor
// record for AlicePlayerController_1 is exactly the PathNode_9 location.
#pragma once

#include <string>
#include <vector>

#include "vm.h"

namespace amr {

struct Object;
class Streaming;
class World;

struct CheckpointLevel {
    const char* package;
    bool load;
    bool visible;
};

// Projection of a saved Sequence.DelayedActivatedOps entry. The remaining
// delay is already elapsed relative to the authored input delay.
struct CheckpointDelayedAudio {
    const char* op;
    int input;
    float remaining;
};

struct ChapterCheckpoint {
    const char* map;         // the persistent level the record belongs to
    const char* start_node;  // the navigation point the saved player stands on
    Vec3 location;           // the saved player position (record + capsule offset)
    int32_t yaw;             // the saved controller yaw
    float capsule_offset;    // player centre above the node (28 units)
    std::vector<CheckpointLevel> levels;  // the true streaming flags
    std::vector<CheckpointDelayedAudio> delayed_audio;
};

// The chapter 1 record from Alice2Checkpoint.sav (see docs/GROUND_TRUTH.md).
const ChapterCheckpoint& chapter1_checkpoint();

// The state the scenario keeps between the pre-frame setup and the pawn spawn.
struct CheckpointStart {
    bool prepared = false;
    std::string map;
    std::string node_name;
    Object* node = nullptr;
    Vec3 node_location{0.f, 0.f, 0.f};
    Rot3 node_rotation{0, 0, 0};
    Vec3 location{0.f, 0.f, 0.f};  // saved player position
    int32_t yaw = 0;
};

// Finds the checkpoint's start node in the adopted persistent level. False when
// the map is not the chapter 1 map or the node is missing; *why says which.
bool checkpoint_find(World& world, const ChapterCheckpoint& record, CheckpointStart* out,
                     std::string* why);

// Applies the checkpoint before the first frame: sets the streamer's start view
// to the saved position (plus the pawn eye height) and requests every level the
// save marks loaded/visible. `streaming` must be initialized and the checkpoint
// start node must exist. The requests are not counted as Kismet requests.
bool checkpoint_begin(World& world, Streaming& streaming, CheckpointStart* out, std::string* why);

// The teleport the native LoadCheckpoint performs for the player: saved
// location and rotation, zero velocity. The floor snap is left to the normal
// pawn placement pass.
bool checkpoint_place_pawn(World& world, const CheckpointStart& start, Object* pawn,
                           std::string* why);

// The accepted --start / run.cfg values: "checkpoint" (default), "playerstart"
// and the named W1 test start "w1_combat_checkpoint".
bool checkpoint_start_mode(const std::string& start);

// --start w1_combat_checkpoint, a named test start that is never the default.
// Chapter1_W1_P's Checkpoints sequence has SeqAct_Checkpoint_3 (export 484),
// whose "Teleport Target" variable (SeqVar_Object_5, export 688) holds
// PathNode_13 (export 373). This start reads that link from the cooked data
// and places Alice on that node, a real game checkpoint location, before
// frame 0. Nothing else is restored: streaming comes from the level's
// LevelStreamingVolumes tested at the node, and Kismet starts as on a normal
// map start. docs/GROUND_TRUTH.md records the values.
extern const char* const kW1CombatCheckpointAction;
// Finds the action and its teleport target, sets the streamer's start view to
// the node (plus the pawn eye height). False when the map is not
// Chapter1_W1_P or the link does not resolve; *why says which.
bool w1_combat_checkpoint_begin(World& world, Streaming& streaming, CheckpointStart* out,
                                std::string* why);
inline constexpr const char* kW1BladeStartLevel = "Chapter1_W1_VoT_04_S";
bool w1_blade_approach_begin(World& world, Streaming& streaming, CheckpointStart* out);
// Places the pawn on the node with the node's yaw, zero velocity. The caller
// runs the common floor snap.
bool w1_combat_checkpoint_place_pawn(World& world, const CheckpointStart& start, Object* pawn,
                                     std::string* why);

}  // namespace amr
