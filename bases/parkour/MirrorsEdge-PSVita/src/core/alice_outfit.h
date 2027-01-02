// Which Alice costume the cooked game state selects (docs/SKELETAL.md,
// "London outfit").
//
// The pawn's meshes are not chosen by the level package: `AliceGameInfo` holds
// an `EAliceArcheType` id and the pawn mirrors it as `ArcheTypeID`/`bInLondon`.
// `AliceGameInfo.SpawnDefaultPawnFor` starts the literal PlayerStart as
// AType_Wonderland (1); the checkpoint path
// (`AlicePlayerController.ApplyCheckpointRecord` ->
// `PostLoadCheckPointChangeArcheType` -> `SwitchToArchetype`) applies the id
// saved in `CheckpointRecord.AliceArchetypeID` and switches the archetype
// pointer. The Chapter1_L1 save records AType_London (0), so the London set is
// the one the original shows in the orphanage.
//
// The rule below is the one `SwitchToArchetype` writes and the AnimTree
// `IsInLondon` nodes read: London when the archetype is AType_London or
// AType_Asylum, or when the pawn's bInLondon flag is set.
#pragma once

#include <cstdint>

namespace amr {

class World;
struct Object;

enum class AliceOutfit : uint8_t {
    Wonderland = 0,
    London = 1,
};

// AliceGame.AliceGameInfo.EAliceArcheType
enum : int {
    kAliceArchetypeLondon = 0,
    kAliceArchetypeWonderland = 1,
    kAliceArchetypeTransition = 2,
    kAliceArchetypeShadowMode = 3,
    kAliceArchetypeGiantMode = 4,
    kAliceArchetypeRollingMode = 5,
    kAliceArchetypeSwimMode = 6,
    kAliceArchetypeWaterWalkMode = 7,
    kAliceArchetypeAsylum = 8,
};

// The archetype the Chapter1_L1 checkpoint record stores (AType_London).
constexpr int kChapter1CheckpointArchetype = kAliceArchetypeLondon;

// True for the two archetypes `SwitchToArchetype` marks as London.
bool alice_archetype_is_london(int archetype_id);

// The selection rule. `bInLondon` is the pawn flag, `archetype_id` the game
// info id; a true flag wins over the id.
AliceOutfit alice_select_outfit(bool b_in_london, int archetype_id);

// Reads the live pawn/game state. A missing object or property reads as
// Wonderland, the pawn CDO's own mesh.
AliceOutfit alice_outfit_for_world(World& world, Object* pawn, Object* game);

const char* alice_outfit_name(AliceOutfit outfit);

}  // namespace amr
