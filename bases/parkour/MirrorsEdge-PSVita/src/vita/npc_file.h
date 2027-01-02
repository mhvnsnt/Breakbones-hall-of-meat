// Reader for the NPC manifest `amr_npc --convert` writes (docs/NPC.md).
//
// One line per placed skeletal actor the Vita has no render path for. The
// desktop converter resolves the actor's mesh, its level Matinee animation and
// its transform; the runtime only has to find the same actor in the world and
// copy the live transform, so the file is a plain text table with `|` fields:
//
//   # amr npc manifest 1
//   # npc|vsk|van|phase|rate|scale|x|y|z|yaw|actor|mesh
//   # mesh|vsk|mesh[|pitch|yaw|roll]
//   # weapon|vsk|mesh[|pitch|yaw|roll]
//   npc|SK_Orphan_BoyA.vsk|SK_Orphan_BoyA_Kids_LSP_Idle_a.van|0.42|1|1.25|33826|2640|116704|-29696|Chapter1_L1_LSP_DocUp.TheWorld.PersistentLevel.SkeletalMeshActorMAT_0|CH_Kids.CH_Orpha.SK_Orphan_BoyA
//
// `van` is "-" when no animation was bound (the bind pose is drawn). `yaw` is
// the UE rotator the actor carries in the cook. No <psp2/...> dependency: the
// host preview (amr_meshes --npc) and the Vita game loop read the same file.
#pragma once

#include <string>
#include <vector>

#include "core/vm.h"  // Vec3

namespace amr {
namespace vita {

struct NpcEntry {
    enum class Kind { Placed, Mesh, Weapon };
    Kind kind = Kind::Placed;
    std::string mesh_file;  // "<Name>.vsk" inside the NPC directory
    std::string anim_file;  // "<Name>.van" or empty (bind pose)
    float phase = 0.0f;     // start offset as a fraction of the clip
    float rate = 1.0f;      // playback rate scale
    float scale = 1.0f;     // actor DrawScale
    Vec3 location{0, 0, 0}; // cooked actor location (UE units)
    int yaw = 0;            // cooked actor yaw (UE rotator)
    std::string actor_path; // "Chapter1_L1_LSP_DocUp.TheWorld.PersistentLevel...."
    std::string mesh_path;  // "CH_Kids.CH_Orpha.SK_Orphan_BoyA"
    Rot3 rot_origin{};      // cooked SkeletalMesh mesh-to-component rotation
};

// The level package an actor path starts with ("Chapter1_L1_LSP_DocUp").
std::string npc_level_of(const std::string& actor_path);
// The object name of an object path ("CH_Kids.CH_Orpha.SK_Orphan_BoyA" ->
// "SK_Orphan_BoyA").
std::string npc_object_name(const std::string& object_path);

// Parses manifest text. Malformed rows are skipped and counted in
// `*skipped`; a missing header or no usable rows sets *error.
bool parse_npc_manifest(const std::string& text, std::vector<NpcEntry>* out,
                        std::string* error, int* skipped = nullptr);

// Reads and parses one file. A missing file is an error, not an empty list.
bool read_npc_manifest(const std::string& path, std::vector<NpcEntry>* out,
                       std::string* error, int* skipped = nullptr);

}  // namespace vita
}  // namespace amr
