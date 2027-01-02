// The chapter 1 checkpoint record (checkpoint.h). The measured values and the
// save-file evidence are in docs/GROUND_TRUTH.md; this file is deliberately
// free of engine calls except the small World/Streaming accessors.
#include "checkpoint.h"

#include <cmath>
#include <cstring>

#include "alice_outfit.h"
#include "linker.h"
#include "names.h"
#include "objects.h"
#include "props.h"
#include "streaming.h"
#include "world.h"

namespace amr {
namespace {

// The pawn's EyeHeight (AliceGame.Default__AlicePawn, cooked): the streaming
// volumes are tested at the camera POV, which is the pawn's eye.
constexpr float kPawnEyeHeight = 54.f;

bool same_map(const World& world, const char* map) {
    Object* wi = world.world_info();
    if (!wi) return false;
    const std::string path = wi->path();
    const std::string prefix = std::string(map) + ".";
    return path.compare(0, prefix.size(), prefix) == 0;
}

Object* find_actor(World& world, const std::string& name) {
    for (Object* a : world.actors()) {
        if (!a || !a->props || a->name.none()) continue;
        if (names().str(a->name) == name) return a;
    }
    return nullptr;
}

}  // namespace

const ChapterCheckpoint& chapter1_checkpoint() {
    // Alice2Checkpoint.sav, run2: header 49/0xF20F; the checkpoint record's
    // CheckpointLocation and the saved AlicePlayerController_1 record; the 34
    // streaming-level flags (15 true). Doctor_Office and Minge_03 are false.
    static const ChapterCheckpoint record = {
        "Chapter1_L1_P",
        "PathNode_9",
        Vec3{35915.6484f, 1735.9916f, 116781.9922f},
        -32768,
        28.f,
        {
            {"Chapter1_L1_Minge_World", true, true},
            {"Chapter1_L1_Cin_114", true, true},
            {"Chapter1_L1_Doctor_Ext", true, true},
            {"Chapter1_L1_LSP_DocUp", true, true},
            {"Chapter1_L1_Doctor_Ins", true, true},
            {"Chapter1_L1_LSP_DocLow", true, true},
            {"Chapter1_L1_Doctor_Ins2", true, true},
            {"Chapter1_L1_Doctor_S", true, true},
            {"Chapter1_L1_LSP_Road", true, true},
            {"Chapter1_L1_Minge_01", true, true},
            {"Chapter1_L1_LSP_Market", true, true},
            {"Chapter1_L1_Minge_02", true, true},
            {"Chapter1_L1_LSP_Pubs", true, true},
            {"Chapter1_L1_Sound_01", true, true},
            {"Chapter1_L1_Music_01", true, true},
        },
        {
            // KismetData, Music_01.Main_Sequence.DelayedActivatedOps[0].
            // Activator = PlayMusicTrack_5 (Statement05); the destination's
            // cooked input delay is 12 s, of which 9.456672 s remain at save.
            {"Chapter1_L1_Music_01.TheWorld.PersistentLevel.Main_Sequence."
             "SeqAct_PlayMusicTrack_2", 0, 9.456671714782715f},
        },
    };
    return record;
}

bool checkpoint_start_mode(const std::string& start) {
    return start == "checkpoint" || start == "playerstart" ||
           start == "w1_combat_checkpoint" || start == "w1_blade_approach";
}

const char* const kW1CombatCheckpointAction =
    "Chapter1_W1_P.TheWorld.PersistentLevel.Main_Sequence.Checkpoints.SeqAct_Checkpoint_3";

bool w1_combat_checkpoint_begin(World& world, Streaming& streaming, CheckpointStart* out,
                                std::string* why) {
    if (!out) {
        if (why) *why = "no output record";
        return false;
    }
    if (!same_map(world, "Chapter1_W1_P")) {
        if (why) *why = "map is not Chapter1_W1_P";
        return false;
    }
    Object* action = world.linker().find(kW1CombatCheckpointAction);
    if (!action || !action->props) {
        if (why) *why = std::string(kW1CombatCheckpointAction) + " is not linked";
        return false;
    }
    // SequenceOp.VariableLinks[i].LinkDesc == "Teleport Target" ->
    // LinkedVariables[0] (a SeqVar_Object) -> ObjValue.
    Property* links = world.prop_of(action, "VariableLinks");
    Property* inner = links ? prop_inner(links) : nullptr;
    Struct* link_struct = inner ? prop_struct_type(inner) : nullptr;
    Property* desc = link_struct ? link_struct->find_prop(names().make("LinkDesc")) : nullptr;
    Property* vars = link_struct ? link_struct->find_prop(names().make("LinkedVariables")) : nullptr;
    if (!links || links->pk != PropKind::Array || !desc || !vars) {
        if (why) *why = "SeqAct_Checkpoint has no VariableLinks layout";
        return false;
    }
    Object* target = nullptr;
    std::string var_path;
    const auto* arr = reinterpret_cast<const ScriptArray*>(action->props + links->offset);
    const int32_t es = prop_element_stride(inner);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num && !target; ++i) {
        const uint8_t* e = static_cast<const uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (desc->pk != PropKind::Str ||
            str_get(*reinterpret_cast<const ScriptArray*>(e + desc->offset)) != "Teleport Target")
            continue;
        const auto* va = reinterpret_cast<const ScriptArray*>(e + vars->offset);
        if (!va->data || va->num < 1) continue;
        Object* var = nullptr;
        std::memcpy(&var, va->data, sizeof var);
        if (!var) continue;
        var_path = var->path();
        target = world.get_object(var, "ObjValue");
    }
    if (!target) {
        if (why) *why = "the checkpoint's Teleport Target variable has no object";
        return false;
    }
    out->prepared = false;
    out->map = "Chapter1_W1_P";
    out->node_name = names().str(target->name);
    out->node = target;
    out->node_location = world.get_vec(target, "Location");
    out->node_rotation = world.get_rot(target, "Rotation");
    out->location = out->node_location;
    out->yaw = out->node_rotation.yaw;
    streaming.set_start_view(Vec3{out->location.x, out->location.y,
                                  out->location.z + kPawnEyeHeight});
    out->prepared = true;
    if (why) *why = var_path;
    return true;
}

bool w1_blade_approach_begin(World& world, Streaming& streaming, CheckpointStart* out) {
    if (!same_map(world, "Chapter1_W1_P")) return false;
    auto* marker = world.linker().find("Chapter1_W1_VoT_04_S.TheWorld.PersistentLevel.Trigger_9");
    if (!marker || !marker->props) return false;
    out->map = "Chapter1_W1_P";
    out->node = marker;
    out->node_name = names().str(marker->name);
    out->node_location = out->location = world.get_vec(marker, "Location");
    out->node_rotation = world.get_rot(marker, "Rotation");
    out->yaw = out->node_rotation.yaw;
    Vec3 eye = out->location;
    eye.z += kPawnEyeHeight;
    streaming.set_start_view(eye);
    out->prepared = true;
    return true;
}

bool w1_combat_checkpoint_place_pawn(World& world, const CheckpointStart& start, Object* pawn,
                                     std::string* why) {
    if (!start.prepared) {
        if (why) *why = "the W1 combat checkpoint was not prepared";
        return false;
    }
    if (!pawn || !pawn->props) {
        if (why) *why = "no pawn";
        return false;
    }
    world.set_vec(pawn, "Location", start.location);
    world.set_rot(pawn, "Rotation", Rot3{0, start.yaw, 0});
    world.set_vec(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});
    world.set_vec(pawn, "Acceleration", Vec3{0.f, 0.f, 0.f});
    return true;
}

bool checkpoint_find(World& world, const ChapterCheckpoint& record, CheckpointStart* out,
                     std::string* why) {
    if (!out) {
        if (why) *why = "no output record";
        return false;
    }
    if (!same_map(world, record.map)) {
        if (why) *why = std::string("map is not ") + record.map;
        return false;
    }
    Object* node = find_actor(world, record.start_node);
    if (!node) {
        if (why) *why = std::string(record.start_node) + " is not in the world";
        return false;
    }
    const Vec3 loc = world.get_vec(node, "Location");
    const Rot3 rot = world.get_rot(node, "Rotation");
    // The saved player point is the node plus the capsule's floor offset; the
    // x/y difference measured in the save is below one unit.
    const float dx = loc.x - record.location.x;
    const float dy = loc.y - record.location.y;
    const float dz = loc.z + record.capsule_offset - record.location.z;
    if (std::fabs(dx) > 5.f || std::fabs(dy) > 5.f || std::fabs(dz) > 1.5f) {
        if (why) *why = std::string(record.start_node) + " is not at the checkpoint";
        return false;
    }
    out->prepared = false;
    out->map = record.map;
    out->node_name = record.start_node;
    out->node = node;
    out->node_location = loc;
    out->node_rotation = rot;
    out->location = record.location;
    out->yaw = record.yaw;
    return true;
}

bool checkpoint_begin(World& world, Streaming& streaming, CheckpointStart* out, std::string* why) {
    const ChapterCheckpoint& record = chapter1_checkpoint();
    if (!checkpoint_find(world, record, out, why)) return false;
    // The engine's checkpoint restore leaves the player at the saved point; the
    // streaming volumes are tested there, not at the map's PlayerStart. Until
    // the local player exists the streamer uses this view (Streaming::set_start_view).
    streaming.set_start_view(Vec3{record.location.x, record.location.y,
                                  record.location.z + kPawnEyeHeight});
    for (const CheckpointLevel& l : record.levels)
        if (l.load) streaming.request(l.package, l.visible, false);
    streaming.set_deferred(true);
    out->prepared = true;
    return true;
}

bool checkpoint_place_pawn(World& world, const CheckpointStart& start, Object* pawn,
                           std::string* why) {
    if (!start.prepared) {
        if (why) *why = "checkpoint was not prepared";
        return false;
    }
    if (!pawn || !pawn->props) {
        if (why) *why = "no pawn";
        return false;
    }
    world.set_vec(pawn, "Location", start.location);
    world.set_rot(pawn, "Rotation", Rot3{0, start.yaw, 0});
    world.set_vec(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});
    world.set_vec(pawn, "Acceleration", Vec3{0.f, 0.f, 0.f});
    // The saved CheckpointRecord.AliceArchetypeID is AType_London (0). The
    // game's LoadCheckpoint applies it through PostLoadCheckPointChangeArcheType
    // -> SwitchToArchetype, which writes the game info id, sets bInLondon for
    // the London ids and calls the SwitchAliceArchetypePointer native to swap
    // the pawn's archetype. The native is not implemented as a VM entry point,
    // so apply the same state here: the archetype id, the pawn flag and the
    // London component template (SK_AliceL + AS_AliceL_Movement_MB) the
    // AnimTree must run on.
    if (Object* game = world.get_object(world.world_info(), "Game"))
        world.set_byte(game, "AliceArcheTypeID", uint8_t(kChapter1CheckpointArchetype));
    const bool london = alice_archetype_is_london(kChapter1CheckpointArchetype);
    world.set_bool(pawn, "bInLondon", london);
    world.set_byte(pawn, "ArcheTypeID", uint8_t(kChapter1CheckpointArchetype));
    if (london) {
        Object* london_component = world.linker().find(
            "CHAR_ArcheTypes.Archetype_AliceLondon.AlicePawnSkeletalMeshComponent");
        if (!london_component) {
            if (why) *why = "London archetype component is not linked";
            return false;
        }
        Property* mesh = world.prop_of(pawn, "Mesh");
        if (!mesh || !pawn->props ||
            (mesh->pk != PropKind::Component && mesh->pk != PropKind::Object)) {
            if (why) *why = "the pawn has no Mesh component property";
            return false;
        }
        store_reference(pawn, mesh->offset, london_component);
        // The projection installs the London form on a pawn spawned from the
        // Wonderland CDO. Do not retain the old form's permission-backup gate.
        world.set_bool(pawn, "bArchetypeWonderLand",
                       world.get_bool(london_component->outer, "bArchetypeWonderLand"));
    }
    return true;
}

}  // namespace amr
