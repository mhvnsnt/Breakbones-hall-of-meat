// Kismet: see kismet.h and docs/KISMET.md. The engine order implemented here:
//   level start: USequence::Initialize registers every event of the root and
//   its nested sequences, then the level-loaded event is checked;
//   each frame: USequence::Update moves output-link impulses to the linked
//   ops' inputs, then updates the active latent ops.
#include "frame_timers.h"
#include "host_checks.h"
#include "kismet.h"
#include "object_path_match.h"

#include <cstdlib>
#include <utility>
#include "core/sphinx/world_service.h"

#include <stdexcept>
#include <algorithm>
#include <limits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <tuple>

#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "config.h"
#include "crowd.h"
#include "matinee.h"
#include "me_ai.h"
#include "me_factories.h"
#include "me_fade.h"
#include "me_training.h"
#include "me_world.h"
#include "movement.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "perf.h"
#include "player.h"
#include "props.h"
#include "scripted_sound.h"
#include "spawn_cost.h"
#include "streaming.h"
#include "world.h"
#include "detmath.h"
#include "engine_clock.h"
#include "ue_math.h"

namespace amr {

bool kismet_queue_slow = std::getenv("ME_KISMET_QUEUE_SLOW") != nullptr;
bool physx_gate_shots = std::getenv("ME_PHYSX_GATE_SHOTS") != nullptr;
namespace {

Property* prop_of(Struct* s, const char* name) {
    return s ? s->find_prop(names().make(name)) : nullptr;
}

Struct* struct_of_array(Property* p) {
    Property* inner = p ? prop_inner(p) : nullptr;
    return inner ? prop_struct_type(inner) : nullptr;
}

int32_t stride_of(Property* p) {
    Property* inner = p ? prop_inner(p) : nullptr;
    return inner ? prop_element_stride(inner) : 0;
}

bool bool_at(Property* p, const uint8_t* e) { return p && bool_get(p, e + p->offset); }
void bool_put(Property* p, uint8_t* e, bool v) {
    if (p) bool_set(p, e + p->offset, v);
}
int32_t int_at(Property* p, const uint8_t* e) {
    int32_t v = 0;
    if (p) std::memcpy(&v, e + p->offset, 4);
    return v;
}
void int_put(Property* p, uint8_t* e, int32_t v) {
    if (p) std::memcpy(e + p->offset, &v, 4);
}
float float_at(Property* p, uint8_t* e) {
    float v = 0;
    if (p) std::memcpy(&v, e + p->offset, 4);
    return v;
}
void float_put(Property* p, uint8_t* e, float v) {
    if (p) std::memcpy(e + p->offset, &v, sizeof v);
}
Object* object_at(Property* p, uint8_t* e) {
    Object* v = nullptr;
    if (p) std::memcpy(&v, e + p->offset, sizeof v);
    return v;
}
Name name_at(Property* p, uint8_t* e) {
    Name v;
    if (p) std::memcpy(&v, e + p->offset, sizeof v);
    return v;
}
std::string str_at(Property* p, uint8_t* e) {
    if (!p || p->pk != PropKind::Str) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(e + p->offset));
}

bool has_class(Object* o, Class* c) {
    if (!o || !o->cls || !c) return false;
    for (Class* k = o->cls; k; k = k->super_class())
        if (k == c) return true;
    return false;
}

bool uses_retail_cinematic_handler(const Object* op) {
    if (!retail_extent_enabled() || !op || !op->cls) return false;
    const auto& cls = op->cls->path();
    return cls == "Engine.SeqAct_Teleport" || cls == "Engine.SeqAct_ToggleCinematicMode" ||
           cls == "Engine.SeqAct_AttachToActor";
}

void set_int_field(World& w, Object* o, const char* name, int32_t v) {
    Property* p = w.prop_of(o, name);
    if (p && o->props && p->pk == PropKind::Int) std::memcpy(o->props + p->offset, &v, 4);
}

bool me_receiver(const std::string& cls) {
    return cls == "TdGame.SeqAct_TdInElevator" ||
           cls == "TdGame.SeqAct_DisableLoadFromLastCheckpoint" ||
           cls == "TdGame.SeqAct_TdBlockWhileLoading" ||
           cls == "TdGame.SeqAct_StreamingZone" ||  // names levels for the checkpoints, no Activated of its own
           cls == "Engine.SeqAct_MakeNoise" || cls == "Engine.SeqAct_SetStaticMesh" ||
           cls == "Engine.SeqAct_AIAbortMoveToActor" || cls == "TdGame.SeqAct_SetHeliTarget" ||
           cls == "TdGame.SeqAct_AIFireAt" || cls == "TdGame.SeqAct_AIForceWalking" ||
           cls == "TdGame.SeqAct_AIImmobile" || cls == "TdGame.SeqAct_TdAIStasis" ||
           cls == "TdGame.SeqAct_SetCombatRange" || cls == "TdGame.SeqAct_AIThrowGrenade" ||
           cls == "Engine.SeqAct_SetMaterial" || cls == "Engine.SeqAct_CauseDamage" ||
           cls == "Engine.SeqAct_Toggle" || cls == "Engine.SeqAct_SetSkeletalMesh" ||
           cls == "Engine.SeqAct_SetParticleSysParam" || cls == "Engine.SeqAct_PlayFaceFXAnim" ||
           cls == "Engine.SeqAct_ForceFeedback" || cls == "TdGame.SeqAct_TdPlayerFail" ||
           cls == "TdGame.SeqAct_TdDisableReactionTime" || cls == "TdGame.SeqAct_TdEnableReactionTime" ||
           cls == "TdGame.SeqAct_TdPauseTimer" || cls == "TdGame.SeqAct_TdFallOnBack" ||
           cls == "TdGame.SeqAct_SetHeliSpeed" || cls == "TdGame.SeqAct_AISetSniperBlindAimSpot";
}

bool uses_stock_action_handler(const Object* op, GameProfile profile) {
    if (!op || !op->cls) return false;
    const auto& cls = op->cls->path();
    if (profile == GameProfile::MirrorsEdge && me_receiver(cls)) {
        // Tutorial_LW's pre-existing mesh dispatch is part of the SP00 VM replay.
        return cls != "Engine.SeqAct_SetStaticMesh" || !op->package || op->package->name() != "Tutorial_LW";
    }
    // TdLookAtPoint uses the active input pin to distinguish registration
    // from release. It must run while bHasImpulse is still set.
    if (cls == "Engine.SeqAct_ActivateLOI" || cls == "Engine.SeqAct_DeactivateLOI" ||
        cls == "TdGame.SeqAct_TdActivateLookAtPoint" ||
        cls == "TdGame.SeqAct_TdAiInitiateAttack" ||
        cls == "TdGame.SeqAct_AIHoldFire" ||
        cls == "TdGame.SeqAct_TdAIPerfectAim" ||
        cls == "TdGame.SeqAct_AIReleaseScripting" ||
        cls == "TdGame.SeqAct_TdSetPathLimits" ||
        cls == "TdGame.SeqAct_TdGiveFullReactionEnergy")
        return true;
    if (cls == "AliceGame.SeqAct_ForceResetCamera" ||
        cls == "AliceGame.SeqAct_UpgradeHealth" ||
        cls == "AliceGame.SeqAct_JumpPadGrowing") return true;
    if (retail_extent_enabled() && (cls == "AliceGame.SeqAct_SwitchLand" ||
        cls == "AliceGame.SeqAct_ChangeWonderlandDress" ||
        cls == "AliceGame.SeqAct_BigMemoryCompleted" ||
        cls == "AliceGame.SeqAct_ToggleDoomGameBreakable" ||
        cls == "AliceGame.SeqAct_TriggerBlockPuzzle" ||
        cls == "AliceGame.SeqAct_AssembleBlock")) return true;
    if (uses_retail_cinematic_handler(op)) return true;

    // Preserve the established handlers used by the legacy replay profile.
    if (cls == "Engine.SeqAct_Teleport")
        return op->package && op->package->name() == "Chapter1_W1_VoT_04_S";
    return cls == "Engine.SeqAct_ToggleCinematicMode" && op->package &&
           op->package->name() == "Chapter1_W1_Cin_Shrink";
}

// ---------------------------------------------------------------------------
// Bound Kismet fields. Class layouts are immutable after linking, so the
// property pointers the per-tick sequence scan and the action dispatcher
// resolve by name are looked up once per class. Every VALUE stays live: flags,
// link arrays, variable contents, counts and the InterpData links are read from
// the instance on each access, so script changes are observed immediately.
// The front cache only avoids an unordered_map bucket division per visited
// object on ARM; the owning map keeps every class with its full pointer key.
// ---------------------------------------------------------------------------
#define AMR_KISMET_FIELDS(X)          \
    X(BrushComponent)                 \
    X(bAborted)                 \
    X(bActive)                        \
    X(bAutoActivateOutputLinks)       \
    X(bCallHandler)                   \
    X(bAimToInteract)                 \
    X(bAllowDeadPawns)                \
    X(bContextActionStarted)          \
    X(bDelayActive)                   \
    X(bEnabled)                       \
    X(bHidden)                        \
    X(bIsDoingContextAction)          \
    X(bLatentExecution)               \
    X(bLooping)                       \
    X(bMakeVisibleAfterLoad)          \
    X(bShouldBlockOnLoad)             \
    X(PawnPhysics)                    \
    X(bNewBlockRigidBody)             \
    X(bOpen)                          \
    X(bPlayerOnly)                    \
    X(bPreferController)               \
    X(bResult)                        \
    X(bRegistered)                    \
    X(bStatusIsOk)                    \
    X(bStopped)                       \
    X(bUnloadAllOtherLevels)          \
    X(bUpdateRotation)                \
    X(bUseInstigator)                 \
    X(bValue)                         \
    X(bCollideActors)                 \
    X(bBlockActors)                   \
    X(bGodMode)                       \
    X(bIgnoreEncroachers)             \
    X(ActivateCount)                  \
    X(AutoDisabledIndices)             \
    X(AutoCloseCount)                 \
    X(ActivationTime)                 \
    X(BlockRigidBody)                 \
    X(CollisionType)                  \
    X(CachedPCs)                      \
    X(FadeTime)                       \
    X(FadeTimeRemaining)              \
    X(FadeOpacity)                    \
    X(bPersistFade)                   \
    X(ClassProximityTypes)            \
    X(Controller)                     \
    X(CurrentCloseCount)              \
    X(CurrentIdx)                     \
    X(SwitchDelay)                    \
    X(NextLinkTime)                   \
    X(CurrentContextActor)            \
    X(DefaultValue)                   \
    X(Duration)                       \
    X(EventLinks)                     \
    X(EventName)                      \
    X(ExpectedType)                   \
    X(ExtraDelay)                     \
    X(FindVarName)                    \
    X(FloatValue)                     \
    X(GeneratedEvents)                \
    X(Game)                           \
    X(SpawnedList)                    \
    X(SpawnRate)                      \
    X(SpawnNum)                       \
    X(Remainder)                      \
    X(TotalSpawnNum)                  \
    X(SpawnLocs)                      \
    X(SafeSpawnLocs)                  \
    X(bSpawningActive)                \
    X(Health)                         \
    X(IgnoredClassProximityTypes)     \
    X(IncrementAmount)                \
    X(Index)                          \
    X(IntValue)                       \
    X(Indices)                        \
    X(InputLinks)                     \
    X(Instigator)                     \
    X(InteractDistance)               \
    X(Level)                          \
    X(LevelName)                      \
    X(LevelNames)                     \
    X(Levels)                         \
    X(LinkCount)                      \
    X(MaxTriggerCount)                \
    X(ObjComment)                     \
    X(ObjValue)                       \
    X(Originator)                     \
    X(OutputLinks)                    \
    X(PackageName)                    \
    X(ParentSequence)                 \
    X(Pawn)                           \
    X(PlaySound)                      \
    X(Players)                        \
    X(PlayerIdx)                      \
    X(RemainingTime)                  \
    X(ReTriggerDelay)                 \
    X(SequenceObjects)                \
    X(SoundDuration)                  \
    X(StrValue)                       \
    X(Targets)                        \
    X(TriggerCount)                   \
    X(ValueA)                         \
    X(ValueB)                         \
    X(VarName)                        \
    X(Max)                            \
    X(Min)                            \
    X(VariableLabel)                  \
    X(VariableLinks)

enum KFieldId {
#define AMR_KISMET_ENUM(name) K##name,
    AMR_KISMET_FIELDS(AMR_KISMET_ENUM)
#undef AMR_KISMET_ENUM
    KFieldCount
};
static const char* const kFieldNames[] = {
#define AMR_KISMET_NAME(name) #name,
    AMR_KISMET_FIELDS(AMR_KISMET_NAME)
#undef AMR_KISMET_NAME
};
static_assert(sizeof(kFieldNames) / sizeof(kFieldNames[0]) == size_t(KFieldCount),
              "one name per bound field");

// The per-tick native update dispatcher keys on the exact cooked action class
// (the old chain compared path strings per action per tick).
enum KUpdateKind : uint8_t {
    KindOther, KindDelay, KindMultiLevelStreaming, KindLevelStreaming,
    KindWaitForLevelsVisible, KindPlaySound, KindInterp, KindCameraFade,
    KindChapterpoint, KindActorFactory, KindAIMoveToActor, KindPlayBink, KindTdFade,
    KindCrossFadeMusic, KindTdAIPlayAnimation, KindCrowd, KindDummyFire, KindGrenade, KindDelaySwitch,
    KindForceMips, KindForceGC
};

struct KClassFields {
    Property* fields[KFieldCount]{};
    uint8_t update_kind = KindOther;
    uint32_t ignores_off = 0;  // outputs that fire even if they are switched off
};
std::unordered_map<Class*, KClassFields> g_kismet_classes;
Class* g_kismet_last_class = nullptr;
const KClassFields* g_kismet_last_fields = nullptr;
struct KClassEntry {
    Class* cls = nullptr;
    const KClassFields* fields = nullptr;
};
KClassEntry g_kismet_cache[64];

uint64_t g_kismet_generation = 0;
void kismet_fields_reset();

// The original sets these outputs without a look at bDisabled. One bit for each output.
uint32_t outputs_that_ignore_off(const std::string& path) {
    static const std::unordered_map<std::string, uint32_t> table = {
        {"Engine.SeqCond_CompareFloat", 0x1f},   {"Engine.SeqCond_CompareInt", 0x1f},
        {"Engine.SeqCond_Increment", 0x1f},      {"Engine.SeqCond_IncrementFloat", 0x1f},
        {"Engine.SeqCond_GetServerType", 7},     {"Engine.SeqCond_IsLoggedIn", 3},
        {"Engine.SeqCond_IsSameTeam", 3},        {"Engine.SeqCond_IsInCombat", 3},
        {"Engine.SeqAct_AddFloat", 1},           {"Engine.SeqAct_AddInt", 1},
        {"Engine.SeqAct_SubtractFloat", 1},      {"Engine.SeqAct_SubtractInt", 1},
        {"Engine.SeqAct_MultiplyFloat", 1},      {"Engine.SeqAct_MultiplyInt", 1},
        {"Engine.SeqAct_DivideFloat", 1},        {"Engine.SeqAct_DivideInt", 1},
        {"Engine.SeqAct_CastToFloat", 1},        {"Engine.SeqAct_CastToInt", 1},
        {"Engine.SeqAct_CrossFadeMusicTracks", 1}, {"Engine.SeqAct_AIMoveToActor", 4},
    };
    const auto it = table.find(path);
    return it == table.end() ? 0 : it->second;
}

const KClassFields& kismet_class(Class* cls) {
    // A destroyed linker frees its classes; a later one can reuse those
    // addresses with another layout, so the old bindings must not survive.
    if (g_kismet_generation != class_generation()) kismet_fields_reset();
    if (cls == g_kismet_last_class && g_kismet_last_fields) return *g_kismet_last_fields;
    const uintptr_t key = reinterpret_cast<uintptr_t>(cls);
    KClassEntry& entry = g_kismet_cache[((key >> 4) ^ (key >> 12)) & 63];
    if (entry.cls == cls && entry.fields) {
        g_kismet_last_class = cls;
        g_kismet_last_fields = entry.fields;
        return *g_kismet_last_fields;
    }
    auto it = g_kismet_classes.find(cls);
    if (it == g_kismet_classes.end()) {
        KClassFields fields;
        auto& name_table = names();
        for (int i = 0; i < KFieldCount; ++i)
            fields.fields[i] = cls->find_prop(name_table.make(kFieldNames[i]));
        const std::string path = cls->path();
        fields.ignores_off = outputs_that_ignore_off(path);
        if (path == "Engine.SeqAct_Delay") fields.update_kind = KindDelay;
        else if (path == "Engine.SeqAct_DelaySwitch") fields.update_kind = KindDelaySwitch;
        else if (path == "Engine.SeqAct_ForceGarbageCollection") fields.update_kind = KindForceGC;
        else if (path == "Engine.SeqAct_ForceMaterialMipsResident") fields.update_kind = KindForceMips;
        else if (path == "Engine.SeqAct_MultiLevelStreaming") fields.update_kind = KindMultiLevelStreaming;
        else if (path == "Engine.SeqAct_LevelStreaming") fields.update_kind = KindLevelStreaming;
        else if (path == "Engine.SeqAct_WaitForLevelsVisible") fields.update_kind = KindWaitForLevelsVisible;
        else if (path == "Engine.SeqAct_Interp") fields.update_kind = KindInterp;
        else if (path == "Engine.SeqAct_CameraFade") fields.update_kind = KindCameraFade;
        else if (path == "TdGame.SeqAct_TdDummyWeaponFire") fields.update_kind = KindDummyFire;
        else if (path == "TdGame.SeqAct_AIThrowGrenade") fields.update_kind = KindGrenade;
        else if (path == "TdGame.SeqAct_TdFadeEffect") fields.update_kind = KindTdFade;
        else if (path == "TdGame.SeqAct_TdAIPlayAnimation") fields.update_kind = KindTdAIPlayAnimation;
        else if (path == "AliceGame.SeqAct_Chapterpoint") fields.update_kind = KindChapterpoint;
        else {
            bool actor_factory = false;
            bool ai_move = false;
            bool play_sound = false;
            bool crossfade_music = false;
            for (Class* base = cls; base; base = base->super_class()) {
                const std::string bp = base->path();
                if (bp == "Engine.SeqAct_ActorFactory") actor_factory = true;
                if (bp == "Engine.SeqAct_CrowdSpawner") fields.update_kind = KindCrowd;
                if (bp == "Engine.SeqAct_AIMoveToActor") ai_move = true;
                if (bp == "Engine.SeqAct_PlaySound") play_sound = true;
                if (bp == "Engine.SeqAct_CrossFadeMusicTracks") crossfade_music = true;
            }
            if (actor_factory) fields.update_kind = KindActorFactory;
            else if (ai_move) fields.update_kind = KindAIMoveToActor;
            else if (crossfade_music) fields.update_kind = KindCrossFadeMusic;
            else if (play_sound || path == "AliceGame.SeqAct_Speak") fields.update_kind = KindPlaySound;
            else if (path == "Engine.SeqAct_PlayBinkMovie") fields.update_kind = KindPlayBink;
        }
        it = g_kismet_classes.emplace(cls, fields).first;
    }
    g_kismet_last_class = cls;
    g_kismet_last_fields = &it->second;  // unordered_map references survive rehash.
    entry = KClassEntry{cls, g_kismet_last_fields};
    return *g_kismet_last_fields;
}

// Limit the new ambient population to the campaign chapters that own it.
// Tutorial and Edge share random draws with gameplay and depend on the
// existing action dispatch and actor allocation order.
uint8_t update_kind(Object* op) {
    const auto kind = kismet_class(op->cls).update_kind;
    if (kind == KindCrowd && !crowd_on) return KindOther;
    if (kind == KindCrowd && op->package) {
        const auto& level = op->package->name();
        if (level.rfind("Edge_", 0) == 0 || level.rfind("Tutorial_", 0) == 0) return KindOther;
    }
    return kind;
}

// Clears the bindings; a new world's linker builds new Class objects.
void kismet_fields_reset() {
    g_kismet_last_class = nullptr;
    g_kismet_last_fields = nullptr;
    for (KClassEntry& e : g_kismet_cache) e = KClassEntry{};
    g_kismet_classes.clear();
    g_kismet_generation = class_generation();
}

Property* kprop(Object* o, KFieldId field) {
    return o && o->cls ? kismet_class(o->cls).fields[field] : nullptr;
}
uint8_t* kaddr(Object* o, KFieldId field) {
    Property* p = kprop(o, field);
    return p && o->props ? o->props + p->offset : nullptr;
}
bool kbool(Object* o, KFieldId field) {
    Property* p = kprop(o, field);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}
int32_t kint(Object* o, KFieldId field) {
    uint8_t* a = kaddr(o, field);
    int32_t v = 0;
    if (a) std::memcpy(&v, a, 4);
    return v;
}
float kfloat(Object* o, KFieldId field) {
    uint8_t* a = kaddr(o, field);
    float v = 0;
    if (a) std::memcpy(&v, a, 4);
    return v;
}
uint8_t kbyte(Object* o, KFieldId field) {
    uint8_t* a = kaddr(o, field);
    return a ? *a : 0;
}
Object* kobject(Object* o, KFieldId field) {
    uint8_t* a = kaddr(o, field);
    Object* v = nullptr;
    if (a) std::memcpy(&v, a, sizeof v);
    return v;
}
Name kname(Object* o, KFieldId field) {
    uint8_t* a = kaddr(o, field);
    Name v;
    if (a) std::memcpy(&v, a, sizeof v);
    return v;
}
std::string kstr(Object* o, KFieldId field) {
    Property* p = kprop(o, field);
    if (!p || p->pk != PropKind::Str || !o->props) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset));
}
void kset_bool(Object* o, KFieldId field, bool v) {
    Property* p = kprop(o, field);
    if (p && p->pk == PropKind::Bool && o->props) bool_set(p, o->props + p->offset, v);
}
void kset_object(Object* o, KFieldId field, Object* v) {
    if (uint8_t* a = kaddr(o, field)) {
        std::memcpy(a, &v, sizeof v);
        note_reference(o, v);
    }
}

// The package name a LevelStreaming object loads.
std::string level_package_name(Object* level) {
    if (!level) return {};
    const Name n = kname(level, KPackageName);
    return n.none() ? std::string() : names().str(n);
}

// The "Levels" array of SeqAct_MultiLevelStreaming is an array of
// LevelStreamingNameCombo structs: a stale Level object pointer (None in the
// cooked level) and the LevelName the editor wrote. Return the names.
std::vector<std::string> combo_level_names(Object* op, KFieldId prop_name) {
    std::vector<std::string> out;
    if (!op || !op->props || !op->cls) return out;
    Property* p = kprop(op, prop_name);
    if (!p || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    if (!inner || es <= 0 || !arr->data) return out;
    Struct* st = inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        std::string name;
        Object* level = nullptr;
        if (st) {
            if (Property* lp = st->find_prop(names().make("Level"))) {
                if (lp->pk == PropKind::Object) std::memcpy(&level, e + lp->offset, sizeof level);
            }
            if (Property* np = st->find_prop(names().make("LevelName"))) {
                if (np->pk == PropKind::Name) {
                    Name n;
                    std::memcpy(&n, e + np->offset, sizeof n);
                    if (!n.none()) name = names().str(n);
                }
            }
        } else if (inner->pk == PropKind::Object) {
            std::memcpy(&level, e, sizeof level);
        }
        if (name.empty()) name = level_package_name(level);
        if (!name.empty()) out.push_back(name);
    }
    return out;
}

// SeqAct_LevelStreaming names one level either through the Level object or the
// editor-written LevelName.
std::string single_level_name(Object* op) {
    if (!op) return {};
    Name n = kname(op, KLevelName);
    if (!n.none()) return names().str(n);
    return level_package_name(kobject(op, KLevel));
}

// A plain array<Name> (SeqAct_WaitForLevelsVisible.LevelNames).
std::vector<std::string> name_list(Object* op, KFieldId prop_name) {
    std::vector<std::string> out;
    if (!op || !op->props || !op->cls) return out;
    Property* p = kprop(op, prop_name);
    if (!p || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    if (!inner || inner->pk != PropKind::Name || es <= 0 || !arr->data) return out;
    for (int32_t i = 0; i < arr->num; ++i) {
        Name n;
        std::memcpy(&n, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof n);
        if (!n.none()) out.push_back(names().str(n));
    }
    return out;
}

std::string format_string(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return {};
    return std::string(buf, size_t(n) < sizeof buf ? size_t(n) : sizeof buf - 1);
}

std::vector<int> int_array(Object* o, KFieldId name) {
    std::vector<int> out;
    if (!o || !o->props || !o->cls) return out;
    Property* p = kprop(o, name);
    if (!p || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    if (!inner || inner->pk != PropKind::Int || es <= 0 || !arr->data) return out;
    for (int32_t i = 0; i < arr->num; ++i) {
        int32_t v = 0;
        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), 4);
        out.push_back(v);
    }
    return out;
}

std::vector<Object*> object_array(World& w, Object* o, const char* name) {
    std::vector<Object*> out;
    Property* p = w.prop_of(o, name);
    if (!p || !o || !o->props || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    if (!inner || inner->pk != PropKind::Object || es <= 0 || !arr->data) return out;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof v);
        out.push_back(v);
    }
    return out;
}

// These authored W2 routes are the qualified consumers of actor toggles
// and streaming unload. Keep the legacy London/W1 routes unchanged.
bool action_in_package(const Object* op, const char* package) {
    return op->package && op->package->name() == package;
}

bool w2_multilevel_unload(const Object* op, int input) {
    return input == 1 && action_in_package(op, "Chapter1_W2_P");
}

std::string op_label(Object* op) {
    if (!op) return "None";
    std::string cls = op->cls ? op->cls->path() : "?";
    std::string name = op->name.none() ? std::string() : names().str(op->name);
    std::string label = name.empty() ? cls : cls + " " + name;
    if (Object* parent = kobject(op, KParentSequence))
        if (!parent->name.none()) label += " [" + names().str(parent->name) + "]";
    return label;
}

}  // namespace

// A departure lists the slots it cleared. A later link can fill those holes
// or append objects. Process a little each streaming tick. A lookup finishes
// any outstanding work before observing the first matching live name.
void MusicBankIndex::prepare(const std::vector<Object*>& objects, uint64_t revision,
                             const FreedSlots& freed, size_t budget) {
    if (freed_ < freed.first || freed_ > freed.end() || objects.size() < slots_ ||
        (unload_slow && freed_ != freed.end())) {
        slots_ = word_ = 0;
        banks_.clear();
        holes_.clear();
        freed_ = freed.end();
    }
    if (revision_ != revision) {
        revision_ = revision;
        word_ = 0;
    }
    if (freed_ != freed.end()) {
        // Several departures may name the same slot. Mark it once, even
        // when a second change interrupts an unfinished pass.
        word_ = 0;
        while (budget && freed_ < freed.end()) {
            const auto id = freed.slots[size_t(freed_++ - freed.first)];
            if (id < slots_) holes_[id / 32] |= 1u << (id % 32);
            --budget;
        }
        banks_.erase(std::remove_if(banks_.begin(), banks_.end(), [&](uint32_t id) {
            return holes_[id / 32] & (1u << (id % 32));
        }), banks_.end());
    }
    if (!budget || (word_ == holes_.size() && slots_ == objects.size())) return;
    const Name key{names().find("MusicTrackBank")};
    Class* last = nullptr;
    bool bank = false;
    auto inspect = [&](uint32_t slot) {
        auto* o = objects[slot];
        if (!o) return false;
        ++inspected_;
        if (key.index != UINT32_MAX && o->cls) {
            if (o->cls != last) {
                last = o->cls;
                auto* p = last->find_prop(key);
                bank = p && p->pk == PropKind::Array;
            }
            if (bank) banks_.insert(std::lower_bound(banks_.begin(), banks_.end(), slot), slot);
        }
        return true;
    };
    while (word_ < holes_.size()) {
        auto& mask = holes_[word_];
        const size_t cost = mask ? 32 : 1;
        if (budget < cost) return;
        budget -= cost;
        for (auto bits = mask; bits; bits &= bits - 1) {
            const auto bit = __builtin_ctz(bits);
            if (inspect(uint32_t(word_ * 32 + bit))) mask &= ~(1u << bit);
        }
        ++word_;
    }
    const size_t end = slots_ + std::min(budget, objects.size() - slots_);
    holes_.resize((end + 31) / 32);
    for (; slots_ < end; ++slots_)
        if (!inspect(uint32_t(slots_))) holes_[slots_ / 32] |= 1u << (slots_ % 32);
    word_ = holes_.size();
}

Object* MusicBankIndex::find(const std::vector<Object*>& objects, uint64_t revision,
                              const FreedSlots& freed, Name wanted) {
    prepare(objects, revision, freed);
    const Name key{names().find("VarName")};
    if (key.index == UINT32_MAX) return nullptr;
    for (uint32_t slot : banks_) {
        auto* o = objects[slot];
        if (!o || !o->props || !o->cls) continue;
        auto* p = o->cls->find_prop(key);
        if (!p || p->pk != PropKind::Name) continue;
        Name value;
        std::memcpy(&value, o->props + p->offset, sizeof value);
        if (value == wanted) return o;
    }
    return nullptr;
}

void Kismet::prepare_music_banks(size_t budget) {
    music_banks_.prepare(lk_.objects(), lk_.binding_revision(), lk_.freed_slots(), budget);
}

Kismet::Kismet(Linker& lk, Vm& vm, World& world) : lk_(lk), vm_(vm), world_(world) {
    bind();
    matinee_ = std::make_unique<Matinee>(lk_, vm_, world_, *this);
}
Kismet::~Kismet() {
    if (bink_owner_) release_bink(bink_owner_);
}

void Kismet::set_bink_backend(BinkMovieBackend* backend) {
    if (bink_owner_) release_bink(bink_owner_);
    bink_backend_ = backend;
}

void Kismet::release_bink(Object* op) {
    if (bink_owner_ != op) return;
    if (bink_backend_) bink_backend_->stop();
    world_.set_bool(op, "bIsPlaying", false);
    bink_owner_ = nullptr;
}

void Kismet::update_bink(Object* op, bool* finished) {
    auto it = bink_actions_.find(op);
    if (it == bink_actions_.end()) { *finished = true; return; }
    auto& action = it->second;
    const bool play = std::exchange(action.play, false);
    const bool stop = std::exchange(action.stop, false);
    if (bink_owner_ != op) {
        if (!play || !bink_backend_ || bink_owner_ || !bink_backend_->start(action.movie)) {
            *finished = true;
            return;
        }
        if (auto* player = world_.local_player()) {
            world_.event_parms(player->controller(), "OnBinkPlay", [&](Function* fn, uint8_t* parms) {
                auto* name = fn->find_prop(names().make("MovieName"));
                if (name && name->pk == PropKind::Str)
                    str_set(*reinterpret_cast<ScriptArray*>(parms + name->offset), action.movie);
            });
        }
        bink_owner_ = op;
        world_.set_bool(op, "bIsPlaying", true);
    } else if (!bink_backend_ || !bink_backend_->playing()) {
        world_.set_bool(op, "bIsPlaying", false);
        bink_owner_ = nullptr;
        return;
    }
    if ((stop || bink_skip_requested_) && world_.get_bool(op, "bSkippable")) {
        action.skipped = true;
        bink_skip_requested_ = false;
        release_bink(op);
        *finished = true;
    }
}

void Kismet::bind() {
    gfx_open_class_ = lk_.find_class("GFxUI.GFxAction_OpenMovie");
    gfx_event_class_ = lk_.find_class("GFxUI.GFxEvent_FsCommand");
    kismet_fields_reset();
    seq_class_ = lk_.find_class("Engine.Sequence");
    seq_op_class_ = lk_.find_class("Engine.SequenceOp");
    seq_obj_class_ = lk_.find_class("Engine.SequenceObject");
    seq_event_class_ = lk_.find_class("Engine.SequenceEvent");
    remote_event_class_ = lk_.find_class("Engine.SeqEvent_RemoteEvent");
    sequence_activated_class_ = lk_.find_class("Engine.SeqEvent_SequenceActivated");
    seq_var_class_ = lk_.find_class("Engine.SequenceVariable");
    seq_var_object_class_ = lk_.find_class("Engine.SeqVar_Object");
    seq_var_external_class_ = lk_.find_class("Engine.SeqVar_External");
    if (lk_.profile() == GameProfile::MirrorsEdge) seq_var_list_class_ = lk_.find_class("Engine.SeqVar_ObjectList");
    seq_action_class_ = lk_.find_class("Engine.SequenceAction");
    ui_action_class_ = lk_.find_class("Engine.UIAction");
    latent_class_ = lk_.find_class("Engine.SeqAct_Latent");
    interp_class_ = lk_.find_class("Engine.SeqAct_Interp");
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        td_used_class_ = lk_.find_class("TdGame.SeqEvent_TdUsed");
        into_cutscene_class_ = lk_.find_class("TdGame.SeqAct_TdIntoCutscene");
    }
    touch_class_ = lk_.find_class("Engine.SeqEvent_Touch");
    controller_class_ = lk_.find_class("Engine.Controller");
    death_event_class_ = lk_.find_class("Engine.SeqEvent_Death");
    destroyed_event_class_ = lk_.find_class("Engine.SeqEvent_Destroyed");
    delay_class_ = lk_.find_class("Engine.SeqAct_Delay");
    checkpoint_class_ = lk_.find_class("AliceGame.SeqAct_Checkpoint");

    Struct* op = seq_op_class_;
    n_.ol_links = prop_of(op, "OutputLinks");
    n_.out_link = struct_of_array(n_.ol_links);
    n_.ol_desc = prop_of(n_.out_link, "LinkDesc");
    n_.ol_impulse = prop_of(n_.out_link, "bHasImpulse");
    n_.ol_disabled = prop_of(n_.out_link, "bDisabled");
    n_.ol_disabled_pig = prop_of(n_.out_link, "bDisabledPIG");
    n_.ol_delay = prop_of(n_.out_link, "ActivateDelay");
    n_.ol_linked_op = prop_of(n_.out_link, "LinkedOp");
    n_.out_links_list = prop_of(n_.out_link, "Links");
    n_.out_input = struct_of_array(n_.out_links_list);
    n_.oi_op = prop_of(n_.out_input, "LinkedOp");
    n_.oi_input = prop_of(n_.out_input, "InputLinkIdx");
    n_.il_desc = prop_of(struct_of_array(prop_of(op, "InputLinks")), "LinkDesc");
    n_.in_link = struct_of_array(prop_of(op, "InputLinks"));
    n_.il_impulse = prop_of(n_.in_link, "bHasImpulse");
    n_.il_queued = prop_of(n_.in_link, "QueuedActivations");
    n_.il_disabled = prop_of(n_.in_link, "bDisabled");
    n_.il_op = prop_of(n_.in_link, "LinkedOp");
    n_.il_delay = prop_of(n_.in_link, "ActivateDelay");
    n_.var_link = struct_of_array(prop_of(op, "VariableLinks"));
    n_.vl_type = prop_of(n_.var_link, "ExpectedType");
    n_.vl_vars = prop_of(n_.var_link, "LinkedVariables");
    n_.vl_desc = prop_of(n_.var_link, "LinkDesc");
    n_.vl_var = prop_of(n_.var_link, "LinkVar");
    n_.vl_prop = prop_of(n_.var_link, "PropertyName");
    n_.vl_write = prop_of(n_.var_link, "bWriteable");
    n_.ev_link = struct_of_array(prop_of(op, "EventLinks"));
    n_.el_events = prop_of(n_.ev_link, "LinkedEvents");
    n_.queued = struct_of_array(prop_of(seq_class_, "QueuedActivations"));
    n_.q_event = prop_of(n_.queued, "ActivatedEvent");
    n_.q_originator = prop_of(n_.queued, "InOriginator");
    n_.q_instigator = prop_of(n_.queued, "InInstigator");
    n_.q_indices = prop_of(n_.queued, "ActivateIndices");
    n_.q_push = prop_of(n_.queued, "bPushTop");
    n_.activate = struct_of_array(prop_of(seq_class_, "ActiveSequenceOps"));
    n_.a_activator = prop_of(n_.activate, "ActivatorOp");
    n_.a_op = prop_of(n_.activate, "Op");
    n_.a_input = prop_of(n_.activate, "InputIdx");
    n_.a_delay = prop_of(n_.activate, "RemainingDelay");
}

bool Kismet::is_a(Object* o, Class* c) const { return has_class(o, c); }
bool Kismet::latent(Object* op) const { return is_a(op, latent_class_); }

[[gnu::noinline]] const Kismet::SequenceObjects* Kismet::sequence_entries(Object* seq) const {
    auto it = objects_of_.find(seq);
    return it == objects_of_.end() ? nullptr : &it->second;
}

[[gnu::noinline]] const std::vector<Object*>& Kismet::sequence_objects(Object* seq) const {
    static const std::vector<Object*> empty;
    const auto* entries = sequence_entries(seq);
    return entries ? entries->objects : empty;
}

bool Kismet::find_event(const std::string& name, Object** out) {
    auto it = remote_events_.find(name);
    if (it == remote_events_.end() || it->second.empty()) return false;
    if (out) *out = it->second.front();
    return true;
}

void Kismet::trace(const std::string& text) {
    if (!trace_on_) return;
    // ME_KISMET_TRACE_LINES: the trace of a whole route holds more.
    static const char* const asked = std::getenv("ME_KISMET_TRACE_LINES");
    static const size_t most = asked ? size_t(std::atoll(asked)) : kTraceLineLimit;
    if (trace_lines_.size() < most) trace_lines_.emplace_back(frame_, text);
}

void Kismet::stop(Object* op, const std::string& why) {
    const std::string cls = op && op->cls ? op->cls->path() : "?";
    ++stops_[cls][why];
}

void Kismet::log_once(const std::string& key, const std::string& text) {
    if (log_once_[key]++ == 0) log_.push_back(text);
}

size_t Kismet::latent_count() const {
    size_t n = 0;
    for (const auto& kv : active_ops_) n += kv.second.size();
    return n;
}

// ---------------------------------------------------------------------------
// Discovery and USequence::Initialize
// ---------------------------------------------------------------------------
void Kismet::discover(const std::vector<std::string>& packages) {
    std::set<std::string> pkgs(packages.begin(), packages.end());
    if (pkgs.empty()) {
        if (world_.world_info() && world_.world_info()->package)
            pkgs.insert(world_.world_info()->package->name());
        for (Object* a : world_.actors())
            if (a && a->package) pkgs.insert(a->package->name());
    }
    if (!seq_class_) return;
    for (Object* o : lk_.objects()) {
        if (!o || o->kind != ObjKind::Object || !o->props || !o->package) continue;
        if (!pkgs.count(o->package->name())) continue;
        if (!o->is_a(seq_class_)) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        // PC packages also export prefab graphs and UI sequence subclasses.
        // Match start_level: only graphs owned by an adopted level run here.
        if (lk_.profile() == GameProfile::MirrorsEdge && !world_.level_associated(graph_owner(o))) continue;
        sequences_.push_back(o);
    }
    for (Object* s : sequences_) collect_objects(s);
    for (Object* s : sequences_)
        if (!kobject(s, KParentSequence)) roots_.push_back(s);
    if (roots_.empty() && !sequences_.empty()) roots_.push_back(sequences_.front());
}

Object* Kismet::graph_owner(const Object* seq) const {
    Object* owner = seq->outer;
    while (owner && owner->is_a(seq_class_)) owner = owner->outer;
    return owner;
}

Object* Kismet::sequence_of(Object* obj) const {
    if (!obj) return nullptr;
    if (obj->is_a(seq_class_)) return obj;
    if (Object* p = kobject(obj, KParentSequence)) return p;
    for (Object* o = obj->outer; o; o = o->outer)
        if (o->is_a(seq_class_)) return o;
    return nullptr;
}

Object* Kismet::game_sequence(const Object* world_info) const {
    // The persistent WorldInfo lives in the level that owns the game sequence.
    // The first discovered root may instead belong to a startup sublevel.
    const Object* level = world_info ? world_info->outer : nullptr;
    if (!level) return nullptr;
    for (Object* root : roots_)
        if (root->outer == level) return root;
    return nullptr;
}

namespace {
void object_array_add_unique(Object* owner, const char* name, Object* value);
std::vector<Object*> object_array_values(Object* owner, const char* name);
bool object_array_remove(Object* owner, const char* name, Object* value);
}  // namespace

// UWorld::AddToWorld appends the root of a streamed level to the objects of
// the persistent root. Script walks that array: Sequence.Reset after a death
// would otherwise leave the consumed events of the streamed levels consumed.
// The runtime keeps ticking these roots by itself, from its own lists.
void Kismet::list_streamed_root(Object* root) {
    if (lk_.profile() != GameProfile::MirrorsEdge) return;
    Object* game = game_sequence(world_.world_info());
    if (!game || root == game || !root->outer || root->outer->cls != game->outer->cls) return;
    root_arrival_.try_emplace(root, frame_);
    object_array_add_unique(game, "SequenceObjects", root);
}

bool Kismet::new_root(Object* root) const {
    const auto it = root_arrival_.find(root);
    return it != root_arrival_.end() && it->second == frame_;
}

void Kismet::leave_new_levels_out(bool out) {
    if (out == new_levels_out_) return;
    new_levels_out_ = out;
    Object* game = game_sequence(world_.world_info());
    for (Object* root : roots_) {
        if (!new_root(root)) continue;
        if (out) object_array_remove(game, "SequenceObjects", root);
        else list_streamed_root(root);
    }
}

void Kismet::end_persistent_work() {
    const auto* persistent = world_.world_info()->package;
    for (auto& [seq, running] : active_ops_) {
        if (seq->package != persistent) continue;
        running.erase(std::remove_if(running.begin(), running.end(), [&](const ActiveOp& action) {
            if (!action.op) return true;
            const auto kind = update_kind(action.op);
            if (kind != KindDelay && kind != KindMultiLevelStreaming && kind != KindLevelStreaming) return false;
            trace("f" + std::to_string(frame_) + " end unfinished " + op_label(action.op));
            if (kind == KindDelay) kset_bool(action.op, KbDelayActive, false);
            kset_bool(action.op, KbActive, false);
            return true;
        }), running.end());
    }
    delayed_inputs_.erase(std::remove_if(delayed_inputs_.begin(), delayed_inputs_.end(), [&](const DelayedInput& input) {
        return input.target->package == persistent;
    }), delayed_inputs_.end());
    // An event that came after the last tick waits here, not on its links.
    for (auto& [seq, chain] : chains_) {
        if (seq->package != persistent) continue;
        for (const auto& waiting : chain)
            for (int i = 0; waiting.op && i < 64; ++i) {
                // The Reset of a Matinee has set its Stop to end it, see KindInterp: that one stays.
                if (!(waiting.inputs >> i & 1) || (i == 2 && update_kind(waiting.op) == KindInterp)) continue;
                if (uint8_t* link = input_link(waiting.op, i)) bool_put(n_.il_impulse, link, false);
            }
        chain.clear();
    }
    queued_events_.erase(std::remove_if(queued_events_.begin(), queued_events_.end(), [&](const QueuedEvent& late) {
        return late.event->package == persistent;
    }), queued_events_.end());
    for (Object* seq : sequences_) {
        if (seq->package != persistent) continue;
        for (const auto& output : objects_of_[seq].outputs) {
            if (!output.op->props) continue;
            const auto* links = reinterpret_cast<const ScriptArray*>(output.op->props + output.offset);
            for (int32_t i = 0; links->data && i < links->num; ++i)
                bool_put(n_.ol_impulse, static_cast<uint8_t*>(links->data) + size_t(i) * size_t(output.stride), false);
        }
    }
}

void Kismet::forget_spent_touches(const std::vector<std::string>& packages) {
    for (auto it = spent_movie_touches_.begin(); it != spent_movie_touches_.end();) {
        const auto package = it->substr(0, it->find('.'));
        if (std::find(packages.begin(), packages.end(), package) != packages.end()) it = spent_movie_touches_.erase(it);
        else ++it;
    }
}

std::vector<Object*> Kismet::find_seq_objects_by_class(Object* seq, Class* cls,
                                                       bool recursive) const {
    if (!seq) return {};
    std::vector<Object*> streamed_roots;
    if (seq == game_sequence(world_.world_info())) {
        for (Object* root : roots_) {
            if (!root->outer || root->outer == seq->outer ||
                root->outer->cls != seq->outer->cls || (new_levels_out_ && new_root(root))) continue;
            if (const Streaming* streaming = streaming_instance(); root->package && streaming) {
                const auto& package = root->package->name();
                if (streaming->has_level(package) && !streaming->level_visible(package)) continue;
            }
            streamed_roots.push_back(root);
        }
    }

    // Streamed roots are children of the game sequence for lookup. Kismet
    // still owns and ticks them separately so load and unload keep their
    // existing lifecycle.
    std::vector<Object*> found;
    std::unordered_set<Object*> visited;
    const auto visit = [&](const auto& visit, Object* current) -> void {
        if (!visited.insert(current).second) return;
        const auto& objects = sequence_objects(current);
        for (Object* obj : objects)
            if (obj && (!cls || obj->is_a(cls))) found.push_back(obj);
        if (current == seq) {
            for (Object* root : streamed_roots)
                if (!cls || root->is_a(cls)) found.push_back(root);
        }
        if (!recursive) return;
        for (Object* obj : objects)
            if (obj && obj->is_a(seq_class_)) visit(visit, obj);
        if (current == seq)
            for (Object* root : streamed_roots) visit(visit, root);
    };
    visit(visit, seq);
    return found;
}

void Kismet::register_event(Object* ev) {
    if (!ev || !ev->is_a(seq_event_class_)) return;
    events_.push_back(ev);
    if (is_a(ev, death_event_class_) || is_a(ev, destroyed_event_class_)) ending_events_.push_back(ev);
    if (is_a(ev, gfx_event_class_))
        if (Object* movie = world_.get_object(ev, "Movie")) ui_events_[movie].push_back(ev);
    world_.event(ev, "RegisterEvent");
    kset_bool(ev, KbRegistered, true);
    Object* originator = kobject(ev, KOriginator);
    if (originator) {
        if (touch_class_ && ev->is_a(touch_class_)) {
            if (!spent_movie_touches_.empty() && kint(ev, KMaxTriggerCount) == 1 &&
                spent_movie_touches_.count(ev->path())) {
                const int32_t once = 1;
                if (auto* count = kaddr(ev, KTriggerCount)) std::memcpy(count, &once, sizeof once);
            }
            // The actor touch pass calls the touch check itself (CheckTouchActivate
            // with its player-only/proximity rules); the event is not put in the
            // actor's GeneratedEvents so the script Trigger.Touch path cannot
            // fire it a second time.
            auto& contacts = touch_events_[originator];
            if (contacts.empty() && apt::is_a(originator, "InterpActor")) touch_movers_.push_back(originator);
            contacts.push_back(ev);
        } else {
            // Every other event is found by the actor's own TriggerEventClass
            // -> FindEventsOfClass -> ActivateEventClass path, which iterates
            // the originator's GeneratedEvents array.
            Property* p = originator->cls ? kprop(originator, KGeneratedEvents)
                                          : nullptr;
            if (p && p->pk == PropKind::Array && originator->props) {
                Property* inner = prop_inner(p);
                const int32_t es = inner ? prop_element_stride(inner) : 0;
                auto* arr = reinterpret_cast<ScriptArray*>(originator->props + p->offset);
                if (inner && inner->pk == PropKind::Object && es > 0) {
                    bool present = false;
                    for (int32_t i = 0; arr->data && i < arr->num; ++i) {
                        Object* e = nullptr;
                        std::memcpy(&e, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                                    sizeof e);
                        present |= (e == ev);
                    }
                    if (!present) {
                        const int32_t at = arr->num;
                        array_resize(*arr, at + 1, es);
                        std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(at) * size_t(es),
                                    &ev, sizeof ev);
                        note_reference(originator, ev);
                    }
                }
            }
        }
    }
    if (is_a(ev, remote_event_class_)) {
        Name en = kname(ev, KEventName);
        if (!en.none()) remote_events_[names().str(en)].push_back(ev);
    }
    if (trace_on_) trace("f" + std::to_string(frame_) + " register " + op_label(ev));
}

void Kismet::init_sequence(Object* seq) {
    if (!seq || initialized_seq_[seq]) return;
    initialized_seq_[seq] = true;
    for (Object* obj : objects_of_[seq].objects) {
        if (!obj) continue;
        if (obj->is_a(seq_event_class_)) {
            register_event(obj);
        } else if (obj->is_a(seq_class_)) {
            if (!objects_of_.count(obj)) collect_objects(obj);
            init_sequence(obj);
        }
    }
    kset_bool(seq, KbActive, !kobject(seq, KParentSequence));
    if (world_.checkpoint_runtime) checkpoint_baseline(seq);
}

[[gnu::noinline]] Kismet::SequenceObjects::~SequenceObjects() = default;

void Kismet::SequenceObjects::append(Object* op, Class* variable_class) {
    objects.push_back(op);
    if (op->is_a(variable_class)) variables.push_back(op);
    // Keep only class layout here. Re-read the live array header and its
    // impulse bits because scripts and checkpoint reloads can replace them.
    Property* p = kprop(op, KOutputLinks);
    if (!p || p->pk != PropKind::Array) return;
    const int32_t stride = stride_of(p);
    if (stride > 0) outputs.push_back({op, p->offset, stride});
}

[[gnu::cold]] void Kismet::append_event(Object* seq, Object* dup) {
    objects_of_[seq].append(dup, seq_var_class_);
    ++output_epoch_;
    // USequence::AddSequenceObject also appends the SequenceObjects
    // property, so serialized level state lists the duplicate.
    if (Property* sop = kprop(seq, KSequenceObjects);
        sop && sop->pk == PropKind::Array && seq->props) {
        Property* inner = prop_inner(sop);
        const int32_t ses = inner ? prop_element_stride(inner) : 0;
        auto* sarr = reinterpret_cast<ScriptArray*>(seq->props + sop->offset);
        if (inner && ses > 0) {
            const int32_t at = sarr->num;
            array_resize(*sarr, at + 1, ses);
            std::memcpy(static_cast<uint8_t*>(sarr->data) + size_t(at) * size_t(ses),
                        &dup, sizeof dup);
            note_reference(seq, dup);
        }
    }
}

void Kismet::collect_objects(Object* s) {
    schedule_dirty_ = true;
    auto& entries = objects_of_[s];
    entries.objects.clear();
    entries.variables.clear();
    entries.outputs.clear();
    if (!s || !s->props) return;
    Property* p = kprop(s, KSequenceObjects);
    if (p && p->pk == PropKind::Array) {
        auto* arr = reinterpret_cast<ScriptArray*>(s->props + p->offset);
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* op = nullptr;
            std::memcpy(&op, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof op);
            if (op) entries.append(op, seq_var_class_);
        }
    }
}

bool Kismet::adopt_sequence(Object* seq, std::string* err) {
    if (!seq || !seq->props || !seq->is_a(seq_class_)) {
        if (err) *err = "not an Engine.Sequence instance";
        return false;
    }
    sequences_.push_back(seq);
    roots_.push_back(seq);
    collect_objects(seq);
    // Hand-built roots: the nested sequences are not in the level package scan,
    // so collect them here or their objects never reach the per-tick loop.
    for (size_t at = 0; at < sequences_.size(); ++at) {
        Object* s = sequences_[at];
        for (Object* obj : objects_of_[s].objects)
            if (obj && obj->is_a(seq_class_) &&
                std::find(sequences_.begin(), sequences_.end(), obj) == sequences_.end()) {
                collect_objects(obj);
                sequences_.push_back(obj);
            }
    }
    init_sequence(seq);
    initialized_ = true;
    return true;
}

bool Kismet::initialize(const std::vector<std::string>& level_packages, std::string* err) {
    if (initialized_) return true;
    if (!seq_class_) {
        if (err) *err = "Engine.Sequence not loaded";
        return false;
    }
    discover(level_packages);
    if (roots_.empty()) {
        if (err) *err = "no Engine.Sequence in the level packages";
        return false;
    }
    for (Object* root : roots_) list_streamed_root(root);
    for (Object* root : roots_) init_sequence(root);
    initialized_ = true;
    return true;
}

void Kismet::start_level(Object* level, bool beginning) {
    if (!level || !level->package || !seq_class_) return;
    std::vector<Object*> added;
    for (Object* o : lk_.objects()) {
        if (!o || !o->props || !o->cls || o->kind != ObjKind::Object ||
            (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) || !o->is_a(seq_class_)) continue;
        Object* outer = o->outer;
        while (outer && outer != level) outer = outer->outer;
        if (outer != level || initialized_seq_[o]) continue;
        sequences_.push_back(o); added.push_back(o);
    }
    for (Object* s : added) collect_objects(s);
    for (Object* s : added) if (!kobject(s, KParentSequence)) roots_.push_back(s);
    for (Object* root : roots_) list_streamed_root(root);
    for (Object* s : added) init_sequence(s);
    initialized_ = true;
    Object* wi = world_.world_info(); Object* game = wi ? kobject(wi, KGame) : nullptr;
    for (Object* s : added) {
        if (checkpoint_boot_ || kobject(s, KParentSequence)) continue;
        if (beginning && wi && level == wi->outer) fire_chapter_loaded(s, wi, game);
        fire_level_loaded(s, wi, game, beginning);
    }
}

void Kismet::level_start() {
    if (!initialized_ || level_started_) return;
    level_started_ = true;
    Object* wi = world_.world_info();
    Object* game = wi ? kobject(wi, KGame) : nullptr;
    if (!checkpoint_boot_) {
        for (Object* root : roots_) {
            if (wi && root->outer == wi->outer) fire_chapter_loaded(root, wi, game);
            fire_level_loaded(root, wi, game, true);
        }
    }
}

// AWorldInfo::NotifyMatchStarted (0x00c108f0) asks the sequences of every level of the world.
void Kismet::match_started(bool startup, bool beginning, const std::vector<std::string>* only) {
    if (!initialized_) return;
    Class* first = startup ? lk_.find_class("Engine.SeqEvent_LevelStartup") : nullptr;
    Class* second = beginning ? lk_.find_class("Engine.SeqEvent_LevelBeginning") : nullptr;
    if (!first && !second) return;
    match_sequences_ = 0;
    const auto roots = roots_;
    for (Object* root : roots) {
        if (!world_.level_associated(graph_owner(root))) continue;
        if (only && std::find(only->begin(), only->end(), root->package->name()) == only->end()) continue;
        fire_match_started(root, first, second);
    }
}

// 0x00e37ae0: the nested sequences first, then the events of this one, each from the world and without an instigator.
void Kismet::fire_match_started(Object* seq, Class* startup, Class* beginning) {
    ++match_sequences_;
    const auto& objects = sequence_objects(seq);
    for (Object* nested : objects)
        if (has_class(nested, seq_class_)) fire_match_started(nested, startup, beginning);
    for (Object* event : objects)
        for (Class* wanted : {startup, beginning})
            if (wanted && has_class(event, wanted)) check_activate(event, world_.world_info(), nullptr, nullptr, false);
}

void Kismet::fire_chapter_loaded(Object* seq, Object* wi, Object* game) {
    const int chapter = world_.chapter_arrival();
    if (chapter < 0) return;
    auto* cls = lk_.find_class("Engine.SeqEvent_ChapterPointLoaded");
    if (!cls) return;
    const auto fire_local = [&](Object* sequence) {
        for (Object* ev : sequence_objects(sequence))
            if (has_class(ev, cls) && world_.get_byte(ev, "PostLoadedChapter") == chapter)
                activate_event(ev, wi, game);
    };
    // Sequence.BeginPlay makes two passes: this sequence, then its direct
    // subsequences. Ordinary LevelLoaded recursion is independent.
    fire_local(seq);
    for (Object* child : sequence_objects(seq))
        if (has_class(child, seq_class_)) fire_local(child);
}

// Walks a sequence and its nested sequences and checks every
// SeqEvent_LevelLoaded. AWorldInfo::NotifyMatchStarted passes "loaded and
// visible" (0) at every load and "beginning of level" (1) on a new game; a
// sublevel loaded by streaming only gets 0.
void Kismet::fire_level_loaded(Object* seq, Object* wi, Object* game, bool beginning) {
    if (!seq) return;
    for (Object* ev : objects_of_[seq].objects) {
        if (!ev) continue;
        if (ev->is_a(seq_event_class_)) {
            const std::string cls = ev->cls ? ev->cls->path() : "";
            if (cls != "Engine.SeqEvent_LevelLoaded") continue;
            if (host_trace) std::fprintf(stderr,"DW_HOST\tLevelLoaded\t%s\n",ev->path().c_str());
            std::vector<int> indices{0};
            if (beginning) indices.push_back(1);
            activate_event(ev, wi, game, &indices);
        } else if (ev->is_a(seq_class_)) {
            fire_level_loaded(ev, wi, game, beginning);
        }
    }
}

size_t Kismet::add_level_package(const std::string& package,
                                 const std::vector<Object*>& objects) {
    if (!initialized_ || !seq_class_) return 0;
    // UWorld::AddToWorld (0x00b84e51) starts the GameSequences of the level and
    // nothing else of its package. A prefab keeps its graph as a template; the
    // level has a copy for each prefab that stands in it.
    const Class* level = lk_.profile() == GameProfile::MirrorsEdge ? lk_.find_class("Engine.Level") : nullptr;
    std::vector<Object*> added;
    for (Object* o : objects) {
        if (!o || o->kind != ObjKind::Object || !o->props) continue;
        if (!o->is_a(seq_class_)) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        if (level) {
            const Object* owner = graph_owner(o);
            if (!owner || owner->cls != level) continue;
        }
        if (initialized_seq_[o]) continue;
        sequences_.push_back(o);
        added.push_back(o);
    }
    for (Object* s : added) collect_objects(s);
    for (Object* s : added)
        if (!kobject(s, KParentSequence)) roots_.push_back(s);
    for (Object* root : roots_) list_streamed_root(root);
    for (Object* s : added) init_sequence(s);
    Object* wi = world_.world_info();
    Object* game = wi ? kobject(wi, KGame) : nullptr;
    for (Object* s : added)
        if (!kobject(s, KParentSequence)) fire_level_loaded(s, wi, game, false);
    if (!added.empty())
        log_once("stream:" + package,
                 "Kismet: added " + std::to_string(added.size()) + " sequence(s) and their events "
                 "from streamed level " + package);
    return added.size();
}

// ---------------------------------------------------------------------------
// Link activation
// ---------------------------------------------------------------------------
bool Kismet::fire_output(Object* op, int index) {
    if (!op || !op->props || index < 0) return false;
    Property* p = kprop(op, KOutputLinks);
    if (!p || p->pk != PropKind::Array) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    if (!arr->data || es <= 0 || index >= arr->num) return false;
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
    if (bool_at(n_.ol_disabled, e) &&
        !(lk_.profile() == GameProfile::MirrorsEdge && kismet_class(op->cls).ignores_off >> index & 1))
        return false;
    bool_put(n_.ol_impulse, e, true);
    ++output_epoch_;
    if (chained() && op != executing_) {
        // A running action sends its outputs with its next update.
        Object* seq = op->is_a(seq_class_) ? kobject(op, KParentSequence) : sequence_of(op);
        if (seq && !running(seq, op)) queue_op(seq, op, -1, false);
    }
    return true;
}

uint8_t* Kismet::input_link(Object* op, int index) const {
    if (!op || !op->props || index < 0) return nullptr;
    Property* p = kprop(op, KInputLinks);
    if (!p || p->pk != PropKind::Array) return nullptr;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t stride = stride_of(p);
    if (!arr->data || stride <= 0 || index >= arr->num) return nullptr;
    return static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(stride);
}

class Kismet::OpClock {
public:
    OpClock(Kismet& kismet, Object* op, int input)
        : kismet_(kismet), op_(kismet.slow_op_us < 0 ? nullptr : op), input_(input) {
        if (!op_) return;
        outer_ = std::exchange(kismet_.inner_ops_us_, 0);
        start_ = engine_clock_us();
    }
    ~OpClock() {
        if (!op_) return;
        const uint64_t all = engine_clock_us() - start_, own = all - std::min(all, kismet_.inner_ops_us_);
        kismet_.inner_ops_us_ = outer_ + all;
        if (int64_t(own) >= kismet_.slow_op_us && kismet_.slow_ops_.size() < 32)
            kismet_.slow_ops_.push_back({op_->path(), input_, uint32_t(own)});
    }
    OpClock(const OpClock&) = delete;
    OpClock& operator=(const OpClock&) = delete;
private:
    Kismet& kismet_;
    Object* op_;
    int input_;
    uint64_t outer_ = 0, start_ = 0;
};

void Kismet::process_impulses(SequenceObjects& entries) {
    // Activating AttachToEvent can append to the sequence and reallocate
    // this vector. Scan the original entries without retaining an iterator.
    const auto& outputs = entries.outputs;
    const size_t count = outputs.size();
    const std::function<void(Object*, int)> direct = [&](Object* op, int input) { activate_input(op, input); };
    for (size_t index = 0; index < count; ++index) {
        const auto output = outputs[index];
        if (!output.op->props) continue;
        if (perf::on) perf::bump(perf::kKismetScan);
        take_outputs(output.op, output.offset, output.stride, direct);
    }
}

// The impulses that wait on the outputs of an action: delayed links join the
// list of delays, the others go to `direct` in the order of the links.
void Kismet::take_outputs(Object* op, int32_t offset, int32_t stride,
                          const std::function<void(Object*, int)>& direct) {
    const auto* arr = reinterpret_cast<const ScriptArray*>(op->props + offset);
    for (int32_t i = 0; arr->data && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(stride);
        if (!bool_at(n_.ol_impulse, e)) continue;
        bool_put(n_.ol_impulse, e, false);
        const std::string desc = str_at(n_.ol_desc, e);
        Property* linksp = n_.out_links_list;
        // A direct activation can rewrite the links or recurse. Keep the
        // snapshot in this invocation, in the original order.
        struct Link { Object* target; int input; };
        Link local[4];
        std::vector<Link> overflow;
        size_t count = 0;
        if (linksp) {
            auto* links = reinterpret_cast<ScriptArray*>(e + linksp->offset);
            const int32_t les = stride_of(linksp);
            for (int32_t k = 0; links->data && les > 0 && k < links->num; ++k) {
                uint8_t* le = static_cast<uint8_t*>(links->data) + size_t(k) * size_t(les);
                Object* t = object_at(n_.oi_op, le);
                if (!t) continue;
                const Link link{t, int_at(n_.oi_input, le)};
                if (count < std::size(local)) local[count] = link;
                else overflow.push_back(link);
                ++count;
            }
        }
        const float output_delay = float_at(n_.ol_delay, e);
        if (!count) {
            if (trace_on_) trace("f" + std::to_string(frame_) + " out " + op_label(op) + " [" +
                  std::to_string(i) + "] \"" + desc + "\" (no linked op)");
            stop(op, "output \"" + desc + "\" has no linked op");
            continue;
        }
        for (size_t k = 0; k < count; ++k) {
            const auto& link = k < std::size(local) ? local[k] : overflow[k - std::size(local)];
            if (trace_on_) trace("f" + std::to_string(frame_) + " out " + op_label(op) + " [" +
                  std::to_string(i) + "] \"" + desc + "\" -> " + op_label(link.target) +
                  " [" + std::to_string(link.input) + "]");
            const int index = link.input < 0 ? 0 : link.input;
            uint8_t* input = input_link(link.target, index);
            // USequence::ExecuteActiveOps: the output and destination
            // input delays are added as float32; a positive sum is queued
            // (an existing record for the same destination/input gets the
            // new timer), otherwise the destination runs now. The input's
            // disable flag is checked when it is activated.
            const float delay = output_delay + (input ? float_at(n_.il_delay, input) : 0.f);
            if (delay > 0.f) {
                bool replaced = false;
                for (DelayedInput& d : delayed_inputs_)
                    if (d.target == link.target && d.index == index) {
                        d.source = op;
                        d.remaining = delay;
                        replaced = true;
                        break;
                    }
                if (!replaced) delayed_inputs_.push_back({op, link.target, index, delay});
            } else {
                direct(link.target, index);
            }
        }
    }
}

bool Kismet::activate_sequence(Object* seq, Object* entry) {
    bool old = kbool(seq, KbActive);
    kset_bool(seq, KbActive, true);
    ++activations_;
    if (trace_on_) trace("f" + std::to_string(frame_) + " activate sequence " + op_label(seq));
    if (!old) call_event(seq, "Activated");
    // USequence::Activated only fires the SequenceActivated event of the
    // impulse's input; the op's update and DeActivated (which would auto-fire
    // the outputs) do not run for a sequence. Its outputs fire through
    // SeqAct_FinishSequence.
    activate_event(entry, seq, nullptr);
    return true;
}

int Kismet::player_use(Object* pawn, Object* instigator) {
    if (!pawn || !pawn->props || !pawn->cls) return 0;
    if (td_used_class_) {
        // Use the controller's cooked GetTriggerUseList ranking and UsedBy
        // dispatch. ME has no Alice CurrentContextActor.
        auto* controller = world_.get_object(pawn, "Controller");
        if (!has_class(controller, lk_.find_class("TdGame.TdPlayerController"))) return 0;
        const int before = event_activations_;
        world_.event(controller, "TriggerInteracted");
        return event_activations_ - before;
    }
    Object* ctx = nullptr;
    if (Property* cp = kprop(pawn, KCurrentContextActor))
        std::memcpy(&ctx, pawn->props + cp->offset, sizeof ctx);
    if (!ctx) return 0;
    int fired = 0;
    for (Object* ev : events_) {
        if (!ev || !ev->props || !ev->cls) continue;
        if (ev->cls->path() != "AliceGame.SeqEvent_ContextActionActivated" &&
            ev->cls->path() != "Engine.SeqEvent_Used")
            continue;
        if (kobject(ev, KOriginator) != ctx) continue;
        if (activate_event(ev, ctx, instigator ? instigator : pawn, nullptr, false)) ++fired;
    }
    if (fired) {
        kset_bool(pawn, KbIsDoingContextAction, false);
        kset_bool(ctx, KbContextActionStarted, false);
        // EndContextAction clears the pawn's context actor after the event.
        if (Property* cp = kprop(pawn, KCurrentContextActor))
            std::memset(pawn->props + cp->offset, 0, sizeof(Object*));
    }
    return fired;
}

void Kismet::restore_delayed_activation(const std::string& path, int input, float remaining) {
    saved_activations_.push_back({path, input, std::max(0.f, remaining)});
    trace("restore delayed " + path + " remaining=" + std::to_string(remaining));
}

std::vector<Kismet::ActiveOp>& Kismet::active_list(Object* seq) {
    auto [it, inserted] = active_ops_.try_emplace(seq);
    // A pin can start a sequence's first latent action during the scan.
    // Publish its list without invalidating the schedule being traversed.
    if (inserted)
        for (auto& work : schedule_)
            if (work.seq == seq) work.active = &it->second;
    return it->second;
}

namespace {
// Matinee carries what stands on a mover, and hard attachments, itself. A
// blocking pawn that is locked to a floor without walking on it inherits the
// displacement of that floor here, including the forced first sample.
struct LockedFloor {
    World& w;
    Object* pawn = nullptr;
    Object* base = nullptr;
    Vec3 start{};
    explicit LockedFloor(World& world) : w(world) {
        if (w.linker().profile() != GameProfile::MirrorsEdge || !w.local_player()) return;
        pawn = w.get_object(w.local_player()->controller(), "Pawn");
        if (!pawn || !w.get_bool(pawn, "bLockBase") || !w.get_bool(pawn, "bBlockActors")) return;
        if (w.get_byte(pawn, "Physics") == PHYS_Walking) return;
        base = w.get_object(pawn, "Base");
        if (base) start = w.get_vec(base, "Location");
    }
    void carry() const {
        if (!base || !w.is_live(base) || !w.is_live(pawn) || !w.get_bool(pawn, "bLockBase") ||
            w.get_object(pawn, "Base") != base) return;
        const Vec3 end = w.get_vec(base, "Location");
        if (start.x == end.x && start.y == end.y && start.z == end.z) return;
        const Vec3 pos = w.get_vec(pawn, "Location");
        w.set_vec(pawn, "Location", {end.x + (pos.x - start.x), end.y + (pos.y - start.y),
                                     end.z + (pos.z - start.z)});
        actor_refresh_collision_components(pawn);
    }
};
}  // namespace

bool Kismet::activate_input(Object* op, int input_index) {
    if (!op || !op->props) return false;
    OpClock clock(*this, op, std::max(input_index, 0));
    if (op->is_a(seq_event_class_)) return false;
    if (input_index < 0) input_index = 0;
    uint8_t* input = input_link(op, input_index);
    if (input && bool_at(n_.il_disabled, input)) return false;
    if (op->is_a(seq_class_)) {
        Object* entry = input ? object_at(n_.il_op, input) : nullptr;
        const auto& children = sequence_objects(op);
        if (!is_a(entry, sequence_activated_class_) ||
            std::find(children.begin(), children.end(), entry) == children.end())
            return false;
        return activate_sequence(op, entry);
    }
    // SeqAct_ActorFactory.bEnabled is the action's spawn toggle (its Enable,
    // Disable and Toggle inputs set it; UpdateOp reads it), not an
    // activation gate.
    if (kprop(op, KbEnabled) && !kbool(op, KbEnabled) &&
        kismet_class(op->cls).update_kind != KindActorFactory)
        return false;
    if (!sequence_of(op)) return false;

    // SeqAct_Interp: the Play/Reverse/Stop/Pause/ChangeDir inputs act on the
    // running Matinee immediately; they are not queued like other latent ops.
    if (interp_class_ && op->is_a(interp_class_)) {
        if (level_left(op)) return false;
        Object* seq = sequence_of(op);
        // 0x00e11d1c: an action that runs takes the input without a new activation.
        const bool me = lk_.profile() == GameProfile::MirrorsEdge;
        if (!me || !running(seq, op)) {
            if (executing_ != op) populate_variables(op);
            kset_bool(op, KbActive, true);
            if (Property* ac = kprop(op, KActivateCount))
                if (ac->pk == PropKind::Int) {
                    int32_t v = 0;
                    std::memcpy(&v, op->props + ac->offset, 4);
                    v += 1;
                    std::memcpy(op->props + ac->offset, &v, 4);
                }
            ++activations_;
            ++op_class_counts_[op->cls ? op->cls->path() : "?"];
            if (trace_on_) trace("f" + std::to_string(frame_) + " activate " + op_label(op));
        }
        if (!matinee_) return false;
        if (!matinee_->has_data(op)) {
            stop(op, "SeqAct_Interp has no InterpData; the outputs fire at once");
            log_once("matinee-nodata",
                     "Kismet Matinee: a SeqAct_Interp has no InterpData; its outputs fire at once");
            for (int i = 0; i < 4; ++i) fire_output(op, i);
            kset_bool(op, KbActive, false);
            return true;
        }
        LockedFloor floor(world_);
        if (me) {
            // One update of the PC reads all the inputs (0x00e522e0) and clears them: a
            // restart of this frame wins over the Stop that a Reset has set.
            unsigned pulses = 1u << std::min(input_index, 31);
            for (int i = 0; i < 5; ++i)
                if (uint8_t* link = input_link(op, i); link && bool_at(n_.il_impulse, link)) {
                    pulses |= 1u << i;
                    bool_put(n_.il_impulse, link, false);
                }
            matinee_->activate_all(op, pulses);
        } else {
            if (uint8_t* halt = input_link(op, 2); halt && input_index <= 2) bool_put(n_.il_impulse, halt, false);
            matinee_->activate(op, input_index);
        }
        floor.carry();
        if (matinee_->wants_update(op) && seq) {
            bool listed = false;
            auto& list = active_list(seq);
            for (const ActiveOp& a : list)
                if (a.op == op) listed = true;
            if (!listed) {
                ActiveOp a;
                a.op = op;
                a.input = input_index;
                a.activated_frame = frame_;
                list.push_back(a);
            }
        }
        return true;
    }

    const auto kind = update_kind(op);
    const bool bink = kind == KindPlayBink;
    const bool me = lk_.profile() == GameProfile::MirrorsEdge;
    // Already running latent op: queue the input for after the current run.
    Object* seq = sequence_of(op);
    if (auto it = active_ops_.find(seq); it != active_ops_.end()) {
        for (ActiveOp& a : it->second)
            if (a.op == op) {
                if (kind == KindCrowd) {
                    // 00fbde20 consumes a single set of impulses, in pin order.
                    if (input_index == 0 && !kbool(op, KbSpawningActive)) crowd_start(op);
                    if (input_index < 3) a.input = std::min(a.input, input_index);
                    return true;
                }
                if (kind == KindDummyFire && input) {
                    if (executing_ != op) populate_variables(op);
                    bool_put(n_.il_impulse, input, true);
                    activate_dummy(op);
                    bool_put(n_.il_impulse, input, false);
                    return true;
                }
                if (me && kind == KindActorFactory) {
                    // An action in progress is not activated again (0x00e11d1c).
                    // Its update reads Enable, Disable and Toggle (0x0125b66f),
                    // so a second Spawn has no effect. The inputs of one frame
                    // are one activation: Enable and Spawn together both count.
                    const bool same = a.activated_frame == frame_ && !world_.get_bool(op, "bIsSpawning");
                    if ((input_index >= 1 && input_index <= 3) || (input_index == 0 && same))
                        actor_factory_activated(op, input_index);
                    return true;
                }
                if (me && kind == KindDelay) {
                    // v536 UpdateOp 0xe088a0. Pause retains RemainingTime.
                    // A Start before a pending Stop is consumed wins.
                    if (input_index != 2 || a.input != 1) a.input = input_index;
                    return true;
                }
                // Play re-enters Activated immediately (0xe2830f). It also
                // supersedes a Stop before the latent update publishes it.
                if (me && kind == KindPlaySound && input_index <= 1) {
                    if (input_index == 0 && executing_ != op) populate_variables(op);
                    td_play_sound_activated(op, input_index, false);
                    a.sound_again = input_index == 0;
                    return true;
                }
                if (input_index == 1 && kismet_class(op->cls).update_kind == KindTdAIPlayAnimation &&
                    world_.get_bool(op, "bStartedAnimation")) {
                    a.input = input_index;
                    return true;
                }
                if (bink) {
                    auto it = bink_actions_.find(op);
                    if (it != bink_actions_.end()) {
                        it->second.play |= input_index == 0;
                        it->second.stop |= input_index == 1;
                    }
                    return true;
                }
                if (input && n_.il_queued)
                    int_put(n_.il_queued, input, int_at(n_.il_queued, input) + 1);
                return true;
            }
    }

    if (executing_ != op) populate_variables(op);
    kset_bool(op, KbActive, true);
    if (Property* ac = kprop(op, KActivateCount))
        if (ac->pk == PropKind::Int) {
            int32_t v = 0;
            std::memcpy(&v, op->props + ac->offset, 4);
            v += 1;
            std::memcpy(op->props + ac->offset, &v, 4);
        }
    ++activations_;
    ++op_class_counts_[op->cls ? op->cls->path() : "?"];
    if (trace_on_) trace("f" + std::to_string(frame_) + " activate " + op_label(op));
    handler_out_ = false;
    if (action_observer_) action_observer_(op, input_index);
    // USequenceOp: the activated input carries bHasImpulse while the op runs
    // its Activated step (scripts such as SeqAct_Checkpoint.Activated branch
    // on InputLinks[i].bHasImpulse); the sequence clears the inputs after the
    // op's step.
    if (input) bool_put(n_.il_impulse, input, true);
    if (object_path_equals(op->cls, "Engine.SeqAct_ToggleCinematicMode") &&
        ((!retail_extent_enabled() && action_in_package(op, "Chapter1_W1_Cin_121b") && op->export_index == 389) ||
         action_in_package(op, "Chapter1_W2_RR_02_S") ||
         (action_in_package(op, "Chapter1_W2_CP_02_S") && op->export_index == 1045) ||
         (action_in_package(op, "Chapter1_W2_RR_03_S") && op->export_index == 581))) {
        auto* player = world_.local_player();
        Object* controller = player ? player->controller() : nullptr;
        const bool enabled = input_index == 0;
        const bool ok = world_.event_parms(controller, "OnToggleCinematicMode",
            [&](Function* fn, uint8_t* parms) {
                if (Property* action = fn->find_prop(names().make("Action")))
                    std::memcpy(parms + action->offset, &op, sizeof op);
            });
        if (ok && trace_on_) trace("f" + std::to_string(frame_) + (enabled ? " cinematic on" : " cinematic off"));
        else stop(op, "AlicePlayerController.SetCinematicMode failed");
    }
    // 01259da0 runs before the cooked Activated reads Moves[93].
    if (into_cutscene_class_ && op->cls == into_cutscene_class_) {
        if (!find_cutscene_actors(op)) {
            if (input) bool_put(n_.il_impulse, input, false);
            kset_bool(op, KbActive, false);
            return false;
        }
    }
    const bool scripted = !bink && script_override(op, "Activated");
    if (kind == KindDummyFire) activate_dummy(op);
    else if (scripted) call_event(op, "Activated");
    if (scripted && object_path_equals(op->cls, "TdGame.SeqAct_TdSpawnPooledEmitter")) {
        // #884 assigns through GetObjectVars. The VM materializes the out
        // array by value, so publish that write back to the wired variables.
        const int index = apt::property(op, "SpawnIndex").as<int32_t>(PropKind::Int, -1);
        auto* point = apt::property(op, "SpawnPoints").element(index).object();
        for (auto* var : named_variables(op, "SelectedSpawnPoint"))
            kset_object(var, KObjValue, point);
    }
    if (kind == KindGrenade && !apt::property(op, "Targets").array().num) {
        if (auto* area = world_.get_object(op, "GrenadeTargetArea")) world_.event(area, "ThrowGrenade");
    } else if (!bink && uses_stock_action_handler(op, lk_.profile())) {
        if (me && object_path_equals(op->cls, "Engine.SeqAct_Toggle")) toggle_links(op);
        dispatch_action_handlers(op);
    }
    else if (!scripted) run_native_activated(op, input_index);
    if (uint8_t* in = input_link(op, input_index)) bool_put(n_.il_impulse, in, false);

    const bool is_latent = bink || latent(op) || kbool(op, KbLatentExecution);
    if (is_latent) {
        ActiveOp a;
        a.op = op;
        a.input = input_index;
        a.activated_frame = frame_;
        a.grenade_targeted = kind == KindGrenade && apt::property(op, "Targets").array().num > 0;
        // Without a HUD that fades, nothing calls the delegate of the node.
        if (kismet_class(op->cls).update_kind == KindTdFade && !me_fade_nodes_follow_hud(world_))
            a.delay = kfloat(op, KFadeTime);
        if (kismet_class(op->cls).update_kind == KindTdAIPlayAnimation && input_index == 0) {
            const auto pawns = target_objs(op);
            // 00e129f0 and 00e0ac60: the action belongs to the controllers it finds, and is aborted without any.
            for (auto* before : object_array_values(op, "LatentActors")) object_array_remove(op, "LatentActors", before);
            for (auto* pawn : pawns)
                if (auto* ai = world_.get_object(pawn, "Controller"); world_.is_live(ai)) object_array_add_unique(op, "LatentActors", ai);
            kset_bool(op, KbAborted, object_array_values(op, "LatentActors").empty());
            start_me_action_anim(world_, op, pawns);
        }
        if (seq) active_list(seq).push_back(a);
    } else {
        if (!is_a(op, gfx_open_class_) && kbool(op, KbAutoActivateOutputLinks) &&
            !object_path_equals(op->cls, "AliceGame.SeqCond_IsPlayTest") &&
            !object_path_equals(op->cls, "Engine.SeqAct_RandomSwitch") &&
            !object_path_equals(op->cls, "AliceGame.SeqAct_ToggleRailRide")) {
            Property* p = kprop(op, KOutputLinks);
            if (p && p->pk == PropKind::Array) {
                auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
                for (int32_t i = 0; i < arr->num; ++i) fire_output(op, i);
            }
        }
        kset_bool(op, KbActive, false);
        if (script_override(op, "Deactivated")) call_event(op, "Deactivated");
    }
    return true;
}

std::vector<Object*> Kismet::target_objs(Object* op) {
    // Populated Targets are preferred, but some cooked actions link the
    // singular Target connector without a reflected PropertyName.
    std::vector<Object*> out;
    if (Property* p = kprop(op, KTargets); p && p->pk == PropKind::Array && op->props) {
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        for (int32_t i = 0;
             arr->data && inner && inner->pk == PropKind::Object && es > 0 && i < arr->num; ++i) {
            Object* o = nullptr;
            std::memcpy(&o, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof o);
            if (o) out.push_back(o);
        }
    }
    for (const char* desc : {"Target", "Targets"})
        for (Object* v : named_variables(op, desc)) {
            std::vector<Object*> objects;
            append_objects(v, objects);
            for (Object* o : objects)
                if (std::find(out.begin(), out.end(), o) == out.end()) out.push_back(o);
        }
    return out;
}

// 00e1c7d0, before it calls the handlers: the linked bools and events. The first active input decides.
void Kismet::toggle_links(Object* op) {
    const auto active = [&](int i) {
        const uint8_t* in = input_link(op, i);
        return in && bool_at(n_.il_impulse, in);
    };
    const int pin = active(0) ? 0 : active(1) ? 1 : active(2) ? 2 : -1;
    const auto next = [&](bool now) { return pin < 0 ? now : pin == 2 ? !now : pin == 0; };
    for (Object* var : named_variables(op, "Bool")) {
        bool ok = false;
        const bool now = var_bool(var, &ok);
        if (ok) set_var_bool(var, next(now));
    }
    for (Object* event : event_link_events(op)) {
        if (!event) continue;
        kset_bool(event, KbEnabled, next(kbool(event, KbEnabled)));
        world_.event(event, "Toggled");
    }
}

void Kismet::dispatch_action_handlers(Object* op) {
    if (!kbool(op, KbCallHandler)) return;
    Name handler = world_.get_name(op, "HandlerName");
    if (handler.none()) {
        const auto cls = names().str(op->cls->name);
        const auto prefix = cls.find('_');
        if (prefix == std::string::npos) return;
        handler = names().make("On" + cls.substr(prefix + 1));
        world_.set_name(op, "HandlerName", handler);
    }

    // A handler can change reflected links. Snapshot the targets in order.
    std::vector<Object*> targets;
    Property* field = kprop(op, KTargets);
    if (field && field->pk == PropKind::Array && stride_of(field) == sizeof(Object*)) {
        const auto& array = *reinterpret_cast<const ScriptArray*>(op->props + field->offset);
        if (array.data && array.num > 0) {
            auto** first = static_cast<Object**>(array.data);
            targets.assign(first, first + array.num);
        }
    }
    // Retail SequenceAction invokes compatible methods on Targets as
    // populated by the variable links. The legacy lane retains its fallback.
    const bool switch_land = object_path_equals(op->cls, "AliceGame.SeqAct_SwitchLand");
    const bool retail = switch_land || uses_retail_cinematic_handler(op);
    const auto& cls = op->cls->path();
    if (targets.empty() && lk_.profile() == GameProfile::MirrorsEdge && me_receiver(cls)) {
        targets = target_objs(op);
        if (targets.empty()) targets = linked_object_values(op, "Player");
    }
    if (targets.empty() && ((!retail && cls == "Engine.SeqAct_Teleport") ||
                            cls == "TdGame.SeqAct_TdAiInitiateAttack" ||
                            cls == "TdGame.SeqAct_TdGiveFullReactionEnergy" ||
                            cls == "AliceGame.SeqAct_ToggleDoomGameBreakable" ||
                            cls == "AliceGame.SeqAct_TriggerBlockPuzzle" ||
                            cls == "AliceGame.SeqAct_AssembleBlock"))
        targets = target_objs(op);
    if (switch_land && targets.empty() && field && stride_of(field) == sizeof(Object*)) {
        // WorldInfo.ControllerList is prepended on registration. Iterating
        // live actors in insertion order finds the last compatible entry
        // in that chain first.
        auto* pc_class = lk_.find_class("Engine.PlayerController");
        for (Object* actor : world_.actors()) {
            if (!has_class(actor, pc_class) || !world_.is_live(actor)) continue;
            auto& array = *reinterpret_cast<ScriptArray*>(op->props + field->offset);
            array_resize(array, 1, sizeof(Object*));
            std::memcpy(array.data, &actor, sizeof actor);
            note_reference(op, actor);
            targets.push_back(actor);
            break;
        }
    }
    if (targets.empty()) return;
    const auto skipped = [&](Object* target) {
        if (lk_.profile() == GameProfile::MirrorsEdge)
            world_.note_once("Kismet " + cls + ": no " + names().str(handler) + " on " + target->cls->path() +
                             ", the target is skipped as on the PC");
    };
    auto* controller_class = lk_.find_class("Engine.Controller");
    const auto handler_name = names().str(handler);
    auto valid = [&](Object* o) {
        return o && o->props && !(o->flags & RF_PendingKill) &&
               (!o->is_a(world_.actor_class()) || world_.is_live(o));
    };
    for (Object* receiver : targets) {
        if (!valid(receiver)) continue;
        auto* const target = receiver;
        Function* fn = vm_.find_function(receiver, handler);
        if (!fn && !retail) {
            if (receiver->is_a(world_.pawn_class()))
                receiver = world_.get_object(receiver, "Controller");
            else if (receiver->is_a(controller_class))
                receiver = world_.get_object(receiver, "Pawn");
            else {
                skipped(target);
                continue;
            }
            if (!valid(receiver)) continue;
            fn = vm_.find_function(receiver, handler);
        }
        if (!fn) {
            skipped(target);
            continue;
        }

        Property* action = nullptr;
        unsigned num_parms = 0;
        for (auto* property : fn->own_props) {
            if (!(property->prop_flags & CPF_Parm)) continue;
            ++num_parms;
            if (property->pk == PropKind::Object &&
                !(property->prop_flags & (CPF_OutParm | CPF_ReturnParm)))
                action = property;
        }
        if (num_parms != 1 || !action || !action->ref ||
            action->ref->kind != ObjKind::Class ||
            !op->is_a(static_cast<Class*>(action->ref))) {
            skipped(target);
            continue;
        }
        if (trace_on_)
            if (trace_on_) trace("f" + std::to_string(frame_) + " handler " + handler_name + " " + receiver->path());
        if (!world_.event_parms(receiver, handler_name.c_str(), [&](Function*, uint8_t* parms) {
                std::memcpy(parms + action->offset, &op, sizeof op);
            })) {
            stop(op, handler_name + " failed on " + receiver->path());
        } else if (cls == "TdGame.SeqAct_TdInElevator" && world_.get_bool(receiver, "bLockBase")) {
            if (auto* floor = world_.get_object(receiver, "Base")) {
                const auto p = world_.get_vec(receiver, "Location");
                const auto b = world_.get_vec(floor, "Location");
                world_.set_vec(receiver, "RelativeLocation", {p.x - b.x, p.y - b.y, p.z - b.z});
            }
        }
    }
}

void Kismet::set_client_camera_fade(Object* pc, Object* op, bool enabled) {
    Object* camera = world_.get_object(pc, "PlayerCamera");
    if (!camera) return;
    const float alpha[2] = {world_.get_float(camera, "FadeAmount"), kfloat(op, KFadeOpacity)};
    const bool ok = world_.event_parms(pc, "ClientSetCameraFade", [&](Function* fn, uint8_t* parms) {
        auto put = [&](const char* name, const void* value, size_t size) {
            if (Property* field = prop_of(fn, name); field && size_t(field->elem_size) == size)
                std::memcpy(parms + field->offset, value, size);
        };
        bool_put(prop_of(fn, "bEnableFading"), parms, enabled);
        if (!enabled) return;
        if (Property* color = world_.prop_of(op, "FadeColor"))
            put("FadeColor", op->props + color->offset, size_t(color->elem_size));
        put("FadeAlpha", alpha, sizeof alpha);
        const float seconds = kfloat(op, KFadeTime);
        put("FadeTime", &seconds, sizeof seconds);
        bool_put(prop_of(fn, "bFadeAudio"), parms, world_.get_bool(op, "bFadeAudio"));
    });
    if (!ok) stop(op, "ClientSetCameraFade failed on " + pc->path());
}

// Chapter 1 weapon announcement and chalkboard tweens (SPEC-Chapter1-GFx), in
// movie seconds on the fixed simulation clock.
constexpr double kGfxEntrance = 0.5;     // fade-in before the key listener
constexpr double kGfxCloseSlide = 0.5;   // slide whose completion calls close(1)
constexpr double kGfxPageOut = 0.5, kGfxPageInDelay = 0.2, kGfxPageIn = 0.5;

bool Kismet::gfx_modal_listening() const {
    return modal_.movie && world_.time() >= modal_.listen_at;
}

bool Kismet::gfx_key_up(int code) {
    if (!gfx_modal_listening()) return false;
    if (code == 13 && modal_.page < modal_.pages) {
        ++modal_.page;
        if (trace_on_) trace("f" + std::to_string(frame_) + " GFx page " + std::to_string(modal_.page) + " on " +
              modal_.movie->path() + " (out " + std::to_string(kGfxPageOut) + " s, in " +
              std::to_string(kGfxPageIn) + " s after " + std::to_string(kGfxPageInDelay) + " s)");
        return true;
    }
    if (code != 13 && code != 27) return false;
    return close_gfx_modal();
}

// The close routine removes the listener and emits onClose with an empty
// argument in the same callback; the 1 s alpha fade and the 0.5 s slide
// follow, and the slide's completion calls ExternalInterface close(1).
bool Kismet::close_gfx_modal() {
    for (Object* event : events_) {
        if (!event || !event->props || !event->cls ||
            event->cls->path() != "GFxUI.GFxEvent_FsCommand" ||
            event->package != modal_.action->package ||
            world_.get_object(event, "Movie") != modal_.movie) continue;
        Property* cmd = world_.prop_of(event, "FSCommand");
        if (!cmd || cmd->pk != PropKind::Str ||
            str_get(*reinterpret_cast<ScriptArray*>(event->props + cmd->offset)) != "onClose")
            continue;
        Object* movie = modal_.movie;
        modal_ = {};
        gfx_closing_.push_back({movie, world_.time() + kGfxCloseSlide});
        auto* player = world_.local_player();
        Object* controller = player ? player->controller() : nullptr;
        Object* pawn = world_.get_object(controller, "Pawn");
        if (trace_on_) trace("f" + std::to_string(frame_) + " GFx onClose " + movie->path());
        return activate_event(event, controller, pawn);
    }
    if (modal_.action->package && modal_.action->package->name() == "Chapter1_W1_VoT_06_S" &&
        modal_.action->export_index == 89) {
        gfx_closing_.push_back({modal_.movie, world_.time() + kGfxCloseSlide});
        modal_ = {};
        return true;
    }
    stop(modal_.action, "the active weapon movie has no matching onClose event");
    return false;
}

void Kismet::tick_gfx() {
    for (size_t i = 0; i < gfx_closing_.size();) {
        if (world_.time() < gfx_closing_[i].second) {
            ++i;
            continue;
        }
        if (trace_on_) trace("f" + std::to_string(frame_) + " GFx close(1) " + gfx_closing_[i].first->path());
        gfx_closing_.erase(gfx_closing_.begin() + i);
    }
}

// ---------------------------------------------------------------------------
// Mirror's Edge sound actions
// ---------------------------------------------------------------------------
namespace {

Property* music_prop(Struct* type, const char* name) {
    return type ? type->find_prop(names().make(name)) : nullptr;
}

float music_param(const uint8_t* track, Struct* track_type, const char* name, float fallback) {
    Property* params = music_prop(track_type, "Params");
    Struct* params_type = params && params->pk == PropKind::Struct ? prop_struct_type(params) : nullptr;
    Property* p = music_prop(params_type, name);
    const uint8_t* base = track;
    if (!p) {
        p = music_prop(track_type, name);
    } else {
        base = track + params->offset;
    }
    float value = fallback;
    if (p && p->pk == PropKind::Float) std::memcpy(&value, base + p->offset, sizeof value);
    return value;
}

Name music_track_type(const uint8_t* track, Struct* track_type) {
    Name value;
    if (Property* p = music_prop(track_type, "TrackType"); p && p->pk == PropKind::Name)
        std::memcpy(&value, track + p->offset, sizeof value);
    return value;
}

Object* music_track_cue(const uint8_t* track, Struct* track_type) {
    Object* value = nullptr;
    if (Property* p = music_prop(track_type, "TheSoundCue");
        p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
        std::memcpy(&value, track + p->offset, sizeof value);
    return value;
}

bool copy_music_track(Property* dst_prop, uint8_t* dst, const uint8_t* src, Struct* src_type) {
    if (!dst_prop || dst_prop->pk != PropKind::Struct || !dst || !src) return false;
    if (prop_struct_type(dst_prop) != src_type) return false;
    prop_copy(dst_prop, dst, src);
    return true;
}

}  // namespace

// 0x00e27ea0 and 0x0125c030 start the action, 0x00e282e0 is its step. A Stop starts an action that has ended too: Out and
// Stopped follow at once, and the maps chain the next line of a talk on them.
void Kismet::td_play_sound_activated(Object* op, int input_index, bool starts) {
    if (!op) return;
    if (input_index == 1) {
        kset_bool(op, KbStopped, true);
        world_.set_float(op, "SoundDuration", 0.f);
        if (auto* audio = audio_instance(vm_)) audio->kismet_stop_sound(op);
        if (starts) fire_output(op, 0);
        return;
    }

    Object* cue = kobject(op, KPlaySound);
    // Both v536 actions rebuild their clock from the cue on each Play
    // (0xe28112 and 0x125c520). SoundDuration is only the countdown.
    auto* audio = audio_instance(vm_);
    float duration = cue ? longest_wave(cue) : 0.f;
    auto* info = world_.world_info();
    const float dilation = info ? world_.get_float(info, "TimeDilation") : 1.f;
    duration = (duration + kfloat(op, KExtraDelay)) * dilation;
    if (cue) world_.set_float(op, "SoundDuration", std::max(0.f, duration));
    kset_bool(op, KbStopped, false);
    // Keep the action as the subtitle policy source even for latent subclasses.
    std::vector<Vec3> offsets;
    for (Object* variable : named_variables(op, "Offset")) {
        if (!world_.prop_of(variable, "VectValue"))
            if (Object* named = resolve_named(variable)) variable = named;
        if (variable && world_.prop_of(variable, "VectValue")) offsets.push_back(world_.get_vec(variable, "VectValue"));
    }
    if (audio) audio->kismet_play_sound(op, offsets);
    if (!cue) {
        stop(op, "no SoundCue; Out and Finished fire at once");
        log_once("kismet-nosound:" + op->path(),
                 "Kismet sound action has no SoundCue; Out and Finished fire at once");
    }
    fire_output(op, 0);
}

// 0x00fbaea0, the kind of the variable 0x00fbacc0.
const uint8_t* Kismet::linked_music_track(Object* op, const char* link, Struct*& type) {
    for (Object* variable : named_variables(op, link)) {
        if (Object* named = resolve_named(variable)) variable = named;
        if (!variable || !variable->props) continue;
        Property* p = world_.prop_of(variable, "MusicTrack");
        if (!p || p->pk != PropKind::Struct) continue;
        type = prop_struct_type(p);
        return variable->props + p->offset;
    }
    return nullptr;
}

// The bank of an action: the linked one (0x00fbac20), else the one that has the name TrackBankName (0x00fbad20).
Object* Kismet::music_bank(Object* op) {
    Object* bank = nullptr;
    auto accept_bank = [&](Object* candidate) {
        if (!candidate || !candidate->props) return false;
        Property* p = world_.prop_of(candidate, "MusicTrackBank");
        if (!p || p->pk != PropKind::Array) return false;
        bank = candidate;
        return true;
    };
    for (Object* variable : named_variables(op, "MusicTrackBank")) {
        if (accept_bank(variable)) break;
        if (accept_bank(resolve_named(variable))) break;
    }
    const Name wanted_bank = world_.get_name(op, "TrackBankName");
    if (!bank && !wanted_bank.none()) {
        perf::FrameTimer timer(&perf::FrameTimers::music);
        bank = music_banks_.find(lk_.objects(), lk_.binding_revision(), lk_.freed_slots(), wanted_bank);
#ifndef __vita__
        if (std::getenv("ME_CHECK_MUSIC")) {
            Object* expected = nullptr;
            for (auto* candidate : lk_.objects()) {
                if (!candidate || !candidate->props || !candidate->cls) continue;
                auto* tracks = world_.prop_of(candidate, "MusicTrackBank");
                if (!tracks || tracks->pk != PropKind::Array) continue;
                auto* name = world_.prop_of(candidate, "VarName");
                if (!name || name->pk != PropKind::Name) continue;
                Name value;
                std::memcpy(&value, candidate->props + name->offset, sizeof value);
                if (value == wanted_bank) {
                    expected = candidate;
                    break;
                }
            }
            if (bank != expected) throw VmError{"music bank mismatch"};
        }
#endif
    }
    return bank;
}

// The track of an action: the one linked to CustomMusicTrack, or the one of this type in its bank.
const uint8_t* Kismet::music_track(Object* op, bool custom, Name wanted, Struct*& type) {
    if (custom) return linked_music_track(op, "CustomMusicTrack", type);
    Object* bank = music_bank(op);
    Property* bank_prop = bank ? world_.prop_of(bank, "MusicTrackBank") : nullptr;
    if (!bank || !bank_prop || wanted.none()) return nullptr;
    Property* inner = prop_inner(bank_prop);
    type = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    const int32_t stride = inner ? prop_element_stride(inner) : 0;
    const auto* arr = reinterpret_cast<const ScriptArray*>(bank->props + bank_prop->offset);
    for (int32_t i = 0; type && arr->data && stride > 0 && i < arr->num; ++i) {
        const uint8_t* track = static_cast<const uint8_t*>(arr->data) + size_t(i) * size_t(stride);
        if (music_track_type(track, type) == wanted) return track;
    }
    return nullptr;
}

// 0x00fbb730: the linked track goes into the bank. It starts nothing. 0x00fb9fb0: a track of the same type gives its place;
// its bAutoPlay stays as it was. Without one the track goes to the end, whole.
void Kismet::set_music_track_activated(Object* op) {
    Object* bank = music_bank(op);
    if (!bank) return;
    Struct* type = nullptr;
    const uint8_t* track = linked_music_track(op, "MusicTrack", type);
    Property* bank_prop = world_.prop_of(bank, "MusicTrackBank");
    Property* inner = prop_inner(bank_prop);
    if (!track || !inner || inner->pk != PropKind::Struct || prop_struct_type(inner) != type) return;
    auto& list = *reinterpret_cast<ScriptArray*>(bank->props + bank_prop->offset);
    const int32_t stride = prop_element_stride(inner);
    const auto at = [&](int32_t i) { return static_cast<uint8_t*>(list.data) + size_t(i) * size_t(stride); };
    int32_t place = 0;
    while (place < list.num && music_track_type(at(place), type) != music_track_type(track, type)) ++place;
    if (place == list.num) {
        array_resize(list, place + 1, stride);
        prop_copy_elem(inner, at(place), track);
    } else {
        for (const char* name : {"Params", "TrackType", "TheSoundCue"})
            if (Property* p = music_prop(type, name)) prop_copy(p, at(place) + p->offset, track + p->offset);
    }
    remember_references(bank);
}

void Kismet::crossfade_music_activated(Object* op, int input_index) {
    if (!op || !op->props) return;
    AudioRuntime* audio = audio_instance(vm_);
    Property* next_prop = world_.prop_of(op, "NextTrackToPlay");
    Struct* next_type = next_prop && next_prop->pk == PropKind::Struct ? prop_struct_type(next_prop) : nullptr;
    uint8_t* next = next_prop ? op->props + next_prop->offset : nullptr;

    auto linked_float = [&](const char* desc, float fallback) {
        for (Object* variable : named_variables(op, desc)) {
            if (!kprop(variable, KFloatValue))
                if (Object* named = resolve_named(variable)) variable = named;
            if (variable && variable->props && kprop(variable, KFloatValue))
                return kfloat(variable, KFloatValue);
        }
        return fallback;
    };
    auto linked_string = [&](const char* desc) {
        for (Object* variable : named_variables(op, desc)) {
            if (!kprop(variable, KStrValue))
                if (Object* named = resolve_named(variable)) variable = named;
            if (variable && variable->props)
                if (Property* p = kprop(variable, KStrValue); p && p->pk == PropKind::Str)
                    return str_get(*reinterpret_cast<ScriptArray*>(variable->props + p->offset));
        }
        return std::string();
    };

    const auto wanted_type = [&] {
        const auto text = linked_string("TrackTypeToFadeTo");
        return text.empty() ? Name{} : names().make_split(text);
    };
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        // 0x00fbb200. The action has its own track and leaves every other sound alone. What it starts here
        // begins in crossfade_music_update, not before the next tick.
        Struct* type = nullptr;
        if (input_index <= 1) {
            const uint8_t* track = music_track(op, input_index == 1, input_index == 1 ? Name{} : wanted_type(), type);
            if (!track) {
                log_once("kismet-musictrack:" + op->path(), "Kismet CrossFadeMusicTracks found no matching music track");
                return;
            }
            if (audio && audio->music_plays(op, music_track_cue(track, type))) return;
            if (!copy_music_track(next_prop, next, track, type)) return;
            remember_references(op);
            float at = float(world_.time());
            if (audio && audio->music_has_track(op)) at += music_param(next, next_type, "DelayBetweenOldAndNewTrack", 0.f);
            world_.set_float(op, "NextTrackToPlayAt", at);
            if (audio) audio->music_queued(op);
        } else if (input_index == 2) {
            // 0x00fbb0d0, then the script ClientFadeOutMusicTrack.
            const uint8_t* track = music_track(op, false, world_.get_name(op, "CurrTrackType"), type);
            if (!track || !audio || !audio->music_has_track(op)) return;
            audio->music_fade_out(op, music_param(track, type, "FadeOutTime", 0.f),
                                  music_param(track, type, "FadeOutVolumeLevel", 0.f));
            world_.set_name(op, "CurrTrackType", Name{});
        } else {
            // ClientAdjustMusicTrackVolume. Both values are 0 without a variable (0x00fbb572, 0x00fbb5c2).
            const float duration = linked_float("AdjustVolumeDuration", 0.f), level = linked_float("AdjustVolumeLevel", 0.f);
            world_.set_float(op, "AdjustVolumeDuration", duration);
            world_.set_float(op, "AdjustVolumeLevel", level);
            if (audio) audio->music_adjust(op, duration, level);
        }
        return;
    }
    const Name music_group = names().make("GameMusic");

    if (input_index == 3) {
        const float duration = linked_float("AdjustVolumeDuration", world_.get_float(op, "AdjustVolumeDuration"));
        const float level = linked_float("AdjustVolumeLevel", world_.get_float(op, "AdjustVolumeLevel"));
        world_.set_float(op, "AdjustVolumeDuration", duration);
        world_.set_float(op, "AdjustVolumeLevel", level);
        world_.set_float(op, "NextTrackToPlayAt", -1.f);
        if (audio) audio->adjust_music(duration, level);
        return;
    }

    if (input_index == 2) {
        const float level = next && next_type ? music_param(next, next_type, "FadeOutVolumeLevel", 0.f) : 0.f;
        const float duration = next && next_type ? music_param(next, next_type, "FadeOutTime", 0.f) : 0.f;
        world_.set_float(op, "NextTrackToPlayAt", -1.f);
        if (level <= 0.f) world_.set_name(op, "CurrTrackType", Name{});
        if (audio) {
            if (level <= 0.f) audio->stop_group(music_group, duration);
            else audio->adjust_music(duration, level);
        }
        return;
    }

    Struct* found_type = nullptr;
    const uint8_t* found = music_track(op, input_index == 1, input_index == 1 ? Name{} : wanted_type(), found_type);
    const bool copied = found && copy_music_track(next_prop, next, found, found_type);
    if (copied) remember_references(op);
    Object* cue = next && next_type ? music_track_cue(next, next_type) : nullptr;
    if (!cue) {
        world_.set_float(op, "NextTrackToPlayAt", -1.f);
        if (!copied)
            log_once("kismet-musictrack:" + op->path(),
                     "Kismet CrossFadeMusicTracks found no matching music track; it completes without audio");
        return;
    }

    if (audio && audio->checkpoint_music() == cue->path()) {
        world_.set_float(op, "NextTrackToPlayAt", -1.f);
        return;
    }
    const float fade_out = music_param(next, next_type, "FadeOutTime", 5.f);
    const float delay = std::max(0.f, music_param(next, next_type, "DelayBetweenOldAndNewTrack", 0.f));
    if (audio) audio->stop_group(music_group, fade_out);
    world_.set_float(op, "NextTrackToPlayAt", float(world_.time()) + delay);
}

bool Kismet::crossfade_music_update(Object* op, bool* produced_output) {
    if (!op || !op->props) return true;
    const float play_at = world_.get_float(op, "NextTrackToPlayAt");
    Property* next_prop = world_.prop_of(op, "NextTrackToPlay");
    Struct* next_type = next_prop && next_prop->pk == PropKind::Struct ? prop_struct_type(next_prop) : nullptr;
    uint8_t* next = next_prop ? op->props + next_prop->offset : nullptr;
    Object* cue = next && next_type ? music_track_cue(next, next_type) : nullptr;
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        // 0x00fba0d0, in every tick of the action, that of its activation included. It asks for the track of
        // NextTrackToPlay each time; the one that the action has already does not start again.
        if (float(world_.time()) <= play_at) return false;
        AudioRuntime* audio = audio_instance(vm_);
        if (cue && audio)
            audio->music_start(op, cue, {music_param(next, next_type, "FadeInTime", 0.f),
                                         music_param(next, next_type, "FadeInVolumeLevel", 0.f),
                                         music_param(next, next_type, "FadeOutTime", 0.f),
                                         music_param(next, next_type, "FadeOutVolumeLevel", 0.f)});
        if (next && next_type) world_.set_name(op, "CurrTrackType", music_track_type(next, next_type));  // 0x00fba980
        if (fire_output(op, 0)) *produced_output = true;
        return true;
    }
    if (play_at >= 0.f && cue && world_.time() + 0.0001 < double(play_at)) return false;

    if (play_at >= 0.f && cue) {
        // PC carries the complete track (including Params) on this action.
        // A PlayMusicTrack proxy isn't available in every engine package.
        if (AudioRuntime* audio = audio_instance(vm_)) audio->kismet_music(op);
        const Name type = music_track_type(next, next_type);
        if (Property* p = world_.prop_of(op, "CurrTrackType"); p && p->pk == PropKind::Name)
            std::memcpy(op->props + p->offset, &type, sizeof type);
        world_.set_float(op, "NextTrackToPlayAt", -1.f);
    }
    if (fire_output(op, 0)) *produced_output = true;
    return true;
}

static bool td_spawn_flag(World& w, Object* actor, const char* method, bool value);

bool Kismet::subtitles_forced_off() const {
    return world_.get_bool(world_.game_engine(), "bSubtitlesForcedOff");
}

// 00F95A47 asks for a higher priority: of two equal signs the first stays until its end.
const Kismet::Subtitle* Kismet::subtitle() const {
    const Subtitle* current = nullptr;
    for (const auto& cue : subtitles_)
        if (cue.start <= subtitle_time_ && subtitle_time_ < cue.start + cue.duration &&
            (!current || current->priority < cue.priority)) current = &cue;
    return current;
}

// The PC config overlay retains the selected translation's extension.
static std::string game_language(const ConfigDb* db) {
    const auto* file = db ? db->localization_file("TdGame") : nullptr;
    return file ? NameTable::lower(file->name.substr(file->name.rfind('.') + 1)) : "int";
}

// 0125f060 resolves each Strings data-store reference before queuing the
// sequence with its duration, wrap flag and priority.
void Kismet::trigger_subtitle(Object* op) {
    auto entries = apt::property(op, "Subtitles");
    auto* engine = world_.game_engine();
    const auto* db = world_.game_config();
    // 0125F2AA: in another language than English this is what a sign says, and the option for subtitles does not hide it.
    const bool translation = game_language(db) != "int";
    if (!entries.array().num || (!translation && (!world_.get_bool(engine, "bSubtitlesEnabled") ||
                                                  world_.get_bool(engine, "bSubtitlesForcedOff")))) return;
    const float duration = world_.get_float(op, "Duration");
    const float priority = world_.get_float(op, "Priority");
    const bool wrap = world_.get_bool(op, "bManualWordWrap");
    // FSubtitleManager::SetSubtitle (00f94eb0) replaces the sequence by ID.
    if (!std::isfinite(priority) || priority <= 0.f ||
        !std::isfinite(duration) || duration <= 0.f) return;
    const auto same = [&](const Subtitle& cue) { return cue.source == op; };
    auto place = std::find_if(subtitles_.begin(), subtitles_.end(), same) - subtitles_.begin();
    subtitles_.erase(std::remove_if(subtitles_.begin(), subtitles_.end(), same), subtitles_.end());
    if (subtitles_.empty()) subtitle_time_ = 0.f;
    for (int i = 0; i < entries.array().num; ++i) {
        const auto entry = entries.element(i);
        const auto field = entry.field("Text");
        if (!field.data || field.property->pk != PropKind::Str) continue;
        std::string text = str_get(*reinterpret_cast<const ScriptArray*>(field.data));
        if (db && text.find("<Strings:") == 0 && text.back() == '>') {
            const size_t dot = text.find('.', 9), last = text.rfind('.');
            if (dot < last) {
                const auto* file = db->localization_file(text.substr(9, dot - 9));
                const auto* group = file ? file->section(text.substr(dot + 1, last - dot - 1)) : nullptr;
                if (const auto* key = group ? group->find(text.substr(last + 1, text.size() - last - 2)) : nullptr)
                    text = key->value;
                if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
                    text = text.substr(1, text.size() - 2);
            }
        }
        const float start = std::min(duration, entry.field("Time").as<float>(PropKind::Float));
        const float end = std::min(duration, entries.element(i + 1).field("Time").as<float>(PropKind::Float, duration));
        if (text.find_first_not_of(" \t\r\n") != std::string::npos && end > start)
            subtitles_.insert(subtitles_.begin() + place++, {std::move(text), subtitle_time_ + start, end - start, priority, wrap, op, translation});
    }
}

// GOG 0125ad60. Each linked agent selects a spawner. Keep repeated links
// and list order because the shared random stream advances for each member.
void td_set_blur_time(World& w, Object* info, Object* op) {
    if (info) w.set_float(info, "TdTimeDilation", std::clamp(w.get_float(op, "DesiredTimeDilation"), 0.f, 1000.f));
}

// 01258df0.
int td_language_output(const std::string& language) { return language == "int" ? 0 : language == "fra" ? 1 : 2; }

bool Kismet::find_cutscene_actors(Object* op) {
    auto destinations = linked_object_values(op, "Destination");
    auto targets = linked_object_values(op, "Target");
    Object* destination = destinations.empty() ? nullptr : destinations.front();
    Object* pawn = targets.empty() ? nullptr : targets.front();
    if (!has_class(pawn, lk_.find_class("TdGame.TdPlayerPawn")) || !world_.is_live(pawn)) pawn = nullptr;
    if (!has_class(destination, world_.actor_class()) || !world_.is_live(destination)) destination = nullptr;
    world_.set_object(op, "DestinationActor", destination);
    world_.set_object(op, "PlayerPawn", pawn);
    return destination && pawn;
}

static void td_set_crowd_damping(World& w, Object* op, const std::vector<Object*>& targets) {
    auto* agent_class = w.linker().find_class("Engine.CrowdAgent");
    const float lo = w.get_float(op, "MinDamping");
    const float hi = w.get_float(op, "MaxDamping");
    for (auto* target : targets) {
        if (!has_class(target, agent_class)) continue;
        auto* spawner = w.get_object(target, "Spawner");
        if (!spawner) continue;
        w.set_float(spawner, "MaxVelDamping", hi);
        w.set_float(spawner, "MinVelDamping", lo);
        const auto list = apt::property(spawner, "SpawnedList");
        for (int i = 0; i < list.array().num; ++i) {
            auto* agent = list.element(i).object();
            if (!agent) continue;
            const float unit = float(core_natives_crt_rand()) * (1.f / 32767.f);
            w.set_float(agent, "VelDamping", lo + (hi - lo) * unit);
        }
    }
}

void Kismet::run_native_activated(Object* op, int input_index) {
    if (!op || !op->cls) return;
    if (interface_action && ui_action_class_ && op->is_a(ui_action_class_)) {
        const uint32_t outputs = interface_action(op);
        for (int i = 0; i < 32; ++i)
            if (outputs >> i & 1) fire_output(op, i);
        return;
    }
    const std::string cls = op->cls->path();
    const bool vot05 = op->package && op->package->name() == "Chapter1_W1_VoT_05_S";
    const bool vot06 = op->package && op->package->name() == "Chapter1_W1_VoT_06_S";
    const bool standin = tutorial_standin_ && (vot05 || vot06);
    if (update_kind(op) == KindCrowd) {
        if (input_index == 0) crowd_start(op);
        else if (input_index == 1 || input_index == 2) {
            // 00fbef98 runs on activation, before the next latent update.
            if (input_index == 2) kill_agents(op);
            kset_bool(op, KbSpawningActive, false);
        }
        return;
    }
    if (cls == "TdGame.SeqAct_TdSetCrowdVelDamping") {
        td_set_crowd_damping(world_, op, linked_object_values(op, "Target"));
        return;
    }
    if (cls == "TdGame.SeqAct_TdTriggerSubtitle") {
        trigger_subtitle(op);
        dispatch_action_handlers(op);
        return;
    }
    if (cls == "TdGame.SeqAct_TdMuteAI") {
        // 012591f0 routes untargeted actions to the GameInfo voice manager.
        if (input_index > 1) return;
        auto targets = linked_object_values(op, "Target");
        targets.erase(std::remove(targets.begin(), targets.end(), nullptr), targets.end());
        if (targets.empty()) {
            Object* game = world_.get_object(world_.world_info(), "Game");
            if (auto* voice = world_.get_object(game, "VoiceOverManager"))
                world_.event(voice, input_index == 0 ? "Mute" : "UnMute");
        }
        for (auto* target : targets) {
            if (!world_.is_live(target)) continue;
            auto* ctrl = world_.get_object(target, "myController");
            if (has_class(target, lk_.find_class("TdGame.TdVehicle_Helicopter")))
                ctrl = world_.get_object(target, "Controller");
            if (ctrl && world_.is_live(ctrl)) td_spawn_flag(world_, ctrl, "OnMute", input_index == 0);
        }
        return;
    }
    if (cls == "TdGame.SeqAct_TdPhysXGate") {
        // 0125e6a0, bPhysXNotGate XOR the hardware PhysX flag (zero on Vita).
        kset_bool(op, KbAutoActivateOutputLinks, false);
        if (input_index) return;
        if (world_.get_bool(op, "bPhysXNotGate") || (physx_gate_shots && only_shots_behind(op))) fire_output(op, 0);
        return;
    }
    if (cls == "TdGame.SeqAct_TdDisarmRopeburn") {
        // 0125b010 stands in the place of the automatic outputs: one of the two, by the button of the player.
        kset_bool(op, KbAutoActivateOutputLinks, false);
        const auto pawns = linked_object_values(op, "PlayerPawn");
        auto* pawn = pawns.empty() ? nullptr : pawns.front();
        if (!has_class(pawn, lk_.find_class("TdGame.TdPlayerPawn"))) return;
        auto* controller = world_.get_object(pawn, "Controller");
        if (has_class(controller, lk_.find_class("TdGame.TdPlayerController")))
            fire_output(op, world_.get_bool(controller, "bRopeburnDisarmSucceeded") ? 0 : 1);
        return;
    }
    if (cls == "TdGame.SeqAct_TdSetTdTimeDilation") {
        td_set_blur_time(world_, world_.world_info(), op);
        return;
    }
    if (cls == "TdGame.SeqAct_TdHairPhysicsControl") {
        // 0125aef0
        const auto targets = linked_object_values(op, "Target");
        auto* pawn = targets.empty() ? nullptr : targets.front();
        if (has_class(pawn, lk_.find_class("TdGame.TdPlayerController"))) pawn = world_.get_object(pawn, "myPawn");
        if (has_class(pawn, lk_.find_class("TdGame.TdPlayerPawn")) && input_index <= 1)
            world_.event(pawn, input_index ? "DisableHairRagdoll" : "EnableHairRagdoll");
        return;
    }
    if ((cls == "Engine.SeqCond_IncrementFloat" || cls == "Engine.SeqCond_CompareFloat") &&
        lk_.profile() == GameProfile::MirrorsEdge) {
        // 00e19c70 uses addss, exact comparisons and five independent pins.
        // 00e19750 compares alone.
        const bool adds = cls == "Engine.SeqCond_IncrementFloat";
        kset_bool(op, KbAutoActivateOutputLinks, false);
        const float a = world_.get_float(op, "ValueA") + (adds ? kfloat(op, KIncrementAmount) : 0.f);
        const float b = world_.get_float(op, "ValueB");
        if (adds) world_.set_float(op, "ValueA", a);
        // 00e0e300 -> 00e1d200 publishes to every A, including read links.
        for (auto* var : adds ? named_variables(op, "A") : std::vector<Object*>{}) {
            if (!kprop(var, KFloatValue)) var = resolve_named(var);
            if (var && var->props) float_put(kprop(var, KFloatValue), var->props, a);
        }
        if (a <= b) fire_output(op, 0);
        if (a > b) fire_output(op, 1);
        if (a == b) fire_output(op, 2);
        if (a < b) fire_output(op, 3);
        if (a >= b) fire_output(op, 4);
        return;
    }
    if (cls == "TdGame.SeqCond_TdCaseLanguage") {
        kset_bool(op, KbAutoActivateOutputLinks, false);
        fire_output(op, td_language_output(game_language(world_.game_config())));
        return;
    }
    if (lk_.profile() == GameProfile::MirrorsEdge && cls == "Engine.SeqAct_SetMatInstScalarParam") {
        // 00e07130 dispatches to the MIC. Keep the existing instance and its overrides.
        Object* mic = world_.get_object(op, "MatInst");
        if (has_class(mic, lk_.find_class("Engine.MaterialInstanceConstant")))
            world_.event_parms(mic, "SetScalarParameterValue", [&](Function* fn, uint8_t* p) {
                Name name = world_.get_name(op, "ParamName");
                if (auto* field = prop_of(fn, "ParameterName")) std::memcpy(p + field->offset, &name, sizeof name);
                float_put(prop_of(fn, "Value"), p, world_.get_float(op, "ScalarValue"));
            }, {}, true);
        return;
    }
    const bool shake = cls == "TdGame.SeqAct_TdCameraShake";
    if (shake || cls == "TdGame.SeqAct_TdCameraFOV") {
        auto targets = linked_object_values(op, "Target");
        Object* pawn = targets.empty() ? nullptr : targets.front();
        // 0125a16c casts to TdPlayerController before reading myPawn (+624).
        if (has_class(pawn, lk_.find_class("TdGame.TdPlayerController")))
            pawn = world_.get_object(pawn, "myPawn");
        if (!has_class(pawn, lk_.find_class("TdGame.TdPlayerPawn")) || !world_.is_live(pawn)) pawn = nullptr;
        world_.set_object(op, "PlayerPawn", pawn);
        if (shake) {
            // PC 01259ee0. The controls draw random angles between these limits. Duration has no reader.
            auto* roll = pawn ? world_.get_object(pawn, "CameraNoiseControlRoll1p") : nullptr;
            auto* pitch = pawn ? world_.get_object(pawn, "CameraNoiseControlPitch1p") : nullptr;
            if (!roll || !pitch) return;
            const bool start = input_index == 0;
            for (auto* control : {roll, pitch}) {
                if (start) {
                    const int angle = int(world_.get_float(op, "Amplitude"));
                    set_int_field(world_, control, "MinAngle", -angle);
                    set_int_field(world_, control, "MaxAngle", angle);
                    world_.set_float(control, "Frequency",
                                     world_.get_float(op, "Frequency") * (control == pitch ? 1.1f : 1.f));
                }
                me_set_control_strength(world_, control, start ? 1.f : 0.f,
                                        world_.get_float(op, start ? "BlendIn" : "BlendOut"));
            }
            return;
        }
        if (pawn && input_index == 0) {
            const float fov = world_.get_float(op, "NewFOV");
            world_.event_parms(pawn, "SetFOV", [&](Function* fn, uint8_t* p) {
                float_put(prop_of(fn, "NewFOV"), p, fov);
                float_put(prop_of(fn, "Rate"), p, std::max(1.f, 2.f * std::abs(90.f - fov)));
            });
        }
        return;
    }
    if (cls == "AliceGame.SeqCond_IsPlayTest") {
        activate_named_output_link(op, "False");
        return;
    }
    if (cls == "Engine.SeqAct_PlayBinkMovie") {
        auto movie = str_at(world_.prop_of(op, "MovieName"), op->props);
        if (bink_backend_ && !movie.empty()) {
            bink_skip_requested_ = false;
            world_.set_bool(op, "bValidCall", true);
            bink_actions_[op] = {std::move(movie), input_index == 0, input_index == 1, false};
            activate_named_output_link(op, "Out");
        }
        return;
    }
    if (!standin && is_a(op, gfx_open_class_)) {
        Object* movie = world_.get_object(op, "Movie");
        bool started = false;
        const auto asset = ui_movie_asset(world_, movie);
        if (world_.local_player() && asset != UiAsset::Unknown) {
            const auto owners = var_objects(op, "Player Owner");
            const auto receivers = var_objects(op, "External Interface");
            if (!owners.empty() && owners.front())
                world_.set_object(movie, "PlayerOwner", owners.front());
            if (!receivers.empty() && receivers.front())
                world_.set_object(movie, "ExternalInterface", receivers.front());
            const bool paused = world_.get_bool(op, "bStartPaused");
            if (!ui_movie_player(world_, movie)) {
                // The op names the SwfMovie itself (GFxAction_OpenMovie.Movie);
                // the native UI runs it without a script-side player.
                started = world_.ui().open(movie, paused);
            } else world_.event_parms(movie, "Start", [&](Function* fn, uint8_t* data) {
                for (Property* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) &&
                        p->pk == PropKind::Bool) bool_set(p, data + p->offset, paused);
            }, [&](Function* fn, const uint8_t* data) {
                Property* p = fn->return_prop;
                started = p && p->pk == PropKind::Bool && bool_get(p, data + p->offset);
            }, true);
            if (started && world_.get_bool(op, "bTakeFocus"))
                world_.ui().focus(movie, true, world_.get_bool(op, "bCaptureInput"));
            if (started && asset == UiAsset::Title) {
                // The Chapter 1 startup goes directly to the player menu.
                world_.ui().pause(movie, false);
                world_.ui().invoke(movie, "showRoot");
            }
        }
        fire_output(op, started ? 0 : 1);
        return;
    }
    if (cls == "GFxUI.GFxAction_CloseMovie") {
        Object* movie = world_.get_object(op, "Movie");
        const bool unload = world_.get_bool(op, "bUnload");
        if (!ui_movie_player(world_, movie)) {
            world_.ui().close(movie);
            return;
        }
        world_.event_parms(movie, "Close", [&](Function* fn, uint8_t* data) {
            for (Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Bool)
                    bool_set(p, data + p->offset, unload);
        }, {}, true);
        return;
    }
    if (cls == "GFxUI.GFxAction_SetFocus") {
        world_.ui().focus(world_.get_object(op, "Movie"), true, world_.get_bool(op, "bCaptureInput"));
        return;
    }
    if (!standin && cls == "GFxUI.GFxAction_Invoke") {
        auto* method = world_.prop_of(op, "MethodName");
        auto* arguments = world_.prop_of(op, "Arguments");
        const uint8_t* data = arguments ? op->props + arguments->offset : nullptr;
        world_.ui().invoke(world_.get_object(op, "Movie"), str_at(method, op->props),
                           ui_argument(arguments, data), ui_argument(arguments, data, 1));
        return;
    }
    if (cls == "GFxUI.GFxAction_SetVariable") {
        const auto values = named_variables(op, "Value");
        if (values.empty()) return;
        Object* value = values.front();
        bool valid = false;
        const int32_t number = var_int(value, &valid);
        if (valid)
            world_.ui().set_variable(world_.get_object(op, "Movie"),
                                     str_at(world_.prop_of(op, "Variable"), op->props), number);
        return;
    }
    auto targets = [&]() { return var_objects(op, "Targets"); };
    auto player_targets = [&]() {
        std::vector<Object*> result;
        auto* player_var = lk_.find_class("Engine.SeqVar_Player");
        for (auto* var : variables_matching(op, player_var, "")) {
            if (!var || !var->is_a(player_var)) continue;
            update_players_list(var);
            auto players = object_array(world_, var, "Players");
            if (world_.get_bool(var, "bAllPlayers")) {
                for (auto* pc : players)
                    if (std::find(result.begin(), result.end(), pc) == result.end()) result.push_back(pc);
            } else if (!players.empty()) {
                const int32_t index = kint(var, KPlayerIdx);
                auto* pc = players[index >= 0 && size_t(index) < players.size() ? size_t(index) : 0];
                if (std::find(result.begin(), result.end(), pc) == result.end()) result.push_back(pc);
            }
        }
        return result;
    };
    // The impulse on an input link while the op runs its Activated step.
    auto input_impulse = [&](int i) {
        uint8_t* in = input_link(op, i);
        return in && bool_at(n_.il_impulse, in);
    };
    auto play_sound = [&]() {
        // USeqAct_PlaySound (and its AliceGame.SeqAct_Speak subclass): the
        // action starts the cue, fires Out at once and stays latent for the
        // cooked cue duration, then fires Finished. The cue's Duration field is
        // the audio data's length (docs/AUDIO.md); without a cue the action
        // completes at once.
        Object* cue = kobject(op, KPlaySound);
        float duration = kfloat(op, KSoundDuration);
        if (duration <= 0.f) {
            if (cue) duration = kfloat(cue, KDuration);
            else {
                duration = 0.f;
                stop(op, "no SoundCue; Out and Finished fire at once");
                log_once("kismet-nosound:" + op->path(),
                         "Kismet sound action has no SoundCue; Out and Finished fire at once");
            }
        }
        duration += kfloat(op, KExtraDelay);
        if (duration < 0.f) duration = 0.f;
        if (uint8_t* a = kaddr(op, KSoundDuration)) std::memcpy(a, &duration, 4);
        kset_bool(op, KbStopped, false);
        const std::string cue_name = cue && !cue->name.none() ? names().str(cue->name) : "None";
        log_once("kismet-sound:" + cue_name,
                 "Kismet sound: " + cue_name + format_string(" (%.3f s); the action waits the "
                 "cooked cue duration, no subtitles are rendered (docs/AUDIO.md)", double(duration)));
        if (trace_on_) trace("f" + std::to_string(frame_) + " sound " + op_label(op) + " cue " + cue_name +
              format_string(" %.3f s", double(duration)));
        fire_output(op, 0);
    };
    if (cls == "Engine.SeqAct_ActivateRemoteEvent") {
        const auto tag = kname(op, KEventName);
        if (tag.none()) return;
        Object* instigator = kobject(op, KInstigator);
        Object* world = nullptr;
        if (lk_.profile() == GameProfile::MirrorsEdge) {
            // 0x00e36500: the world is the originator, and the instigator too if there is none.
            world = world_.world_info();
            if (!instigator) kset_object(op, KInstigator, instigator = world);
        }
        send_remote(tag, instigator, world);
    } else if (retail_extent_enabled() && (cls == "Engine.SeqAct_AddInt" ||
                                           cls == "Engine.SeqAct_SubtractInt")) {
        const auto sum = [&](const char* connector, int32_t fallback) {
            uint32_t result = 0;
            bool found = false;
            for (auto* variable : named_variables(op, connector)) {
                bool valid = false;
                const int32_t value = var_int(variable, &valid);
                if (valid) { result += uint32_t(value); found = true; }
            }
            return found ? result : uint32_t(fallback);
        };
        const uint32_t a = sum("A", kint(op, KValueA));
        const uint32_t b = sum("B", kint(op, KValueB));
        const uint32_t bits = cls == "Engine.SeqAct_AddInt" ? a + b : a - b;
        int32_t result;
        std::memcpy(&result, &bits, sizeof result);
        for (auto* variable : named_variables(op, "IntResult")) set_var_int(variable, result);
        if (auto* p = world_.prop_of(op, "IntResult")) int_put(p, op->props, result);
        world_.set_float(op, "FloatResult", float(result));
    } else if (retail_extent_enabled() && (cls == "Engine.SeqAct_AddFloat" || cls == "Engine.SeqAct_SubtractFloat")) {
        // 0x00e17ea0 and 0x00e18b50
        const auto value = [&](const char* connector, const char* field) {
            float sum = 0.f;
            bool found = false;
            for (auto* variable : named_variables(op, connector)) {
                if (auto* named = resolve_named(variable)) variable = named;
                if (kprop(variable, KFloatValue)) {
                    sum += kfloat(variable, KFloatValue);
                    found = true;
                }
            }
            return found ? sum : world_.get_float(op, field);
        };
        const float a = value("A", "ValueA"), b = value("B", "ValueB"), result = cls == "Engine.SeqAct_AddFloat" ? a + b : a - b;
        world_.set_float(op, "FloatResult", result);
        const auto whole = int32_t(std::lrint(result));  // to the nearest, a half to the even one
        if (auto* p = world_.prop_of(op, "IntResult")) int_put(p, op->props, whole);
        for (auto* variable : named_variables(op, "IntResult")) set_var_int(variable, whole);
        for (auto* variable : named_variables(op, "FloatResult")) {
            if (auto* named = resolve_named(variable)) variable = named;
            if (variable && variable->props) float_put(kprop(variable, KFloatValue), variable->props, result);
        }
    } else if (lk_.profile() == GameProfile::MirrorsEdge && (cls == "Engine.SeqAct_SetInt" || cls == "Engine.SeqAct_SetFloat")) {
        // 0x00e18890 and 0x00e187d0: the field Value, which the linked variables have filled, goes into the field Target.
        Property *from = world_.prop_of(op, "Value"), *to = world_.prop_of(op, "Target");
        if (from && to && op->props && from->pk == to->pk) {
            std::memcpy(op->props + to->offset, op->props + from->offset, 4);
            for (auto* variable : named_variables(op, "Target")) {
                if (from->pk == PropKind::Int) {
                    set_var_int(variable, int_at(from, op->props));
                    continue;
                }
                if (auto* named = resolve_named(variable)) variable = named;
                if (variable && variable->props) float_put(kprop(variable, KFloatValue), variable->props, world_.get_float(op, "Value"));
            }
        }
    } else if (retail_extent_enabled() && cls == "Engine.SeqAct_SetFloat") {
        float result = 0.f;
        bool found = false;
        for (auto* variable : named_variables(op, "Value")) {
            if (auto* named = resolve_named(variable)) variable = named;
            if (kprop(variable, KFloatValue)) {
                result += kfloat(variable, KFloatValue);
                found = true;
            }
        }
        if (!found) result = world_.get_float(op, "DefaultValue");
        for (auto* variable : named_variables(op, "Target")) {
            if (auto* named = resolve_named(variable)) variable = named;
            if (variable && variable->props) float_put(kprop(variable, KFloatValue), variable->props, result);
        }
    } else if (cls == "Engine.SeqAct_SetInt" && retail_extent_enabled()) {
        int32_t result = 0;
        const auto values = named_variables(op, "Value");
        if (!values.empty()) {
            for (auto* value : values) {
                bool valid = false;
                result += var_int(value, &valid);
            }
        } else if (Property* vp = world_.prop_of(op, "Value"); vp && vp->pk == PropKind::Array && op->props) {
            if (Property* inner = prop_inner(vp); inner && inner->pk == PropKind::Int) {
                const auto* arr = reinterpret_cast<const ScriptArray*>(op->props + vp->offset);
                const auto* ints = static_cast<const int32_t*>(arr->data);
                for (int32_t i = 0; ints && i < arr->num; ++i) result += ints[i];
            }
        }
        for (auto* target : named_variables(op, "Target")) set_var_int(target, result);
    } else if (retail_extent_enabled() && cls == "Engine.SeqAct_SetObject") {
        const auto values = named_variables(op, "Value");
        auto* value = values.empty() ? nullptr : var_object(values.front());
        // 0x00e089d0: an empty variable gives the default too.
        if (values.empty() || (!value && lk_.profile() == GameProfile::MirrorsEdge)) value = world_.get_object(op, "DefaultValue");
        for (auto* target : named_variables(op, "Target")) {
            if (!kprop(target, KObjValue)) target = resolve_named(target);
            if (target) kset_object(target, KObjValue, value);
        }
    } else if (cls == "Engine.SeqAct_SetBool") {
        bool value = kbool(op, KDefaultValue);
        std::vector<Object*> vals = named_variables(op, "Value");
        if (!vals.empty()) {
            bool ok = false;
            bool v = var_bool(vals.front(), &ok);
            if (ok) value = v;
        }
        for (Object* v : named_variables(op, "Target")) set_var_bool(v, value);
    } else if (cls == "Engine.SeqAct_SetMesh" && retail_extent_enabled()) {
        const bool skeletal = world_.get_byte(op, "MeshType") == 1;
        auto* mesh = world_.get_object(op, skeletal ? "NewSkeletalMesh" : "NewStaticMesh");
        for (auto* actor : target_objs(op)) {
            auto* component = apt::property(actor, skeletal ? "SkeletalMeshComponent" : "StaticMeshComponent").object();
            if (!component && skeletal) component = apt::property(actor, "Mesh").object();
            if (!component) continue;
            world_.event_parms(component, skeletal ? "SetSkeletalMesh" : "SetStaticMesh",
                               [&](Function* fn, uint8_t* parms) {
                for (auto* p : fn->own_props) {
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object &&
                        !(p->prop_flags & CPF_ReturnParm)) {
                        std::memcpy(parms + p->offset, &mesh, sizeof mesh);
                        break;
                    }
                }
            });
        }
    } else if (cls == "AliceGame.SeqAct_ToggleRailRide") {
        auto bound = var_objects(op, "Target", true);
        if (bound.empty()) bound = object_array(world_, op, "Targets");
        auto* actor = bound.empty() ? nullptr : bound.front();
        if (!has_class(actor, lk_.find_class("AliceGame.RailRideActor")) || !world_.is_live(actor)) {
            // Return before the ordinary SequenceAction tail if the first
            // explicit target is null or the wrong type (retail 0x82AF1258).
            return;
        }
        const bool previous = world_.get_bool(actor, "bActived");
        const bool enabled = input_impulse(0) ||
            (!input_impulse(1) && (input_impulse(2) ? !previous : previous));
        world_.set_bool(actor, "bActived", enabled);
        if (auto* player = world_.local_player()) {
            auto* controller = player->controller();
            if (has_class(controller, lk_.find_class("AliceGame.AlicePlayerController")))
                world_.set_bool(controller, "bInRailRideMode", enabled);
        }
        dispatch_action_handlers(op);
        if (kbool(op, KbAutoActivateOutputLinks)) fire_output(op, 0);
    } else if (cls == "AliceGame.SeqAct_Fire2DTurret") {
        // 0x82AF1C48 copies the action state into the typed targets.
        // It does not synchronously call their cooked Fire function.
        auto bound = target_objs(op);
        const auto* turret = lk_.find_class("AliceGame.Alice2DTurret");
        for (auto* actor : bound) {
            if (!actor || !actor->is_a(turret) || !world_.is_live(actor)) continue;
            auto state = world_.turret_fire_state(actor);
            if (input_impulse(0)) state.shooting = true;
            else if (input_impulse(1)) state.shooting = false;
            state.keep_firing = world_.get_bool(op, "bKeepFiring");
            world_.set_turret_fire_state(actor, state);
        }
    } else if (cls == "Engine.SeqAct_Toggle") {
        for (Object* v : named_variables(op, "Target")) {
            bool ok = false;
            bool cur = var_bool(v, &ok);
            if (ok) set_var_bool(v, !cur);
        }
        if (kbool(op, KbCallHandler)) {
            for (Object* receiver : target_objs(op)) {
                const bool volume = receiver->is_a(lk_.find_class("Engine.LevelStreamingVolume"));
                const bool aim_switch = receiver->is_a(lk_.find_class("AliceGame.AimSwitchActorBase"));
                const bool floating_mine = has_class(receiver, lk_.find_class("AliceGame.FloatingMine"));
                if (!volume && !aim_switch && !floating_mine) continue;
                if (!world_.call_with_object(receiver, names().make("OnToggle"), op, "OnToggle")) {
                    stop(op, "OnToggle missing on " + receiver->path());
                }
            }
        }
    } else if (cls == "Engine.SeqAct_Destroy" || cls == "AliceGame.SeqAct_ToggleContextActor" ||
               cls == "Kynapse.SeqAct_SphinxNotifyKismetControl" ||
               cls == "Kynapse.SeqAct_SphinxSubConditionNotify" ||
               cls == "Kynapse.SeqAct_SphinxNotifyTeammateFight") {
        if (!kbool(op, KbCallHandler)) return;
        const bool sphinx = cls.rfind("Kynapse.", 0) == 0;
        const char* handler = cls == "Kynapse.SeqAct_SphinxSubConditionNotify" ? "OnSphinxSubConditionNotify" :
                              cls == "Kynapse.SeqAct_SphinxNotifyTeammateFight" ? "OnSphinxNotifyTeammateFight" :
                              sphinx ? "OnSphinxNotifyKismetControl" :
                              cls == "Engine.SeqAct_Destroy" ? "OnDestroy" : "OnToggleContextActor";
        for (Object* receiver : target_objs(op)) {
            if (sphinx && receiver->is_a(world_.pawn_class()))
                receiver = world_.get_object(receiver, "Controller");
            if (!receiver || !world_.is_live(receiver)) continue;
            if (!world_.call_with_object(receiver, names().make(handler), op, handler))
                stop(op, std::string(handler) + " missing on " + receiver->path());
            else if (cls == "Kynapse.SeqAct_SphinxNotifyKismetControl")
                if (trace_on_) trace("f" + std::to_string(frame_) + " Sphinx Kismet control " + receiver->path() +
                      (world_.get_bool(op, "bSetKismetControl") ? " on" : " off"));
        }
    } else if (cls == "AliceGame.SeqAct_ToggleUI" && action_in_package(op, "Chapter1_W2_RR_02_S") &&
               str_at(world_.prop_of(op, "UIText"), op->props) == "Tut_Hysteria") {
        // Only the specified tutorial state is owned here, not Hysteria
        // admission, timing/effects or a guessed GFx presentation.
        const bool visible = input_impulse(0);
        world_.ui().set_kismet_tutorial(visible ? "Tut_Hysteria" : "");
        if (trace_on_) trace("f" + std::to_string(frame_) + " tutorial Tut_Hysteria " + (visible ? "on" : "off"));
    } else if (retail_extent_enabled() && cls == "AliceGame.SeqAct_ToggleUI") {
        const auto text = str_at(world_.prop_of(op, "UIText"), op->props);
        const auto type = world_.get_byte(op, "UIType");
        if (!text.empty() && (type == 0 || type == 3)) {
            const bool show = input_impulse(0);
            world_.ui().set_timed_kismet_text(type, show ? text : std::string(),
                                              world_.get_float(op, "Duration"));
        }
    } else if (cls == "AliceGame.SeqAct_ChapterCompleted") {
        if (!kbool(op, KbCallHandler)) return;
        const Name handler = names().make("OnChapterCompleted");
        auto receivers = player_targets();
        for (auto* receiver : target_objs(op)) {
            if (receiver->is_a(world_.pawn_class())) receiver = kobject(receiver, KController);
            if (receiver && std::find(receivers.begin(), receivers.end(), receiver) == receivers.end())
                receivers.push_back(receiver);
        }
        for (auto* receiver : receivers) {
            if (!world_.is_live(receiver)) continue;
            if (world_.call_with_object(receiver, handler, op, "OnChapterCompleted"))
                if (trace_on_) trace("f" + std::to_string(frame_) + " OnChapterCompleted " + receiver->path());
        }
        if (receivers.empty()) stop(op, "chapter completion has no player target");
    } else if (cls == "Engine.SeqAct_ConsoleCommand") {
        if (!kbool(op, KbCallHandler)) return;
        auto receivers = target_objs(op);
        auto* player_var = lk_.find_class("Engine.SeqVar_Player");
        for (auto* var : named_variables(op, "Target")) {
            if (!player_var || !var->is_a(player_var)) continue;
            update_players_list(var);
            const auto players = object_array(world_, var, "Players");
            if (world_.get_bool(var, "bAllPlayers")) {
                for (auto* controller : players)
                    if (std::find(receivers.begin(), receivers.end(), controller) == receivers.end())
                        receivers.push_back(controller);
            } else {
                int32_t index = 0;
                if (auto* property = world_.prop_of(var, "PlayerIdx");
                    var->props && property && property->pk == PropKind::Int)
                    std::memcpy(&index, var->props + property->offset, sizeof index);
                if (index >= 0 && size_t(index) < players.size() &&
                    std::find(receivers.begin(), receivers.end(), players[index]) == receivers.end())
                    receivers.push_back(players[index]);
            }
        }
        for (auto* receiver : receivers)
            if (world_.is_live(receiver))
                world_.call_with_object(receiver, names().make("OnConsoleCommand"), op, "OnConsoleCommand");
    } else if (cls == "Engine.SeqAct_SetPhysics") {
        if (!kbool(op, KbCallHandler)) return;
        for (Object* target : target_objs(op)) {
            if (!target->is_a(world_.actor_class()) || !world_.is_live(target)) continue;
            const bool handled = world_.event_parms(target, "OnSetPhysics", [&](Function* fn, uint8_t* parms) {
                if (Property* action = fn->find_prop(names().make("Action")))
                    std::memcpy(parms + action->offset, &op, sizeof op);
            });
            if (!handled) stop(op, "OnSetPhysics failed on " + target->path());
            else if (trace_on_)
                if (trace_on_) trace("f" + std::to_string(frame_) + " OnSetPhysics " + target->path() +
                      " requested " + std::to_string(world_.get_byte(op, "newPhysics")));
        }
    } else if (cls == "Engine.SeqAct_Teleport") {
        // Legacy fallback for as-yet unqualified teleport scenes.
        Object* dest = nullptr;
        std::vector<Object*> d = var_objects(op, "Destination");
        if (!d.empty()) dest = d.front();
        if (dest) {
            Vec3 loc = world_.get_vec(dest, "Location");
            Rot3 rot = world_.get_rot(dest, "Rotation");
            for (Object* t : targets()) {
                Object* actor = t;
                if (actor && !has_class(actor, world_.actor_class())) actor = kobject(actor, KPawn);
                if (!actor) continue;
                world_.set_vec(actor, "Location", loc);
                if (kbool(op, KbUpdateRotation)) world_.set_rot(actor, "Rotation", rot);
            }
        }
    } else if (cls == "Engine.SeqAct_ToggleHidden") {
        // USequenceAction::Activated calls each target's OnToggleHidden,
        // redirecting between pawn and controller when the target lacks it.
        // Actor.OnToggleHidden reads the impulse: Hide, UnHide, else toggle.
        if (!kbool(op, KbCallHandler)) return;
        const Name handler = names().make("OnToggleHidden");
        for (Object* target : target_objs(op)) {
            Object* receiver = target;
            if (!vm_.find_function(receiver, handler)) {
                if (receiver->is_a(world_.pawn_class())) receiver = world_.get_object(receiver, "Controller");
                else receiver = kobject(receiver, KPawn);
            }
            if (!receiver || !world_.is_live(receiver) || !vm_.find_function(receiver, handler)) continue;
            const bool handled = world_.event_parms(receiver, "OnToggleHidden", [&](Function* fn, uint8_t* parms) {
                if (Property* action = fn->find_prop(names().make("Action")))
                    std::memcpy(parms + action->offset, &op, sizeof op);
            });
            if (!handled) stop(op, "OnToggleHidden failed on " + receiver->path());
            else if (trace_on_)
                if (trace_on_) trace("f" + std::to_string(frame_) + " OnToggleHidden " + receiver->path() + " input " +
                      std::to_string(input_index) + " hidden " + std::to_string(world_.get_bool(receiver, "bHidden")));
        }
    } else if (cls == "Engine.SeqAct_CameraFade") {
        float_put(kprop(op, KFadeTimeRemaining), op->props, kfloat(op, KFadeTime));
        auto* cached = reinterpret_cast<ScriptArray*>(kaddr(op, KCachedPCs));
        std::vector<Object*> pcs;
        auto* pc_class = lk_.find_class("Engine.PlayerController");
        if (auto* targets = reinterpret_cast<ScriptArray*>(kaddr(op, KTargets));
            targets && targets->num > 0) {
            for (int i = 0; i < targets->num; ++i) {
                Object* target = static_cast<Object**>(targets->data)[i];
                if (target && target->is_a(world_.pawn_class()))
                    target = world_.get_object(target, "Controller");
                if (has_class(target, pc_class) && world_.is_live(target)) pcs.push_back(target);
            }
        } else {
            for (Object* target : world_.actors())
                if (has_class(target, pc_class) && world_.is_live(target)) pcs.push_back(target);
        }
        if (cached) {
            array_resize(*cached, int32_t(pcs.size()), sizeof(Object*));
            if (!pcs.empty()) std::memcpy(cached->data, pcs.data(), pcs.size() * sizeof(Object*));
            for (Object* pc : pcs) note_reference(op, pc);
        }
        for (Object* pc : pcs) set_client_camera_fade(pc, op, true);
        fire_output(op, 0);
    } else if (cls == "AliceGame.SeqAct_SwitchLand") {
        stop(op, "land/archetype switch is not simulated; Out fires as on completion");
        log_once("AliceGame.SeqAct_SwitchLand",
                 "Kismet SwitchLand: the land/archetype switch is not simulated; the output fires "
                 "as on completion");
    } else if (cls == "Engine.SeqAct_MultiLevelStreaming" || cls == "Engine.SeqAct_LevelStreaming") {
        // Both subclasses use the Load and Unload impulses of
        // USeqAct_LevelStreamingBase::ActivateLevel.
        if (Streaming* streaming = streaming_instance()) {
            const auto levels = cls == "Engine.SeqAct_MultiLevelStreaming"
                ? combo_level_names(op, KLevels) : std::vector<std::string>{single_level_name(op)};
            const bool visible = kbool(op, KbMakeVisibleAfterLoad);
            for (const std::string& name : levels) {
                if (name.empty()) continue;
                if (w2_multilevel_unload(op, input_index) ||
                    (streaming->stock_kismet_actions() && input_index == 1))
                    streaming->release_request(name);
                else if (!streaming->stock_kismet_actions() || input_index == 0)
                    streaming->request(name, visible);
            }
            kset_bool(op, KbStatusIsOk, false);
            if (kbool(op, KbUnloadAllOtherLevels))
                stop(op, "bUnloadAllOtherLevels is not simulated; only named levels change");
        }
    } else if (cls == "Engine.SeqAct_BlendTwoMatineeAnim") {
        // Retail 0x826D31F8 writes the requested duration to the target
        // skeletal component, then forwards the two authored Matinee inputs.
        kset_bool(op, KbAutoActivateOutputLinks, false);
        if (!input_impulse(0)) return;
        const float blend_time = world_.get_float(op, "BlendTime");
        for (Object* target : target_objs(op)) {
            Object* mesh = target;
            if (!world_.prop_of(mesh, "DesiredMatineeBlendTime"))
                mesh = world_.get_object(target, "SkeletalMeshComponent");
            if (!mesh) mesh = world_.get_object(target, "Mesh");
            if (mesh) world_.set_float(mesh, "DesiredMatineeBlendTime", blend_time);
        }
        fire_output(op, 0);
        fire_output(op, 1);
    } else if (cls == "Engine.SeqAct_PlayMusicTrack") {
        // AudioRuntime polls the activation count after Kismet and consumes
        // the action's cooked MusicTrack, including stop/fade entries.
    } else if (cls == "Engine.SeqAct_SetSoundMode") {
        stop(op, "the SoundClassesAndModes asset is absent; the sound mode is unchanged");
        log_once("Engine.SeqAct_SetSoundMode",
                 "Kismet SetSoundMode: the SoundClassesAndModes asset is not in the cook; the sound "
                 "mode is unchanged (docs/AUDIO.md)");
    } else if (cls == "Engine.SeqAct_Switch") {
        kset_bool(op, KbAutoActivateOutputLinks, false);
        if (retail_extent_enabled() || lk_.profile() == GameProfile::MirrorsEdge) {
            // Retail reads the current one-based slot, fires that link, then
            // advances it. The authored Index variable and auto-disable are
            // orthogonal; preserve both when they appear on the same action.
            auto* values = reinterpret_cast<ScriptArray*>(kaddr(op, KIndices));
            auto* outputs = reinterpret_cast<ScriptArray*>(kaddr(op, KOutputLinks));
            auto* output_field = kprop(op, KOutputLinks);
            if (!values || !outputs || !output_field || outputs->num <= 0 || !outputs->data ||
                !input_impulse(0)) return;
            const auto links = named_variables(op, "Index");
            auto* rows = static_cast<int32_t*>(values->data);
            const auto stride = stride_of(output_field);
            const bool loop = kbool(op, KbLooping);
            const bool disable = world_.get_bool(op, "bAutoDisableLinks");
            const int32_t increment = kint(op, KIncrementAmount);
            for (int32_t i = 0; rows && i < values->num; ++i) {
                bool linked = false;
                const int32_t linked_index = i < int32_t(links.size()) ? var_int(links[i], &linked) : 0;
                const int32_t index = linked ? linked_index : rows[i];
                if (index >= 1 && index <= outputs->num && fire_output(op, index - 1) && disable)
                    bool_put(n_.ol_disabled, static_cast<uint8_t*>(outputs->data) +
                             size_t(index - 1) * stride, true);
                if (increment != 0) {
                    int64_t next = int64_t(index) + increment;
                    if (loop) next = 1 + ((next - 1) % outputs->num + outputs->num) % outputs->num;
                    rows[i] = int32_t(std::clamp(next, int64_t(INT32_MIN), int64_t(INT32_MAX)));
                    if (linked) set_var_int(links[i], rows[i]);
                }
            }
        } else {
            // Keep the legacy tape's zero-based load behavior.
            const auto indices = int_array(op, KIndices);
            const int link_count = kint(op, KLinkCount);
            if (!indices.empty()) {
                for (int idx : indices)
                    if (idx >= 0 && (link_count <= 0 || idx < link_count)) fire_output(op, idx);
            } else {
                int idx = kint(op, KIndex);
                if (idx >= 0 && (link_count <= 0 || idx < link_count)) fire_output(op, idx);
                const int inc = kint(op, KIncrementAmount);
                idx += inc ? inc : 1;
                if (kbool(op, KbLooping) && link_count > 0) idx %= link_count;
                if (uint8_t* a = kaddr(op, KIndex)) std::memcpy(a, &idx, 4);
            }
        }
    } else if (cls == "Engine.SeqAct_SetBlockRigidBody") {
        // USeqAct_SetBlockRigidBody: input 0 enables, input 1 disables (the
        // cooked class has two input links and a Targets variable link). The
        // runtime writes the actors' BlockRigidBody flag; there is no physics
        // body to update (docs/KNOWN_DIVERGENCES.md).
        bool enable = input_index == 0;
        if (Property* p = kprop(op, KbNewBlockRigidBody))
            if (p->pk == PropKind::Bool) enable = bool_get(p, op->props + p->offset);
        for (Object* t : targets()) {
            if (!t || !t->props || !t->cls) continue;
            if (Property* p = kprop(t, KBlockRigidBody))
                if (p->pk == PropKind::Bool) bool_set(p, t->props + p->offset, enable);
        }
        stop(op, "no physics body exists to block; BlockRigidBody is written");
        log_once("Engine.SeqAct_SetBlockRigidBody",
                 "Kismet SetBlockRigidBody: BlockRigidBody is written; no physics body exists to "
                 "update");
    } else if ((cls == "Engine.SeqAct_PlaySound" && lk_.profile() == GameProfile::MirrorsEdge) ||
               cls == "TdGame.SeqAct_TdPlaySound" || cls == "TdGame.SeqAct_TdPlaySoundOnRandomAI") {
        td_play_sound_activated(op, input_index, true);
    } else if (cls == "Engine.SeqAct_PlaySound" || cls == "AliceGame.SeqAct_Speak") {
        play_sound();
    } else if (cls == "Engine.SeqAct_CrossFadeMusicTracks") {
        crossfade_music_activated(op, input_index);
    } else if (cls == "Engine.SeqAct_SetMusicTrack") {
        set_music_track_activated(op);
    } else if (cls == "Engine.SeqAct_SetString") {
        // cpptext Activated(): Target = Value. PopulateLinkedVariableValues
        // has already copied every linked Value into the action's own Value;
        // write the string targets directly because their PropertyName is the
        // writeable Target slot.
        const std::string stored = str_at(world_.prop_of(op, "Value"), op->props);
        if (Property* target_prop = world_.prop_of(op, "Target"); target_prop && target_prop->pk == PropKind::Str)
            str_set(*reinterpret_cast<ScriptArray*>(op->props + target_prop->offset), stored);
        for (Object* variable : named_variables(op, "Target")) {
            if (!kprop(variable, KStrValue))
                if (Object* named = resolve_named(variable)) variable = named;
            if (variable && variable->props)
                if (Property* target = kprop(variable, KStrValue); target && target->pk == PropKind::Str)
                    str_set(*reinterpret_cast<ScriptArray*>(variable->props + target->offset), stored);
        }
    } else if (cls == "Engine.SeqAct_DelaySwitch" && lk_.profile() == GameProfile::MirrorsEdge) {
        delay_switch_activated(op);
    } else if (cls == "Engine.SeqAct_ForceGarbageCollection" && lk_.profile() == GameProfile::MirrorsEdge) {
        // 0x00e08d30 asks each player controller. The level collector runs in Update below.
        if (auto* player = lk_.find_class("Engine.PlayerController"))
            for (auto* controller : world_.controller_list())
                if (controller->is_a(player)) call_event(controller, "ClientForceGarbageCollection");
    } else if (cls == "Engine.SeqAct_ForceMaterialMipsResident" && lk_.profile() == GameProfile::MirrorsEdge) {
        float_put(kprop(op, KRemainingTime), op->props, world_.get_float(op, "ForceDuration"));
    } else if (cls == "Engine.SeqAct_CauseDamageRadial" && lk_.profile() == GameProfile::MirrorsEdge) {
        radial_damage(op);
    } else if (cls == "Engine.SeqAct_Delay" || cls == "Engine.SeqAct_WaitForLevelsVisible") {
        // The action starts on activation; the wait or countdown runs in Update.
    } else if (cls == "AliceGame.SeqAct_Checkpoint") {
        stop(op, "checkpoint save/load data is not implemented");
        log_once("AliceGame.SeqAct_Checkpoint",
                 "Kismet checkpoint: chapter 1 has a startup restore. This action runs its "
                 "script without reading or writing save data");
    } else if (cls == "Engine.SeqAct_RandomSwitch" &&
               !(retail_extent_enabled() && op->package &&
                 op->package->name().rfind("Chapter1_W1_", 0) == 0)) {
        // Retail 0x826D2778. Reset is independent of In, and always comes first.
        Property* links_prop = kprop(op, KOutputLinks);
        auto* links = reinterpret_cast<ScriptArray*>(kaddr(op, KOutputLinks));
        const int stride = stride_of(links_prop);
        auto row = [&](int32_t i) { return static_cast<uint8_t*>(links->data) + size_t(i) * stride; };
        auto* saved = reinterpret_cast<ScriptArray*>(kaddr(op, KAutoDisabledIndices));
        const bool auto_disable = world_.get_bool(op, "bAutoDisableLinks");
        auto restore = [&](std::vector<int32_t>* retry) {
            if (!saved) return;
            for (int32_t i = 0; saved->data && i < saved->num; ++i) {
                int32_t index;
                std::memcpy(&index, static_cast<const uint8_t*>(saved->data) + size_t(i) * 4, 4);
                if (!links || !links->data || index < 0 || index >= links->num) continue;
                bool_put(n_.ol_disabled, row(index), false);
                if (retry && !bool_at(n_.ol_disabled_pig, row(index))) retry->push_back(index);
            }
            array_resize(*saved, 0, 4);
        };
        if (input_impulse(1)) restore(nullptr);
        if (!input_impulse(0) || !links || !links->data) return;

        std::vector<int32_t> candidates;
        for (int32_t i = 0; i < links->num; ++i)
            if (!bool_at(n_.ol_disabled, row(i)) && !bool_at(n_.ol_disabled_pig, row(i)))
                candidates.push_back(i);  // unwired outputs are candidates too
        if (candidates.empty() && auto_disable && world_.get_bool(op, "bLooping"))
            restore(&candidates);  // recorded order, not physical order
        if (candidates.empty()) return;

        const int32_t selected = candidates[core_natives_crt_rand() % candidates.size()];
        // process_impulses consumes this even though future draws must skip the row.
        bool_put(n_.ol_impulse, row(selected), true);
        ++output_epoch_;
        if (auto_disable && saved) {
            const int32_t at = saved->num;
            array_resize(*saved, at + 1, 4);
            std::memcpy(static_cast<uint8_t*>(saved->data) + size_t(at) * 4, &selected, 4);
            bool_put(n_.ol_disabled, row(selected), true);
        }
        const int32_t index = selected + 1;
        const auto* vars = reinterpret_cast<const ScriptArray*>(kaddr(op, KVariableLinks));
        const int var_stride = stride_of(kprop(op, KVariableLinks));
        const Name indices = names().make("Indices");
        for (int32_t i = 0; vars && vars->data && i < vars->num; ++i) {
            auto* vlink = static_cast<uint8_t*>(vars->data) + size_t(i) * var_stride;
            if (name_at(n_.vl_prop, vlink) != indices) continue;
            for (Object* v : link_objects(op, i)) {
                if (Object* named = resolve_named(v)) v = named;
                if (uint8_t* addr = kaddr(v, KIntValue)) std::memcpy(addr, &index, 4);
            }
        }
    } else if (cls == "Engine.SeqAct_Gate") {
        // USeqAct_Gate::Activated: Open arms bOpen and the AutoCloseCount
        // threshold, Close clears it, Toggle flips it (arming on open); an In
        // impulse then passes only while the gate is open, and an open gate
        // whose ActivateCount reached CurrentCloseCount closes itself.
        const bool in_impulse = input_impulse(0);
        const int activate_count = kint(op, KActivateCount);
        const int auto_close = kint(op, KAutoCloseCount);
        // Retail also decrements CurrentCloseCount when the In input fires
        // together with Open/Toggle; this runtime sets only the activated
        // input's impulse, so that path is dead here (deferred: making
        // multi-input impulses live is a scheduler change).
        if (input_impulse(1)) {
            kset_bool(op, KbOpen, true);
            int ccc = activate_count + auto_close;
            if (uint8_t* a = kaddr(op, KCurrentCloseCount)) std::memcpy(a, &ccc, 4);
        } else if (input_impulse(2)) {
            kset_bool(op, KbOpen, false);
        } else if (input_impulse(3)) {
            const bool open = !kbool(op, KbOpen);
            kset_bool(op, KbOpen, open);
            if (open) {
                int ccc = activate_count + auto_close;
                if (uint8_t* a = kaddr(op, KCurrentCloseCount)) std::memcpy(a, &ccc, 4);
            }
        }
        if (trace_on_) trace("f" + std::to_string(frame_) + " gate " + op_label(op) +
              (kbool(op, KbOpen) ? " open" : " closed") +
              (in_impulse ? " (In impulse)" : ""));
        if (kbool(op, KbOpen) && in_impulse) {
            fire_output(op, 0);
            // The class of Mirror's Edge has no CurrentCloseCount: the limit is AutoCloseCount itself.
            const int32_t limit = lk_.profile() == GameProfile::MirrorsEdge ? auto_close : kint(op, KCurrentCloseCount);
            if (auto_close > 0 && activate_count >= limit)
                kset_bool(op, KbOpen, false);  // closed due to autocount exceeded
        }
    } else if (retail_extent_enabled() && cls == "Engine.SeqCond_SwitchClass") {
        kset_bool(op, KbAutoActivateOutputLinks, false);
        const auto cases = apt::property(op, "ClassArray");
        std::vector<int32_t> selected;
        const Name default_case = names().make("Default");
        for (auto* object : var_objects(op, "Object")) {
            for (int32_t i = 0; i < cases.array().num; ++i) {
                const auto row = cases.element(i);
                const auto key = row.field("ClassName").as<Name>(PropKind::Name);
                bool matches = key == default_case;
                for (auto* type = object->cls; !matches && type; type = type->super_class())
                    matches = type->name == key;
                if (!matches) continue;
                if (std::find(selected.begin(), selected.end(), i) == selected.end())
                    selected.push_back(i);
                if (key == default_case || !row.field("bFallThru").as<uint8_t>(PropKind::Byte)) break;
            }
        }
        for (const int32_t i : selected) fire_output(op, i);
    } else if (retail_extent_enabled() && cls == "Engine.SeqAct_IsInObjectList") {
        kset_bool(op, KbAutoActivateOutputLinks, false);
        const auto candidates = var_objects(op, "Object(s)ToTest", true);
        const auto list = linked_object_values(op, "ObjectListVar");
        const auto contained = [&](Object* object) {
            return std::find(list.begin(), list.end(), object) != list.end();
        };
        const bool found = world_.get_bool(op, "bCheckForAllObjects")
            ? !candidates.empty() && std::all_of(candidates.begin(), candidates.end(), contained)
            : std::any_of(candidates.begin(), candidates.end(), contained);
        world_.set_bool(op, "bObjectFound", found);
        fire_output(op, found ? 0 : 1);
    } else if (retail_extent_enabled() && cls == "Engine.SeqAct_ModifyObjectList") {
        const auto candidates = var_objects(op, "ObjectRef", true);
        const auto* list_class = lk_.find_class("Engine.SeqVar_ObjectList");
        int32_t count = 0;
        for (auto* list : named_variables(op, "ObjectListVar")) {
            if (auto* named = resolve_named(list)) list = named;
            if (!list->is_a(list_class)) continue;
            auto* p = world_.prop_of(list, "ObjList");
            if (!p || !list->props || stride_of(p) != sizeof(Object*)) continue;
            auto& field = *reinterpret_cast<ScriptArray*>(list->props + p->offset);
            auto values = object_array(world_, list, "ObjList");
            if (input_impulse(0)) {
                for (auto* candidate : candidates)
                    if (std::find(values.begin(), values.end(), candidate) == values.end())
                        values.push_back(candidate);
            } else if (input_impulse(1)) {
                for (auto* candidate : candidates)
                    values.erase(std::remove(values.begin(), values.end(), candidate), values.end());
            } else if (input_impulse(2)) values.clear();
            array_resize(field, int32_t(values.size()), sizeof(Object*));
            if (!values.empty()) std::memcpy(field.data, values.data(), values.size() * sizeof(Object*));
            for (Object* value : values) note_reference(list, value);
            count += int32_t(values.size());
        }
        if (auto* p = world_.prop_of(op, "ListEntriesCount")) int_put(p, op->props, count);
        for (auto* variable : named_variables(op, "ListEntriesCount")) set_var_int(variable, count);
    } else if (cls == "Engine.SeqCond_CompareObject") {
        // A linked SeqVar_Object may deliberately hold None. The tutorial
        // compares the retained "Spawned 1" variable to an empty variable
        // before deciding whether to reuse the sparring partner.
        auto value = [&](const char* pin) -> Object* {
            const auto objects = var_objects(op, pin, true);
            return objects.empty() ? nullptr : objects.front();
        };
        const bool same = value("A") == value("B");
        if (trace_on_) trace("f" + std::to_string(frame_) + " compare object " + op_label(op) +
              (same ? " equal" : " different"));
        fire_output(op, same ? 0 : 1);
    } else if (cls == "Engine.SeqCond_CompareBool") {
        // USeqCond_CompareBool::Activated: bResult is the AND of every linked
        // "Bool" variable; True (0) or False (1) fires from it, and the
        // writeable "Result" link receives bResult.
        bool result = true;
        for (Object* v : named_variables(op, "Bool")) {
            bool ok = false;
            const bool b = var_bool(v, &ok);
            if (ok) result = result && b;
        }
        kset_bool(op, KbResult, result);
        for (Object* v : named_variables(op, "Result")) set_var_bool(v, result);
        if (trace_on_) trace("f" + std::to_string(frame_) + " compare bool " + op_label(op) +
              (result ? " true" : " false"));
        fire_output(op, result ? 0 : 1);
    } else if (cls == "Engine.SeqCond_CompareInt" || cls == "Engine.SeqCond_Increment") {
        // USeqCond_CompareInt / USeqCond_Increment::Activated: ValueA and
        // ValueB are the published values of the "A"/"B" links. UE3's
        // USeqVar_Int::PublishValue sums every Int var linked under the
        // description, so sum all linked vars here too. Increment adds
        // IncrementAmount to ValueA first and writes it back to the first
        // "A" var. The five outputs are A<=B, A>B, A==B, A<B, A>=B.
        std::vector<Object*> va = named_variables(op, "A");
        std::vector<Object*> vb = named_variables(op, "B");
        int32_t a = kint(op, KValueA);
        int32_t b = kint(op, KValueB);
        bool ok = false;
        int32_t sum = 0;
        for (Object* v : va) {
            const int32_t x = var_int(v, &ok);
            if (ok) { sum += x; a = sum; }
        }
        ok = false;
        sum = 0;
        for (Object* v : vb) {
            const int32_t x = var_int(v, &ok);
            if (ok) { sum += x; b = sum; }
        }
        if (cls == "Engine.SeqCond_Increment") {
            a += kint(op, KIncrementAmount);
            if (uint8_t* p = kaddr(op, KValueA)) std::memcpy(p, &a, 4);
            if (!va.empty()) set_var_int(va.front(), a);
        }
        if (uint8_t* p = kaddr(op, KValueB)) std::memcpy(p, &b, 4);
        if (trace_on_) trace("f" + std::to_string(frame_) + " compare int " + op_label(op) +
              format_string(" A=%d B=%d", a, b));
        if (a <= b) fire_output(op, 0);
        if (a > b) fire_output(op, 1);
        if (a == b) fire_output(op, 2);
        if (a < b) fire_output(op, 3);
        if (a >= b) fire_output(op, 4);
    } else if (cls == "Engine.SeqAct_ToggleGodMode") {
        // USeqAct_ToggleGodMode::Activated -> AController::OnToggleGodMode:
        // the Enable input sets bGodMode, Disable clears it, Toggle flips it.
        // A pawn target resolves to its controller, as the retail cast does.
        bool handled = false;
        for (Object* t : target_objs(op)) {
            Object* controller = t;
            if (controller_class_ && t && !t->is_a(controller_class_))
                controller = kobject(t, KController);
            if (!controller || !controller->props || !kprop(controller, KbGodMode)) continue;
            const bool next = input_index == 0 ? true : input_index == 1 ? false
                                                               : !kbool(controller, KbGodMode);
            kset_bool(controller, KbGodMode, next);
            if (trace_on_) trace("f" + std::to_string(frame_) + " god mode " + op_label(op) + " " +
                  controller->path() + (next ? " on" : " off"));
            handled = true;
        }
        if (!handled) {
            stop(op, "no target resolved to a controller; bGodMode is unchanged");
            log_once("Engine.SeqAct_ToggleGodMode",
                     "Kismet ToggleGodMode: a target without a controller leaves bGodMode "
                     "unchanged");
        }
    } else if (cls == "Engine.SeqAct_ChangeCollision") {
        // USeqAct_ChangeCollision -> AActor::OnChangeCollision: with a current
        // ObjInstanceVersion the authored CollisionType drives the result
        // (SetCollisionType); the cooked ops carry flags false/false with
        // CollisionType BlockAll/NoCollision, so the flags are only the legacy
        // (ObjInstanceVersion < class version) path. The op's own serialized
        // CollisionType is never overwritten. SetCollisionType writes the
        // flags of the CollisionComponent too, a mesh or a brush. An actor
        // without one gets the flags alone; no untouch/reattach runs.
        uint8_t collision = kbyte(op, KCollisionType);
        const bool use_type = collision != 0;  // COLLIDE_CustomDefault -> legacy flags
        if (!use_type) {
            collision = 1;  // COLLIDE_NoCollision
            if (kbool(op, KbBlockActors)) collision = 2;        // COLLIDE_BlockAll
            else if (kbool(op, KbCollideActors)) collision = 4;  // COLLIDE_TouchAll
        }
        bool any = false;
        for (Object* t : target_objs(op)) {
            if (!t || !t->props || !t->cls) continue;
            const bool collided_before = kbool(t, KbCollideActors);
            if (uint8_t* a = kaddr(t, KCollisionType)) *a = collision;
            if (use_type && set_collision_type(world_, t, collision)) {
                // The actor and its component are up to date.
            } else if (use_type) {
                // SetCollisionFromCollisionType: NoCollision clears both flags,
                // the Block* family sets both, the Touch* family only collides.
                const bool block = collision == 2 || collision == 3 || collision == 6 ||
                                   collision == 8;
                world_.set_bool(t, "bCollideActors", collision != 1);
                world_.set_bool(t, "bBlockActors", block);
                // AActor::SetCollisionFromCollisionType changes the brush
                // primitive as well as the owning actor.
                if (Object* brush = kobject(t, KBrushComponent)) {
                    world_.set_bool(brush, "CollideActors", collision != 1);
                    world_.set_bool(brush, "BlockRigidBody", collision == 2 || collision == 6 || collision == 8);
                    if (collision != 1) {
                        world_.set_bool(brush, "BlockActors", block);
                        world_.set_bool(brush, "BlockZeroExtent", (collision >= 2 && collision <= 5) || collision == 8);
                        world_.set_bool(brush, "BlockNonZeroExtent", collision == 2 || collision == 4 ||
                                        collision == 6 || collision == 7);
                    }
                }
            } else {
                world_.set_bool(t, "bCollideActors", kbool(op, KbCollideActors));
                world_.set_bool(t, "bBlockActors", kbool(op, KbBlockActors));
                kset_bool(t, KbIgnoreEncroachers, kbool(op, KbIgnoreEncroachers));
            }
            if (trace_on_)
                if (trace_on_) trace("f" + std::to_string(frame_) + " collision " + t->path() +
                      " type=" + std::to_string(collision) + " bCollideActors=" +
                      std::to_string(collided_before) + " -> " + std::to_string(kbool(t, KbCollideActors)));
            any = true;
        }
        if (!any) stop(op, "ChangeCollision has no Target");
        stop(op, "no physics components to untouch/reattach; the collision flags are written");
        log_once("Engine.SeqAct_ChangeCollision",
                 "Kismet ChangeCollision: the actors' bCollideActors/bBlockActors/"
                 "bIgnoreEncroachers/CollisionType are written; component untouch and "
                 "reattach are not simulated");
    } else if (cls == "Engine.SeqAct_AttachToEvent") {
        // USeqAct_AttachToEvent::Activated: for every Attachee (a controller
        // resolves to its pawn unless bPreferController, a pawn to its
        // controller when set) each event of EventLinks(0) is duplicated into
        // the parent sequence with Originator set to the target and registered,
        // so the actor's TriggerEventClass -> FindEventsOfClass path fires it.
        std::vector<Object*> attachees = var_objects(op, "Attachee");
        std::vector<Object*> events = event_link_events(op);  // EventLinks(0) only
        // AddUniqueItem: duplicate attachees/events are processed once.
        std::vector<Object*> uniq_attachees, uniq_events;
        for (Object* a : attachees)
            if (a && std::find(uniq_attachees.begin(), uniq_attachees.end(), a) ==
                          uniq_attachees.end())
                uniq_attachees.push_back(a);
        for (Object* ev : events)
            if (ev && std::find(uniq_events.begin(), uniq_events.end(), ev) == uniq_events.end())
                uniq_events.push_back(ev);
        attachees = std::move(uniq_attachees);
        events = std::move(uniq_events);
        Object* seq = sequence_of(op);
        if (attachees.empty()) {
            stop(op, "AttachToEvent has no Attachee");
            log_once("Engine.SeqAct_AttachToEvent:noattachee",
                     "Kismet AttachToEvent with no Attachee does nothing");
        }
        if (events.empty()) {
            stop(op, "AttachToEvent has no linked Event");
            log_once("Engine.SeqAct_AttachToEvent:noevent",
                     "Kismet AttachToEvent with no linked Event does nothing");
        }
        static int dup_counter = 0;
        int made = 0;
        for (Object* a : attachees) {
            if (!a || !a->props || !seq) continue;
            Object* actor = a;
            const bool prefer_controller = kbool(op, KbPreferController);
            if (!prefer_controller && controller_class_ && actor->is_a(controller_class_)) {
                if (Object* pawn = kobject(actor, KPawn)) actor = pawn;
            } else if (prefer_controller) {
                if (Object* c = kobject(actor, KController)) actor = c;
            }
            for (Object* ev : events) {
                if (!ev || !ev->cls) continue;
                // MakeUniqueObjectName(Seq, Class, "<ClassName>_AttachDup").
                const std::string cls_name = ev->cls->name.none() ? std::string("SequenceEvent")
                                                                   : names().str(ev->cls->name);
                Object* dup = vm_.new_object(
                    ev->cls, seq,
                    names().make(cls_name + "_AttachDup" + std::to_string(++dup_counter)));
                if (!dup || !dup->props) continue;
                // StaticConstructObject with the source event as the template:
                // deep-copy the props (arrays included) so the duplicate never
                // aliases the source's ScriptArray buffers.
                struct_destroy(ev->cls, dup->props);
                struct_copy(ev->cls, dup->props, ev->props);
                remember_references(dup);
                kset_object(dup, KParentSequence, seq);
                kset_object(dup, KOriginator, actor);
                append_event(seq, dup);
                register_event(dup);
                // evt->Originator->eventReceivedNewEvent(evt) (script hook).
                world_.event_parms(actor, "ReceivedNewEvent",
                                   [&](Function* f, uint8_t* p) {
                                       for (Property* pr : f->own_props)
                                           if ((pr->prop_flags & CPF_Parm) &&
                                               !(pr->prop_flags & CPF_ReturnParm) &&
                                               pr->pk == PropKind::Object) {
                                               std::memcpy(p + pr->offset, &dup, sizeof dup);
                                               break;
                                           }
                                   });
                // The source event keeps its duplicates (editor bookkeeping).
                if (Property* dp = ev->cls->find_prop(names().make("DuplicateEvts"));
                    dp && dp->pk == PropKind::Array && ev->props) {
                    Property* inner = prop_inner(dp);
                    const int32_t des = inner ? prop_element_stride(inner) : 0;
                    auto* darr = reinterpret_cast<ScriptArray*>(ev->props + dp->offset);
                    if (inner && des > 0) {
                        const int32_t at = darr->num;
                        array_resize(*darr, at + 1, des);
                        std::memcpy(static_cast<uint8_t*>(darr->data) + size_t(at) * size_t(des),
                                    &dup, sizeof dup);
                        note_reference(ev, dup);
                    }
                }
                ++made;
                if (trace_on_) trace("f" + std::to_string(frame_) + " attach " + op_label(ev) + " -> " +
                      op_label(actor) + " as " + (dup->name.none() ? std::string("?")
                                                                  : names().str(dup->name)));
            }
        }
        if (made == 0 && !attachees.empty() && !events.empty())
            stop(op, "AttachToEvent could not create the event duplicate");
    } else if (kismet_class(op->cls).update_kind == KindActorFactory) {
        actor_factory_activated(op, input_index);
    } else if (kismet_class(op->cls).update_kind == KindAIMoveToActor) {
        ai_move_to_actor_activated(op, input_index);
    } else if (cls == "Engine.SeqAct_FinishSequence") {
        // USeqAct_FinishSequence::Activated: every enabled output of the
        // parent sequence whose LinkedOp is this action fires; the parent's
        // own sequence routes it (link and input delays included).
        Object* seq = sequence_of(op);
        bool fired = false;
        if (seq && seq->props && n_.ol_linked_op) {
            if (Property* p = kprop(seq, KOutputLinks); p && p->pk == PropKind::Array) {
                auto* arr = reinterpret_cast<ScriptArray*>(seq->props + p->offset);
                const int32_t es = stride_of(p);
                for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
                    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
                    if (object_at(n_.ol_linked_op, e) != op) continue;
                    if (chained()) {
                        // 0x00e12ca0: the first enabled output only, straight to the
                        // inputs behind it, whatever delay the links have.
                        if (bool_at(n_.ol_disabled, e)) continue;
                        fired = true;
                        if (trace_on_) trace("f" + std::to_string(frame_) + " finish sequence " + op_label(seq) +
                              " output [" + std::to_string(i) + "] \"" + str_at(n_.ol_desc, e) + "\"");
                        Object* parent = kobject(seq, KParentSequence);
                        const auto* links = n_.out_links_list
                            ? reinterpret_cast<const ScriptArray*>(e + n_.out_links_list->offset) : nullptr;
                        const int32_t row = n_.out_links_list ? stride_of(n_.out_links_list) : 0;
                        for (int32_t k = 0; parent && links->data && row > 0 && k < links->num; ++k) {
                            auto* link = static_cast<uint8_t*>(links->data) + size_t(k) * size_t(row);
                            if (Object* target = object_at(n_.oi_op, link))
                                queue_op(parent, target, std::max(0, int_at(n_.oi_input, link)), true);
                        }
                        break;
                    }
                    if (fire_output(seq, i)) {
                        fired = true;
                        if (trace_on_) trace("f" + std::to_string(frame_) + " finish sequence " + op_label(seq) +
                                              " output [" + std::to_string(i) + "] \"" + str_at(n_.ol_desc, e) + "\"");
                    }
                }
            }
        }
        // The reference does not deactivate the sequence: ops inside it keep
        // running, so an action that finishes after the output still fires.
        if (!fired) stop(op, "FinishSequence has no enabled parent output linked to it");
    } else if (standin && cls == "GFxUI.GFxAction_OpenMovie" &&
               ((vot05 && (op->export_index == 71 || op->export_index == 72)) ||
                (vot06 && (op->export_index == 88 || op->export_index == 89 || op->export_index == 90)))) {
        kset_bool(op, KbAutoActivateOutputLinks, false);
        Object* movie = world_.get_object(op, "Movie");
        if (!movie || modal_.movie) {
            stop(op, "Vorpal popup could not open its cooked movie");
            fire_output(op, 1);
            return;
        }
        // The chalkboard (export 72) fades in on its first frame; the
        // announcement (73) starts its fade-in when `found` attaches it.
        modal_.movie = movie;
        modal_.action = op;
        modal_.page = 1;
        modal_.pages = vot06 && op->export_index == 88 ? 2 : 1;
        const bool wait_for_found = vot06 ? op->export_index == 90 : op->export_index == 72;
        modal_.listen_at = !wait_for_found ? world_.time() + kGfxEntrance
                                                  : std::numeric_limits<double>::infinity();
        log_once("vorpal-gfx", "Vorpal GFx movies use a host stand-in with retail key-up rules and tween "
                               "timings and no rendering");
        if (trace_on_) trace("f" + std::to_string(frame_) + " GFx open " + movie->path());
        fire_output(op, 0);
    } else if (standin && cls == "GFxUI.GFxAction_Invoke" &&
               ((vot05 && op->export_index == 70) || (vot06 && op->export_index == 87))) {
        Property* method = world_.prop_of(op, "MethodName");
        if (world_.get_object(op, "Movie") != modal_.movie || !modal_.movie ||
            !method || method->pk != PropKind::Str ||
            str_get(*reinterpret_cast<const ScriptArray*>(op->props + method->offset)) != "found") {
            stop(op, "Weapon tutorial popup could not invoke found on its open movie");
            return;
        }
        modal_.listen_at = world_.time() + kGfxEntrance;
        std::string invocation = vot06 ? "found" : "found(\"1\")";
        if (vot06) {
            Property* args = world_.prop_of(op, "Arguments");
            Struct* arg_type = args ? prop_struct_type(prop_inner(args)) : nullptr;
            Property* type = arg_type ? arg_type->find_prop(names().make("Type")) : nullptr;
            Property* value = arg_type ? arg_type->find_prop(names().make("S")) : nullptr;
            if (!type || type->pk != PropKind::Byte || !value || value->pk != PropKind::Str) {
                stop(op, "Pepper Grinder found could not resolve the cooked argument type");
                return;
            }
            const auto& arguments = *reinterpret_cast<const ScriptArray*>(op->props + args->offset);
            const auto* arg = static_cast<const uint8_t*>(arguments.data);
            constexpr uint8_t kActionScriptString = 3;
            if (!arg || arguments.num != 1 || arg[type->offset] != kActionScriptString) {
                stop(op, "Pepper Grinder found requires one ActionScript string");
                return;
            }
            const auto weapon = str_get(*reinterpret_cast<const ScriptArray*>(arg + value->offset));
            invocation += "(\"" + weapon + "\")";
            modal_.listen_at = world_.time() + 0.5;
        }
        if (trace_on_) trace("f" + std::to_string(frame_) + " GFx invoke " + invocation +
              " on " + modal_.movie->path());
    } else if (cls == "AliceGame.SeqAct_AliceAbilityControl") {
        // The native captures the locally possessed Alice before recording the
        // acquisition. The graph's Out does not imply a permission was written.
        kset_bool(op, KbAutoActivateOutputLinks, false);
        auto* player = world_.local_player();
        Object* controller = player ? player->controller() : nullptr;
        if (controller && controller->is_a(lk_.find_class("AliceGame.AlicePlayerController"))) {
            Object* pawn = world_.get_object(controller, "MyAlicePawn");
            const bool add = input_impulse(0);
            const uint8_t ability = world_.get_byte(op, "AbilityToControl");
            world_.set_object(op, "APC", controller);
            world_.set_object(op, "Alice", pawn);
            if (!world_.event_parms(controller, "SetAbility", [&](Function* fn, uint8_t* parms) {
                    if (auto* index = fn->find_prop(names().make("Index")))
                        parms[index->offset] = ability;
                })) {
                stop(op, "AlicePlayerController.SetAbility failed");
                return;
            }

            static constexpr const char* permissions[] = {
                "bCanCombat", "bCanDoubleJump", "bCanFloat", "bCanShrink", "bCanClockBomb",
                "bCanHysteria", "bCanBlock", "bCanDeflect", "bCanDodge", "bCanEnableSonar",
                "bCanAiming", "bCanLockon", "bCanShowCat", "bCanShowPath",
            };
            static constexpr const char* weapon_events[][2] = {
                {"RemoveVorpalBlade", "AddVorpalBlade"},
                {"RemovePiperGrinder", "AddPiperGrinder"},
                {"RemoveHobbyHorse", "AddHobbyHorse"},
                {"RemoveTeapotCannon", "AddTeapotCannon"},
            };
            if (ability < std::size(permissions)) {
                if (pawn) world_.set_bool(pawn, permissions[ability], add);
            } else if (const unsigned weapon = ability - std::size(permissions);
                       weapon < std::size(weapon_events) && pawn) {
                const char* action = weapon_events[weapon][add];
                if (!world_.event(op, action)) {
                    stop(op, std::string("SeqAct_AliceAbilityControl.") + action + " failed");
                    return;
                }
            }
            if (trace_on_) trace("f" + std::to_string(frame_) + " ability " + (add ? "Add " : "Remove ") +
                  std::to_string(ability));
        }
        fire_output(op, 0);
    } else if (cls == "AliceGame.SeqAct_ToggleSpawnXPAndHP") {
        for (Object* target : target_objs(op)) {
            if (!world_.event_parms(target, "OnToggleSpawnXPAndHP", [&](Function* fn, uint8_t* parms) {
                    if (Property* action = fn->find_prop(names().make("Action")))
                        std::memcpy(parms + action->offset, &op, sizeof op);
                }))
                stop(op, "OnToggleSpawnXPAndHP failed on " + target->path());
        }
    } else if (cls == "Kynapse.SeqAct_ConfigSphinxAgent") {
        // The native action rebuilds ConfigObjects even when the pawn's
        // controller has no brain. Out is independent of that guard.
        const auto configs = var_objects(op, "ConfigObject Target", true);
        Property* field = world_.prop_of(op, "ConfigObjects");
        if (field && field->pk == PropKind::Array && stride_of(field) == sizeof(Object*)) {
            auto& array = *reinterpret_cast<ScriptArray*>(op->props + field->offset);
            array_resize(array, int32_t(configs.size()), sizeof(Object*));
            auto** items = static_cast<Object**>(array.data);
            for (size_t i = 0; i < configs.size(); ++i)
                note_reference(op, items[i] = configs[i] && configs[i]->is_a(world_.actor_class())
                                                  ? configs[i] : nullptr);
        }
        for (Object* target : var_objects(op, "Target")) {
            Object* receiver = target->is_a(world_.pawn_class()) ? world_.get_object(target, "Controller") : target;
            world_.event_parms(receiver, "OnConfigSphinxAgent", [&](Function* fn, uint8_t* parms) {
                for (Property* p : fn->own_props) {
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object) {
                        std::memcpy(parms + p->offset, &op, sizeof op);
                        break;
                    }
                }
            });
        }
    } else if (cls.rfind("Engine.SeqAct_", 0) == 0 || cls.rfind("AliceGame.SeqAct_", 0) == 0 ||
               cls.rfind("TdGame.SeqAct_", 0) == 0 || cls.rfind("Kynapse.SeqAct_", 0) == 0 ||
               (lk_.profile() == GameProfile::MirrorsEdge && cls.find(".UIAction_") != std::string::npos)) {
        // Whatever else the PC does for this class, a target with a handler gets it (00e12820).
        if (lk_.profile() == GameProfile::MirrorsEdge) {
            const bool ours = update_kind(op) == KindTdAIPlayAnimation;  // activate_input starts it after this
            if (!ours) world_.note_native_gap(cls, "action without native code of ours", op->path());
            if (!handler_out_) dispatch_action_handlers(op);
            if (ours) return;
        }
        stop(op, "action " + cls + " is not simulated");
    }
}

void Kismet::run_native_update(Object* op, int input, float dt, bool* finished, bool* produced_output,
                               bool grenade_targeted) {
    *finished = false;
    *produced_output = false;
    if (!op || !op->cls) {
        *finished = true;
        return;
    }
    switch (update_kind(op)) {
    case KindDelay: {
        if (lk_.profile() == GameProfile::MirrorsEdge) {
            kset_bool(op, KbDelayActive, input == 0);
            if (input != 0) {
                *finished = input == 1;
                break;
            }
        }
        if (!kbool(op, KbDelayActive)) {
            *finished = true;
            break;
        }
        // 0x00e088e5: not in the tick that started it.
        if (auto* a = chained() ? running(sequence_of(op), op) : nullptr; a && a->activated_frame == frame_) break;
        float left = kfloat(op, KRemainingTime) - dt;
        uint8_t* a = kaddr(op, KRemainingTime);
        if (a) std::memcpy(a, &left, 4);
        if (left <= 0.f) {
            kset_bool(op, KbDelayActive, false);
            // v536 output 1 is Aborted. A completed timer only pulses Finished.
            const int outputs = lk_.profile() == GameProfile::MirrorsEdge ? 1 : 2;
            for (int i = 0; i < outputs; ++i)
                if (fire_output(op, i)) *produced_output = true;
            *finished = true;
        }
        break;
    }
    case KindMultiLevelStreaming:
    case KindLevelStreaming: {
        Streaming* streaming = streaming_instance();
        const auto kind = kismet_class(op->cls).update_kind;
        if (!streaming) {
            if (kind == KindMultiLevelStreaming) {
                stop(op, "level streaming is not simulated; levels count visible, Finished fires");
                log_once("Engine.SeqAct_MultiLevelStreaming",
                         "Kismet level streaming: the level packages are loaded whole, so the streamed "
                         "levels count as visible and Finished fires");
                fire_output(op, 0);
                *produced_output = true;
            }
            *finished = true;
            break;
        }
        const bool multiple = kind == KindMultiLevelStreaming;
        const auto levels = multiple ? combo_level_names(op, KLevels)
                                     : std::vector<std::string>{single_level_name(op)};
        const bool visible = kbool(op, KbMakeVisibleAfterLoad);
        bool ready = true;
        if (streaming->stock_kismet_actions()) {
            for (const std::string& name : levels) {
                if (!streaming->has_level(name) || streaming->any_failed({name})) continue;
                const bool loaded = streaming->level_loaded(name);
                ready = streaming->state().wants_loaded(name)
                    ? loaded && (!visible || streaming->level_visible(name)) : !loaded;
                if (!ready) break;
            }
            if (multiple) ready = streaming->visit_stream_action(input == 1, ready);
        } else {
            ready = multiple && w2_multilevel_unload(op, input)
                ? std::none_of(levels.begin(), levels.end(), [&](const std::string& name) {
                    return streaming->level_loaded(name);
                })
                : streaming->all_loaded(levels) && (!visible || streaming->all_visible(levels));
            if (!ready && streaming->any_failed(levels)) {
                if (multiple) stop(op, "a streamed level failed to load; Finished fires to release the sequence");
                ready = true;
            }
        }
        if (ready) {
            kset_bool(op, KbStatusIsOk, true);
            fire_output(op, 0);
            *produced_output = true;
            *finished = true;
        }
        break;
    }
    case KindWaitForLevelsVisible: {
        Streaming* streaming = streaming_instance();
        if (!streaming) {
            stop(op, "level streaming is not simulated; levels count visible, Finished fires");
            log_once("Engine.SeqAct_WaitForLevelsVisible",
                     "Kismet WaitForLevelsVisible: every level package is loaded whole; Finished "
                     "fires on the first update");
            fire_output(op, 0);
            *produced_output = true;
            *finished = true;
        } else if (streaming->stock_kismet_actions()) {
            using Row = Streaming::VisibilityRow;
            const auto levels = name_list(op, KLevelNames);
            Row state = Row::Ready;
            std::string blocked;
            for (const auto& level : levels) {
                state = streaming->visibility_row(level);
                if (state != Row::Ready) { blocked = level; break; }
            }
            const bool blocking = kbool(op, KbShouldBlockOnLoad);
            Object* pawn = nullptr;
            if (blocking)
                if (auto* player = world_.local_player())
                    pawn = world_.get_object(player->controller(), "Pawn");
            auto* capture = kprop(op, KPawnPhysics);
            const int32_t saved = capture ? int_at(capture, op->props) : -1;
            if (state != Row::Ready) {
                if (pawn) {
                    if (capture && saved < 0)
                        int_put(capture, op->props, world_.get_byte(pawn, "Physics"));
                    actor_set_physics(world_, pawn, 0); // PHYS_None
                }
                // Signal the stream loader only when the package/world is
                // missing. Do not pin a level already requested by a volume.
                if (blocking && state == Row::PackageOrWorldAbsent) {
                    world_.set_bool(world_.world_info(), "bRequestedBlockOnAsyncLoading", true);
                    if (!streaming->state().wants_loaded(blocked)) streaming->request(blocked, true);
                }
                if (trace_on_)
                    if (trace_on_) trace("f" + std::to_string(frame_) + " visibility wait " + blocked +
                          " pending " + std::to_string(static_cast<int>(state)));
                break;
            }
            if (pawn && saved >= 0) {
                actor_checked_far_move(world_, pawn, world_.get_vec(pawn, "Location"));
                actor_set_physics(world_, pawn, saved == 10 ? 10 : 1);
                int_put(capture, op->props, -1);
                // The blocking tail first releases the movement hold. Allow
                // the stream owner one more update before publishing Finished.
                break;
            }
            fire_output(op, 0);
            *produced_output = true;
            *finished = true;
        } else {
            const std::vector<std::string> names = name_list(op, KLevelNames);
            bool ready = streaming->all_visible(names);
            if (!ready && streaming->any_failed(names)) {
                stop(op, "a streamed level failed to load; Finished fires to release the sequence");
                ready = true;
            }
            if (ready) {
                fire_output(op, 0);
                *produced_output = true;
                *finished = true;
            }
        }
        break;
    }
    case KindCrossFadeMusic:
        if (crossfade_music_update(op, produced_output)) *finished = true;
        break;
    case KindPlaySound: {
        if (kbool(op, KbStopped)) {
            fire_output(op, 2);
            *produced_output = true;
            *finished = true;
            break;
        }
        auto* a = chained() ? running(sequence_of(op), op) : nullptr;
        const bool again = a && std::exchange(a->sound_again, false);
        float left = kfloat(op, KSoundDuration) - (again || (a && !kobject(op, KPlaySound)) ? 0.f : dt);
        if (uint8_t* a = kaddr(op, KSoundDuration)) std::memcpy(a, &left, 4);
        if (left <= 0.f) {
            fire_output(op, 1);
            *produced_output = true;
            *finished = true;
        }
        break;
    }
    case KindInterp: {
        if (!matinee_ || level_left(op)) {
            *finished = true;
            break;
        }
        // SeqAct_Interp.Reset rewinds an active Matinee and sets the impulse of
        // its Stop input. Without it a cutscene goes on after a restart.
        if (uint8_t* halt = input_link(op, 2); halt && lk_.profile() == GameProfile::MirrorsEdge &&
            bool_at(n_.il_impulse, halt)) {
            bool_put(n_.il_impulse, halt, false);
            matinee_->halt(op);
            break;
        }
        bool done;
        {
            perf::Zone z(perf::kMatinee);
            LockedFloor floor(world_);
            done = matinee_->update(op, dt);
            floor.carry();
        }
        *finished = done;
        break;
    }
    case KindTdFade:
        // 0x01258da0 waits for bFadeCompleted, which the HUD sets through FadeCompleted at the end of the
        // fade, or as soon as another fade takes its place.
        if (me_fade_nodes_follow_hud(world_)) {
            if (!me_fade_node_ended(world_, op)) break;
        } else world_.event(op, "FadeCompleted");
        *produced_output = activate_named_output_link(op, "Completed");
        *finished = true;
        break;
    case KindCameraFade: {
        const float remaining = kfloat(op, KFadeTimeRemaining) - dt;
        float_put(kprop(op, KFadeTimeRemaining), op->props, remaining);
        if (remaining > 0.f) break;
        if (auto* cached = reinterpret_cast<ScriptArray*>(kaddr(op, KCachedPCs))) {
            if (!kbool(op, KbPersistFade) || kfloat(op, KFadeOpacity) == 0.f)
                for (int i = 0; i < cached->num; ++i) {
                    Object* pc = static_cast<Object**>(cached->data)[i];
                    if (world_.is_live(pc)) set_client_camera_fade(pc, op, false);
                }
            array_resize(*cached, 0, sizeof(Object*));
        }
        *produced_output = fire_output(op, 1);
        *finished = true;
        break;
    }
    case KindPlayBink:
        update_bink(op, finished);
        break;
    case KindChapterpoint:
        *finished = true;
        break;
    case KindCrowd:
        *finished = crowd_update(op, input, dt);
        break;
    case KindDummyFire: {
        // #661 tests DummyPawn.LifeSpan > 0. While firing, LifeSpan is
        // zero and the pawn's WeaponFired callback still owns this action.
        // #658 and Stop set it to one second and pulse their own output.
        bool stopped = false;
        *finished = !call_update(op, dt, &stopped) || stopped ||
                    !world_.is_live(world_.get_object(op, "DummyPawn"));
        break;
    }
    case KindGrenade: {
        // 01258c10 only waits for the first bot's KismetThrowGrenadeState.
        const auto targets = apt::property(op, "Targets");
        Object* pawn = targets.element(0).object();
        Object* ctrl = world_.get_object(pawn, "myController");
        // A cleared target is still a targeted throw. Only the area path
        // normally finishes without a pawn (01254ec0, 00e08420).
        const bool lost = (grenade_targeted || targets.array().num) &&
            (!world_.is_live(pawn) || (pawn->flags & RF_PendingKill) || kint(pawn, KHealth) <= 0 ||
             !world_.is_live(ctrl) || (ctrl->flags & RF_PendingKill));
        const bool aborted = lost || world_.get_bool(op, "bAborted");
        bool throwing = false;
        if (!lost && ctrl) {
            world_.event_parms(ctrl, "IsThrowingKismetTriggeredGrenade", {},
                [&](Function* fn, const uint8_t* p) {
                    if (auto* r = fn->return_prop) throwing = bool_get(r, p + r->offset);
                });
        }
        if (!throwing) {
            // One output for the bot that answers, then the one of the end of every lasting action (00e08420).
            if (!lost && ctrl) *produced_output = fire_output(op, 0);
            *produced_output |= fire_output(op, aborted && apt::property(op, "OutputLinks").array().num > 1 ? 1 : 0);
            world_.set_bool(op, "bAborted", false);
        }
        *finished = !throwing;
        break;
    }
    case KindActorFactory:
        *finished = actor_factory_update(op, dt, produced_output);
        if (*finished) actor_factory_ended(op);
        break;
    case KindAIMoveToActor:
        *finished = ai_move_to_actor_update(op, dt, produced_output);
        break;
    case KindTdAIPlayAnimation: {
        const auto state = update_me_action_anim(world_, op, input == 1);
        if (state == MeActionAnim::Playing) break;
        *finished = true;
        if (state == MeActionAnim::Idle) break;  // a Stop without a Start has no output
        for (auto* ai : object_array_values(op, "LatentActors"))
            if (!world_.is_live(ai)) kset_bool(op, KbAborted, true);  // 00e083c0
        // The update (012598b2) and then the end that all lasting actions share (00e08420) choose an output each. A
        // stopped or interrupted animation gives both: only this lets a chain go on after an animation that loops.
        *produced_output = fire_output(op, state == MeActionAnim::Finished ? 0 : 1);
        *produced_output |= fire_output(op, kbool(op, KbAborted) ? 1 : 0);
        kset_bool(op, KbAborted, false);
        break;
    }
    case KindDelaySwitch:
        if (lk_.profile() == GameProfile::MirrorsEdge) {
            *finished = delay_switch_update(op, dt, produced_output);
            break;
        }
        [[fallthrough]];
    case KindForceMips:
        if (lk_.profile() == GameProfile::MirrorsEdge) {
            // 0x00e0bbe0, then 0x00e08420 sends Finished. The textures themselves need nothing here.
            const float left = kfloat(op, KRemainingTime) - dt;
            float_put(kprop(op, KRemainingTime), op->props, left);
            *finished = left <= 0.f;
            if (*finished) *produced_output = fire_output(op, 0);
            break;
        }
        [[fallthrough]];
    case KindForceGC:
        if (lk_.profile() == GameProfile::MirrorsEdge) {
            // 0x00e07250 waits for collection and the end of the deferred purge.
            // Only departed objects can be freed here. Give the next tick the first slice.
            if (auto* a = chained() ? running(sequence_of(op), op) : nullptr; a && a->activated_frame == frame_) break;
            *finished = lk_.reclaim(1000);
            if (*finished) *produced_output = fire_output(op, 0);
            break;
        }
        [[fallthrough]];
    case KindOther:
    default:
        if (op->cls->name == names().make("SeqAct_TdTutorialMessage") && vm_.me_state && vm_.me_state->scene_client &&
            !vm_.me_state->tutorial_message) {  // the scenes of the PC, not our HUD
            // 0125ec40: it waits while the game stands still, then the script opens, changes or closes the scene.
            *finished = !world_.get_object(world_.world_info(), "Pauser");
            if (*finished) call_event(op, "BeginShowTutorialMessage");
            break;
        }
        if (op->cls->name == names().make("SeqAct_TdTutorialCompleted")) {
            // 0125eb50: it waits for OnStayInTutorial. 00e07f60 then sends the output that shows the level again.
            *finished = world_.get_bool(op, "bFinished");
            if (*finished && world_.get_bool(op, "bAutoActivateOutputLinks")) *produced_output = fire_output(op, 0);
            break;
        }
        if (latent(op)) {
            const std::string cls = op->cls->path();
            stop(op, "latent action needs a system this runtime does not have");
            log_once("latent:" + cls, "Kismet latent action " + cls +
                                         " needs a system this runtime does not have; it completes "
                                         "at once and its outputs fire");
            Property* p = kprop(op, KOutputLinks);
            if (p && p->pk == PropKind::Array) {
                auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
                for (int32_t i = 0; i < arr->num; ++i)
                    if (fire_output(op, i)) *produced_output = true;
            }
        }
        *finished = true;
        break;
    }
}

bool Kismet::script_override(Object* op, const char* func) const {
    if (!op) return false;
    // The sound-mode manager asset is not in the cook (docs/AUDIO.md); the
    // cooked Activated would call into that missing object. The native branch
    // logs it and fires Out.
    if (op->cls && object_path_equals(op->cls, "Engine.SeqAct_SetSoundMode")) return false;
    Function* fn = const_cast<Vm&>(vm_).find_function(op, names().make(func));
    if (!fn) return false;
    return fn->outer && fn->outer != seq_op_class_ && fn->outer != seq_event_class_ &&
           fn->outer != seq_class_;
}

bool Kismet::call_event(Object* op, const char* func) { return world_.event(op, func); }

bool Kismet::call_update(Object* op, float dt, bool* returned_true) {
    Function* fn = vm_.find_function(op, names().make("Update"));
    if (!fn) return false;
    bool bool_return = fn->return_prop && fn->return_prop->pk == PropKind::Bool;
    bool ret = false;
    world_.event_parms(
        op, "Update",
        [&](Function* f, uint8_t* p) {
            for (Property* pr : f->own_props)
                if ((pr->prop_flags & CPF_Parm) && pr->pk == PropKind::Float && !(pr->prop_flags & CPF_ReturnParm)) {
                    std::memcpy(p + pr->offset, &dt, 4);
                    break;
                }
        },
        [&](Function* f, const uint8_t* p) {
            if (bool_return) ret = bool_get(f->return_prop, p + f->return_prop->offset);
        });
    if (returned_true) *returned_true = ret;
    return true;
}

// ---------------------------------------------------------------------------
// Per-tick update
// ---------------------------------------------------------------------------
void Kismet::flush_level_streaming() {
    // Publishing or unloading a level can invalidate the current sequence walk.
    // Finish that walk first, without spending another simulation frame.
    if (flushing_) return;
    auto* stream = streaming_instance();
    // The PC only marks the world here and flushes after its tick
    // (0x00fa7490, 0x00ecde90). With slices the session does that.
    if (stream && stream->sliced()) return stream->request_flush();
    if (ticking_) { flush_requested_ = true; return; }
    flush_requested_ = false;
    if (!stream) return;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{flushing_};
    flushing_ = true;
    stream->tick(world_.frame());
    stream->flush_checkpoint();
    stream->tick(world_.frame());
}

void Kismet::tick(float dt) {
    if (tutorial_standin_) tick_gfx();
    if (!initialized_) return;
    const uint64_t find0 = perf::rows[perf::kFindProp].calls;
    const uint64_t name0 = perf::rows[perf::kNameMake].calls;
    {
        struct Restore { bool& flag; bool prior; ~Restore() { flag = prior; } } restore{ticking_, ticking_};
        ticking_ = true;
        tick_sequences(dt);
    }
    if (matinee_) matinee_->rest_movers();
    if (flush_requested_) flush_level_streaming();
    if (perf::on) {
        perf::rows[perf::kKismetFind].calls += perf::rows[perf::kFindProp].calls - find0;
        perf::rows[perf::kKismetName].calls += perf::rows[perf::kNameMake].calls - name0;
    }
}

void Kismet::tick_sequences(float dt) {
    if (!subtitles_.empty()) {
        subtitle_time_ += dt;
        subtitles_.erase(std::remove_if(subtitles_.begin(), subtitles_.end(), [&](const Subtitle& cue) {
            return cue.start + cue.duration <= subtitle_time_;
        }), subtitles_.end());
    }
    ++frame_;
    if (chained()) return tick_chains(dt);
    for (size_t i = 0; i < delayed_inputs_.size();) {
        auto& pending = delayed_inputs_[i];
        pending.remaining -= dt;
        if (pending.remaining > 0.f) {
            ++i;
            continue;
        }
        const DelayedInput ready = pending;
        delayed_inputs_.erase(delayed_inputs_.begin() + long(i));
        activate_input(ready.target, ready.index);
    }
    for (size_t i = 0; i < saved_activations_.size();) {
        auto& saved = saved_activations_[i];
        saved.remaining -= dt;
        bool activated = false;
        if (saved.remaining <= 0.f) {
            // Only registered sequences may receive the impulse. Objects can
            // be linked while their streaming level is still not adopted.
            for (Object* seq : sequences_) {
                for (Object* op : sequence_objects(seq)) {
                    if (op && op->path() == saved.path) {
                        if (trace_on_) trace("f" + std::to_string(frame_) + " resume delayed " + saved.path);
                        activate_input(op, saved.input);
                        // Disabled destinations consume the saved impulse too.
                        activated = true;
                        break;
                    }
                }
                if (activated) break;
            }
        }
        if (activated) saved_activations_.erase(saved_activations_.begin() + long(i));
        else ++i;
    }
    rebuild_schedule();
    for (auto& work : schedule_) {
        if (work.seen_native == output_epoch_ && work.seen_script == vm_.output_links_epoch()) continue;
        Object* seq = work.seq;
        // Never acknowledge a sleeping sequence. Its pins may already be set
        // when bActive changes, even if no further output is written (SP00).
        if (!seq->props || (kobject(seq, KParentSequence) && !kbool(seq, KbActive))) continue;
        // A callback can fire a pin behind the scan cursor. Keep that write
        // pending for next tick while later sequences see it this tick.
        work.seen_native = output_epoch_;
        work.seen_script = vm_.output_links_epoch();
        process_impulses(*work.entries);
    }
    for (const auto& work : schedule_) {
        if (!work.active) continue;
        auto& list = *work.active;
        for (size_t i = 0; i < list.size();) {
            ActiveOp& a = list[i];
            if (!a.op) {
                list.erase(list.begin() + long(i));
                continue;
            }
            if (a.activated_frame >= frame_) {
                ++i;  // activated this frame: the first update is the next one
                continue;
            }
            bool produced = false;
            auto* op = a.op;
            if (!step_active(a, dt, &produced)) {
                ++i;
                continue;
            }
            list.erase(list.begin() + long(i));
            // A zero-delay successor can activate on the Finished visit.
            // Only consume this op's impulses. Dispatch can grow list.
            if (auto* stream = streaming_instance(); produced && stream && stream->sliced() &&
                update_kind(op) == KindMultiLevelStreaming) {
                SequenceObjects finished_op;
                finished_op.append(op, seq_var_class_);
                process_impulses(finished_op);
            }
        }
    }
}

// One update of a running action. True when it ended; the caller drops it.
bool Kismet::step_active(ActiveOp& a, float dt, bool* produced) {
    if (a.delay > 0.f) {
        a.delay -= dt;
        if (a.delay > 0.f) return false;
    }
    OpClock clock(*this, a.op, -1);
    if (!a.started) {
        a.started = true;
        if (a.op->cls == delay_class_) {
            float d = kfloat(a.op, KDuration);
            uint8_t* rem = kaddr(a.op, KRemainingTime);
            if (rem) std::memcpy(rem, &d, 4);
            kset_bool(a.op, KbDelayActive, true);
        }
    }
    if (td_used_class_ && a.op->cls == td_used_class_) {
        // 01254e00: only the move script pulses links. StopMove clears bInteract.
        if (world_.get_bool(a.op, "bInteract")) return false;
        deactivate(a.op);
        return true;
    }
    if (into_cutscene_class_ && a.op->cls == into_cutscene_class_) {
        bool keep = false;
        const bool aborted = world_.get_bool(a.op, "bAborted");
        if (!aborted && call_update(a.op, dt, &keep) && keep) return false;
        // 00e08420 selects one output unless an explicit callback already did.
        if (!a.move_signalled) fire_output(a.op, aborted ? 1 : 0);
        world_.set_bool(a.op, "bAborted", false);
        deactivate(a.op);
        return true;
    }
    if (a.op->cls == checkpoint_class_ && script_override(a.op, "Update")) {
        // SeqAct_Latent.Update returns true to keep waiting;
        // USeqAct_Latent::UpdateOp completes when it returns false.
        bool keep = false;
        call_update(a.op, dt, &keep);
        if (world_.checkpoint_runtime) {
            const auto* latent = world_.prop_of(a.op, "LatentActors");
            const auto* actors = latent && latent->pk == PropKind::Array ?
                reinterpret_cast<const ScriptArray*>(a.op->props + latent->offset) : nullptr;
            keep |= !checkpoint_can_finish(
                world_.get_byte(world_.game_engine(), "PendingCheckpointAction"),
                kfloat(a.op, KActivationTime), float(world_.time()), actors ? actors->num : 0);
        }
        if (!keep || !kbool(a.op, KbActive)) {
            if (trace_on_) trace("f" + std::to_string(frame_) + " finish " + op_label(a.op));
            deactivate(a.op);
            return true;
        }
        return false;
    }
    bool finished = false;
    run_native_update(a.op, a.input, dt, &finished, produced, a.grenade_targeted);
    if (!finished && update_kind(a.op) == KindCrowd) a.input = 3; // no pending impulse
    if (!finished) return false;
    if (trace_on_) trace("f" + std::to_string(frame_) + " finish " + op_label(a.op));
    deactivate(a.op);
    return true;
}

bool Kismet::chained() const { return !scan_order_ && lk_.profile() == GameProfile::MirrorsEdge; }

void Kismet::rebuild_schedule() {
    if (!schedule_dirty_ && schedule_.size() == sequences_.size()) return;
    schedule_.clear();
    schedule_.reserve(sequences_.size());
    std::unordered_set<Object*> listed;
    const auto list = [&](Object* seq) {
        if (!listed.insert(seq).second) return false;
        auto it = active_ops_.find(seq);
        schedule_.push_back({seq, &objects_of_[seq], it == active_ops_.end() ? nullptr : &it->second,
                             chained() ? &chains_[seq] : nullptr});
        return true;
    };
    if (chained()) {
        // 0x00e12300: the actions of a sequence, then each sequence inside it.
        // The levels that streamed in follow what the first level holds.
        const std::function<void(Object*)> walk = [&](Object* seq) {
            if (!list(seq)) return;
            for (Object* op : sequence_objects(seq))
                if (op->is_a(seq_class_) && objects_of_.count(op)) walk(op);
        };
        if (Object* game = game_sequence(world_.world_info()); game && objects_of_.count(game)) walk(game);
        for (Object* root : roots_) walk(root);
    }
    for (auto* seq : sequences_) list(seq);
    schedule_dirty_ = false;
}

bool Kismet::sequence_runs(Object* seq) const {
    for (; seq; seq = kobject(seq, KParentSequence))
        if (!seq->props || (kprop(seq, KbEnabled) && !kbool(seq, KbEnabled))) return false;
    return true;
}

Kismet::ActiveOp* Kismet::running(Object* seq, Object* op) {
    const auto it = active_ops_.find(seq);
    if (it == active_ops_.end()) return nullptr;
    for (auto& a : it->second)
        if (a.op == op) return &a;
    return nullptr;
}

// 0x00e0e530: the end of the list runs first. An action waits once; a second
// impulse joins the first.
bool Kismet::queue_op(Object* seq, Object* op, int input, bool top) {
    if (!seq || !op || !op->props) return false;
    uint8_t* link = input < 0 ? nullptr : input_link(op, input);
    if (link && bool_at(n_.il_disabled, link)) return false;
    auto& chain = chains_[seq];
    auto it = std::find_if(chain.begin(), chain.end(), [&](const Queued& q) { return q.op == op; });
    if (it == chain.end()) it = chain.insert(top ? chain.end() : chain.begin(), Queued{op, 0});
    if (input >= 0) it->inputs |= uint64_t(1) << std::min(input, 63);
    if (link) bool_put(n_.il_impulse, link, true);
    return true;
}

void Kismet::force_input(Object* op, int input) {
    Object* seq = !op ? nullptr : op->is_a(seq_class_) ? kobject(op, KParentSequence) : sequence_of(op);
    if (chained() && seq) queue_op(seq, op, std::max(0, input), false);
    else activate_input(op, input);
}

// After a load the links carry the impulses that waited at the save.
void Kismet::queue_impulses() {
    for (Object* seq : sequences_)
        for (Object* op : sequence_objects(seq)) {
            const auto flagged = [&](KFieldId field, Property* impulse, auto&& found) {
                Property* p = kprop(op, field);
                if (!p || p->pk != PropKind::Array) return;
                const auto* links = reinterpret_cast<const ScriptArray*>(op->props + p->offset);
                for (int32_t i = 0; links->data && i < links->num; ++i)
                    if (bool_at(impulse, static_cast<uint8_t*>(links->data) + size_t(i) * size_t(stride_of(p))))
                        found(i);
            };
            flagged(KInputLinks, n_.il_impulse, [&](int32_t i) { queue_op(seq, op, i, false); });
            flagged(KOutputLinks, n_.ol_impulse, [&](int32_t) { queue_op(seq, op, -1, false); });
        }
}

void Kismet::expire_delays(float dt) {
    expired_.clear();
    for (size_t i = 0; i < delayed_inputs_.size();) {
        auto& pending = delayed_inputs_[i];
        Object* seq = pending.target->is_a(seq_class_) ? kobject(pending.target, KParentSequence)
                                                       : sequence_of(pending.target);
        if (!sequence_runs(seq) || (pending.remaining -= dt) > 0.f) {
            ++i;
            continue;
        }
        expired_.push_back({seq, pending.target, pending.index});
        delayed_inputs_.erase(delayed_inputs_.begin() + long(i));
    }
    for (size_t i = 0; i < saved_activations_.size();) {
        auto& saved = saved_activations_[i];
        saved.remaining -= dt;
        bool found = false;
        if (saved.remaining <= 0.f)
            for (Object* seq : sequences_) {
                for (Object* op : sequence_objects(seq)) {
                    if (!op || op->path() != saved.path) continue;
                    if (trace_on_) trace("f" + std::to_string(frame_) + " resume delayed " + saved.path);
                    expired_.push_back({seq, op, saved.input});
                    found = true;
                    break;
                }
                if (found) break;
            }
        if (found) saved_activations_.erase(saved_activations_.begin() + long(i));
        else ++i;
    }
}

namespace {
// ME_CHECK_KISMET_QUEUE: look again at what the queue passes over.
struct QueueCheck {
#if ME_HOST_CHECKS
    unsigned long long lists = 0, waits = 0, absent = 0, passed = 0, left = 0, ends = 0, other = 0, changed = 0;
    bool on = std::getenv("ME_CHECK_KISMET_QUEUE") != nullptr;
    ~QueueCheck() {
        if (on) std::fprintf(stderr, "ME_CHECK_KISMET_QUEUE lists=%llu actions=%llu absent=%llu outputs passed=%llu with an impulse=%llu, "
                             "queues left=%llu other=%llu, as many but not the same=%llu\n",
                             lists, waits, absent, passed, left, ends, other, changed);
    }
#endif
    template <class List, class Chain>
    void all_wait(const List& list, const Chain& chain) {
#if ME_HOST_CHECKS
        if (!on) return;
        ++lists;
        for (const auto& a : list) {
            ++waits;
            absent += std::none_of(chain.begin(), chain.end(), [&](const auto& q) { return q.op == a.op; });
        }
#else
        (void)list, (void)chain;
#endif
    }
    // What waits for the next tick: each kept action that still runs, the first one on top.
    template <class List, class Chain>
    void left_waiting(const std::vector<Object*>& kept, const List* list, const Chain& chain) {
#if ME_HOST_CHECKS
        if (!on || !list || chain.size() > kept.size()) return;
        std::vector<Object*> want;
        for (size_t i = kept.size(); i-- > 0;)
            if (kept[i]->props && std::any_of(list->begin(), list->end(), [&](const auto& a) { return a.op == kept[i]; })) want.push_back(kept[i]);
        ++ends;
        changed += list->size() == kept.size() && !std::equal(kept.begin(), kept.end(), list->begin(), [](Object* o, const auto& a) { return a.op == o; });
        other += !std::equal(want.begin(), want.end(), chain.begin(), chain.end(), [](Object* o, const auto& q) { return q.op == o; });
#else
        (void)kept, (void)list, (void)chain;
#endif
    }
    void taken(Object* op, Property* links, int32_t stride, Property* impulse) {
#if ME_HOST_CHECKS
        if (!on || stride <= 0) return;
        const auto* arr = reinterpret_cast<const ScriptArray*>(op->props + links->offset);
        for (int32_t i = 0; arr->data && i < arr->num; ++i, ++passed)
            left += bool_at(impulse, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(stride));
#else
        (void)op, (void)links, (void)stride, (void)impulse;
#endif
    }
} queue_check;
}  // namespace

void Kismet::tick_chains(float dt) {
    expire_delays(dt);
    rebuild_schedule();
    for (size_t at = 0; at < schedule_.size(); ++at) {
        const auto work = schedule_[at];
        // The running actions first, in the order they ran in the last tick;
        // then the events since that tick; then the delays that expired.
        for (const auto& late : expired_)
            if (late.seq == work.seq) queue_op(late.seq, late.op, late.input, false);
        auto& chain = *work.chain;
        if ((chain.empty() && (!work.active || work.active->empty())) || !sequence_runs(work.seq)) continue;
        if (work.active) {
            auto& list = *work.active;
            list.erase(std::remove_if(list.begin(), list.end(), [](const ActiveOp& a) { return !a.op; }), list.end());
            if (kismet_queue_slow || !all_wait(list, chain))
                for (size_t i = list.size(); i-- > 0;) queue_op(work.seq, list[i].op, -1, true);
            else queue_check.all_wait(list, chain);
        }
        run_chain(work.seq, chain, dt);
    }
}

// True when each running action waits in the queue already, in the order that run_chain leaves. False says nothing.
bool Kismet::all_wait(const std::vector<ActiveOp>& list, const std::vector<Queued>& chain) {
    size_t at = 0;
    for (size_t i = list.size(); i-- > 0; ++at) {
        while (at < chain.size() && chain[at].op != list[i].op) ++at;
        if (at == chain.size()) return false;
    }
    return true;
}

// The list of a sequence stays where it is as long as its queue does, so a step looks it up once.
Kismet::ActiveOp* Kismet::running(Object* seq, Object* op, std::vector<ActiveOp>*& list) {
    if (kismet_queue_slow) return running(seq, op);
    if (!list) {
        const auto it = active_ops_.find(seq);
        if (it == active_ops_.end()) return nullptr;
        list = &it->second;
    }
    if (!list->empty() && list->back().op == op) return &list->back();
    for (auto& a : *list)
        if (a.op == op) return &a;
    return nullptr;
}

void Kismet::run_chain(Object* seq, std::vector<Queued>& chain, float dt) {
    // 00e11ae0: what still runs is kept once, at the place of its first step, and waits on top for the next tick.
    std::vector<Object*> kept;
    if (!kismet_queue_slow) kept.swap(kept_);
    std::vector<ActiveOp>* list = nullptr;
    for (int steps = 0; !chain.empty() && steps < 999; ++steps) {
        const Queued next = chain.back();
        chain.pop_back();
        run_queued(seq, next, dt, list);
        if (running(seq, next.op, list) && std::find(kept.begin(), kept.end(), next.op) == kept.end())
            kept.push_back(next.op);
    }
    // Most often each one ran once and all of them still run.
    bool as_is = !kismet_queue_slow && chain.empty() && list && list->size() == kept.size();
    for (size_t i = 0; as_is && i < kept.size(); ++i) as_is = (*list)[i].op == kept[i] && kept[i]->props;
    if (as_is)
        for (size_t i = kept.size(); i-- > 0;) chain.push_back({kept[i], 0});
    else
        for (size_t i = kept.size(); i-- > 0;)
            if (running(seq, kept[i], list)) queue_op(seq, kept[i], -1, true);
    if (kismet_queue_slow) return;
    queue_check.left_waiting(kept, list, chain);
    kept.clear();
    kept.swap(kept_);
}

void Kismet::give_impulses(Object* op, uint64_t inputs) {
    const auto clear = [&] {
        for (int i = 0; i < 64; ++i)
            if (inputs >> i & 1)
                if (uint8_t* link = input_link(op, i)) bool_put(n_.il_impulse, link, false);
    };
    int first = 0;
    while (!(inputs >> first & 1)) ++first;
    const auto kind = update_kind(op);
    // These take their inputs one by one here; the others look at the links in
    // order and follow the first.
    if (op->is_a(seq_class_) || kind == KindActorFactory || kind == KindCrowd || kind == KindDummyFire ||
        kind == KindPlaySound || kind == KindPlayBink) {
        clear();
        // Play is asked first. The sound that it starts forgets a Stop of the same step, unless the action starts too.
        if (kind == KindPlaySound && first == 0 && chained() && (running(sequence_of(op), op) || !kobject(op, KPlaySound))) inputs = 1;
        for (int i = first; i < 64; ++i)
            if (inputs >> i & 1) activate_input(op, i);
        return;
    }
    activate_input(op, first);
    clear();
}

void Kismet::run_queued(Object* seq, const Queued& next, float dt, std::vector<ActiveOp>*& running_list) {
    Object* op = next.op;
    if (!op->props) return;
    struct Executing {
        Object*& now;
        Object* prior;
        ~Executing() { now = prior; }
    } executing{executing_, executing_};
    executing_ = op;
    populate_variables(op);  // 0x00e11d12: in every step, before the activation and the update, also of an action that runs
    if (next.inputs) give_impulses(op, next.inputs);
    if (auto* a = running(seq, op, running_list)) {
        bool produced = false;
        const bool ended = step_active(*a, dt, &produced);
        // The kept ones stay in the order they ran in.
        auto& list = running_list ? *running_list : active_list(seq);
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].op != op) continue;
            const ActiveOp kept = list[i];
            list.erase(list.begin() + long(i));
            if (!ended) list.push_back(kept);
            break;
        }
    }
    if (!running(seq, op, running_list)) return_variables(op);  // 0x00e11e0c
    Property* links = kprop(op, KOutputLinks);
    int32_t stride = links && links->pk == PropKind::Array ? stride_of(links) : 0;
    if (running_list && !running_list->empty() && running_list->back().op == op) {
        ActiveOp& a = running_list->back();
        const uint64_t script = vm_.output_links_epoch();
        if (a.taken_native == output_epoch_ && a.taken_script == script) {
            queue_check.taken(op, links, stride, n_.ol_impulse);
            stride = 0;
        }
        a.taken_native = output_epoch_, a.taken_script = script;
    }
    if (stride > 0) {
        std::vector<std::pair<Object*, int>> follow;
        take_outputs(op, links->offset, stride, [&](Object* to, int input) { follow.push_back({to, input}); });
        for (size_t i = follow.size(); i-- > 0;) queue_op(seq, follow[i].first, follow[i].second, true);
    }
    for (size_t i = 0; i < queued_events_.size(); ++i) {
        if (queued_events_[i].event != op) continue;
        const QueuedEvent again = queued_events_[i];
        queued_events_.erase(queued_events_.begin() + long(i));
        executing_ = nullptr;
        const bool all = again.outputs.size() == 1 && again.outputs[0] == -1;
        deliver_event(op, again.originator, again.instigator, all ? nullptr : &again.outputs, true);
        break;
    }
}

void Kismet::signal_scripted_move(Object* op, int output) {
    auto found = active_ops_.find(sequence_of(op));
    if (found == active_ops_.end()) return;
    for (auto& action : found->second) {
        if (action.op != op || action.move_signalled) continue;
        action.move_signalled = true;
        fire_output(op, output);
        return;
    }
}

void Kismet::deactivate(Object* op) {
    if (!op) return;
    if (matinee_ && interp_class_ && op->is_a(interp_class_)) matinee_->detach(op);
    kset_bool(op, KbActive, false);
    if (kismet_class(op->cls).update_kind == KindPlayBink) {
        auto it = bink_actions_.find(op);
        const bool skipped = it != bink_actions_.end() && it->second.skipped;
        release_bink(op);
        world_.set_bool(op, "bValidCall", false);
        if (it != bink_actions_.end()) bink_actions_.erase(it);
        activate_named_output_link(op, skipped ? "Skipped" : "Finished");
    } else if (script_override(op, "Deactivated")) call_event(op, "Deactivated");
}

// ---------------------------------------------------------------------------
// SeqAct_ActorFactory (USeqAct_ActorFactory::Activated / UpdateOp / Spawned)
// ---------------------------------------------------------------------------
namespace {

Object* object_ref(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    if (!p || !o || !o->props ||
        (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class))
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

std::string str_field(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    if (!p || !o || !o->props || p->pk != PropKind::Str) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset));
}

int32_t int_field(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    int32_t v = 0;
    if (p && o->props && p->pk == PropKind::Int) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

int32_t array_count(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    if (!p || !o->props || p->pk != PropKind::Array) return 0;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset)->num;
}

}  // namespace

void Kismet::actor_factory_activated(Object* op, int input_index) {
    // Input 0 "Spawn Actor" with a factory starts spawning and resets the
    // transient counters; otherwise CheckToggle (inputs 1/2/3: Enable,
    // Disable, Toggle).
    if (input_index == 0 && object_ref(world_, op, "Factory")) {
        drop_arrival(op);
        world_.set_bool(op, "bIsSpawning", true);
        world_.set_float(op, "RemainingDelay", 0.f);
        set_int_field(world_, op, "SpawnedCount", 0);
        // A level that a respawn could not load again keeps its factory. The
        // bot it was setting up is gone with KillBots.
        if (int_field(world_, op, "DeferState") && !world_.is_live(object_ref(world_, op, "DeferPawn")))
            td_defer_forget(op);
        return;
    }
    if (input_index == 1) kset_bool(op, KbEnabled, true);
    else if (input_index == 2) kset_bool(op, KbEnabled, false);
    else if (input_index == 3) kset_bool(op, KbEnabled, !kbool(op, KbEnabled));
    else if (input_index == 4) {
        if (!world_.event(op, "Reset")) {
            set_int_field(world_, op, "DeathCount", 0);
            set_int_field(world_, op, "SpawnedCount", 0);
            world_.set_float(op, "RemainingDelay", 0.f);
            set_int_field(world_, op, "LastSpawnIdx", 0);
            world_.set_bool(op, "bIsSpawning", false);
            kset_bool(op, KbEnabled, true);
        }
    }
}

// 0x00e06ba0, and 0x01254e10 for the counters.
void Kismet::actor_factory_ended(Object* op) {
    drop_arrival(op);
    if (lk_.profile() != GameProfile::MirrorsEdge) return;
    world_.set_bool(op, "bIsSpawning", false);
    if (!has_class(op, lk_.find_class("TdGame.SeqAct_TdActorFactory"))) return;
    set_int_field(world_, op, "SpawnedCount", 0);
    set_int_field(world_, op, "DeathCount", 0);
}

bool Kismet::level_left(Object* op) {
    return !left_levels_.empty() &&
           std::find(left_levels_.begin(), left_levels_.end(), graph_owner(sequence_of(op))) != left_levels_.end();
}

bool Kismet::actor_factory_update(Object* op, float dt, bool* produced_output) {
    if (level_left(op)) return true;
    if (!kbool(op, KbEnabled) || !world_.get_bool(op, "bIsSpawning") || arrivals_.ended(op)) return true;
    // 0x0125b92c: the action that makes policemen lasts until as many have died
    // as it makes. Until then the same wave does not come again.
    const bool policemen = lk_.profile() == GameProfile::MirrorsEdge &&
        has_class(op, lk_.find_class("TdGame.SeqAct_TdActorFactory"));
    const auto reached = [&](const char* count) {
        return int_field(world_, op, count) >= int_field(world_, op, "SpawnCount");
    };
    Object* factory = object_ref(world_, op, "Factory");
    std::vector<Object*> points = object_array(world_, op, "SpawnPoints");
    if (!factory || points.empty()) {
        if (!factory) stop(op, "actor factory action has no factory; it finishes");
        if (points.empty()) {
            if (array_count(world_, op, "SpawnLocations") > 0) {
                stop(op, "Spawn Location inputs are not implemented; the action finishes");
                log_once("factory-locations", "Kismet actor factory: spawning at Spawn Location "
                                              "vectors is not implemented; the action finishes "
                                              "without spawning");
            } else {
                stop(op, "actor factory action has no spawn points; it finishes");
            }
        }
        return true;
    }
    if (policemen && reached("SpawnedCount")) return reached("DeathCount");
    // 0125b6ee: the setup of the last bot comes before the delay of the next,
    // which stands still meanwhile.
    if (int_field(world_, op, "DeferState")) {
        // KillBots of a respawn took him: the next Spawn starts the squad again.
        if (!world_.is_live(object_ref(world_, op, "DeferPawn"))) {
            td_defer_forget(op);
            return true;
        }
        // His weapon lives on its own while he is hidden: one that comes late
        // is given the time that it had on the PC.
        const auto weapon = [&] {
            auto* pawn = object_ref(world_, op, "DeferPawn");
            return pawn && world_.is_live(pawn) ? world_.get_object(pawn, "Weapon") : nullptr;
        };
        const auto next = [&] {
            const auto* before = weapon();
            const bool done = td_defer_step(op, factory);
            if (auto* made = weapon(); made && made != before)
                for (int late = arrivals_.late(op); late > 0 && world_.is_live(made); --late) world_.update_timers(made, dt);
            return done;
        };
        bool ready = next();
        for (int step = 1; !ready && world_.is_live(object_ref(world_, op, "DeferPawn")) &&
                           arrivals_.catches_up(op, frame_, step, int_field(world_, op, "DeferState") <= 1); ++step)
            ready = next();
        if (!ready) return false;
        auto* pawn = object_ref(world_, op, "DeferPawn");
        const int32_t index = int_field(world_, op, "DeferIndex");
        td_defer_forget(op);
        return actor_factory_publish(op, factory, pawn, index, false, produced_output) &&
               (!policemen || reached("DeathCount"));
    }
    float remaining = world_.get_float(op, "RemainingDelay");
    if (remaining > 0.f) {
        world_.set_float(op, "RemainingDelay", remaining - dt);
        return int_field(world_, op, "SpawnedCount") >= int_field(world_, op, "SpawnCount");
    }
    // Only a man comes in stages. A weapon that is laid down has no pawn to build.
    if (policemen && ai_arrival != AiArrival::Together && !has_class(factory, lk_.find_class("TdGame.TdActorFactoryPickup")) &&
        !has_man_to_recycle(op)) {
        if (ai_arrival == AiArrival::Stages) {
            const bool busy = arrival_tick(op, factory);
            me_keep_guard_places(world_, arrivals_.to_come());
            if (busy) return false;
        } else if (arrivals_.waits(op, frame_)) {
            me_keep_guard_places(world_, arrivals_.to_come());
            return false;
        }
    }
    if (points.size() > 1) {
        const uint8_t selection = world_.get_byte(op, "PointSelection");
        Property* p = world_.prop_of(op, "SpawnPoints");
        const size_t stride = size_t(prop_element_stride(prop_inner(p)));
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        // Both orders stay in the array of the action.
        const auto swap = [&](int32_t a, int32_t b) {
            auto* data = static_cast<uint8_t*>(arr->data);
            std::memcpy(data + size_t(a) * stride, &points[size_t(b)], sizeof(Object*));
            std::memcpy(data + size_t(b) * stride, &points[size_t(a)], sizeof(Object*));
            std::swap(points[size_t(a)], points[size_t(b)]);
        };
        if (selection == 1) {  // PS_Random, 0x0125b7d9 and 0x00e08799: shuffled before each creation, then the first
            for (int32_t i = 0; i < arr->num; ++i) swap(i + int32_t(core_natives_crt_rand() % uint32_t(arr->num - i)), i);
            set_int_field(world_, op, "LastSpawnIdx", -1);
        } else if (selection == 2) {  // PS_Reverse
            for (int32_t i = 0; i < arr->num / 2; ++i) swap(i, arr->num - 1 - i);
        }
    }
    Object* spawned = nullptr;
    bool recycled = false;
    int32_t idx = int_field(world_, op, "LastSpawnIdx");
    for (size_t count = 0; count < points.size() && !spawned; ++count) {
        if (++idx >= int32_t(points.size())) idx = 0;
        Object* point = points[size_t(idx)];
        if (!point) continue;
        set_int_field(world_, op, "CurrentSpawnIdx", idx);
        const Vec3 loc = world_.get_vec(point, "Location");
        const Rot3 rot = world_.get_rot(point, "Rotation");
        auto* man = arrivals_.find(op);
        if (man && man->part != Arrival::Enter) man = nullptr;
        spawned = factory_create_actor(factory, loc, rot, op, recycled, man);
        if (!spawned) {
            if (trace_on_) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " failed to spawn at " +
                                  names().str(point->name));
            if (man) {
                man = arrivals_.find(op);
                if (!man) return true;
                // His own scripts took him away: the next point gets another.
                if (man->listed) man->listed = false, man->pawn = nullptr;
            }
            stop(op, "the factory created no actor at the spawn point");
            continue;
        }
        world_.set_bool(spawned, "bKillDuringLevelTransition", true);
        if (man) {
            man = arrivals_.find(op);  // the scripts of his start can have ended the wave
            if (!man) return true;
            man->part = Arrival::Control;
            man->point = idx;
            return false;
        }
        if (int_field(world_, op, "DeferState")) {
            arrivals_.made(frame_);
            if (ai_arrival != AiArrival::Together) {
                me_take_guard_place(world_, world_.get_object(spawned, "Controller"), arrivals_.to_come(op));
                me_keep_guard_places(world_, arrivals_.to_come());
            }
            set_int_field(world_, op, "DeferIndex", idx);
            world_.set_float(op, "RemainingDelay", world_.get_float(op, "SpawnDelay"));
            return false;
        }
        world_.set_float(op, "RemainingDelay", world_.get_float(op, "SpawnDelay"));
        return actor_factory_publish(op, factory, spawned, idx, recycled, produced_output) &&
               (!policemen || reached("DeathCount"));
    }
    drop_arrival(op);  // no place for him
    world_.set_float(op, "RemainingDelay", world_.get_float(op, "SpawnDelay"));
    return int_field(world_, op, "SpawnedCount") >= int_field(world_, op, "SpawnCount");
}

namespace {
// What td_defer_setup changes to take a man out of the game.
constexpr const char* kSetAside[] = {"bCollideWorld", "bHidden", "bStasis", "bInitializing"};
}

// The parts of a man for this tick. False: he enters the world now, by the
// caller, who looks for the place. His controller comes one tick later.
bool Kismet::arrival_tick(Object* op, Object* factory) {
    auto* man = &arrivals_.man_of(op, frame_);
    bool unused = false;
    if (man->part == Arrival::Make) {
        if (!arrivals_.due(*man, frame_)) return true;
        auto* pawn = factory_create_actor(factory, {}, {}, op, unused, man);
        man = arrivals_.find(op);
        if (!man) return true;
        man->pawn = pawn;
        man->part = pawn ? Arrival::Build : Arrival::Enter;  // the usual way reports what is missing
    }
    if (man->part == Arrival::Build) {
        if (!arrivals_.due(*man, frame_)) return true;
        perf::SpawnWhole cost(frame_);
        cost.made(man->pawn->name, false);
        auto* mesh = world_.get_object(man->pawn, "Mesh");
        if (mesh && world_.get_object(mesh, "AnimTreeTemplate"))
            if (auto* tree = animtree_runtime(world_, mesh)) (void)tree->valid();
        man->part = Arrival::Enter;
    }
    if (man->part == Arrival::Enter) return !arrivals_.due(*man, frame_);
    if (frame_ <= man->enter) return true;
    if (!world_.is_live(man->pawn)) {  // taken before his setup, as KillBots does during it
        arrivals_.end(op);
        return true;
    }
    for (int i = 0; i < 4; ++i) world_.set_bool(man->pawn, kSetAside[i], man->flags[i]);
    const int point = man->point, late = frame_ - man->start;
    auto* pawn = factory_create_actor(factory, man->at, world_.get_rot(man->pawn, "Rotation"), op, unused, man);
    man = arrivals_.find(op);
    if (!man) return true;
    if (!pawn || !int_field(world_, op, "DeferState")) {
        arrivals_.end(op);
        return true;
    }
    man->part = Arrival::Setup;
    man->late = late;
    me_take_guard_place(world_, world_.get_object(pawn, "Controller"), arrivals_.to_come(op));
    set_int_field(world_, op, "DeferIndex", point);
    world_.set_float(op, "RemainingDelay", world_.get_float(op, "SpawnDelay"));
    return true;
}

void Kismet::checkpoint_comes() {
    if (checkpoint_stores_actors(lk_.profile())) finish_arrivals();
}

void Kismet::finish_arrivals() {
    if (ai_arrival != AiArrival::Stages) return;
    std::vector<const Object*> ops;
    for (const auto& man : arrivals_.men()) if (man.part != Arrival::Setup && !man.ended) ops.push_back(man.op);
    for (const auto* known : ops) {
        auto* op = const_cast<Object*>(known);
        // Two updates at most: he enters, then his controller comes.
        for (int i = 0; i < 2; ++i) {
            auto* man = arrivals_.find(op);
            if (!man || man->part == Arrival::Setup || man->ended) break;
            man->enter = std::min(man->enter, man->part == Arrival::Control ? frame_ - 1 : frame_);
            man->make = man->build = man->enter;
            (void)actor_factory_update(op, 0.f, nullptr);
        }
    }
}

// The wave of `op` ends before its man is complete.
void Kismet::drop_arrival(const Object* op) {
    if (const auto* man = arrivals_.find(op)) {
        const auto was = *man;
        arrivals_.forget(op);
        release_man(was);
        me_keep_guard_places(world_, arrivals_.to_come());
    }
}

void Kismet::end_arrivals() {
    const auto men = arrivals_.men();
    arrivals_.end_all();
    for (const auto& man : men) {
        if (man.part == Arrival::Setup) continue;
        arrivals_.end(man.op);
        release_man(man);
    }
    if (!men.empty()) me_keep_guard_places(world_, arrivals_.to_come());
}

void Kismet::release_man(const Arrival& man) {
    // From the setup on he belongs to the action, through DeferPawn.
    if (man.part == Arrival::Setup || !world_.is_live(man.pawn)) return;
    if (man.listed) world_.destroy(man.pawn);
    else world_.discard_actor(man.pawn);
}

// The new actor joins the script: its count, its variable, the output links.
bool Kismet::actor_factory_publish(Object* op, Object* factory, Object* spawned, int32_t index, bool recycled,
                                   bool* produced_output) {
    if (trace_on_) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " SpawnedByKismet " + spawned->path());
    world_.event(spawned, "SpawnedByKismet");
    const int32_t spawn_number = int_field(world_, op, "SpawnedCount") + 1;
    set_int_field(world_, op, "SpawnedCount", spawn_number);
    auto write_spawned = [&](const std::string& desc) {
        bool wrote = false;
        for (Object* v : named_variables(op, desc.c_str())) {
            Object* target = v;
            if (!kprop(v, KObjValue)) target = resolve_named(v);
            if (target) kset_object(target, KObjValue, spawned);
            wrote = true;
            if (trace_on_) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " " + desc + " -> " +
                                  (target ? target->path() : std::string("unresolved ") + v->path()));
        }
        return wrote;
    };
    const std::string numbered = "Spawned " + std::to_string(spawn_number);
    const bool done = spawn_number >= int_field(world_, op, "SpawnCount");
    set_int_field(world_, op, "LastSpawnIdx", index);
    bool fired;
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        // 0125b970: the first output only with the last man. 00e26f30 and 00e26e70: with each actor. Only the last one, the
        // plain factory, has a variable without a number.
        write_spawned(has_class(op, lk_.find_class("Engine.SeqAct_ActorFactoryEx")) ? numbered : "Spawned");
        const bool all = !has_class(op, lk_.find_class("TdGame.SeqAct_TdActorFactory")) || done;
        fired = all && fire_output(op, 0);
        fired |= activate_named_output_link(op, numbered);
    } else {
        if (!write_spawned(numbered)) write_spawned("Spawned");
        fired = activate_named_output_link(op, numbered) || activate_named_output_link(op, "Spawned");
        fired = fired ? fired | (done && activate_named_output_link(op, "Finished")) : fire_output(op, 0);
    }
    if (fired && produced_output) *produced_output = true;
    // 01258fb0 publishes the base factory pins before AddGunner. The crew
    // order is the connector order, which can differ from bot spawn order.
    if (op->cls->path() == "TdGame.SeqAct_TdHelicopterFactory") {
        for (auto* crew : linked_object_values(op, "Crew"))
            if (has_class(crew, world_.pawn_class()) && world_.is_live(crew))
                world_.call_with_object(spawned, names().make("AddGunner"), crew, "Helicopter.AddGunner");
        if (auto* p = world_.prop_of(op, "SpawnedChoppers")) {
            auto& list = *reinterpret_cast<ScriptArray*>(op->props + p->offset);
            const auto at = list.num;
            array_resize(list, at + 1, sizeof(Object*));
            if (list.num > at) static_cast<Object**>(list.data)[at] = spawned;
            note_reference(op, spawned);
        }
    }
    if (factory->cls && factory->cls->path() == "TdGame.TdActorFactoryAI")
        td_spawn_published(op, spawned, recycled);
    return done;
}

// Both the reuse check and fresh creation resolve the exact placeholder
// class. Explicit specializations (including subclasses) stay as authored.
static Class* td_bot_template(Linker& lk, Class* type) {
    return type && type == lk.find_class("TdGame.AITemplate_Default")
               ? lk.find_class("TdGame.AITemplate_Assault") : type;
}

// GOG 0124b2c2..0124b325: the factory override takes priority over the
// action, even when there is no RecycleBot link.
Class* td_factory_template(Linker& lk, Object* op, Object* factory) {
    auto* type = apt::property(factory, "Template").object();
    if (!type) type = apt::property(op, "BotTemplate").object();
    return td_bot_template(lk, type && type->kind == ObjKind::Class ? static_cast<Class*>(type) : nullptr);
}

// He is there already and appears at once: nothing to wait for.
bool Kismet::has_man_to_recycle(Object* op) {
    const auto desc = "RecycleBot " + std::to_string(int_field(world_, op, "SpawnedCount") + 1);
    return !named_variables(op, desc.c_str()).empty();
}

// PC 0125B82D. A recycle link is a single-use input, including a rejected
// candidate. Health does not determine eligibility. RecycleBot itself has
// separate provisions for a corpse and for a living pawn with inventory.
Object* Kismet::take_recycle_bot(Object* op, Class*& template_class) {
    const auto desc = "RecycleBot " + std::to_string(int_field(world_, op, "SpawnedCount") + 1);
    auto vars = named_variables(op, desc.c_str());
    if (vars.empty()) return nullptr;
    auto* var = vars.front();
    if (!kprop(var, KObjValue)) var = resolve_named(var);
    if (!var || !kprop(var, KObjValue)) return nullptr;
    auto* pawn = kobject(var, KObjValue);
    kset_object(var, KObjValue, nullptr);
    template_class = td_bot_template(lk_, template_class);
    if (!template_class || !pawn || !pawn->is_a(lk_.find_class("TdGame.TdBotPawn")) ||
        !world_.is_live(pawn)) return nullptr;
    auto* ctrl = world_.get_object(pawn, "myController");
    if (!world_.is_live(ctrl)) return nullptr;
    auto* tmpl = world_.get_object(ctrl, "myTemplate");
    return tmpl && tmpl->cls == template_class ? pawn : nullptr;
}

// 0x0125bd60. The variable makes its team the first time that anything reads it.
static Object* ai_team_of(Linker& lk, World& w, Object* var, std::string* why = nullptr) {
    auto* team = w.get_object(var, "Team");
    if (w.is_live(team)) return team;
    team = w.spawn(lk.find_class("TdGame.AITeam"), nullptr, Name{}, {}, {}, nullptr, why);
    if (!team) return nullptr;
    w.set_object(var, "Team", team);
    w.set_byte(team, "Side", w.get_byte(var, "Side"));
    auto* name = w.prop_of(team, "TeamName");
    if (name && name->pk == PropKind::Str)
        str_set(*reinterpret_cast<ScriptArray*>(team->props + name->offset), str_field(w, var, "TeamName"));
    return team;
}

// Linked teams are shared by identity of the SeqVar_AITeam. Two variables
// can have the same display name (e.g. Pusher_Cops). An unlinked story
// factory owns a private team for all the pawns it spawns.
Object* Kismet::td_factory_team(Object* op) {
    auto* team = world_.get_object(op, "Team");
    if (world_.is_live(team)) return team;
    std::string why;
    const auto linked = named_variables(op, "Team");
    const auto var = std::find_if(linked.begin(), linked.end(), [&](Object* o) {
        return o && o->is_a(lk_.find_class("TdGame.SeqVar_AITeam"));
    });
    team = var != linked.end() ? ai_team_of(lk_, world_, *var, &why)
                               : world_.spawn(lk_.find_class("TdGame.AITeam"), nullptr, Name{}, {}, {}, nullptr, &why);
    if (!team) {
        stop(op, "Td team spawn refused: " + why);
        return nullptr;
    }
    world_.set_object(op, "Team", team);
    return team;
}

static bool td_spawn_flag(World& w, Object* actor, const char* method, bool value) {
    return w.event_parms(actor, method, [&](Function* fn, uint8_t* parms) {
        for (auto* p : fn->own_props) {
            if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Bool) {
                bool_set(p, parms + p->offset, value);
                return;
            }
        }
    });
}

void Kismet::td_spawn_published(Object* op, Object* pawn, bool recycled) {
    auto* ctrl = world_.get_object(pawn, "Controller");
    if (!world_.call_with_object(op, names().make("OnSpawn"), pawn, "OnSpawn"))
        stop(op, "SeqAct_TdActorFactory.OnSpawn failed");

    if (ctrl && world_.get_bool(op, "bSeePlayerOnSpawn")) {
        Object* player_pawn = nullptr;
        if (auto* player = world_.local_player())
            player_pawn = world_.get_object(player->controller(), "Pawn");
        if (player_pawn) {
            if (ctrl->is_a(lk_.find_class("TdGame.TdAI_Tutorial"))) {
                if (!world_.get_object(ctrl, "Team") &&
                    !world_.call_with_object(ctrl, names().make("SetEnemy"), player_pawn, "SetEnemy"))
                    stop(op, "TdAI_Tutorial.SetEnemy failed");
                world_.call_with_object(ctrl, names().make("SeePlayer"), player_pawn, "SeePlayer");
            } else {
                world_.call_with_object(ctrl, names().make("ExposePlayer"), player_pawn, "ExposePlayer");
            }
        }
    }
    if (ctrl && world_.get_bool(op, "SpawnIntoKismetState"))
        world_.event(ctrl, "WaitForKismetCommand");
    if (!recycled && ctrl && !ctrl->is_a(lk_.find_class("TdGame.TdAI_Tutorial"))) {
        td_spawn_flag(world_, pawn, "SetPawnRunnerVision", world_.get_bool(op, "bUseRunnerVision"));
        world_.event(ctrl, "UpdateDifficultyLevel");
    }
}

// 012544a0, 012546d0. SetupTemplate runs one phase of its switch per call and
// returns a positive number once the last one is done.
bool Kismet::td_setup_phase(Object* op, Object* actor, Object* tmpl, bool give_inventory) {
    int32_t left = 0;
    const bool called = world_.event_parms(actor, "SetupTemplate", [&](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            const std::string key = names().str(p->name);
            if (key == "TheTemplate" && p->pk == PropKind::Object)
                std::memcpy(parms + p->offset, &tmpl, sizeof tmpl);
            else if (key == "bGiveDefaultInventory" && p->pk == PropKind::Bool)
                bool_set(p, parms + p->offset, give_inventory);
        }
    }, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop && fn->return_prop->pk == PropKind::Int)
            std::memcpy(&left, parms + fn->return_prop->offset, sizeof left);
    });
    if (!called) stop(op, "SetupTemplate failed on " + actor->cls->path());
    return !called || left > 0;
}

void Kismet::td_set_ammo_drop(Object* op, Object* pawn) {
    world_.event_parms(pawn, "SetMainWeaponAmmoDrop", [&](Function* fn, uint8_t* parms) {
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm) ||
                p->pk != PropKind::Int) continue;
            const auto key = "MainWeaponAmmo" + names().str(p->name);
            const int32_t value = int_field(world_, op, key.c_str());
            std::memcpy(parms + p->offset, &value, sizeof value);
        }
    });
}

// 012587ce. The new bot is out of the game until its setup is over: hidden,
// in stasis, without world collision. World::tick leaves it alone.
void Kismet::td_defer_setup(Object* op, Object* pawn, Object* tmpl) {
    world_.set_bool(pawn, "bCollideWorld", false);
    world_.set_bool(pawn, "bHidden", true);
    world_.set_bool(pawn, "bStasis", true);
    world_.set_bool(pawn, "bInitializing", true);
    set_int_field(world_, op, "DeferState", 1);
    world_.set_object(op, "DeferPawn", pawn);
    world_.set_object(op, "DeferTemplate", tmpl);
}

void Kismet::td_defer_forget(Object* op) {
    set_int_field(world_, op, "DeferState", 0);
    set_int_field(world_, op, "DeferIndex", 0);
    world_.set_object(op, "DeferPawn", nullptr);
    world_.set_object(op, "DeferTemplate", nullptr);
}

// 012588f0, one step per tick. True once the bot is ready.
bool Kismet::td_defer_step(Object* op, Object* factory) {
    auto* pawn = object_ref(world_, op, "DeferPawn");
    if (!world_.is_live(pawn)) return false;
    auto* ctrl = world_.get_object(pawn, "myController");
    auto* tmpl = object_ref(world_, op, "DeferTemplate");
    const int32_t state = int_field(world_, op, "DeferState");
    set_int_field(world_, op, "DeferState", state + 1);
    switch (state) {
    case 1:
        if (!td_setup_phase(op, pawn, tmpl, world_.get_bool(factory, "bGiveDefaultInventory")))
            set_int_field(world_, op, "DeferState", state);
        return false;
    case 2:  // 01232830
        world_.set_float(pawn, "SpeedMaxBaseVelocity", world_.get_float(pawn, "AnimationWalkSpeed"));
        world_.set_float(pawn, "GroundSpeed", world_.get_float(pawn, "AnimationRunSpeed"));
        world_.set_float(pawn, "SpeedMinBaseVelocity", 1.f);
        world_.event(pawn, "UpdateAnimationBaseSpeed");
        return false;
    case 3:
        if (!td_setup_phase(op, ctrl, tmpl, false)) set_int_field(world_, op, "DeferState", state);
        return false;
    case 4:
        td_set_ammo_drop(op, pawn);
        return false;
    case 5:
        // The training controller uses its own explicit player/focus setup.
        if (!ctrl->is_a(lk_.find_class("TdGame.TdAI_Tutorial")))
            if (auto* team = td_factory_team(op))
                world_.call_with_object(team, names().make("AddMember"), ctrl, "AddMember");
        if (!world_.event(ctrl, "Initialize")) stop(op, "TdAIController.Initialize failed");
        world_.set_bool(pawn, "bCollideWorld", true);
        world_.set_bool(pawn, "bHidden", false);
        world_.set_bool(pawn, "bInitializing", false);
        world_.set_bool(pawn, "bStasis", false);
        return true;
    }
    return false;
}

static Class* class_value(World& w, Object* o, const char* field) {
    auto* p = w.prop_of(o, field);
    Object* v = nullptr;
    if (p && p->pk == PropKind::Class) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v && v->kind == ObjKind::Class ? static_cast<Class*>(v) : nullptr;
}

Object* Kismet::factory_create_actor(Object* factory, const Vec3& loc, const Rot3& rot, Object* op,
                                     bool& recycled, Arrival* man) {
    perf::FrameTimer timer(&perf::FrameTimers::factory);
    perf::SpawnWhole cost(frame_);
    const std::string fcls = factory->cls ? factory->cls->path() : std::string("?");
    const bool td_ai = fcls == "TdGame.TdActorFactoryAI";
    const bool td_heli = fcls == "TdGame.TdActorFactoryHelicopter";
    if (fcls == "Engine.ActorFactoryEmitter" && lk_.profile() == GameProfile::MirrorsEdge) {
        // 00ee2260, software path selects ParticleSystem, not ParticleSystemPhysX.
        auto* gameplay = object_ref(world_, factory, "GameplayActorClass");
        auto* type = gameplay && gameplay->kind == ObjKind::Class ? static_cast<Class*>(gameplay) : nullptr;
        auto* emitter = type ? world_.spawn(type, nullptr, Name{}, loc, rot, nullptr, nullptr, nullptr, me_factory_level(world_, factory)) : nullptr;
        if (emitter) {
            auto* component = object_ref(world_, emitter, "ParticleSystemComponent");
            auto* asset = object_ref(world_, factory, "ParticleSystem");
            if (asset && component)
                world_.call_with_object(component, names().make("SetTemplate"), asset, "Emitter.SetTemplate");
        }
        return emitter;
    }
    if (fcls == "Engine.ActorFactoryPhysicsAsset" && !loose_old) {
        // 00ee2390. A thing with loose parts, thrown.
        auto* asset = object_ref(world_, factory, "PhysicsAsset");
        auto* mesh = object_ref(world_, factory, "SkeletalMesh");
        if (asset && !mesh) mesh = object_ref(world_, asset, "DefaultSkelMesh");
        auto kind = [&](const char* field) {
            auto* v = object_ref(world_, factory, field);
            return v && v->kind == ObjKind::Class ? static_cast<Class*>(v) : nullptr;
        };
        auto* type = kind("GameplayActorClass") ? kind("GameplayActorClass") : kind("NewActorClass");
        auto* thing = asset && mesh && type ? world_.spawn(type, nullptr, Name{}, loc, rot, nullptr, nullptr, nullptr, me_factory_level(world_, factory)) : nullptr;
        auto* component = thing ? object_ref(world_, thing, "SkeletalMeshComponent") : nullptr;
        if (!component) return thing;
        world_.set_object(component, "SkeletalMesh", mesh);
        world_.set_object(component, "PhysicsAsset", asset);
        world_.set_object(thing, "ReplicatedMesh", mesh);
        world_.set_object(thing, "ReplicatedPhysAsset", asset);
        for (const char* flag : {"bNotifyRigidBodyCollision", "bUseCompartment", "bCastDynamicShadow"})
            world_.set_bool(component, flag, world_.get_bool(factory, flag));
        world_.set_vec(thing, "DrawScale3D", world_.get_vec(factory, "DrawScale3D"));
        world_.set_bool(thing, "bDamageAppliesImpulse", world_.get_bool(factory, "bDamageAppliesImpulse"));
        world_.set_vec(thing, "Velocity", world_.get_vec(factory, "InitialVelocity"));
        if (vm_.me_state) {
            auto& bodies = vm_.me_state->rigid_bodies;
            if (bodies.of(world_, component, thing) && world_.get_bool(factory, "bStartAwake")) bodies.wake(component);
        }
        return thing;
    }
    if (Object* made = nullptr; lk_.profile() == GameProfile::MirrorsEdge && me_factory_create(vm_, factory, loc, rot, made)) return made;
    if (fcls == "TdGame.TdActorFactoryPickup") {
        // 011bd460: the weapon first, then the pickup that holds it.
        auto* type = class_value(world_, factory, "InventoryClass");
        auto* inside = type ? world_.spawn(type, nullptr, Name{}, loc, rot, nullptr, nullptr) : nullptr;
        if (!inside) return nullptr;
        auto* shape = class_value(world_, inside, "DroppedPickupClass");
        if (!shape) shape = class_value(world_, factory, "NewActorClass");
        auto* pickup = shape ? world_.spawn(shape, nullptr, Name{}, loc, rot, nullptr, nullptr) : nullptr;
        if (!pickup || !has_class(pickup, lk_.find_class("TdGame.TdPickup"))) {
            world_.destroy(inside);
            return nullptr;
        }
        world_.set_object(pickup, "Inventory", inside);
        if (auto* p = world_.prop_of(pickup, "InventoryClass")) store_reference(pickup, p->offset, type);  // its level can leave
        world_.call_with_object(pickup, names().make("SetPickupMesh"), world_.get_object(inside, "DroppedPickupMesh"),
                                "TdPickup.SetPickupMesh");
        world_.set_float(pickup, "LifeSpan", world_.get_bool(factory, "bLiveForever")
                                                 ? 0.f : world_.get_float(factory, "LifeSpanInSeconds"));
        if (has_class(op, lk_.find_class("TdGame.SeqAct_TdActorFactory")))
            world_.event_parms(pickup, "SetAmmoCountByDifficulty", [&](Function* fn, uint8_t* parms) {
                const char* const fields[] = {"MainWeaponAmmoDrop_Easy", "MainWeaponAmmoDrop_Medium", "MainWeaponAmmoDrop_Hard"};
                size_t i = 0;
                for (Property* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || p->pk != PropKind::Int || i == 3) continue;
                    const int32_t count = int_field(world_, op, fields[i++]);
                    std::memcpy(parms + p->offset, &count, sizeof count);
                }
            });
        return pickup;
    }
    if (fcls != "AliceGame.AliceActorFactoryArchetypeAI" && !td_ai && !td_heli) {
        log_once("factory:" + fcls, "Kismet actor factory: CreateActor of " + fcls +
                                        " is not implemented; no actor is created");
        return nullptr;
    }

    auto class_field = [&](Object* owner, const char* name) -> Class* {
        Object* v = object_ref(world_, owner, name);
        return v && v->kind == ObjKind::Class ? static_cast<Class*>(v) : nullptr;
    };
    auto possess = [&](Object* ctrl, Object* pawn) {
        return world_.event_parms(ctrl, "Possess", [&](Function* fn, uint8_t* parms) {
            bool first = true;
            for (Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                if (first && p->pk == PropKind::Object)
                    std::memcpy(parms + p->offset, &pawn, sizeof pawn);
                else if (p->pk == PropKind::Bool) // bVehicleTransition, 012323b8
                    bool_set(p, parms + p->offset, td_heli);
                first = false;
            }
        });
    };
    if (td_ai || td_heli) {
        auto class_from_path = [&](const std::string& path) -> Class* {
            if (path.empty()) return nullptr;
            if (Class* cls = lk_.find_class(path)) return cls;
            const size_t dot = path.find('.');
            if (Streaming* streaming = streaming_instance(); streaming && dot != std::string::npos)
                streaming->load_asset_package(path.substr(0, dot));
            return lk_.find_class(path);
        };
        auto placed = [&](Object* actor) {
            const auto points = object_array(world_, op, "SpawnPoints");
            if (!points.empty() && points.front())
                world_.set_object(actor, "SteamingLevel", points.front()->outer);
            if (trace_on_)
                for (const std::string& line : spawned_report(frame_)) trace(line);
            return actor;
        };
        Object* tmpl = nullptr;
        Object* pawn = nullptr;
        if (td_ai) {
            auto* template_cls = class_field(op, "BotTemplate");
            pawn = take_recycle_bot(op, template_cls);
            recycled = pawn != nullptr;
            if (!recycled) template_cls = td_factory_template(lk_, op, factory);
            tmpl = recycled ? world_.get_object(world_.get_object(pawn, "myController"), "myTemplate")
                            : object_ref(world_, factory, "LastTemplate");
            if (template_cls && (!tmpl || tmpl->cls != template_cls)) {
                tmpl = vm_.new_object(template_cls, factory, template_cls->name);
                tmpl->outer = factory;
                vm_.note_lifetime(tmpl);
                world_.set_object(factory, "LastTemplate", tmpl);
            }
        }
        Class* ctrl_cls = nullptr;
        if (td_ai && tmpl) ctrl_cls = class_from_path(str_field(world_, tmpl, "ControllerClass"));
        if (!ctrl_cls) ctrl_cls = class_field(factory, "ControllerClass");
        // The training controller uses its own explicit player/focus setup.
        const bool tutorial = ctrl_cls && ctrl_cls->cdo &&
                              ctrl_cls->cdo->is_a(lk_.find_class("TdGame.TdAI_Tutorial"));
        Object* team = td_ai && tmpl && !tutorial ? td_factory_team(op) : nullptr;
        Object* ctrl = nullptr;
        if (recycled) {
            ctrl = world_.get_object(pawn, "myController");
            // PC 012584C2. Reuse the controller, weapon and template. The
            // old death delegate must run before OnSpawn replaces it.
            // TdAIController.Possess appends a fresh manager row before
            // calling Super. Retire the existing registration together with
            // its pathfinding data and update cursors, including on same-pawn
            // possession where Super has no old pawn to detach.
            if (auto* manager = world_.get_object(ctrl, "AIManager")) {
                const auto registered = object_array(world_, manager, "AIControllers");
                if (std::find(registered.begin(), registered.end(), ctrl) != registered.end() &&
                    !world_.call_with_object(manager, names().make("RemoveBot"), ctrl, "RemoveBot"))
                    stop(op, "Td manager could not retire previous possession");
            }
            if (!possess(ctrl, pawn) || !world_.event(pawn, "RecycleBot"))
                stop(op, "Td factory bot recycle failed");
            td_spawn_flag(world_, pawn, "SetChaseAI", world_.get_bool(op, "bChaseAI"));
            actor_checked_far_move(world_, pawn, loc);
            world_.set_rot(pawn, "Rotation", rot);
            td_spawn_flag(world_, pawn, "SetPawnRunnerVision", world_.get_bool(op, "bUseRunnerVision"));
            world_.event(ctrl, "UpdateDifficultyLevel");
            if (trace_on_) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " recycle " + pawn->path());
        } else {
            Class* actor_cls = nullptr;
            if (td_ai) {
                if (tmpl) actor_cls = class_from_path(str_field(world_, tmpl, "PawnClass"));
                if (!actor_cls) actor_cls = class_field(factory, "PawnClass");
                if (!actor_cls) actor_cls = class_field(factory, "NewActorClass");
            } else {
                actor_cls = class_field(factory, "VehicleClass");
                if (!actor_cls) actor_cls = class_field(factory, "NewActorClass");
            }
            if (!actor_cls) {
                stop(op, "Td actor factory has no actor class");
                return nullptr;
            }
            std::string why;
            if (man && man->part == Arrival::Make) {
                pawn = world_.make_actor(actor_cls, nullptr, Name{}, nullptr, &why);
                auto* mesh = world_.get_object(pawn, "Mesh");
                if (mesh && world_.get_object(mesh, "AnimTreeTemplate"))
                    if (auto* tree = animtree_runtime(world_, mesh)) (void)tree->graph_ready();
                if (pawn) cost.made(pawn->name, false);
                return pawn;
            }
            // UWorld::SpawnActor 00c15774 fits the new actor in the world. A
            // path node is at the height of the scout, not of a policeman.
            Vec3 at = loc;
            const bool entered = man && man->part == Arrival::Control;
            if (entered) pawn = man->pawn;
            else if (td_ai && !actor_test_spot(world_, actor_cls->cdo, at)) {
                why = "no room at the spawn point";
            } else if (td_ai && actor_birth_refused(world_, actor_cls->cdo, at)) {
                // SpawnActor makes him, asks and destroys him, each tick until the place is free. To make him is most of the cost.
                why = "it would stand in another actor";
                if (host_trace) std::fprintf(stderr, "DW_NATIVE\tRefused\t%s\t%s\n", op->path().c_str(), actor_cls->path().c_str());
            } else {
                if (man && man->pawn) man->listed = true;
                pawn = man && man->pawn ? world_.enter_actor(man->pawn, nullptr, at, rot, &why)
                                        : world_.spawn(actor_cls, nullptr, Name{}, at, rot, nullptr, &why);
            }
            if (!pawn) {
                stop(op, "Td actor spawn refused: " + why);
                log_once("factory-spawn:" + actor_cls->path(), "Kismet actor factory: spawning " +
                                                                  actor_cls->path() + " was refused (" + why + ")");
                return nullptr;
            }
            if (trace_on_ && !entered) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " spawn " + pawn->path() +
                                  " class " + pawn->cls->path() +
                                  format_string(" at (%.2f, %.2f, %.2f) yaw %d", double(loc.x), double(loc.y),
                                                double(loc.z), int(rot.yaw)));
            if (man && !entered) {
                // The scripts of his start can have moved the rows.
                if (auto* row = arrivals_.find(op)) {
                    row->pawn = pawn;
                    row->listed = true;
                    row->at = at;
                    for (int i = 0; i < 4; ++i) {
                        row->flags[i] = world_.get_bool(pawn, kSetAside[i]);
                        world_.set_bool(pawn, kSetAside[i], i != 0);
                    }
                }
                cost.made(pawn->name, false);
                return placed(pawn);
            }
            spawned_.push_back({pawn, nullptr});

            if (ctrl_cls) ctrl = world_.spawn(ctrl_cls, nullptr, Name{}, at, rot, nullptr, &why);
            if (!ctrl) {
                stop(op, ctrl_cls ? "Td controller spawn refused: " + why
                                  : "Td actor factory has no ControllerClass");
            } else {
                if (trace_on_) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " controller " +
                                      ctrl->path() + " class " + ctrl_cls->path() + " Possess " + pawn->path());
                spawned_.back().controller = ctrl;
                if (!possess(ctrl, pawn)) stop(op, "Td factory controller Possess failed");
                world_.associate_spawned_controller(pawn, ctrl);
            }
        }

        if (td_ai) {
            if (!tmpl) {
                stop(op, "TdActorFactoryAI has no usable AI template");
                log_once("factory-template:" + op->path(),
                         "Kismet Td actor factory: no BotTemplate object could be created; pawn and "
                         "controller template setup is skipped");
            } else if (!recycled) {
                td_spawn_flag(world_, pawn, "SetChaseAI", world_.get_bool(op, "bChaseAI"));
                if (ctrl && op->is_a(lk_.find_class("TdGame.SeqAct_TdActorFactory"))) {
                    td_defer_setup(op, pawn, tmpl);
                    cost.made(pawn->name, false);
                    return placed(pawn);
                }
                // Another action has no deferred setup of its own. Run the
                // phases back to back.
                const bool give_inventory = world_.get_bool(factory, "bGiveDefaultInventory");
                for (auto* actor : {pawn, ctrl})
                    for (int i = 0; actor && i < 8 && !td_setup_phase(op, actor, tmpl, give_inventory); ++i) {}
                td_set_ammo_drop(op, pawn);
            }

            if (ctrl) {
                if (team) world_.call_with_object(team, names().make("AddMember"), ctrl, "AddMember");
                // TdActorFactoryAI (0124b2b0). Possess initializes the pawn.
                // New controllers bind their focus, cover and interrupt stack
                // after joining the team. RecycleBot retains that setup.
                if (!recycled && !world_.event(ctrl, "Initialize"))
                    stop(op, "TdAIController.Initialize failed");
            }
        } else if (Object* mesh = object_ref(world_, factory, "HelicopterSkeletalMesh")) {
            // UTdActorFactoryHelicopter (PC 0x01232270). Keep the hidden
            // vehicle mesh for physics. The visible mesh follows Chassis.
            auto* visual = object_ref(world_, pawn, "HelicopterSkeletalMesh");
            auto* body = object_ref(world_, pawn, "Mesh");
            if (visual && visual != body && visual->outer == pawn && body && body->outer == pawn) {
                world_.set_object(visual, "SkeletalMesh", mesh);
                world_.set_skeletal_attachment(visual, body, names().make("Chassis"));
            }
        }

        if (td_heli && ctrl && op->cls->path() == "TdGame.SeqAct_TdHelicopterFactory") {
            if (world_.get_object(pawn, "myController") != ctrl)
                world_.call_with_object(pawn, names().make("Initialize"), ctrl, "Helicopter.Initialize");
        }

        cost.made(pawn->name, recycled);
        return placed(pawn);
    }

    // AliceActorFactoryArchetypeAI.CreateActor (retail 0x82ACA180): spawn the
    // ArchetypePawn's class with the archetype as template at the point, then
    // the ControllerClass (the factory CDO's when the instance leaves it
    // unset), which possesses the pawn.
    Object* arch = object_ref(world_, factory, "ArchetypePawn");
    if (!arch || !arch->cls) {
        stop(op, "AliceActorFactoryArchetypeAI has no ArchetypePawn");
        return nullptr;
    }
    std::string why;
    Object* pawn = world_.spawn(arch->cls, nullptr, Name{}, loc, rot, arch, &why);
    if (!pawn) {
        stop(op, "archetype pawn spawn refused: " + why);
        log_once("factory-spawn:" + arch->path(), "Kismet actor factory: spawning " + arch->path() +
                                                      " was refused (" + why + ")");
        return nullptr;
    }
    if (trace_on_) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " spawn " + pawn->path() +
                          " class " + pawn->cls->path() + " archetype " + arch->path() +
                          format_string(" at (%.2f, %.2f, %.2f) yaw %d", double(loc.x), double(loc.y),
                                        double(loc.z), int(rot.yaw)));
    spawned_.push_back({pawn, nullptr});
    Object* ctrl_obj = object_ref(world_, factory, "ControllerClass");
    Class* ctrl_cls = ctrl_obj && ctrl_obj->kind == ObjKind::Class ? static_cast<Class*>(ctrl_obj)
                                                                    : nullptr;
    Object* ctrl = ctrl_cls ? world_.spawn(ctrl_cls, nullptr, Name{}, loc, rot, nullptr, &why)
                            : nullptr;
    if (!ctrl) {
        stop(op, ctrl_cls ? "controller spawn refused: " + why
                          : "AliceActorFactoryArchetypeAI has no ControllerClass");
    } else {
        if (trace_on_) trace("f" + std::to_string(frame_) + " factory " + op_label(op) + " controller " +
                              ctrl->path() + " class " + ctrl_cls->path() + " Possess " + pawn->path());
        spawned_.back().controller = ctrl;
        if (!possess(ctrl, pawn))
            stop(op, "factory controller Possess failed");
        world_.associate_spawned_controller(pawn, ctrl);
        if (auto* service = world_.sphinx_service()) service->possession(pawn);
        if (Object* pri = world_.get_object(ctrl, "PlayerReplicationInfo")) {
            Property* field = world_.prop_of(factory, "PawnName");
            const std::string name = field && field->pk == PropKind::Str
                ? str_get(*reinterpret_cast<ScriptArray*>(factory->props + field->offset))
                : std::string();
            if (!name.empty() &&
                !world_.event_parms(pri, "SetPlayerName", [&](Function* fn, uint8_t* parms) {
                    for (Property* p : fn->own_props) {
                        if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm) ||
                            p->pk != PropKind::Str) continue;
                        str_set(*reinterpret_cast<ScriptArray*>(parms + p->offset), name);
                        break;
                    }
                }))
                stop(op, "factory PlayerReplicationInfo.SetPlayerName failed");
        }
    }
    if (Class* npc = lk_.find_class("AliceGame.AliceGameKynapsePawn"); npc && pawn->is_a(npc))
        world_.set_bool(pawn, "bIsUsingSphinxConfigInit", true);
    const auto points = object_array(world_, op, "SpawnPoints");
    if (!points.empty() && points.front())
        world_.set_object(pawn, "SteamingLevel", points.front()->outer);
    if (trace_on_)
        for (const std::string& line : spawned_report(frame_)) trace(line);
    return pawn;
}
// ---------------------------------------------------------------------------
// SeqAct_AIMoveToActor
// ---------------------------------------------------------------------------
namespace {

ScriptArray* object_array_field(Object* owner, const char* name, Property** out_prop = nullptr,
                                int32_t* out_stride = nullptr) {
    if (!owner || !owner->props || !owner->cls) return nullptr;
    Property* p = owner->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Array) return nullptr;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    if (!inner || inner->pk != PropKind::Object || es <= 0) return nullptr;
    if (out_prop) *out_prop = p;
    if (out_stride) *out_stride = es;
    return reinterpret_cast<ScriptArray*>(owner->props + p->offset);
}

bool object_array_contains(ScriptArray* arr, int32_t es, Object* value) {
    for (int32_t i = 0; arr && arr->data && i < arr->num; ++i) {
        Object* at = nullptr;
        std::memcpy(&at, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof at);
        if (at == value) return true;
    }
    return false;
}

void object_array_add_unique(Object* owner, const char* name, Object* value) {
    int32_t es = 0;
    ScriptArray* arr = object_array_field(owner, name, nullptr, &es);
    if (!arr || !value || object_array_contains(arr, es, value)) return;
    const int32_t at = arr->num;
    array_resize(*arr, at + 1, es);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(at) * size_t(es), &value, sizeof value);
    note_reference(owner, value);
}

bool object_array_remove(Object* owner, const char* name, Object* value) {
    int32_t es = 0;
    ScriptArray* arr = object_array_field(owner, name, nullptr, &es);
    if (!arr || !arr->data) return false;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* at = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        Object* cur = nullptr;
        std::memcpy(&cur, at, sizeof cur);
        if (cur != value) continue;
        if (i + 1 < arr->num)
            std::memmove(at, at + es, size_t(arr->num - i - 1) * size_t(es));
        array_resize(*arr, arr->num - 1, es);
        return true;
    }
    return false;
}

std::vector<Object*> object_array_values(Object* owner, const char* name) {
    std::vector<Object*> out;
    int32_t es = 0;
    ScriptArray* arr = object_array_field(owner, name, nullptr, &es);
    for (int32_t i = 0; arr && arr->data && i < arr->num; ++i) {
        Object* at = nullptr;
        std::memcpy(&at, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof at);
        out.push_back(at);
    }
    return out;
}

Object* ai_controller_for(Object* actor) {
    if (!actor || !actor->props || !actor->cls) return nullptr;
    if (actor->cls->find_prop(names().make("Pawn"))) return actor;
    if (Property* p = actor->cls->find_prop(names().make("Controller"));
        p && (p->pk == PropKind::Object || p->pk == PropKind::Component)) {
        Object* ctrl = nullptr;
        std::memcpy(&ctrl, actor->props + p->offset, sizeof ctrl);
        return ctrl;
    }
    return nullptr;
}

}  // namespace

// Script Spawn defaults to PersistentLevel. Keep transient actors and their
// instanced children in the level that owns the action for VM reclamation.
void Kismet::own_streamed_actor(Object* op, Object* actor) {
    if (!actor) return;
    auto* level = op->outer;
    while (level && level->is_a(seq_class_)) level = level->outer;
    if (world_.level_associated(level)) {
        actor->outer = level;
        vm_.note_lifetime(actor);
        world_.set_object(actor, "Outer", level);
    }
}

void Kismet::activate_dummy(Object* op) {
    {
        Vm::LeavingSpawn scope(vm_);
        call_event(op, "Activated");
    }
    auto* dummy = world_.get_object(op, "DummyPawn");
    if (!world_.is_live(dummy)) return;
    if (std::find(dummy_actions_.begin(), dummy_actions_.end(), op) == dummy_actions_.end())
        dummy_actions_.push_back(op); // Stop leaves a one-second tail after deactivation.
    world_.set_bool(dummy, "bHidden", true);
    own_streamed_actor(op, dummy);
    auto* manager = world_.get_object(dummy, "InvManager");
    own_streamed_actor(op, manager);
    own_streamed_actor(op, world_.get_object(dummy, "Weapon"));
    own_streamed_actor(op, world_.get_object(manager, "InventoryChain"));
}

void Kismet::release_dummy(Object* op) {
    auto* dummy = world_.get_object(op, "DummyPawn");
    if (!dummy) return;
    auto* manager = world_.get_object(dummy, "InvManager");
    auto* weapon = world_.get_object(dummy, "Weapon");
    auto* inventory = world_.get_object(manager, "InventoryChain");
    if (world_.is_live(dummy)) {
        world_.event(dummy, "StopWeaponFiring");
        world_.destroy(dummy);
    }
    // Destroyed can already have released some or all of the inventory.
    for (auto* actor : {weapon, inventory, manager})
        if (world_.is_live(actor)) world_.destroy(actor);
    world_.set_object(op, "DummyPawn", nullptr);
}

// PC 00fbe9f0. Stop preserves the population, so keep tracking stopped
// actions too until their sequence leaves the world.
void Kismet::crowd_start(Object* op) {
    if (std::find(crowds_.begin(), crowds_.end(), op) == crowds_.end())
        crowds_.push_back(op);
    kset_bool(op, KbSpawningActive, true);
    set_int_field(world_, op, "TotalSpawnNum", 0);
    world_.set_float(op, "Remainder", float(core_natives_crt_rand()) / 32767.f);
    auto bind = [&](const char* field, const char* link) {
        auto* list = object_array_field(op, field);
        if (!list) return;
        list->num = 0;
        for (auto* value : linked_object_values(op, link))
            if (world_.is_live(value)) object_array_add_unique(op, field, value);
    };
    bind("SpawnLocs", "Target");
    bind("AssignedMoveTargets", "Attractors");
    bind("SafeSpawnLocs", "SafeLoc");
    if (auto* player = world_.local_player()) {
        PlayerCameraPOV view;
        world_.set_object(op, "CachedPC", player->controller());
        if (player->camera_pov(&view))
            world_.set_float(op, "HalfCameraFOVCosine", detmath::cos(view.fov * (3.14159265f / 360.f)));
    }
    if (auto* times = world_.prop_of(op, "SpawnLocsHiddenTimes")) {
        auto& array = *reinterpret_cast<ScriptArray*>(op->props + times->offset);
        array.num = 0;
        array_resize(array, array_count(world_, op, "SpawnLocs"), sizeof(float));
        std::fill_n(static_cast<float*>(array.data), array.num, 3.4e38f); // 00fbeb64
    }
}

void Kismet::kill_agents(Object* op) {
    // 00fbd320. Destroy through World so components, timers and actor lists
    // are detached even when the sequence has already stopped ticking.
    if (auto* list = object_array_field(op, "SpawnedList")) {
        while (list->num) {
            Object*& slot = static_cast<Object**>(list->data)[--list->num];
            auto* agent = std::exchange(slot, nullptr);
            if (agent && world_.is_live(agent)) world_.destroy(agent);
        }
    }
}

bool Kismet::crowd_update(Object* op, int input, float dt) {
    if (input == 0) kset_bool(op, KbSpawningActive, true);
    else if (input == 1 || input == 2) {
        if (input == 2) kill_agents(op);
        kset_bool(op, KbSpawningActive, false);
    }
    auto* list = reinterpret_cast<ScriptArray*>(kaddr(op, KSpawnedList));
    if (!list) return true;
    auto** agents = static_cast<Object**>(list->data);
    int live = 0;
    for (int i = 0; i < list->num; ++i) {
        auto* agent = agents[i];
        if (agent && !(agent->flags & RF_PendingKill) && world_.is_live(agent))
            agents[live++] = agent;
    }
    while (list->num > live) agents[--list->num] = nullptr;
    if (!kbool(op, KbSpawningActive)) return true;
    // 00fbdf90, 00fbe14b. No scratch vectors or script calls at capacity.
    constexpr int max_agents = 64;
    const int limit = std::min(max_agents, kint(op, KSpawnNum));
    if (live >= limit) return false;
    auto* points = reinterpret_cast<ScriptArray*>(kaddr(op, KSpawnLocs));
    if (!points || !points->num) return true;
    // 00fbdfe0. Initial placement can use any point. Replacement agents
    // prefer points outside the view cone long enough, then the SafeLoc list.
    const bool initial = kint(op, KTotalSpawnNum) < limit;
    bool available = initial;
    auto times = apt::property(op, "SpawnLocsHiddenTimes").array();
    auto* hidden = times.num == points->num ? static_cast<float*>(times.data) : nullptr;
    auto** locs = static_cast<Object**>(points->data);
    const float threshold = world_.get_float(op, "RespawnHiddenTime");
    PlayerCameraPOV view;
    auto* player = world_.local_player();
    if (hidden && player && player->camera_pov(&view)) {
        float forward[3];
        rot_to_vector(view.rotation.pitch, view.rotation.yaw, forward);
        const float cosine = world_.get_float(op, "HalfCameraFOVCosine");
        for (int i = 0; i < points->num; ++i) {
            if (!world_.is_live(locs[i])) continue;
            const auto loc = world_.get_vec(locs[i], "Location");
            const float x = loc.x - view.location.x, y = loc.y - view.location.y, z = loc.z - view.location.z;
            const float dot = x * forward[0] + y * forward[1] + z * forward[2];
            hidden[i] = dot > cosine * detmath::sqrt(x*x + y*y + z*z) ? 0.f : hidden[i] + dt;
            available |= hidden[i] >= threshold;
        }
    }
    float remaining = kfloat(op, KRemainder) + dt * kfloat(op, KSpawnRate);
    for (int attempts = 0; remaining > 1.f && list->num < limit && attempts < limit; ++attempts) {
        auto* choices = available ? points : reinterpret_cast<ScriptArray*>(kaddr(op, KSafeSpawnLocs));
        if (!choices || !choices->num) {
            remaining = .99f;
            break;
        }
        int index = core_natives_crt_rand() % choices->num;
        if (available && !initial && hidden) {
            for (int i = 0; i < choices->num && hidden[index] < threshold; ++i)
                index = (index + 1) % choices->num;
        }
        auto* point = static_cast<Object**>(choices->data)[index];
        remaining -= 1.f;
        if (!world_.is_live(point)) continue;
        Object* agent = nullptr;
        // The cooked SpawnAgent selects the mesh, material, animation tree,
        // light environment and attachments and records the owning Spawner.
        Vm::LeavingSpawn scope(vm_);
        if (!world_.event_parms(op, "SpawnAgent", [&](Function* fn, uint8_t* p) {
                if (auto* arg = fn->find_prop(names().make("SpawnLoc")))
                    std::memcpy(p + arg->offset, &point, sizeof point);
            }, [&](Function* fn, const uint8_t* p) {
                if (auto* r = fn->return_prop) std::memcpy(&agent, p + r->offset, sizeof agent);
            }) || !world_.is_live(agent)) continue;
        own_streamed_actor(op, agent);
        const int at = list->num;
        array_resize(*list, at + 1, sizeof(Object*));
        if (list->num <= at) {
            world_.destroy(agent);
            break;
        }
        static_cast<Object**>(list->data)[at] = agent;
        note_reference(op, agent);
        set_int_field(world_, op, "TotalSpawnNum", std::min(kint(op, KTotalSpawnNum), INT32_MAX - 1) + 1);
        for (auto* var : named_variables(op, "Crowd")) kset_object(var, KObjValue, agent);
    }
    float_put(kprop(op, KRemainder), op->props, remaining);
    return false;
}

void Kismet::ai_move_to_actor_activated(Object* op, int input_index) {
    if (input_index == 1) {
        // Input 1 ("Abort"): cancel every active controller move on this action.
        world_.set_bool(op, "bAborted", true);
        for (Object* controller : object_array_values(op, "LatentActors")) {
            object_array_remove(controller, "LatentActions", op);
            if (controller) vm_.state_of(controller).clear_latent();
        }
        int32_t es = 0;
        if (ScriptArray* arr = object_array_field(op, "LatentActors", nullptr, &es))
            array_resize(*arr, 0, es);
        return;
    }
    if (input_index != 0) return;
    world_.set_bool(op, "bAborted", false);
    if (ScriptArray* arr = object_array_field(op, "LatentActors")) {
        Property* p = nullptr;
        int32_t es = 0;
        arr = object_array_field(op, "LatentActors", &p, &es);
        array_resize(*arr, 0, es);
    }
    activate_named_output_link(op, "Out");
    int started = 0;
    for (Object* target : target_objs(op)) {
        Object* controller = ai_controller_for(target);
        if (!controller) {
            stop(op, "AIMoveToActor target has no controller");
            continue;
        }
        object_array_add_unique(controller, "LatentActions", op);
        object_array_add_unique(op, "LatentActors", controller);
        ++started;
        if (trace_on_) trace("f" + std::to_string(frame_) + " ai move " + op_label(op) + " controller " +
              controller->path());
        if (!world_.event_parms(controller, "OnAIMoveToActor", [&](Function* fn, uint8_t* parms) {
                for (Property* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm) ||
                        p->pk != PropKind::Object) continue;
                    std::memcpy(parms + p->offset, &op, sizeof op);
                    break;
                }
            }))
            stop(op, "AIController.OnAIMoveToActor failed");
    }
    if (!started) stop(op, "AIMoveToActor has no controllable target");
}

bool Kismet::ai_move_to_actor_update(Object* op, float dt, bool* produced_output) {
    (void)dt;
    bool keep = false;
    const std::vector<Object*> actors = object_array_values(op, "LatentActors");
    for (Object* controller : actors) {
        bool active = controller && world_.is_live(controller);
        if (active) {
            int32_t es = 0;
            ScriptArray* actions = object_array_field(controller, "LatentActions", nullptr, &es);
            active = actions && object_array_contains(actions, es, op);
        }
        if (active) keep = true;
        else object_array_remove(op, "LatentActors", controller);
    }
    if (keep) return false;
    const bool aborted = world_.get_bool(op, "bAborted");
    if (activate_named_output_link(op, aborted ? "Aborted" : "Finished") && produced_output)
        *produced_output = true;
    return true;
}

std::vector<std::string> Kismet::spawned_report(int frame) {
    std::vector<std::string> out;
    auto state_name = [&](Object* o) -> std::string {
        if (!o || !world_.is_live(o)) return "-";
        const StateFrame* sf = world_.script_state(o);
        if (!sf || !sf->state) return "None";
        std::string s = names().str(sf->state->name);
        if (sf->latent) s += " (latent)";
        return s;
    };
    for (const Spawned& sp : spawned_) {
        Object* p = sp.pawn;
        if (!p || !world_.is_live(p)) {
            out.push_back(format_string("f%d spawned %s is gone", frame,
                                        p ? p->path().c_str() : "None"));
            continue;
        }
        const Vec3 loc = world_.get_vec(p, "Location");
        int32_t health = 0;
        if (Property* hp = world_.prop_of(p, "Health"))
            if (hp->pk == PropKind::Int) std::memcpy(&health, p->props + hp->offset, 4);
        Object* pawn_ctrl = world_.get_object(p, "Controller");
        Object* ctrl_pawn = sp.controller ? world_.get_object(sp.controller, "Pawn") : nullptr;
        out.push_back(format_string(
            "f%d spawned %s class %s loc (%.2f, %.2f, %.2f) physics %d Health %d bHidden %d "
            "state %s | Controller %s | controller %s class %s Pawn %s state %s",
            frame, p->path().c_str(), p->cls->path().c_str(), double(loc.x), double(loc.y),
            double(loc.z), int(world_.get_byte(p, "Physics")), int(health),
            world_.get_bool(p, "bHidden") ? 1 : 0, state_name(p).c_str(),
            pawn_ctrl ? pawn_ctrl->path().c_str() : "None",
            sp.controller ? sp.controller->path().c_str() : "None",
            sp.controller ? sp.controller->cls->path().c_str() : "-",
            ctrl_pawn ? ctrl_pawn->path().c_str() : "None", state_name(sp.controller).c_str()));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
bool Kismet::send_remote(Name tag, Object* instigator, Object* originator) {
    if (tag.none()) return false;
    const auto name = names().str(tag);
    const auto receivers = remote_events_.find(name);
    if (receivers == remote_events_.end() || receivers->second.empty()) {
        log_once("remote-event:" + name, "Kismet remote event \"" + name +
                 "\" has no SeqEvent_RemoteEvent in the loaded levels");
        return false;
    }
    for (Object* receiver : receivers->second)
        activate_event(receiver, originator ? originator : instigator, instigator);
    return true;
}

bool Kismet::ui_command(Object* movie, const std::string& command, const std::string& argument) {
    auto entry = ui_events_.find(movie);
    if (entry == ui_events_.end()) return false;
    bool matched = false;
    for (Object* event : entry->second) {
        if (world_.get_object(event, "Movie") != movie ||
            str_at(world_.prop_of(event, "FSCommand"), event->props) != command) continue;
        matched = true;
        Object* originator = world_.local_player() ? world_.local_player()->controller() : nullptr;
        Object* instigator = world_.get_object(originator, "Pawn");
        if (!activate_event(event, originator, instigator, nullptr, true)) continue;
        for (Object* var : variables_matching(event, nullptr, "Argument")) {
            Property* p = kprop(var, KStrValue);
            if (p && p->pk == PropKind::Str && var->props)
                str_set(*reinterpret_cast<ScriptArray*>(var->props + p->offset), argument);
        }
        activate_event(event, originator, instigator);
    }
    return matched;
}

bool Kismet::activate_event(Object* ev, Object* originator, Object* instigator,
                            const std::vector<int>* output_indices, bool test) {
    if (!ev || !ev->props) return false;
    if (!ev->is_a(seq_event_class_)) return false;
    const bool registered = kbool(ev, KbRegistered);
    if (!registered) return false;
    if (ev->cls && (ev->cls == td_used_class_ || ev->cls->path() == "Engine.SeqEvent_Used") &&
        !used_check(ev, originator, instigator, true))
        return false;
    if (Property* bEnable = kprop(ev, KbEnabled))
        if (bEnable->pk == PropKind::Bool && !bool_get(bEnable, ev->props + bEnable->offset)) return false;
    const int max_trigger = kint(ev, KMaxTriggerCount);
    const int triggers = kint(ev, KTriggerCount);
    // 0x00e06849: only 0 has no limit. A count of -1 never runs.
    if ((lk_.profile() == GameProfile::MirrorsEdge ? max_trigger != 0 : max_trigger > 0) && triggers >= max_trigger) return false;
    const float delay = kfloat(ev, KReTriggerDelay);
    if (delay > 0.f && triggers > 0) {
        const float last = kfloat(ev, KActivationTime);
        if (float(world_.time()) - last < delay) return false;
    }
    return test || deliver_event(ev, originator, instigator, output_indices);
}

bool Kismet::check_activate(Object* ev, Object* originator, Object* instigator,
                           const std::vector<int>* output_indices, bool test) {
    if (!ev || !ev->props || !ev->is_a(seq_event_class_) || !originator ||
        !world_.begun_play() || (ev->flags & RF_PendingKill)) return false;

    if (td_used_class_ && ev->cls == td_used_class_ && !used_check(ev, originator, instigator, true))
        return false;
    const uint8_t net_mode = world_.get_byte(world_.world_info(), "NetMode");
    if (world_.get_bool(ev, "bClientSideOnly") ? net_mode == 1 : net_mode == 3)
        return false;  // NM_DedicatedServer, NM_Client

    Object* root = nullptr;
    for (Object* seq = sequence_of(ev); seq; seq = kobject(seq, KParentSequence)) {
        if (kprop(seq, KbEnabled) && !kbool(seq, KbEnabled)) return false;
        root = seq;
    }
    // Streamed sequence roots are associated with the persistent game
    // sequence in find_seq_objects_by_class without rewriting their outers.
    Object* persistent = game_sequence(world_.world_info());
    if (root && persistent && root != persistent &&
        kprop(persistent, KbEnabled) && !kbool(persistent, KbEnabled)) return false;

    if (kbool(ev, KbPlayerOnly) && !actor_is_player_owned(world_, instigator)) return false;
    const int triggers = kint(ev, KTriggerCount);
    const int max_triggers = kint(ev, KMaxTriggerCount);
    if (max_triggers != 0 && triggers >= max_triggers) return false;
    const float delay = kfloat(ev, KReTriggerDelay);
    if (triggers > 0 && delay != 0.f &&
        float(world_.time()) - kfloat(ev, KActivationTime) <= delay) return false;
    return test || (kprop(ev, KbEnabled) && !kbool(ev, KbEnabled)) ||
           deliver_event(ev, originator, instigator, output_indices);
}

bool Kismet::deliver_event(Object* ev, Object* originator, Object* instigator,
                           const std::vector<int>* output_indices, bool again) {
    kset_object(ev, KOriginator, originator);
    kset_object(ev, KInstigator, instigator);
    if (!again) {
        const float t = float(world_.time());
        if (uint8_t* a = kaddr(ev, KActivationTime)) std::memcpy(a, &t, 4);
        const int32_t triggers = kint(ev, KTriggerCount) + 1;
        if (uint8_t* a = kaddr(ev, KTriggerCount)) std::memcpy(a, &triggers, 4);
    }
    if (chained() && !(td_used_class_ && ev->cls == td_used_class_)) {
        // 0x00e123d0: an event that still waits keeps a second activation for
        // later, with the actors of that one.
        const auto it = chains_.find(sequence_of(ev));
        if (it != chains_.end() && std::any_of(it->second.begin(), it->second.end(),
                                               [&](const Queued& q) { return q.op == ev; })) {
            queued_events_.push_back({ev, originator, instigator, {}});
            if (output_indices) queued_events_.back().outputs = *output_indices;
            else queued_events_.back().outputs = {-1};
            return true;
        }
    }
    ++event_activations_;
    ++event_class_counts_[ev->cls ? ev->cls->path() : "?"];
    // An event fired on a nested sequence must make that sequence (and its
    // parents) active or the next update would not move its output impulses.
    for (Object* seq = sequence_of(ev); seq; seq = kobject(seq, KParentSequence))
        if (!kbool(seq, KbActive)) kset_bool(seq, KbActive, true);

    if (td_used_class_ && ev->cls == td_used_class_) {
        // 01258f60. NotifyActivateUsed clears the initial impulses and claims
        // the event only if TdMove_Interact can start. Do not emit Finished.
        publish_variables(ev);
        return_variables(ev);
        if (!world_.event_parms(instigator, "NotifyActivateUsed", [&](Function* fn, uint8_t* p) {
            if (auto* arg = prop_of(fn, "InOriginator")) put_object(p + arg->offset, originator);
            if (auto* arg = prop_of(fn, "UsedEvent")) put_object(p + arg->offset, ev);
        })) return false;
        if (world_.get_bool(ev, "bInteract")) {
            kset_bool(ev, KbActive, true);
            ActiveOp action;
            action.op = ev;
            action.activated_frame = frame_;
            active_list(sequence_of(ev)).push_back(action);
        }
        return true;
    }

    Property* op = kprop(ev, KOutputLinks);
    int count = 0;
    if (op && op->pk == PropKind::Array)
        count = reinterpret_cast<ScriptArray*>(ev->props + op->offset)->num;
    std::vector<int> all;
    const std::vector<int>* indices = output_indices;
    if (!indices) {
        for (int i = 0; i < count; ++i) all.push_back(i);
        indices = &all;
    }
    for (int idx : *indices) {
        if (idx < 0 || idx >= count) continue;
        std::string desc;
        if (op) {
            auto* arr = reinterpret_cast<ScriptArray*>(ev->props + op->offset);
            const int32_t es = stride_of(op);
            if (arr->data && es > 0)
                desc = str_at(n_.ol_desc, static_cast<uint8_t*>(arr->data) + size_t(idx) * size_t(es));
        }
        if (trace_on_) trace("f" + std::to_string(frame_) + " event " + op_label(ev) + " [" + std::to_string(idx) +
              "] \"" + desc + "\"");
        if (trace_on_ && ev->cls && ev->cls->path() == "AliceGame.SeqEvent_AliceContext" &&
            world_.get_byte(ev, "ContextItem") == 20) {
            Object* pawn = instigator && instigator->is_a(controller_class_)
                ? kobject(instigator, KPawn) : instigator;
            trace(std::string("EC_Hysteria.") + (idx == 0 ? "Started" : "Finished") +
                  " active=" + std::to_string(world_.get_bool(pawn, "bInHysteriaMode")) +
                  " playing=" + std::to_string(world_.get_bool(pawn, "bHysteriaPlaying")));
        }
        fire_output(ev, idx);
    }
    // 00e123d0: an event waits in the queue even if each of its outputs is switched off.
    if (chained() && ev != executing_) queue_op(sequence_of(ev), ev, -1, false);
    publish_variables(ev);
    return_variables(ev);  // 0x00e1251f
    return true;
}

static Object* touch_instigator(World& w, Object* ev, Object* actor) {
    // Cast at 00e09a60 resolves Engine.Projectile (literal 01c23a72).
    if (w.get_bool(ev, "bUseInstigator") && has_class(actor, w.linker().find_class("Engine.Projectile"))) {
        if (auto* owner = w.get_object(actor, "Instigator")) return owner;
    }
    return actor;
}

bool Kismet::touch_check(Object* ev, Object* originator, Object* instigator, bool begin,
                         bool test) {
    if (!ev || !ev->props || !touch_class_ || !ev->is_a(touch_class_)) return false;
    const bool me = lk_.profile() == GameProfile::MirrorsEdge;
    if (me) {
        // 00e082b5 gates both directions, including test-only queries.
        if (!kbool(ev, KbEnabled)) return false;
        instigator = touch_instigator(world_, ev, instigator);
        int32_t stride = 0;
        auto* list = object_array_field(ev, "TouchedList", nullptr, &stride);
        const bool inside = object_array_contains(list, stride, instigator);
        if (!instigator || inside == begin) return false;
        if (begin && !kbool(ev, KbAllowDeadPawns) && instigator->is_a(world_.pawn_class()) &&
            kint(instigator, KHealth) <= 0) return false;
    }
    if (!me && kbool(ev, KbPlayerOnly) && !actor_is_player_owned(world_, instigator)) {
        if (trace_on_) trace("f" + std::to_string(frame_) + " touch " + op_label(ev) +
              " rejected: instigator is not player-owned");
        return false;
    }
    if (!me && !kbool(ev, KbAllowDeadPawns) && instigator) {
        Property* hp = kprop(instigator, KHealth);
        if (hp && hp->pk == PropKind::Float) {
            float health = 0.f;
            std::memcpy(&health, instigator->props + hp->offset, 4);
            if (health <= 0.f) {
                if (trace_on_) trace("f" + std::to_string(frame_) + " touch " + op_label(ev) +
                      " rejected: dead pawn");
                return false;
            }
        }
    }
    auto class_list = [&](KFieldId prop_name, std::vector<Object*>* out) {
        Property* p = kprop(ev, prop_name);
        if (!p || p->pk != PropKind::Array) return;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(ev->props + p->offset);
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* cls = nullptr;
            std::memcpy(&cls, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                        sizeof cls);
            if (cls) out->push_back(cls);
        }
    };
    std::vector<Object*> proximity;
    class_list(KClassProximityTypes, &proximity);
    if (!proximity.empty()) {
        bool match = false;
        for (Object* cls : proximity)
            if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
                match = true;
        if (!match) {
            if (trace_on_) trace("f" + std::to_string(frame_) + " touch " + op_label(ev) +
                  " rejected: class proximity");
            return false;
        }
    }
    std::vector<Object*> ignored;
    class_list(KIgnoredClassProximityTypes, &ignored);
    for (Object* cls : ignored)
        if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
            return false;
    if (me) {
        // 00e0aae0 temporarily clears player-only and ActivationTime for the
        // exit gate. Restore both before dispatch, including on a test query.
        const bool player_only = kbool(ev, KbPlayerOnly);
        const float last = kfloat(ev, KActivationTime);
        if (!begin) {
            kset_bool(ev, KbPlayerOnly, false);
            float_put(kprop(ev, KActivationTime), ev->props, 0.f);
        }
        const bool accepted = check_activate(ev, originator, instigator, nullptr, true);
        if (!begin) {
            kset_bool(ev, KbPlayerOnly, player_only);
            float_put(kprop(ev, KActivationTime), ev->props, last);
        }
        if (!accepted || test) return accepted;
        // Both PC touch classes dispatch the five-argument ActivateEvent
        // (+18c). The separate TdTouch +198 slot calling ShouldActivate
        // is not on this path, even for an initial stationary overlap.
        const std::vector<int> links{begin ? 0 : 1};
        if (!deliver_event(ev, originator, instigator, &links)) return false;
        if (begin) object_array_add_unique(ev, "TouchedList", instigator);
        else object_array_remove(ev, "TouchedList", instigator);
        ++touch_activations_;
        return true;
    }
    Object* activator = kbool(ev, KbUseInstigator) ? instigator : originator;
    const std::vector<int> indices = {begin ? 0 : 1};
    const bool fired = activate_event(ev, activator, instigator, &indices, test);
    if (fired && !test) ++touch_activations_;
    return fired;
}

// USeqEvent_Used::CheckActivate: the player-only flag and class arrays are the
// touch ones; InteractDistance comes from the originator (or the pawn) and
// bAimToInteract requires the originator to be in front of the instigator.
bool Kismet::used_check(Object* ev, Object* originator, Object* instigator, bool test) {
    if (!ev || !ev->props || !ev->cls) return false;
    if (ev->cls == td_used_class_) {
        // Moves[39] is shared by all buttons. Another NotifyActivateUsed would
        // overwrite the active move's trigger even when CanDoMove rejects it.
        if (!kbool(ev, KbEnabled) || !originator || !has_class(instigator, lk_.find_class("TdGame.TdPawn")) ||
            world_.get_bool(ev, "bInteract") || kbool(ev, KbActive) ||
            world_.get_byte(instigator, "MovementState") == 39) return false;
    } else if (ev->cls->path() != "Engine.SeqEvent_Used") return false;
    auto class_list = [&](KFieldId prop_name, std::vector<Object*>* out) {
        Property* p = kprop(ev, prop_name);
        if (!p || p->pk != PropKind::Array) return;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(ev->props + p->offset);
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* cls = nullptr;
            std::memcpy(&cls, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof cls);
            if (cls) out->push_back(cls);
        }
    };
    if (kbool(ev, KbPlayerOnly) && !actor_is_player_owned(world_, instigator)) {
        if (trace_on_) trace("f" + std::to_string(frame_) + " used " + op_label(ev) +
              " rejected: instigator is not player-owned");
        return false;
    }
    std::vector<Object*> proximity;
    class_list(KClassProximityTypes, &proximity);
    if (!proximity.empty()) {
        bool match = false;
        for (Object* cls : proximity)
            if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
                match = true;
        if (!match) return false;
    }
    std::vector<Object*> ignored;
    class_list(KIgnoredClassProximityTypes, &ignored);
    for (Object* cls : ignored)
        if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
            return false;
    if (originator && instigator) {
        const Vec3 o = world_.get_vec(originator, "Location");
        const Vec3 i = world_.get_vec(instigator, "Location");
        const float dx = o.x - i.x, dy = o.y - i.y, dz = o.z - i.z;
        const float distance = detmath::sqrt(dx * dx + dy * dy + dz * dz);
        const float interact = kfloat(ev, KInteractDistance);
        if (interact > 0.f && distance > interact) {
            if (trace_on_) trace("f" + std::to_string(frame_) + " used " + op_label(ev) + " rejected: distance " +
                  format_string("%.1f > %.1f", double(distance), double(interact)));
            return false;
        }
        if (kbool(ev, KbAimToInteract)) {
            const Rot3 r = world_.get_rot(instigator, "Rotation");
            const double yaw = double(r.yaw) * (6.28318530718 / 65536.0);
            const float fx = detmath::cos(float(yaw)), fy = detmath::sin(float(yaw));
            if (dx * fx + dy * fy < 0.f) {
                if (trace_on_) trace("f" + std::to_string(frame_) + " used " + op_label(ev) +
                      " rejected: originator is behind the instigator");
                return false;
            }
        }
    }
    if (test) return true;
    const std::vector<int> indices = {0};
    const bool fired = activate_event(ev, originator, instigator, &indices, false);
    if (fired) ++touch_activations_;
    return fired;
}

void Kismet::notify_touch(Object* originator, Object* instigator, bool begin) {
    if (checkpoint_boot_) return;
    if (!originator) return;
    auto it = touch_events_.find(originator);
    if (it == touch_events_.end()) return;
    // Copy: an activation can add events to a streamed level.
    const std::vector<Object*> events = it->second;
    for (Object* ev : events) touch_check(ev, originator, instigator, begin, false);
}

void Kismet::check_ending_events() const {
    std::vector<Object*> all;
    for (Object* ev : events_)
        if (ev && (is_a(ev, death_event_class_) || is_a(ev, destroyed_event_class_))) all.push_back(ev);
    if (all != ending_events_) throw std::logic_error("ME_CHECK_DESTROY: the list of the ending events is not complete");
}

// APawn::Died / AController death notification: TriggerEventClass fires the
// registered SeqEvent_Death events of the pawn and of its controller.
int Kismet::notify_death(Object* pawn, Object* instigator) {
    if (checkpoint_boot_) return 0;
    if (!pawn || !death_event_class_) return 0;
    Object* controller = kobject(pawn, KController);
    // Copy: firing an event can attach new ones (SeqAct_AttachToEvent).
    if (destroy_check) check_ending_events();
    const std::vector<Object*> events = events_slow ? events_ : ending_events_;
    destroy_reads.events += events.size();
    int fired = 0;
    for (Object* ev : events) {
        if (!ev || !ev->props || !ev->is_a(death_event_class_)) continue;
        Object* originator = kobject(ev, KOriginator);
        if (!originator || (originator != pawn && originator != controller)) continue;
        // A controller-originator death event takes the controller as its
        // instigator (the originator itself); a pawn-originator one takes
        // the killer.
        Object* evt_instigator = originator == controller ? controller
                                                          : (instigator ? instigator : pawn);
        if (activate_event(ev, originator, evt_instigator, nullptr, false)) ++fired;
    }
    return fired;
}

void Kismet::notify_rigid_collision(Object* actor, Object* other, float speed, Vec3 at) {
    const auto* kind = lk_.find_class("Engine.SeqEvent_RigidBodyCollision");
    if (checkpoint_boot_ || !actor || !kind) return;
    for (Object* ev : object_array(world_, actor, "GeneratedEvents")) {
        if (!ev || !ev->is_a(kind) || !(speed > world_.get_float(ev, "MinCollisionVelocity"))) continue;
        if (!check_activate(ev, actor, other, nullptr, false)) continue;
        for (Object* var : variables_matching(ev, nullptr, "ImpactVelocity"))
            if (world_.prop_of(var, "FloatValue")) world_.set_float(var, "FloatValue", speed);
        for (Object* var : variables_matching(ev, nullptr, "ImpactLocation"))
            if (world_.prop_of(var, "VectValue")) world_.set_vec(var, "VectValue", at);
    }
}

// AActor::Destroyed: the engine fires the actor's SeqEvent_Destroyed events.
int Kismet::notify_destroyed(Object* actor) {
    if (checkpoint_boot_) return 0;
    if (!actor || !destroyed_event_class_) return 0;
    if (destroy_check) check_ending_events();
    const std::vector<Object*> events = events_slow ? events_ : ending_events_;
    destroy_reads.events += events.size();
    int fired = 0;
    for (Object* ev : events) {
        if (!ev || !ev->props || !ev->is_a(destroyed_event_class_)) continue;
        if (kobject(ev, KOriginator) != actor) continue;
        if (activate_event(ev, actor, actor, nullptr, false)) ++fired;
    }
    return fired;
}

// ---------------------------------------------------------------------------
// Variables
// ---------------------------------------------------------------------------
Object* Kismet::resolve_named(Object* var) {
    if (!var) return nullptr;
    Name find = kname(var, KFindVarName);
    if (find.none()) find = kname(var, KVarName);
    if (find.none()) return nullptr;
    const auto* streaming = streaming_instance();
    Object* game = streaming && streaming->stock_kismet_actions() ? game_sequence(world_.world_info()) : nullptr;
    for (Object* seq = sequence_of(var); seq;) {
        if (const auto* entries = sequence_entries(seq))
            for (Object* o : entries->variables)
                if (kname(o, KVarName) == find) return o;
        Object* parent = kobject(seq, KParentSequence);
        if (!parent && game != seq) parent = game; // UE3 attaches streamed roots to the game sequence
        seq = parent;
    }
    return nullptr;
}

Object* Kismet::var_object(Object* var) {
    if (!var || !var->props || !var->cls) return nullptr;
    if (Object* named = resolve_named(var)) {
        if (named != var) return var_object(named);
    }
    for (Object* ext : resolve_external(var)) {
        if (Object* o = var_object(ext)) return o;
    }
    Function* fn = vm_.find_function(var, names().make("GetObjectValue"));
    const bool own_getter = fn && fn->outer && fn->outer != seq_var_object_class_;
    if (!own_getter) {
        if (kprop(var, KObjValue))
            if (Object* v = kobject(var, KObjValue)) return v;
        const Class* teams = lk_.find_class("TdGame.SeqVar_AITeam");
        return teams && var->is_a(teams) && !level_left(var) ? ai_team_of(lk_, world_, var) : nullptr;
    }
    Object* out = nullptr;
    world_.event_parms(
        var, "GetObjectValue", {},
        [&](Function* f, const uint8_t* p) {
            Property* rp = f->return_prop;
            if (!rp) {
                for (Property* pr : f->own_props)
                    if ((pr->prop_flags & (CPF_OutParm | CPF_ReturnParm)) && pr->pk == PropKind::Object) rp = pr;
            }
            if (rp && rp->pk == PropKind::Object) std::memcpy(&out, p + rp->offset, sizeof out);
        });
    return out;
}

bool Kismet::var_bool(Object* var, bool* ok) {
    *ok = false;
    if (!var) return false;
    if (Object* named = resolve_named(var)) {
        if (named != var) return var_bool(named, ok);
    }
    for (Object* ext : resolve_external(var)) {
        bool eok = false;
        bool v = var_bool(ext, &eok);
        if (eok) {
            *ok = true;
            return v;
        }
    }
    if (Property* p = kprop(var, KbValue)) {
        int32_t v = 0;
        std::memcpy(&v, var->props + p->offset, 4);
        *ok = true;
        return v != 0;
    }
    return false;
}

bool Kismet::set_var_bool(Object* var, bool value) {
    if (!var) return false;
    if (Object* named = resolve_named(var)) {
        if (named != var) return set_var_bool(named, value);
    }
    if (Property* p = kprop(var, KbValue)) {
        int32_t v = value ? 1 : 0;
        std::memcpy(var->props + p->offset, &v, 4);
        return true;
    }
    return false;
}

// USeqVar_External: a link to an external variable redirects through the
// parent sequence's VariableLinks (the entry whose LinkVar is the external's
// name), recursing through nested externals (AddExternalVariablesToLink).
std::vector<Object*> Kismet::resolve_external(Object* var) {
    std::vector<Object*> out;
    if (!var || !var->cls || !seq_var_external_class_ || !var->is_a(seq_var_external_class_))
        return out;
    std::vector<Object*> seen{var};
    std::vector<Object*> work{var};
    while (!work.empty()) {
        Object* ext = work.back();
        work.pop_back();
        const std::string want = ext->name.none() ? std::string() : names().str(ext->name);
        // UE3 AddExternalVariablesToLink looks only at extVar->ParentSequence
        // (no ancestor walk), matched by LinkVar == extVar name; chained
        // external vars recurse (handled by the work list below).
        for (Object* seq = kobject(ext, KParentSequence); seq; seq = nullptr) {
            if (!seq->props) continue;
            Property* p = kprop(seq, KVariableLinks);
            if (!p || p->pk != PropKind::Array) continue;
            auto* arr = reinterpret_cast<ScriptArray*>(seq->props + p->offset);
            const int32_t es = stride_of(p);
            for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
                uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
                Name lv = name_at(n_.vl_var, e);
                if (lv.none() || names().str(lv) != want) continue;
                if (!n_.vl_vars) continue;
                auto* vars = reinterpret_cast<ScriptArray*>(e + n_.vl_vars->offset);
                const int32_t ves = stride_of(n_.vl_vars);
                for (int32_t k = 0; vars->data && ves > 0 && k < vars->num; ++k) {
                    Object* v = nullptr;
                    std::memcpy(&v, static_cast<uint8_t*>(vars->data) + size_t(k) * size_t(ves),
                                sizeof v);
                    if (!v) continue;
                    if (v->is_a(seq_var_external_class_)) {
                        if (std::find(seen.begin(), seen.end(), v) == seen.end()) {
                            seen.push_back(v);
                            work.push_back(v);
                        }
                    } else if (std::find(out.begin(), out.end(), v) == out.end()) {
                        out.push_back(v);
                    }
                }
            }
        }
    }
    return out;
}

int32_t Kismet::var_int(Object* var, bool* ok) {
    *ok = false;
    if (!var || !var->props) return 0;
    if (Object* named = resolve_named(var)) {
        if (named != var) return var_int(named, ok);
    }
    for (Object* ext : resolve_external(var)) {
        int32_t v = var_int(ext, ok);
        if (*ok) return v;
    }
    if (Property* p = kprop(var, KIntValue)) {
        int32_t v = 0;
        std::memcpy(&v, var->props + p->offset, 4);
        *ok = true;
        return v;
    }
    if (Property* p = kprop(var, KbValue)) {
        int32_t v = 0;
        std::memcpy(&v, var->props + p->offset, 4);
        *ok = true;
        return v != 0 ? 1 : 0;
    }
    return 0;
}

bool Kismet::set_var_int(Object* var, int32_t value) {
    if (!var || !var->props) return false;
    if (Object* named = resolve_named(var)) {
        if (named != var) return set_var_int(named, value);
    }
    for (Object* ext : resolve_external(var))
        if (set_var_int(ext, value)) return true;
    if (Property* p = kprop(var, KIntValue)) {
        std::memcpy(var->props + p->offset, &value, 4);
        return true;
    }
    if (Property* p = kprop(var, KbValue)) {
        int32_t v = value != 0 ? 1 : 0;
        std::memcpy(var->props + p->offset, &v, 4);
        return true;
    }
    return false;
}

// The events linked to an op's EventLinks(0) (SeqAct_AttachToEvent's "Event";
// UE3 reads only EventLinks(0).LinkedEvents).
std::vector<Object*> Kismet::event_link_events(Object* op) {
    std::vector<Object*> out;
    if (!op || !op->props || !n_.el_events) return out;
    Property* p = kprop(op, KEventLinks);
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num && i == 0; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        auto* events = reinterpret_cast<ScriptArray*>(e + n_.el_events->offset);
        const int32_t ves = stride_of(n_.el_events);
        for (int32_t k = 0; events->data && ves > 0 && k < events->num; ++k) {
            Object* ev = nullptr;
            std::memcpy(&ev, static_cast<uint8_t*>(events->data) + size_t(k) * size_t(ves), sizeof ev);
            if (ev) out.push_back(ev);
        }
    }
    return out;
}

std::vector<Object*> Kismet::link_objects(Object* op, int link_index, int* desc_index, bool retain_null) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = kprop(op, KVariableLinks);
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    if (!arr->data || es <= 0 || link_index < 0 || link_index >= arr->num) return out;
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(link_index) * size_t(es);
    if (desc_index) *desc_index = link_index;
    if (!n_.vl_vars) return out;
    auto* vars = reinterpret_cast<ScriptArray*>(e + n_.vl_vars->offset);
    const int32_t ves = stride_of(n_.vl_vars);
    if (vars->num > 0) out.reserve(size_t(vars->num));
    for (int32_t i = 0; vars->data && ves > 0 && i < vars->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(vars->data) + size_t(i) * size_t(ves), sizeof v);
        if (!v) {
            if (retain_null) out.push_back(nullptr);
            continue;
        }
        // A linked SeqVar_External redirects to the variables the parent
        // sequence connects to its LinkVar entry.
        std::vector<Object*> ext = resolve_external(v);
        if (!ext.empty()) {
            for (Object* r : ext)
                if (retain_null || std::find(out.begin(), out.end(), r) == out.end())
                    out.push_back(r);
        } else {
            out.push_back(v);
        }
    }
    return out;
}

// USequenceOp::GetObjectVars, 0x00e25e30: a list gives every object it holds (0x00e08570), any other variable its one object.
void Kismet::append_objects(Object* var, std::vector<Object*>& out, bool retain_null) {
    Object* list = seq_var_list_class_ && var && var->cls != seq_var_object_class_ ? resolve_named(var) : nullptr;
    if (!list) list = var;
    if (list && list->props && list->cls && seq_var_list_class_ && list->is_a(seq_var_list_class_)) {
        for (Object* object : object_array(world_, list, "ObjList"))
            if (object || retain_null) out.push_back(object);
        return;
    }
    Object* object = var_object(var);
    if (object || retain_null) out.push_back(object);
}

std::vector<Object*> Kismet::var_objects(Object* op, const char* desc, bool retain_null) {
    std::vector<Object*> out;
    auto collect = [&](auto&& recurse, Object* source, const char* label, unsigned depth) -> void {
        if (!source || !source->props || depth == 32) return;
        Property* p = kprop(source, KVariableLinks);
        if (!p || p->pk != PropKind::Array) return;
        auto* arr = reinterpret_cast<ScriptArray*>(source->props + p->offset);
        const int32_t es = stride_of(p);
        for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
            uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
            if (label && str_at(n_.vl_desc, e) != label) continue;
            for (Object* v : link_objects(source, i, nullptr, retain_null)) {
                if (v && v->cls && v->cls->path() == "Engine.SeqVar_External") {
                    const auto external = str_at(world_.prop_of(v, "VariableLabel"), v->props);
                    const size_t before = out.size();
                    recurse(recurse, sequence_of(v), external.c_str(), depth + 1);
                    if (retain_null && before == out.size()) out.push_back(nullptr);
                } else {
                    append_objects(v, out, retain_null);
                }
            }
        }
    };
    collect(collect, op, desc, 0);
    return out;
}

std::vector<int> Kismet::var_ints(Object* op, const char* desc) {
    std::vector<int> out;
    if (!op || !op->props) return out;
    Property* p = kprop(op, KVariableLinks);
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (desc && str_at(n_.vl_desc, e) != desc) continue;
        for (Object* v : link_objects(op, i)) {
            bool ok = false;
            bool b = var_bool(v, &ok);
            if (ok) out.push_back(b ? 1 : 0);
        }
    }
    return out;
}

std::vector<Object*> Kismet::named_variables(Object* op, const char* desc) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = kprop(op, KVariableLinks);
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (desc && str_at(n_.vl_desc, e) != desc) continue;
        for (Object* v : link_objects(op, i)) out.push_back(v);
    }
    return out;
}

namespace {

// The value of a link is the sum of its floats (0x00e1d000) or whole numbers (0x00e1d370), and for a flag whether all are set (0x00e1cdc0).
bool joins_variables(const Object* op, GameProfile profile) {
    if (profile == GameProfile::MirrorsEdge) return true;
    const auto path = op->cls->path();
    return path == "Engine.SeqCond_IncrementFloat" || path == "Engine.SeqCond_CompareFloat";
}

bool has_variables(const Property* list, const uint8_t* link) {
    return list && reinterpret_cast<const ScriptArray*>(link + list->offset)->num > 0;
}

// Does the field, an object or a list of them, already hold what these plain variables hold? Nearly always, once the action runs.
bool holds_objects(const Property* field, const uint8_t* at, const ScriptArray& variables, const Class* plain) {
    const Property* inner = field->pk == PropKind::Array ? prop_inner(field) : nullptr;
    if (field->pk != PropKind::Object && (!inner || inner->pk != PropKind::Object)) return false;
    const auto* const list = reinterpret_cast<const ScriptArray*>(at);
    if ((inner ? list->num : 1) != variables.num || !variables.data || (inner && !list->data)) return false;
    auto* const* const held = static_cast<Object* const*>(inner ? list->data : static_cast<const void*>(at));
    auto* const* const from = static_cast<Object* const*>(variables.data);
    for (int32_t i = 0; i < variables.num; ++i)
        if (!held[i] || !from[i] || from[i]->cls != plain || !from[i]->props || kobject(from[i], KObjValue) != held[i]) return false;
    return true;
}

float read_float_variable(Object* v, Property* field, GameProfile profile) {
    float f = 0;
    Property* const least = profile == GameProfile::MirrorsEdge ? kprop(v, KMin) : nullptr;
    if (least && least->pk == PropKind::Float) {  // only SeqVar_RandomFloat has them
        // v536 0xe0cec0 samples and stores FloatValue on each read. Its
        // cooked zero is only the initial value.
        const float low = kfloat(v, KMin);
        const float high = kfloat(v, KMax);
        const float unit = float(core_natives_crt_rand()) * (1.f / 32767.f);
        f = low + (high - low) * unit;
        float_put(field, v->props, f);
    } else {
        std::memcpy(&f, v->props + field->offset, 4);
    }
    return f;
}

}  // namespace

// 0x00e1ebf0. The time between two outputs is the sum of the linked floats; a random one is drawn once here.
void Kismet::delay_switch_activated(Object* op) {
    float delay = 0.f;
    for (Object* v : named_variables(op, "Delay")) {
        if (!kprop(v, KFloatValue))
            if (Object* named = resolve_named(v)) v = named;
        if (Property* field = kprop(v, KFloatValue)) delay += read_float_variable(v, field, lk_.profile());
    }
    int_put(kprop(op, KCurrentIdx), op->props, 0);
    float_put(kprop(op, KSwitchDelay), op->props, delay);
    float_put(kprop(op, KNextLinkTime), op->props, delay);
}

// 0x00e2a7a0. Each linked target is a centre and is not hurt itself. The place of the hit is the centre.
void Kismet::radial_damage(Object* op) {
    Object* instigator = kobject(op, KInstigator);
    if (instigator && !has_class(instigator, controller_class_))
        instigator = instigator->is_a(world_.pawn_class()) ? kobject(instigator, KController) : nullptr;
    Object* const type = world_.get_object(op, "DamageType");
    for (Object* centre : var_objects(op, "Target")) {
        if (!has_class(centre, world_.actor_class()) || !world_.is_live(centre)) continue;
        const Vec3 place = world_.get_vec(centre, "Location");
        for (const RadialHit& hit : radial_hits(world_, centre, world_.get_float(op, "DamageRadius"), world_.get_float(op, "DamageAmount"),
                                                world_.get_float(op, "Momentum"), world_.get_bool(op, "bDamageFalloff"))) {
            if (trace_on_) trace("f" + std::to_string(frame_) + " radial damage " + std::to_string(hit.damage) + " " + hit.actor->path());
            world_.event_parms(hit.actor, "TakeDamage", [&](Function* fn, uint8_t* parms) {
                const auto put = [&](const char* name, const auto& value) {
                    if (Property* p = fn->find_prop(names().make(name))) std::memcpy(parms + p->offset, &value, sizeof value);
                };
                put("DamageAmount", hit.damage);
                put("EventInstigator", instigator);
                put("HitLocation", place);
                put("Momentum", hit.momentum);
                put("DamageType", type);
            });
        }
    }
}

// 0x00e1ecd0. One output each time the clock runs out, the first one too. An output that is switched off keeps its
// turn, so the action stays there.
bool Kismet::delay_switch_update(Object* op, float dt, bool* produced_output) {
    Property* links = kprop(op, KOutputLinks);
    if (!links || !kprop(op, KCurrentIdx) || !kprop(op, KSwitchDelay) || !kprop(op, KNextLinkTime)) return true;
    const int32_t count = reinterpret_cast<const ScriptArray*>(op->props + links->offset)->num;
    int32_t index = kint(op, KCurrentIdx);
    float left = kfloat(op, KNextLinkTime);
    if (left <= 0.f) {
        if (index < count && fire_output(op, index)) {
            *produced_output = true;
            ++index;
            for (Object* v : named_variables(op, "Active Link")) set_var_int(v, index);
            int_put(kprop(op, KCurrentIdx), op->props, index);
        }
        left = kfloat(op, KSwitchDelay);
    } else {
        left -= dt;
    }
    float_put(kprop(op, KNextLinkTime), op->props, left);
    return index >= count;
}

void Kismet::populate_variables(Object* op) {
    if (!op || !op->props) return;
    Property* p = kprop(op, KVariableLinks);
    if (!p || p->pk != PropKind::Array) return;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    const bool joins = joins_variables(op, lk_.profile());
    static const Name kept_name = names().make("Targets");
    const Name targets_name = kismet_queue_slow ? names().make("Targets") : kept_name;
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (bool_at(n_.vl_write, e)) continue;  // output links are published, not read
        Name pn = name_at(n_.vl_prop, e);
        if (pn.none()) continue;
        const bool targets = pn == targets_name;
        if (!targets && !has_variables(n_.vl_vars, e)) continue;
        Property* dst = op->cls->find_prop(pn);
        if (!dst) continue;
        if (joins && holds_objects(dst, op->props + dst->offset, *reinterpret_cast<const ScriptArray*>(e + n_.vl_vars->offset),
                                   seq_var_object_class_)) continue;
        if (joins && dst->pk == PropKind::Float) {
            // Most links of actions that run are these: floats of the sequence itself.
            const auto& list = *reinterpret_cast<const ScriptArray*>(e + n_.vl_vars->offset);
            auto* const* const from = static_cast<Object* const*>(list.data);
            if (std::all_of(from, from + list.num, [](Object* v) { return v && v->props && kprop(v, KFloatValue); })) {
                float sum = 0.f;
                for (int32_t k = 0; k < list.num; ++k) sum += read_float_variable(from[k], kprop(from[k], KFloatValue), lk_.profile());
                float_put(dst, op->props, sum);
                continue;
            }
        }
        std::vector<Object*> objs;
        std::vector<int> ints;
        std::vector<float> floats;
        std::vector<std::string> strings;
        const bool handler_targets =
            targets && uses_stock_action_handler(op, lk_.profile());
        Class* player_variable = handler_targets ? lk_.find_class("Engine.SeqVar_Player") : nullptr;
        const auto variables = link_objects(op, i);
        // An unwired connector may have an explicit Targets array. A wired
        // variable resolving to None, on the other hand, must clear stale targets.
        if (handler_targets && variables.empty() && lk_.profile() == GameProfile::MirrorsEdge &&
            me_receiver(op->cls->path())) continue;
        if (dst->pk == PropKind::Array) objs.reserve(variables.size());
        for (Object* v : variables) {
            if (dst->pk == PropKind::Array) {
                if (v && v->is_a(player_variable)) {
                    // The native variable link enumerates controllers, unlike
                    // the cooked GetObjectValue's single pawn-facing value.
                    update_players_list(v);
                    Property* players = kprop(v, KPlayers);
                    if (!players || stride_of(players) != sizeof(Object*)) continue;
                    const auto& list = *reinterpret_cast<const ScriptArray*>(v->props + players->offset);
                    if (!list.data || list.num <= 0) continue;
                    auto** first = static_cast<Object**>(list.data);
                    if (world_.get_bool(v, "bAllPlayers")) objs.insert(objs.end(), first, first + list.num);
                    else {
                        const int index = int_at(world_.prop_of(v, "PlayerIdx"), v->props);
                        if (index >= 0 && index < list.num) objs.push_back(first[index]);
                    }
                } else append_objects(v, objs);
            } else if (dst->pk == PropKind::Object || dst->pk == PropKind::Class ||
                       dst->pk == PropKind::Component) {
                append_objects(v, objs);
            } else if (dst->pk == PropKind::Bool) {
                bool ok = false;
                bool b = var_bool(v, &ok);
                if (ok) ints.push_back(b ? 1 : 0);
            } else if (dst->pk == PropKind::Int && joins) {
                bool ok = false;
                const int32_t number = var_int(v, &ok);
                if (ok) ints.push_back(number);
            } else if (dst->pk == PropKind::Int || dst->pk == PropKind::Byte) {
                bool ok = false;
                bool b = var_bool(v, &ok);
                if (ok) ints.push_back(b ? 1 : 0);
            } else if (dst->pk == PropKind::Float) {
                if (!kprop(v, KFloatValue) && joins)
                    if (auto* named = resolve_named(v)) v = named;
                if (Property* fv = kprop(v, KFloatValue)) {
                    floats.push_back(read_float_variable(v, fv, lk_.profile()));
                } else {
                    bool ok = false;
                    bool b = var_bool(v, &ok);
                    if (ok) floats.push_back(b ? 1.f : 0.f);
                }
            } else if (dst->pk == PropKind::Name) {
                if (Property* nv = kprop(v, KVarName)) {
                    Name n;
                    std::memcpy(&n, v->props + nv->offset, sizeof n);
                    if (!n.none()) strings.push_back(names().str(n));
                }
            } else if (dst->pk == PropKind::Str) {
                if (Property* sv = kprop(v, KStrValue))
                    strings.push_back(str_get(*reinterpret_cast<ScriptArray*>(v->props + sv->offset)));
            }
        }
        if (handler_targets && objs.empty() && dst->pk == PropKind::Array)
            array_resize(*reinterpret_cast<ScriptArray*>(op->props + dst->offset), 0, stride_of(dst));
        if (joins && !ints.empty()) {
            uint32_t sum = 0;
            for (int n : ints) sum += uint32_t(n);
            ints = {dst->pk == PropKind::Bool ? int(sum == ints.size()) : int(sum)};
        }
        write_link_property(op, dst, objs, ints, floats, strings);
    }
}

void Kismet::write_link_property(Object* op, Property* dst, const std::vector<Object*>& objs,
                                  const std::vector<int>& ints, const std::vector<float>& floats,
                                  const std::vector<std::string>& strings) {
    if (!op || !dst || !op->props) return;
    uint8_t* a = op->props + dst->offset;
    if (dst->pk == PropKind::Array) {
        Property* inner = prop_inner(dst);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        if (!inner || es <= 0) return;
        auto* arr = reinterpret_cast<ScriptArray*>(a);
        if (inner->pk == PropKind::Object) {
            if (objs.empty()) return;
            array_resize(*arr, int32_t(objs.size()), es);
            for (size_t i = 0; i < objs.size(); ++i)
                std::memcpy(static_cast<uint8_t*>(arr->data) + i * size_t(es), &objs[i], sizeof(Object*));
            for (Object* value : objs) note_reference(op, value);
        } else if (inner->pk == PropKind::Bool) {
            if (ints.empty()) return;
            array_resize(*arr, int32_t(ints.size()), es);
            for (size_t i = 0; i < ints.size(); ++i)
                bool_set(inner, static_cast<uint8_t*>(arr->data) + i * size_t(es), ints[i] != 0);
        }
    } else if (dst->pk == PropKind::Object && !objs.empty()) {
        store_reference(op, dst->offset, objs.front());
    } else if (dst->pk == PropKind::Bool && !ints.empty()) {
        bool_set(dst, a, ints.front() != 0);
    } else if ((dst->pk == PropKind::Int || dst->pk == PropKind::Byte) && !ints.empty()) {
        if (dst->pk == PropKind::Byte) *a = uint8_t(ints.front());
        else std::memcpy(a, &ints.front(), 4);
    } else if (dst->pk == PropKind::Float && !floats.empty()) {
        float value = floats.front();
        if (joins_variables(op, lk_.profile()))
            for (size_t i = 1; i < floats.size(); ++i) value += floats[i];
        std::memcpy(a, &value, 4);
    } else if (dst->pk == PropKind::Name && !strings.empty()) {
        Name n = names().make(strings.front());
        std::memcpy(a, &n, sizeof n);
    } else if (dst->pk == PropKind::Str && !strings.empty()) {
        str_set(*reinterpret_cast<ScriptArray*>(a), strings.front());
    }
}

// 0x00e0e300: at the end of an action, and as soon as an event fires, its fields go back into the variables that fill them.
// A random number is drawn once more for that (0x00e1be20 reads each variable), then the field replaces it. Objects and lists
// hold what was read from the same variables in this step, so they are left out.
void Kismet::return_variables(Object* op) {
    if (!op || !op->props || lk_.profile() != GameProfile::MirrorsEdge) return;
    Property* p = kprop(op, KVariableLinks);
    if (!p || p->pk != PropKind::Array) return;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    // The PC writes the links in their order. A sum that goes back into one of its terms stays there: its link comes later.
    const auto filled_later = [&](int32_t i, const Object* v) {
        for (++i; i < arr->num; ++i) {
            const uint8_t* e = static_cast<const uint8_t*>(arr->data) + size_t(i) * size_t(es);
            if (!bool_at(n_.vl_write, e) || !has_variables(n_.vl_vars, e)) continue;
            for (Object* o : link_objects(op, i))
                if (o == v || (o && resolve_named(o) == v)) return true;
        }
        return false;
    };
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        const Name field = name_at(n_.vl_prop, e);
        if (field.none() || !has_variables(n_.vl_vars, e) || bool_at(n_.vl_write, e)) continue;  // the action itself fills an output link
        Property* from = op->cls->find_prop(field);
        if (!from || (from->pk != PropKind::Float && from->pk != PropKind::Int && from->pk != PropKind::Bool)) continue;
        const auto kind = from->pk == PropKind::Float ? KFloatValue : from->pk == PropKind::Int ? KIntValue : KbValue;
        const int32_t number = from->pk == PropKind::Bool ? int32_t(bool_at(from, op->props)) : int_at(from, op->props);
        for (Object* v : link_objects(op, i)) {
            if (v && !kprop(v, kind)) v = resolve_named(v);
            Property* to = v && v->props ? kprop(v, kind) : nullptr;
            if (!to || filled_later(i, v)) continue;
            if (from->pk == PropKind::Float) read_float_variable(v, to, lk_.profile());
            std::memcpy(v->props + to->offset, from->pk == PropKind::Float ? static_cast<const void*>(op->props + from->offset) : &number, 4);
        }
    }
}

void Kismet::publish_variables(Object* op) {
    if (!op || !op->props) return;
    Property* p = kprop(op, KVariableLinks);
    if (!p || p->pk != PropKind::Array) return;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (!bool_at(n_.vl_write, e)) continue;
        const std::string desc = str_at(n_.vl_desc, e);
        Object* src = nullptr;
        if (desc == "Instigator") src = kobject(op, KInstigator);
        else if (desc == "Originator") src = kobject(op, KOriginator);
        else if (Name pn = name_at(n_.vl_prop, e); !pn.none())
            if (Property* dp = op->cls->find_prop(pn))
                if (dp->pk == PropKind::Object) src = object_at(dp, op->props);
        for (Object* v : link_objects(op, i)) {
            if (src) kset_object(v, KObjValue, src);
        }
    }
}

// ---------------------------------------------------------------------------
// Activation helpers used by the natives and the tests
// ---------------------------------------------------------------------------
bool Kismet::activate_output_link(Object* op, int index) { return fire_output(op, index); }

bool Kismet::activate_named_output_link(Object* op, const std::string& desc) {
    if (!op || !op->props) return false;
    Property* p = kprop(op, KOutputLinks);
    if (!p || p->pk != PropKind::Array) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        // InterpTrackEvent names preserve the spelling seen first when the
        // package loaded. The serialized LinkDesc may spell it differently.
        const auto output = str_at(n_.ol_desc, e);
        if (output == desc || (output.size() == desc.size() &&
                              NameTable::lower(output) == NameTable::lower(desc)))
            return fire_output(op, i);
    }
    return false;
}

std::vector<Object*> Kismet::variables_matching(Object* op, Class* want, const std::string& desc) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = kprop(op, KVariableLinks);
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (!desc.empty() && str_at(n_.vl_desc, e) != desc) continue;
        for (Object* v : link_objects(op, i)) {
            if (want && !v->is_a(want)) continue;
            out.push_back(v);
        }
    }
    return out;
}

std::vector<Object*> Kismet::linked_object_values(Object* op, const std::string& desc) {
    std::vector<Object*> values;
    const Class* list_class = lk_.find_class("Engine.SeqVar_ObjectList");
    for (Object* var : variables_matching(op, seq_var_object_class_, desc)) {
        if (var->is_a(list_class)) {
            if (Property* p = world_.prop_of(var, "ObjList");
                p && var->props && p->pk == PropKind::Array && stride_of(p) == sizeof(Object*)) {
                const auto& list = *reinterpret_cast<const ScriptArray*>(var->props + p->offset);
                if (list.data && list.num > 0) {
                    auto** first = static_cast<Object**>(list.data);
                    values.insert(values.end(), first, first + list.num);
                }
            }
        } else {
            values.push_back(var_object(var));
        }
    }
    return values;
}

std::vector<Object*> Kismet::linked_ops(Object* op, Class* want, bool recurse) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = kprop(op, KOutputLinks);
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    Property* linksp = n_.out_links_list;
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (!linksp) continue;
        auto* links = reinterpret_cast<ScriptArray*>(e + linksp->offset);
        const int32_t les = stride_of(linksp);
        for (int32_t k = 0; links->data && les > 0 && k < links->num; ++k) {
            uint8_t* le = static_cast<uint8_t*>(links->data) + size_t(k) * size_t(les);
            Object* t = object_at(n_.oi_op, le);
            if (!t) continue;
            if (!want || t->is_a(want)) out.push_back(t);
            if (recurse) {
                for (Object* r : linked_ops(t, want, true))
                    if (std::find(out.begin(), out.end(), r) == out.end()) out.push_back(r);
            }
        }
    }
    return out;
}

// Bullets hit panes and walls with or without the PhysX hardware. Cloth, force fields and loose pieces need it, so one
// action of another kind keeps the gate shut, and so does a shot at a cloth, which is a SkeletalMeshActor.
bool Kismet::only_shots_behind(Object* gate) {
    std::vector<Object*> found = linked_ops(gate, nullptr, false);
    bool shots = false;
    for (size_t i = 0; i < found.size(); ++i) {
        auto* op = found[i];
        if (apt::is_a(op, "SeqAct_TdDummyWeaponFire")) {
            for (auto* target : linked_object_values(op, "Target"))
                if (target && apt::is_a(target, "SkeletalMeshActor")) return false;
            shots = true;
        } else if (!apt::is_a(op, "SeqAct_Gate") && !apt::is_a(op, "SeqAct_Delay")) {
            return false;
        }
        for (auto* next : linked_ops(op, nullptr, false))
            if (std::find(found.begin(), found.end(), next) == found.end()) found.push_back(next);
    }
    return shots;
}

void Kismet::abort_for(Object* actor) {
    if (!actor) return;
    if (matinee_) matinee_->abort_for(actor);
    // Match the sequence tick and checkpoint walks. Deactivation may
    // enqueue another operation, so never retain a vector iterator.
    const auto sequences = sequences_;
    for (auto* seq : sequences) {
        auto it = active_ops_.find(seq);
        if (it == active_ops_.end()) continue;
        auto& ops = it->second;
        for (size_t i = 0; i < ops.size();) {
            Object* op = ops[i].op;
            if (op && kobject(op, KInstigator) == actor) {
                if (trace_on_) trace("f" + std::to_string(frame_) + " abort " + op_label(op));
                deactivate(op);
                ops.erase(ops.begin() + long(i));
                if (chained()) queue_op(seq, op, -1, false);
                continue;
            }
            ++i;
        }
    }
}

void Kismet::update_players_list(Object* var) {
    if (!var || !var->props) return;
    Property* p = kprop(var, KPlayers);
    if (!p || p->pk != PropKind::Array) return;
    Class* pc = lk_.find_class("Engine.PlayerController");
    if (!pc) return;
    std::vector<Object*> players;
    for (Object* a : world_.actors())
        if (a && world_.is_live(a) && a->is_a(pc)) players.push_back(a);
    auto* arr = reinterpret_cast<ScriptArray*>(var->props + p->offset);
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    if (!inner || es <= 0) return;
    array_resize(*arr, int32_t(players.size()), es);
    for (size_t i = 0; i < players.size(); ++i)
        std::memcpy(static_cast<uint8_t*>(arr->data) + i * size_t(es), &players[i], sizeof(Object*));
    for (Object* player : players) note_reference(var, player);
}

// ---------------------------------------------------------------------------
// Natives
// ---------------------------------------------------------------------------
namespace {

Kismet& K(Vm& vm, Frame& f) {
    // A Kismet native runs inside one world's script, and the Vm carries the
    // world it serves (set by World's constructor, cleared by its destructor),
    // so a native resolves its own instance instead of a process-wide one.
    if (!vm.world) vm.fail(&f, "Kismet native called without a World");
    if (!vm.world->kismet()) vm.fail(&f, "Kismet native called without a Kismet instance");
    return *vm.world->kismet();
}

bool out_array(Vm& vm, Frame& f, uint8_t* temp, Property** out_prop, ScriptArray** arr) {
    *out_prop = nullptr;
    uint8_t* addr = vm.get_ref(f, temp, out_prop);
    *arr = reinterpret_cast<ScriptArray*>(addr);
    return addr != nullptr && *out_prop && (*out_prop)->pk == PropKind::Array;
}

void fill_object_array(ScriptArray* arr, Property* prop, const std::vector<Object*>& items,
                       bool append = false) {
    Property* inner = prop ? prop_inner(prop) : nullptr;
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    if (!inner || inner->pk != PropKind::Object || es <= 0 || !arr) return;
    const int32_t first = append ? arr->num : 0;
    array_resize(*arr, first + int32_t(items.size()), es);
    for (size_t i = 0; i < items.size(); ++i)
        std::memcpy(static_cast<uint8_t*>(arr->data) + (first + i) * size_t(es),
                    &items[i], sizeof(Object*));
}

void n_ScriptLog(Vm& vm, Frame& f, Object*, uint8_t*) {
    std::string text = vm.get_str(f);
    bool warning = vm.get_bool(f);
    vm.finish(f);
    if (warning) text = "ScriptWarning: " + text;
    vm.log().push_back(text);
}

void n_SetEnabled(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool enabled = vm.get_bool(f);
    vm.finish(f);
    kset_bool(self, KbEnabled, enabled);
}

void n_ActivateOutputLink(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int idx = vm.get_int(f);
    vm.finish(f);
    if (r) put_bool(r, K(vm, f).activate_output_link(self, idx));
}

void n_TdEveryoneDied(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    // The script checks the number of deaths before entering this native.
    K(vm, f).activate_output_link(self, 2);
}

void n_ActivateNamedOutputLink(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string desc = vm.get_str(f);
    vm.finish(f);
    if (r) put_bool(r, K(vm, f).activate_named_output_link(self, desc));
}

void n_ForceActivateInput(Vm& vm, Frame& f, Object* self, uint8_t*) {
    int idx = vm.get_int(f);
    vm.finish(f);
    K(vm, f).force_input(self, idx);
}

void n_HasLinkedOps(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool with_inputs = vm.get_bool(f);
    if (!vm.last_parm_given()) with_inputs = false;
    vm.finish(f);
    Kismet& k = K(vm, f);
    bool has = !k.linked_ops(self, nullptr, false).empty();
    if (!has && with_inputs) {
        Property* p = kprop(self, KInputLinks);
        if (p && p->pk == PropKind::Array) {
            auto* arr = reinterpret_cast<ScriptArray*>(self->props + p->offset);
            has = arr->num > 0;
        }
    }
    if (r) put_bool(r, has);
}

void n_GetLinkedObjects(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    Object* cls_obj = vm.get_object(f);
    bool recurse = vm.get_bool(f);
    if (!vm.last_parm_given()) recurse = false;
    vm.finish(f);
    if (!have) return;
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    fill_object_array(arr, op, K(vm, f).linked_ops(self, want, recurse));
}

void var_list_native(Vm& vm, Frame& f, Object* self, const char* want_path) {
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    std::string desc = vm.get_str(f);
    vm.finish(f);
    if (!have) return;
    Kismet& k = K(vm, f);
    Class* want = want_path ? vm.linker().find_class(want_path) : nullptr;
    fill_object_array(arr, op, k.variables_matching(self, want, desc));
}

void n_GetObjectVars(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* prop = nullptr;
    ScriptArray* arr = nullptr;
    const bool have = out_array(vm, f, temp, &prop, &arr);
    const std::string desc = vm.get_str(f);
    vm.finish(f);
    // Stock script callers receive the linked values, not the SeqVar objects.
    if (have) fill_object_array(arr, prop, K(vm, f).linked_object_values(self, desc), true);
}
void n_GetBoolVars(Vm& vm, Frame& f, Object* self, uint8_t*) { var_list_native(vm, f, self, "Engine.SeqVar_Bool"); }
void n_GetInterpDataVars(Vm& vm, Frame& f, Object* self, uint8_t*) { var_list_native(vm, f, self, "Engine.SeqVar_InterpData"); }

void n_LinkedVariables(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* cls_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    std::string desc = vm.get_str(f);
    vm.finish(f);
    Kismet& k = K(vm, f);
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    std::vector<Object*> vars = k.variables_matching(self, want, desc);
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (next >= vars.size()) return false;
        if (out) std::memcpy(out, &vars[next++], sizeof(Object*));
        return true;
    });
}

void n_PopulateLinkedVariableValues(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    K(vm, f).populate_variables(self);
}
void n_PublishLinkedVariableValues(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    K(vm, f).publish_variables(self);
}

// AActor::FindEventsOfClass (script): the engine walks the actor's
// GeneratedEvents array; the cooked script filter returns nothing for the
// instance arrays this runtime builds, so the native answers from the Kismet
// event registry with the same conditions (class, enabled, trigger count,
// originator).
void n_FindEventsOfClass(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* cls_obj = vm.get_object(f);
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* out_prop = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &out_prop, &arr);
    bool include_disabled = vm.get_bool(f);
    if (!vm.last_parm_given()) include_disabled = false;
    vm.finish(f);
    Kismet& k = K(vm, f);
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    std::vector<Object*> found;
    for (Object* ev : k.events()) {
        if (!ev || !ev->props || !ev->cls) continue;
        if (self && kobject(ev, KOriginator) != self) continue;
        if (want && !ev->is_a(want)) continue;
        if (!include_disabled && !kbool(ev, KbEnabled)) continue;
        const int max = kint(ev, KMaxTriggerCount);
        if (max > 0 && kint(ev, KTriggerCount) >= max) continue;
        found.push_back(ev);
    }
    if (have) fill_object_array(arr, out_prop, found);
    if (r) put_bool(r, !found.empty());
}

template<int Output>
void n_SignalScriptedMove(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    K(vm, f).signal_scripted_move(self, Output);
}

void n_CheckActivate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* originator = vm.get_object(f);
    Object* instigator = vm.get_object(f);
    bool test = vm.get_bool(f);
    if (!vm.last_parm_given()) test = false;
    std::vector<int> indices;
    bool have_indices = false;
    {
        uint8_t temp[sizeof(ScriptArray)] = {0};
        Property* arr_prop = nullptr;
        auto* arr = reinterpret_cast<ScriptArray*>(vm.get_ref(f, temp, &arr_prop));
        have_indices = f.parm_buffer || vm.last_parm_given();
        if (have_indices && arr_prop && arr_prop->pk == PropKind::Array && arr) {
            Property* inner = prop_inner(arr_prop);
            const int32_t es = inner ? prop_element_stride(inner) : 0;
            for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
                int32_t v = 0;
                std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), 4);
                indices.push_back(v);
            }
        }
        if (arr_prop) prop_destroy(arr_prop, temp);
    }
    // bPushTop is the fifth (optional) parameter. Queue priority is not
    // modeled here, but the cooked caller still serializes its empty slot.
    vm.get_bool(f);
    vm.finish(f);
    // SUB_826C2390 passes a null index list for an empty array (all outputs).
    bool ok = K(vm, f).check_activate(self, originator, instigator,
                                    have_indices && !indices.empty() ? &indices : nullptr, test);
    if (r) put_bool(r, ok);
}

void n_CheckTouchActivate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* originator = vm.get_object(f);
    Object* instigator = vm.get_object(f);
    bool test = vm.get_bool(f);
    if (!vm.last_parm_given()) test = false;
    vm.finish(f);
    auto& k = K(vm, f);
    // Script may ask about actors outside the collision pass. Engine contact
    // notifications already have their overlap established by actor_collision.
    if (vm.linker().profile() == GameProfile::MirrorsEdge && self &&
        vm.world->get_bool(self, "bForceOverlapping")) {
        auto* actor = touch_instigator(*vm.world, self, instigator);
        if (!actor || !originator ||
            !bodies_touch(*vm.world, actor_shape(*vm.world, actor), actor_shape(*vm.world, originator))) {
            if (r) put_bool(r, false);
            return;
        }
    }
    bool ok = k.touch_check(self, originator, instigator, true, test);
    if (r) put_bool(r, ok);
}

void n_CheckUnTouchActivate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* originator = vm.get_object(f);
    Object* instigator = vm.get_object(f);
    bool test = vm.get_bool(f);
    if (!vm.last_parm_given()) test = false;
    vm.finish(f);
    bool ok = K(vm, f).touch_check(self, originator, instigator, false, test);
    if (r) put_bool(r, ok);
}

void n_ResetDelayActive(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    float d = kfloat(self, KDuration);
    if (uint8_t* a = kaddr(self, KRemainingTime)) std::memcpy(a, &d, 4);
    kset_bool(self, KbDelayActive, true);
}

void n_AbortFor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* actor = vm.get_object(f);
    vm.finish(f);
    if (object_array_remove(self, "LatentActors", actor)) kset_bool(self, KbAborted, true);
    K(vm, f).abort_for(actor);
}

void n_InterpSetPosition(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float pos = vm.get_float(f);
    bool jump = vm.get_bool(f);
    if (!vm.last_parm_given()) jump = false;
    vm.finish(f);
    Kismet& k = K(vm, f);
    if (k.matinee()) k.matinee()->set_position(self, pos, jump);
    if (r) put_bool(r, true);
}
void n_InterpStop(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    Kismet& k = K(vm, f);
    if (k.matinee()) k.matinee()->stop_input(self);
    kset_bool(self, KbActive, false);
}
void n_InterpAddPlayer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* pc = vm.get_object(f);
    vm.finish(f);
    Kismet& k = K(vm, f);
    if (k.matinee()) k.matinee()->add_player_to_director_tracks(self, pc);
}

void n_UpdatePlayersList(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    K(vm, f).update_players_list(self);
}

void n_FindSeqObjectsByClass(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* cls_obj = vm.get_object(f);
    bool recursive = vm.get_bool(f);
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    vm.finish(f);
    if (!have) return;
    if (arr == reinterpret_cast<ScriptArray*>(temp)) {
        prop_destroy(op, temp);
        return;
    }
    prop_destroy(op, temp);
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    fill_object_array(arr, op, K(vm, f).find_seq_objects_by_class(self, want, recursive), true);
}

void n_GetContextEvents(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* cls_obj = vm.get_object(f);
    uint8_t temp[sizeof(ScriptArray)] = {};
    Property* prop = nullptr;
    ScriptArray* arr = nullptr;
    const bool have = out_array(vm, f, temp, &prop, &arr);
    vm.finish(f);
    if (!have) return;
    if (arr != reinterpret_cast<ScriptArray*>(temp)) {
        Kismet& k = K(vm, f);
        Class* cls = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
        fill_object_array(arr, prop, k.find_seq_objects_by_class(
            k.game_sequence(vm.world->world_info()), cls, true), true);
    }
    prop_destroy(prop, temp);
}

void n_FindSeqObjectsByName(Vm& vm, Frame& f, Object* self, uint8_t*) {
    std::string name = vm.get_str(f);
    bool check_comment = vm.get_bool(f);
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    bool recursive = vm.get_bool(f);
    if (!vm.last_parm_given()) recursive = false;
    vm.finish(f);
    if (!have) return;
    Kismet& k = K(vm, f);
    std::vector<Object*> found;
    for (Object* s : k.sequences()) {
        for (Object* o : k.sequence_objects(s)) {
            if (!o) continue;
            std::string n = o->name.none() ? std::string() : names().str(o->name);
            std::string c = kstr(o, KObjComment);
            if (n == name || (check_comment && c == name)) found.push_back(o);
        }
        if (!recursive) break;
    }
    if (!recursive) {
        found.clear();
        for (Object* o : k.sequence_objects(self)) {
            if (!o) continue;
            std::string n = o->name.none() ? std::string() : names().str(o->name);
            std::string c = kstr(o, KObjComment);
            if (n == name || (check_comment && c == name)) found.push_back(o);
        }
    }
    fill_object_array(arr, op, found);
}

}  // namespace

void Kismet::register_natives() {
    struct E { const char* path; NativeFn fn; };
    static const E table[] = {
        {"Engine.SequenceObject.ScriptLog", n_ScriptLog},
        {"Engine.Sequence.SetEnabled", n_SetEnabled},
        {"AliceGame.AlicePawn.GetContextEvents", n_GetContextEvents},
        {"Engine.Sequence.FindSeqObjectsByClass", n_FindSeqObjectsByClass},
        {"Engine.Sequence.FindSeqObjectsByName", n_FindSeqObjectsByName},
        {"Engine.SequenceOp.ActivateOutputLink", n_ActivateOutputLink},
        {"Engine.SequenceOp.ActivateNamedOutputLink", n_ActivateNamedOutputLink},
        {"Engine.SequenceOp.ForceActivateInput", n_ForceActivateInput},
        {"Engine.SequenceOp.HasLinkedOps", n_HasLinkedOps},
        {"Engine.SequenceOp.GetLinkedObjects", n_GetLinkedObjects},
        {"Engine.SequenceOp.GetObjectVars", n_GetObjectVars},
        {"Engine.SequenceOp.GetBoolVars", n_GetBoolVars},
        {"Engine.SequenceOp.GetInterpDataVars", n_GetInterpDataVars},
        {"Engine.SequenceOp.LinkedVariables", n_LinkedVariables},
        {"Engine.SequenceOp.PopulateLinkedVariableValues", n_PopulateLinkedVariableValues},
        {"Engine.SequenceOp.PublishLinkedVariableValues", n_PublishLinkedVariableValues},
        {"Engine.Actor.FindEventsOfClass", n_FindEventsOfClass},
        {"Engine.SequenceEvent.CheckActivate", n_CheckActivate},
        {"Engine.SeqEvent_Touch.CheckTouchActivate", n_CheckTouchActivate},
        {"Engine.SeqEvent_Touch.CheckUnTouchActivate", n_CheckUnTouchActivate},
        {"Engine.SeqAct_Delay.ResetDelayActive", n_ResetDelayActive},
        {"Engine.SeqAct_Latent.AbortFor", n_AbortFor},
        {"Engine.SeqAct_Interp.SetPosition", n_InterpSetPosition},
        {"Engine.SeqAct_Interp.Stop", n_InterpStop},
        {"Engine.SeqAct_Interp.AddPlayerToDirectorTracks", n_InterpAddPlayer},
        {"Engine.SeqVar_Player.UpdatePlayersList", n_UpdatePlayersList},
        {"Engine.SeqVar_PlayerPawn.UpdatePlayersList", n_UpdatePlayersList},
    };
    for (const E& e : table)
        if (!vm_.register_native(e.path, e.fn)) log_.push_back(std::string("kismet native not found: ") + e.path);
    // FindEventsOfClass has a script body in this cook but its filter returns
    // nothing for the instance GeneratedEvents this runtime builds. The engine
    // function is the C++ event scan, so the registered native replaces the
    // script body (as the audio shim does for SeqAct_PlaySound.Activated).
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        vm_.register_native("Engine.SeqAct_CrowdSpawner.KillAgents",
            [](Vm& vm, Frame& f, Object* self, uint8_t*) {
                vm.finish(f);
                K(vm, f).kill_agents(self);
            });
        vm_.register_native("Engine.SeqAct_CrowdSpawner.UpdateSpawning",
            [](Vm& vm, Frame& f, Object* self, uint8_t*) {
                float dt = vm.get_float(f);
                vm.finish(f);
                K(vm, f).crowd_update(self, 3, dt);
            });
        vm_.register_native("TdGame.SeqAct_TdIntoCutscene.AbortScriptedMove", n_SignalScriptedMove<1>);
        vm_.register_native("TdGame.SeqAct_TdIntoCutscene.FinishScriptedMove", n_SignalScriptedMove<0>);
        vm_.register_native("TdGame.SeqAct_TdActorFactory.EveryoneDied", n_TdEveryoneDied);
        return;
    }
    if (Object* o = lk_.find("Engine.Actor.FindEventsOfClass", "Function")) {
        Function* fn = static_cast<Function*>(o);
        fn->func_flags |= FUNC_Native;
        if (Class* actor = lk_.find_class("Engine.Actor"))
            actor->funcs[name_key(fn->name)] = fn;
    }
}

// ---------------------------------------------------------------------------
// Host hooks
// ---------------------------------------------------------------------------
void register_kismet_natives(Vm& vm, World& world, bool trace) {
    world.kismet_ = std::make_unique<Kismet>(vm.linker(), vm, world);
    world.kismet_->set_trace(trace);
    world.kismet_->register_natives();
}

void kismet_level_start(World& world) {
    Kismet* k = world.kismet();
    if (!k) return;
    std::string err;
    k->initialize({}, &err);
    k->level_start();
}

void kismet_tick(World& world, float dt) {
    if (Kismet* k = world.kismet()) k->tick(dt);
}

std::vector<std::string> Kismet::touch_trace() const {
    std::vector<std::string> out;
    for (const auto& t : trace_lines_) {
        const std::string& s = t.second;
        if (s.find("register ") != std::string::npos) continue;
        if (s.find("Touch") == std::string::npos && s.find("ToggleHidden") == std::string::npos &&
            s.find("touch ") == std::string::npos)
            continue;
        out.push_back(s);
    }
    return out;
}

void kismet_print_summary(const World& world) {
    if (const Kismet* k = world.kismet()) k->print_summary();
}

std::string kismet_matinee_report(const World& world) {
    const Kismet* k = world.kismet();
    if (!k || !k->matinee()) return std::string();
    return k->matinee()->summary_line();
}

namespace {
const std::initializer_list<const char*> graph_fields = {
    "bActive", "bEnabled", "TriggerCount", "ActivationTime", "ActivateCount",
    "bDelayActive", "RemainingTime", "bStatusIsOk", "bValue", "IntValue",
    "FloatValue", "StrValue", "ObjValue", "ObjList", "Originator", "Instigator",
    "Index", "Indices", "AutoDisabledIndices", "LinkCount", "AutoCloseCount", "CurrentCloseCount",
    "bOpen", "bStopped", "ValueA", "ValueB", "SpawnCount", "LastSpawnTime",
    "SpawnedCount", "LatentActors"
};
} // namespace

const Kismet::CheckpointDescriptor& Kismet::checkpoint_descriptor(Object* o) const {
    auto [it, inserted] = checkpoint_descriptors_.try_emplace(o->cls);
    auto& desc = it->second;
    if (inserted) {
        for (auto name : graph_fields)
            if (const auto* p = o->cls->find_prop(names().make(name)))
                desc.fields.emplace_back(name, p);
        desc.inputs = kprop(o, KInputLinks);
        desc.outputs = kprop(o, KOutputLinks);
    }
    return desc;
}

void Kismet::checkpoint_encode_op(Object* o, CheckpointWriter& w, bool key) const {
    const auto& desc = checkpoint_descriptor(o);
    w.word(uint32_t(desc.fields.size()));
    for (const auto& [name, prop] : desc.fields) {
        if (key) {
            checkpoint_property_key(w, prop, o->props + prop->offset);
            continue;
        }
        w.text(name);
        const auto start = w.bytes.size();
        w.word(0);
        checkpoint_write_property(w, prop, o->props + prop->offset);
        w.patch(start, uint32_t(w.bytes.size() - start - 4));
    }
    auto save_links = [&](Property* p, Property* impulse, Property* disabled, Property* queued) {
        const auto* arr = p ? reinterpret_cast<const ScriptArray*>(o->props + p->offset) : nullptr;
        const int count = arr && arr->data ? arr->num : 0;
        w.word(uint32_t(count));
        const int stride = p ? stride_of(p) : 0;
        for (int i = 0; i < count; ++i) {
            auto* e = static_cast<uint8_t*>(arr->data) + size_t(i) * stride;
            w.byte(bool_at(impulse, e) | (bool_at(disabled, e) << 1));
            if (queued) w.word(uint32_t(int_at(queued, e)));
        }
    };
    save_links(desc.inputs, n_.il_impulse, n_.il_disabled, n_.il_queued);
    save_links(desc.outputs, n_.ol_impulse, n_.ol_disabled, nullptr);
}

bool Kismet::checkpoint_matches_baseline(Object* o, const CheckpointBytes& key) const {
    const auto& desc = checkpoint_descriptor(o);
    const uint8_t* at = key.data();
    const uint8_t* end = at + key.size();
    auto byte = [&](uint8_t v) { return at != end && *at++ == v; };
    auto word = [&](uint32_t v) {
        return byte(uint8_t(v)) && byte(uint8_t(v >> 8)) &&
               byte(uint8_t(v >> 16)) && byte(uint8_t(v >> 24));
    };
    if (!word(uint32_t(desc.fields.size()))) return false;
    for (const auto& field : desc.fields)
        if (!checkpoint_property_matches_key(field.second, o->props + field.second->offset, at, end))
            return false;
    auto pin_matches = [&](Property* p, Property* impulse, Property* disabled, Property* queued) {
        const auto* arr = p ? reinterpret_cast<const ScriptArray*>(o->props + p->offset) : nullptr;
        const int count = arr && arr->data ? arr->num : 0;
        if (!word(uint32_t(count))) return false;
        const int stride = p ? stride_of(p) : 0;
        for (int i = 0; i < count; ++i) {
            const auto* e = static_cast<const uint8_t*>(arr->data) + size_t(i) * stride;
            if (!byte(bool_at(impulse, e) | (bool_at(disabled, e) << 1)) ||
                (queued && !word(uint32_t(int_at(queued, e))))) return false;
        }
        return true;
    };
    return pin_matches(desc.inputs, n_.il_impulse, n_.il_disabled, n_.il_queued) &&
           pin_matches(desc.outputs, n_.ol_impulse, n_.ol_disabled, nullptr) && at == end;
}

void Kismet::checkpoint_baseline(Object* sequence) {
    auto remember = [&](Object* o) {
        if (!o || !o->props || !o->cls || checkpoint_baselines_.count(o)) return;
        try {
            CheckpointWriter row;
            checkpoint_encode_op(o, row, true);
            checkpoint_baselines_.emplace(o, CheckpointBaseline{std::move(row.bytes)});
        } catch (const std::runtime_error&) {
            // An unsupported descriptor must not abort startup. Capture will
            // report if that property cannot be serialized later.
        }
    };
    remember(sequence);
    for (auto* o : sequence_objects(sequence)) remember(o);
}

CheckpointBytes Kismet::checkpoint_capture() const {
    CheckpointWriter w;
    w.bytes.reserve(128 * 1024);
    w.word(2);
    w.word(uint32_t(frame_));
    const auto epoch = ++checkpoint_epoch_;
    auto save_op = [&](Object* o) {
        if (!o || !o->props || !o->cls) return;
        auto& baseline = checkpoint_baselines_[o];
        if (baseline.visited == epoch) return;
        baseline.visited = epoch;
        if (!baseline.key.empty() && checkpoint_matches_baseline(o, baseline.key)) return;
        w.text(o->path());
        w.text(o->cls->path());
        checkpoint_encode_op(o, w);
    };
    for (auto* seq : sequences_) {
        save_op(seq);
        for (auto* op : sequence_objects(seq)) save_op(op);
    }
    w.text(""); // end of graph
    for (auto* seq : sequences_) {
        const auto it = active_ops_.find(seq);
        if (it == active_ops_.end()) continue;
        for (const auto& a : it->second) {
            if (!a.op) continue;
            w.text(a.op->path());
            w.word(uint32_t(a.input));
            w.real(a.delay);
            w.byte(a.started);
            w.word(uint32_t(a.activated_frame));
            if (matinee_) matinee_->checkpoint_capture(a.op, w);
            else w.byte(0);
        }
    }
    w.text(""); // end of active queue
    w.word(uint32_t(delayed_inputs_.size()));
    for (const auto& d : delayed_inputs_) {
        w.text(d.source ? d.source->path() : "");
        w.text(d.target->path());
        w.word(uint32_t(d.index));
        w.real(d.remaining);
    }
    w.word(uint32_t(saved_activations_.size()));
    for (const auto& d : saved_activations_) {
        w.text(d.path);
        w.word(uint32_t(d.input));
        w.real(d.remaining);
    }
    return std::move(w.bytes);
}

void Kismet::checkpoint_validate(Linker& linker, const CheckpointBytes& data) {
    if (data.empty()) return;
    CheckpointReader r{data};
    if (r.word() != 2) throw std::runtime_error("unsupported Kismet checkpoint version");
    (void)r.count(INT32_MAX - 1);
    const auto* input = linker.find_class("Engine.SequenceOp");
    const auto* inputs = input ? input->find_prop(names().make("InputLinks")) : nullptr;
    const auto* inner = prop_struct_type(prop_inner(inputs));
    const bool queued = inner && inner->find_prop(names().make("QueuedActivations"));
    auto bits = [&](uint8_t max) {
        if (r.byte() > max) throw std::runtime_error("invalid Kismet checkpoint flags");
    };
    for (auto path = r.text(); !path.empty(); path = r.text()) {
        auto type = r.text();
        auto* cls = linker.find_class(type);
        checkpoint_validate_fields(r, cls, graph_fields);
        if (!cls) throw std::runtime_error("unknown checkpoint sequence class");
        for (auto n = r.count(8192); n; --n) { bits(3); if (queued) (void)r.word(); }
        for (auto n = r.count(8192); n; --n) bits(3);
    }
    for (auto path = r.text(); !path.empty(); path = r.text()) {
        (void)r.word(); (void)r.real(); bits(1); (void)r.word();
        const auto has_play = r.byte();
        if (has_play > 1) throw std::runtime_error("invalid Matinee checkpoint marker");
        if (has_play) {
            (void)r.real(); (void)r.real(); bits(63);
            for (auto n = r.count(8192); n; --n) {
                (void)r.text(); bits(7); (void)r.byte();
                for (int i = 0; i < 10; ++i) (void)r.word();
            }
        }
    }
    for (auto n = r.count(8192); n; --n) {
        (void)r.text(); (void)r.text(); (void)r.count(8192); (void)r.real();
    }
    for (auto n = r.count(8192); n; --n) {
        (void)r.text(); (void)r.count(8192); (void)r.real();
    }
    r.end();
}

void Kismet::checkpoint_restore(const CheckpointBytes& data, const CheckpointResolve& resolve) {
    CheckpointReader r{data};
    if (r.word() != 2) throw std::runtime_error("unsupported Kismet checkpoint version");
    frame_ = int(r.count(INT32_MAX - 1));
    subtitles_.clear();
    // A Destroyed callback can start a different action. Drain only the
    // old list and leave new registrations attached to the live sequence.
    for (auto* op : std::exchange(dummy_actions_, {})) release_dummy(op);
    for (auto* op : std::exchange(crowds_, {})) kill_agents(op);
    if (matinee_) matinee_->checkpoint_clear();
    schedule_.clear();
    active_ops_.clear();
    delayed_inputs_.clear();
    saved_activations_.clear();
    arrivals_ = {};
    chains_.clear();
    queued_events_.clear();
    for (auto path = r.text(); !path.empty(); path = r.text()) {
        auto* o = lk_.find(path);
        const auto type = r.text();
        if (!o || !o->props || !o->is_a(seq_obj_class_) || o->cls->path() != type) o = nullptr;
        checkpoint_read_fields(r, o, graph_fields, resolve);
        auto load_links = [&](KFieldId field, Property* impulse, Property* disabled, Property* queued) {
            Property* p = o ? kprop(o, field) : nullptr;
            auto* arr = p ? reinterpret_cast<ScriptArray*>(o->props + p->offset) : nullptr;
            const auto count = r.count(8192);
            for (unsigned i = 0; i < count; ++i) {
                const auto bits = r.byte();
                const auto q = queued ? r.word() : 0;
                if (!arr || !arr->data || i >= unsigned(arr->num)) continue;
                auto* e = static_cast<uint8_t*>(arr->data) + size_t(i) * stride_of(p);
                bool_put(impulse, e, (bits & 1) != 0);
                bool_put(disabled, e, (bits & 2) != 0);
                if (queued) int_put(queued, e, int32_t(q));
            }
        };
        load_links(KInputLinks, n_.il_impulse, n_.il_disabled, n_.il_queued);
        load_links(KOutputLinks, n_.ol_impulse, n_.ol_disabled, nullptr);
    }
    for (auto path = r.text(); !path.empty(); path = r.text()) {
        auto* op = lk_.find(path);
        ActiveOp a{op, int32_t(r.word()), r.real(), r.byte() != 0, int32_t(r.word())};
        if (matinee_) matinee_->checkpoint_restore(op && op->is_a(interp_class_) ? op : nullptr, r);
        else if (r.byte()) throw std::runtime_error("Matinee checkpoint without runtime");
        if (op && op->is_a(seq_op_class_)) {
            if (update_kind(op) == KindGrenade)
                a.grenade_targeted = apt::property(op, "Targets").array().num > 0;
            if (update_kind(op) == KindCrowd && a.input != 1 && a.input != 2)
                crowd_start(op);
            if (auto* seq = sequence_of(op)) active_list(seq).push_back(a);
        }
    }
    for (auto n = r.count(8192); n; --n) {
        const auto source = r.text(), target = r.text();
        const int input = int(r.count(8192));
        const float remaining = r.real();
        auto* op = lk_.find(target);
        if (op && op->is_a(seq_op_class_) && sequence_of(op))
            delayed_inputs_.push_back({lk_.find(source), op, input, remaining});
        else
            saved_activations_.push_back({target, input, remaining});
    }
    for (auto n = r.count(8192); n; --n)
        saved_activations_.push_back({r.text(), int(r.count(8192)), r.real()});
    r.end();
    if (chained()) queue_impulses();
}

void Kismet::checkpoint_post_load() {
    std::unordered_set<Object*> seen;
    std::function<void(Object*)> visit = [&](Object* sequence) {
        if (!sequence || !seen.insert(sequence).second) return;
        world_.event(sequence, "PostCheckpointLoad");
        for (auto* entry : sequence_objects(sequence))
            if (entry && entry->is_a(seq_class_)) visit(entry);
    };
    for (auto* root : roots_) visit(root);
    checkpoint_boot_ = false;
}

void Kismet::print_summary() const {
    size_t objects = 0;
    for (const auto& kv : objects_of_) objects += kv.second.objects.size();
    std::printf("kismet: %llu sequences (%llu root), %llu objects, %llu events registered, "
                "%llu latent now\n",
                static_cast<unsigned long long>(sequences_.size()),
                static_cast<unsigned long long>(roots_.size()),
                static_cast<unsigned long long>(objects),
                static_cast<unsigned long long>(events_.size()),
                static_cast<unsigned long long>(latent_count()));
    std::printf("kismet: %d op activations, %d event activations, %d frames\n", activations_,
                event_activations_, frame_);
    std::vector<std::tuple<int, std::string, std::string>> rows;
    for (const auto& cls : stops_)
        for (const auto& why : cls.second) rows.emplace_back(why.second, cls.first, why.first);
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        if (std::get<0>(a) != std::get<0>(b)) return std::get<0>(a) > std::get<0>(b);
        if (std::get<1>(a) != std::get<1>(b)) return std::get<1>(a) < std::get<1>(b);
        return std::get<2>(a) < std::get<2>(b);
    });
    std::printf("kismet stops (ranked):\n");
    if (rows.empty()) std::printf("  none\n");
    for (const auto& r : rows)
        std::printf("  %5d  %-42s %s\n", std::get<0>(r), std::get<1>(r).c_str(), std::get<2>(r).c_str());
    if (matinee_) matinee_->print_summary();
    for (const std::string& l : log_) std::printf("  | %s\n", l.c_str());
}


void Kismet::visit_objects(const std::function<void(Object*)>& visit) const {
    for (const auto& cue : subtitles_) visit(cue.source);
    for (const auto& pending : delayed_inputs_) { visit(pending.source); visit(pending.target); }
    for (const auto& man : arrivals_.men()) visit(man.pawn);
    visit(modal_.movie);
    visit(modal_.action);
    for (const auto& entry : gfx_closing_) visit(entry.first);
    matinee_->visit_objects(visit);
}

// RemoveFromWorld (0x00b85110, call at 0x00b85183) calls CleanUp, virtual
// 0x14c, on each sequence of the level, and USequence (0x00e08da0) on each of
// its objects. This is how the policemen of a level leave: a factory makes them
// in the persistent level, and nothing else takes them away.
void Kismet::clean_up_level(Object* level) {
    if (!level || lk_.profile() != GameProfile::MirrorsEdge) return;
    const auto* factory = lk_.find_class("TdGame.SeqAct_TdActorFactory");
    const auto* team = lk_.find_class("TdGame.SeqVar_AITeam");
    const auto* helicopter = lk_.find_class("TdGame.SeqAct_TdHelicopterFactory");
    // The script of a destroyed actor can start actions: choose first.
    std::vector<Object*> ops;
    const std::function<void(Object*)> visit = [&](Object* seq) {
        for (auto* op : sequence_objects(seq)) {
            if (!op) continue;
            if (op->is_a(seq_class_)) visit(op);
            else if (op->is_a(factory) || op->is_a(team) || op->is_a(helicopter) || (matinee_ && interp_class_ && op->is_a(interp_class_)))
                ops.push_back(op);
        }
    };
    for (auto* root : roots_) if (root->outer == level) visit(root);
    // The original no longer ticks these sequences. Here they last until the
    // level is unloaded: no factory may make one more.
    left_levels_.push_back(level);
    const auto destroy = [&](Object* actor) { if (world_.is_live(actor)) world_.destroy(actor); };
    for (auto* op : ops) {
        if (matinee_ && interp_class_ && op->is_a(interp_class_)) {  // 0x00e44e90
            matinee_->clean_up(op);
            for (auto* actor : object_array_values(op, "LatentActors")) object_array_remove(actor, "LatentActions", op);
            continue;
        }
        if (op->is_a(helicopter)) {  // 0x01259170
            const auto made = object_array(world_, op, "SpawnedChoppers");
            if (auto* list = object_array_field(op, "SpawnedChoppers")) list->num = 0;
            for (auto* actor : made) destroy(actor);
            continue;
        }
        // The man being set up joins the team at the end only.
        if (op->is_a(factory)) drop_arrival(op);
        if (op->is_a(factory) && int_field(world_, op, "DeferState")) {
            auto* pawn = object_ref(world_, op, "DeferPawn");
            td_defer_forget(op);
            destroy(pawn);
        }
        // 0x01254e30 and 0x01254e70. The team decides, not the place: a man who
        // has walked into the next level goes too, and the dead have no team.
        auto* group = object_ref(world_, op, "Team");
        if (!world_.is_live(group)) continue;
        // 0x0122c4b0 takes the first member until none is left. His controller
        // leaves the list when it ends, so this is the order of the list.
        for (auto* member : object_array(world_, group, "Members"))
            if (world_.is_live(member)) destroy(world_.get_object(member, "Pawn"));
        destroy(group);
        world_.set_object(op, "Team", nullptr);
    }
}

void Kismet::level_shown(Object* level) {
    left_levels_.erase(std::remove(left_levels_.begin(), left_levels_.end(), level), left_levels_.end());
}

void Kismet::remove_level(const ObjectSet& removed) {
    // The object of a factory that leaves is gone with its man. A man whose
    // factory stays loses his own only when his class leaves.
    std::vector<const Object*> gone;
    for (const auto& man : arrivals_.men())
        if (removed.count(const_cast<Object*>(man.op)) || removed.count(man.pawn)) gone.push_back(man.op);
    for (const auto* op : gone) {
        if (auto* man = arrivals_.find(op); removed.count(man->pawn)) man->pawn = nullptr;
        drop_arrival(op);
    }
    left_levels_.erase(std::remove_if(left_levels_.begin(), left_levels_.end(),
        [&](Object* level) { return removed.count(level); }), left_levels_.end());
    subtitles_.erase(std::remove_if(subtitles_.begin(), subtitles_.end(), [&](const Subtitle& cue) {
        return removed.count(cue.source);
    }), subtitles_.end());
    // Keep survivor and callback order independent of allocation addresses.
    // Never hold a vector iterator across a script call.
    auto departing = [&](std::vector<Object*>& registered) {
        std::vector<Object*> actions;
        for (auto* op : registered) if (removed.count(op)) actions.push_back(op);
        registered.erase(std::remove_if(registered.begin(), registered.end(),
            [&](Object* op) { return removed.count(op); }), registered.end());
        return actions;
    };
    for (auto* op : departing(dummy_actions_)) release_dummy(op);
    for (auto* op : departing(crowds_)) kill_agents(op);
    // Persist only consumed one-shot touches wired straight to a Matinee.
    // Reusable triggers, remote events and unrelated pickup logic reset normally.
    for (auto* ev : events_) {
        if (!removed.count(ev) || !ev || !touch_class_ || !ev->is_a(touch_class_) ||
            kint(ev, KMaxTriggerCount) != 1 || kint(ev, KTriggerCount) < 1) continue;
        const auto first = apt::property(ev, "OutputLinks").element(0).field("Links");
        bool play = false, cinematic = false;
        for (int i = 0; i < first.array().num; ++i) {
            const auto link = first.element(i);
            auto* op = link.field("LinkedOp").object();
            if (!op || op->package != ev->package) continue;
            play |= interp_class_ && op->is_a(interp_class_) &&
                    link.field("InputLinkIdx").as<int32_t>(PropKind::Int, -1) == 0;
            cinematic |= apt::is_a(op, "SeqAct_ToggleCinematicMode");
        }
        if (play && cinematic) spent_movie_touches_.insert(ev->path());
    }
    erase_keys(checkpoint_baselines_, removed);
    // A modded streamed package can define classes and property layouts.
    erase_keys(checkpoint_descriptors_, removed);
    if (removed.count(modal_.movie) || removed.count(modal_.action)) modal_ = {};
    gfx_closing_.erase(std::remove_if(gfx_closing_.begin(), gfx_closing_.end(),
        [&](const auto& entry) { return removed.count(entry.first); }), gfx_closing_.end());
    auto prune = [&](auto& list) {
        list.erase(std::remove_if(list.begin(), list.end(),
            [&](Object* o) { return removed.count(o); }), list.end());
    };
    spawned_.erase(std::remove_if(spawned_.begin(), spawned_.end(),
        [&](const Spawned& entry) { return removed.count(entry.pawn); }), spawned_.end());
    for (Spawned& entry : spawned_)
        if (removed.count(entry.controller)) entry.controller = nullptr;
    matinee_->remove_level(removed);
    if (bink_owner_ && removed.count(bink_owner_)) release_bink(bink_owner_);
    erase_keys(bink_actions_, removed);
    for (auto& spawn : spawned_) {
        if (removed.count(spawn.pawn)) spawn.pawn = nullptr;
        if (removed.count(spawn.controller)) spawn.controller = nullptr;
    }
    schedule_.clear();
    if (Object* game = game_sequence(world_.world_info()); game && !removed.count(game))
        for (Object* root : roots_)
            if (removed.count(root)) object_array_remove(game, "SequenceObjects", root);
    if (unload_slow) for (auto* o : removed) root_arrival_.erase(o);
    else erase_keys(root_arrival_, removed);
    prune(sequences_); prune(roots_); prune(events_); prune(ending_events_);
    for (auto it = objects_of_.begin(); it != objects_of_.end(); ) {
        if (removed.count(it->first)) it = objects_of_.erase(it);
        else {
            prune(it->second.objects);
            prune(it->second.variables);
            auto& out = it->second.outputs;
            out.erase(std::remove_if(out.begin(), out.end(), [&](const auto& item) {
                return removed.count(item.op);
            }), out.end());
            ++it;
        }
    }
    for (auto it = active_ops_.begin(); it != active_ops_.end(); ) {
        if (removed.count(it->first)) it = active_ops_.erase(it);
        else {
            auto& ops = it->second;
            ops.erase(std::remove_if(ops.begin(), ops.end(),
                [&](const ActiveOp& op) { return removed.count(op.op); }), ops.end());
            ++it;
        }
    }
    for (auto it = initialized_seq_.begin(); it != initialized_seq_.end(); )
        if (removed.count(it->first)) it = initialized_seq_.erase(it); else ++it;
    for (auto& kv : remote_events_) prune(kv.second);
    for (auto it = ui_events_.begin(); it != ui_events_.end();) {
        prune(it->second);
        if (removed.count(it->first) || it->second.empty()) it = ui_events_.erase(it);
        else ++it;
    }
    delayed_inputs_.erase(std::remove_if(delayed_inputs_.begin(), delayed_inputs_.end(),
        [&](const DelayedInput& pending) {
            return removed.count(pending.source) || removed.count(pending.target);
        }), delayed_inputs_.end());
    erase_keys(chains_, removed);
    for (auto& [seq, chain] : chains_)
        chain.erase(std::remove_if(chain.begin(), chain.end(),
            [&](const Queued& q) { return removed.count(q.op); }), chain.end());
    queued_events_.erase(std::remove_if(queued_events_.begin(), queued_events_.end(),
        [&](const QueuedEvent& q) { return removed.count(q.event); }), queued_events_.end());
    for (auto it = touch_events_.begin(); it != touch_events_.end(); ) {
        if (removed.count(it->first)) it = touch_events_.erase(it);
        else { prune(it->second); ++it; }
    }
    touch_movers_.erase(std::remove_if(touch_movers_.begin(), touch_movers_.end(), [&](Object* actor) {
        const auto it = touch_events_.find(actor);
        return it == touch_events_.end() || it->second.empty();
    }), touch_movers_.end());
}

}  // namespace amr
