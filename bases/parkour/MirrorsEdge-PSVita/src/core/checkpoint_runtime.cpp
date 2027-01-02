#include "checkpoint_runtime.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <stdexcept>
#include <unordered_map>

#include "actor_collision.h"
#include "audio_runtime.h"
#include "checkpoint_reflection.h"
#include "body_blob.h"
#include "game.h"
#include "kismet.h"
#include "linker.h"
#include "names.h"
#include "natives_engine.h"
#include "package.h"
#include "player.h"
#include "props.h"
#include "streaming.h"
#include "world.h"

namespace amr {
namespace {

const std::initializer_list<const char*> game_fields = {
    "CurrentGameDifficulty", "LowestGameDifficulty", "AliceArcheTypeID",
    "ChapterComplete", "OverallCompletion", "CurrentSnoutNum", "CurrentAliceFamilyMemories",
    "TrohpyChallengeRoomCount", "TrophyInteractiveObjectCount", "HealthUpgradePickupCount",
    "UseGoldenPathCount", "MemoriesCollected", "CurrentChapterSnoutNum", "CurrentMemoriesNum",
    "CurrentChallengeRoomCount", "CompleteGameOnAnyDifficult", "SkipCinematicCounter",
    "UseHysteriaCounter", "IsNewGamePlus", "DressAbilityActive_Oriental", "DressAbilityActive_Water",
    "DressAbilityActive_Hatter", "DressAbilityActive_Default", "DressAbilityActive_Queen",
    "DressAbilityActive_Doll", "DressAbilityActive_QFlesh", "DressAbilityActive_MatHatter",
    "DressAbilityActive_Chess", "DressAbilityActive_WRabbit", "DressAbilityActive_Cheshire",
    "DressAbilityActive_Caterpillar"
};
const std::initializer_list<const char*> manager_fields = {
    "LastCheckPoint"
};
const std::initializer_list<const char*> controller_fields = {
    "WeaponLevel", "StoryModeSaveDressID", "iFirstTimeWeaponUpgrade", "CaveCompleted",
    "MemoryCompleted", "ChapterCompleted", "ChapterCompletedHighestDifficulty",
    "UnlockEnemy", "UpgradeHealth", "TheVeryLastCheckPointGot", "BinkPlayed",
    "AbilityGot", "MemoryFragment", "SountActive", "SecretPick",
    "DestroyedDoomBarriers", "FrozenTotalCountEnemy", "DefeatTotalRuinNpcs",
    "DefeatTotalCardGuardNpcs", "Achievements43Npcs", "Achievements30Npcs", "AchievementsNew38Npcs"
};
const std::initializer_list<const char*> pawn_progress = {
    "HealthMax", "XPValue", "CurWonderlandDress"
};
const std::initializer_list<const char*> pawn_motion = {
    "Velocity", "Acceleration", "DesiredRotation", "Physics",
    "bDesiredRotationSet", "bForceDesiredRotation", "bUnlockWhenReached", "bLockDesiredRotation",
    "Floor", "bJustTeleported", "bForceFloorCheck", "bIsJumping", "bIsDoubleJumping",
    "bWasOnGround", "bSimulateGravity", "GroundSpeed", "AirSpeed", "AccelRate",
    "RotationRate", "MaxStepHeight", "bIgnoreBaseRotation", "bUpdateSimulatedPosition"
};
const std::initializer_list<const char*> controller_motion = {
    "Rotation", "DesiredRotation", "PreCameraRot", "OldCameraRot", "bLastTickOnGround",
    "OriginalInputVector", "bProjectInputToControllerSpace", "bProjectInputToPreCameraSpace",
    "bEnableARM", "bCheatFlying", "bCinematicMode", "bIgnoreMoveInput", "bIgnoreLookInput"
};
// REQ-0047: the persistent controller tail is fifteen byte booleans in
// retail order. It is not an acquisition bitset or part of the actor record.
struct AbilityFields { const char* live; const char* backup; };
#define ABILITY(field) {#field, #field "BackupWonderLand"}
constexpr AbilityFields abilities[] = {
    ABILITY(bCanDoubleJump), ABILITY(bCanFloat), ABILITY(bCanSprint), ABILITY(bCanCombat),
    ABILITY(bCanShrink), ABILITY(bCanLockon), ABILITY(bCanAiming), ABILITY(bCanShowPath),
    ABILITY(bCanShowCat), ABILITY(bCanEnableSonar), ABILITY(bCanClockBomb), ABILITY(bCanHysteria),
    ABILITY(bCanBlock), ABILITY(bCanDeflect), ABILITY(bCanDodge)
};
#undef ABILITY
using WonderlandPermissions = std::array<bool, std::size(abilities)>;

void write_wonderland_permissions(CheckpointWriter& writer, World& w, Object* pawn) {
    const bool sample = w.get_bool(pawn, "bArchetypeWonderLand");
    for (const auto& ability : abilities) {
        if (sample) w.set_bool(pawn, ability.backup, w.get_bool(pawn, ability.live));
        writer.byte(w.get_bool(pawn, ability.backup));
    }
}

WonderlandPermissions read_wonderland_permissions(CheckpointReader& reader) {
    WonderlandPermissions values{};
    for (auto& value : values) {
        const auto v = reader.byte();
        if (v > 1) throw std::runtime_error("invalid Wonderland permission byte");
        value = v != 0;
    }
    reader.end();
    return values;
}

void apply_wonderland_permissions(World& w, Object* pawn, const WonderlandPermissions& values) {
    for (size_t i = 0; i < values.size(); ++i)
        w.set_bool(pawn, abilities[i].backup, values[i]);
    if (w.get_bool(pawn, "bArchetypeWonderLand"))
        for (size_t i = 0; i < values.size(); ++i)
            w.set_bool(pawn, abilities[i].live, values[i]);
}

Object* checkpoint_default(World& w) {
    auto* c = w.linker().find_class("AliceGame.AliceCheckpoint");
    return c ? c->cdo : nullptr;
}

const ScriptArray* actor_class_list(World& w, const char* list) {
    auto* def = checkpoint_default(w);
    const auto* p = w.prop_of(def, list);
    if (!def || !def->props || !p || p->pk != PropKind::Array) return nullptr;
    return reinterpret_cast<const ScriptArray*>(def->props + p->offset);
}

bool in_class_list(const Object* actor, const ScriptArray* arr) {
    if (!arr) return false;
    const auto* classes = static_cast<Object* const*>(arr->data);
    for (int i = 0; classes && i < arr->num; ++i)
        if (classes[i] && classes[i]->kind == ObjKind::Class &&
            actor->is_a(static_cast<const Class*>(classes[i]))) return true;
    return false;
}
bool in_class_list(World& w, const Object* actor, const char* list) {
    return in_class_list(actor, actor_class_list(w, list));
}

Property* record_parm(Function* fn) {
    for (auto* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Struct && prop_struct_type(p))
            return p;
    return nullptr;
}

bool can_record(World& world, Object* actor) {
    bool accepted = true;
    world.event_parms(actor, "ShouldSaveForCheckpoint", {}, [&](Function* fn, const uint8_t* v) {
        if (auto* p = fn->return_prop; p && p->pk == PropKind::Bool)
            accepted = bool_get(p, v + p->offset);
    });
    return accepted;
}

std::array<int32_t, 4> persisted_weapon_levels(World& w, Object* controller, Object* pawn) {
    // The persistent serializer's slot order differs from the HUD weapon IDs.
    static constexpr const char* classes[] = {
        "AliceGame.VorpalBlade", "AliceGame.HobbyHorse", "AliceGame.TeapotCannon", "AliceGame.EyeStaff"
    };
    std::array<int32_t, 4> slots{};
    const auto* p = w.prop_of(controller, "WeaponLevel");
    if (p && p->pk == PropKind::Int && p->array_dim == int(slots.size()))
        std::memcpy(slots.data(), controller->props + p->offset, sizeof slots);
    for (auto& level : slots) level = std::clamp(level, int32_t(0), int32_t(4));
    auto* inventory = w.get_object(pawn, "InvManager");
    auto* item = w.get_object(inventory, "InventoryChain");
    for (unsigned depth = 0; item && depth < 128; ++depth, item = w.get_object(item, "Inventory")) {
        for (unsigned i = 0; i < slots.size(); ++i) {
            const auto* cls = w.linker().find_class(classes[i]);
            if (!cls || !item->is_a(cls)) continue;
            // Acquisition on the port can create the live inventory before
            // the controller's persistent slot has been projected.
            const auto* level = w.prop_of(item, "WeaponLevel");
            int32_t live = 1;
            if (level && level->pk == PropKind::Int) std::memcpy(&live, item->props + level->offset, 4);
            slots[i] = std::max(slots[i], std::clamp(live, int32_t(1), int32_t(4)));
        }
    }
    return slots;
}

CheckpointSnapshot capture(World& w, Streaming* stream, const Vec3& location, int64_t utc_seconds) {
    if (auto* graph = w.kismet()) graph->checkpoint_comes();
    CheckpointSnapshot s;
    auto* wi = w.world_info();
    auto* game = w.get_object(wi, "Game");
    auto* controller = w.local_player() ? w.local_player()->controller() : nullptr;
    auto* pawn = w.get_object(controller, "Pawn");
    if (!wi || !wi->package || !controller) throw std::runtime_error("checkpoint requires a live local player");
    s.map = wi->package->name();
    s.location = location;
    checkpoint_utc_date(utc_seconds, s.date);
    if (auto* audio = audio_instance(); audio && audio->owns_world(w))
        s.cue = audio->checkpoint_music();

    auto* manager = w.get_object(game, "MyCheckPointManager");
    CheckpointWriter pm, pg, pc;
    checkpoint_write_fields(pm, manager, manager_fields);
    if (const auto* p = w.prop_of(manager, "AliceChapterLockState");
        p && p->pk == PropKind::Int && p->array_dim == int(s.chapter_locks.size()))
        std::memcpy(s.chapter_locks.data(), manager->props + p->offset, sizeof s.chapter_locks);
    checkpoint_write_fields(pg, game, game_fields);
    // The local controller/pawn paths may have different generated suffixes
    // after travel. Store identities for rebinding Kismet refs, not pointers.
    pc.text(controller->path());
    pc.text(pawn ? pawn->path() : "");
    const auto levels = persisted_weapon_levels(w, controller, pawn);
    checkpoint_write_fields(pc, controller, controller_fields, "WeaponLevel",
                            reinterpret_cast<const uint8_t*>(levels.data()));
    checkpoint_write_fields(pc, pawn, pawn_progress);
    write_wonderland_permissions(pc, w, pawn);
    s.manager = std::move(pm.bytes); s.game = std::move(pg.bytes); s.controller = std::move(pc.bytes);

    w.event(checkpoint_default(w), "PreSaveCheckpoint");

    // Take streaming flags before walking the saved actor set. Completing a
    // pending package updates its actual membership but not the authored flags.
    if (stream) {
        stream->flush_checkpoint();
        for (const auto& l : stream->state().levels())
            s.levels.push_back({l.name, l.kismet_load || l.volume_load,
                               l.kismet_visible || l.volume_visible});
    }

    auto actors = w.actors(); // script callbacks may change membership
    const auto* record_classes = actor_class_list(w, "ActorClassesToRecord");
    std::unordered_map<Class*, bool> eligible;
    s.actors.reserve(256);
    for (auto* actor : actors) {
        if (!w.is_live(actor)) continue;
        auto [it, inserted] = eligible.try_emplace(actor->cls, false);
        if (inserted) it->second = in_class_list(actor, record_classes);
        if (!it->second || !can_record(w, actor)) continue;
        CheckpointWriter bytes;
        const bool ok = w.event_parms(actor, "CreateCheckpointRecord", {},
            [&](Function* fn, const uint8_t* parms) {
                if (auto* p = record_parm(fn))
                    checkpoint_write_property(bytes, p, parms + p->offset);
            });
        if (ok && !bytes.bytes.empty()) {
            s.actors.push_back({actor->path(), actor->cls->path(), std::move(bytes.bytes)});
        }
    }

    // AMR continuation metadata belongs in KismetData, independent of
    // the retail controller record (which contains no velocity or clock).
    CheckpointWriter k;
    k.word(3);
    const auto write_names = [&](const std::vector<std::string>& values) {
        k.word(uint32_t(values.size()));
        for (const auto& value : values) k.text(value);
    };
    write_names(stream ? stream->checkpoint_startup_levels() : std::vector<std::string>{s.map});
    std::vector<std::string> loaded;
    if (stream) for (const auto& pkg : w.linker().packages())
        if (pkg && stream->level_loaded(pkg->name())) loaded.push_back(pkg->name());
    write_names(loaded);
    k.word(uint32_t(w.frame()));
    uint64_t time;
    const double current = w.time();
    std::memcpy(&time, &current, sizeof time);
    k.word(uint32_t(time)); k.word(uint32_t(time >> 32));
    const auto pawn_loc = w.get_vec(pawn ? pawn : controller, "Location");
    k.real(pawn_loc.x); k.real(pawn_loc.y); k.real(pawn_loc.z);
    const auto pawn_rot = w.get_rot(pawn ? pawn : controller, "Rotation");
    k.word(pawn_rot.pitch); k.word(pawn_rot.yaw); k.word(pawn_rot.roll);
    auto write_ref = [&](Object* o) { k.text(o ? o->path() : ""); };
    write_ref(w.get_object(pawn, "Base"));
    const auto contacts = actor_contacts(w, pawn);
    auto write_contacts = [&](const auto& list) {
        std::vector<std::string> paths;
        for (auto* o : list) paths.push_back(o->path());
        std::sort(paths.begin(), paths.end());
        write_names(paths);
    };
    write_contacts(contacts.touching);
    write_contacts(contacts.volumes);
    write_ref(contacts.physics_volume);
    checkpoint_write_fields(k, pawn, pawn_motion);
    checkpoint_write_fields(k, controller, controller_motion);
    if (stream) {
        k.word(uint32_t(stream->state().levels().size()));
        for (const auto& l : stream->state().levels()) {
            k.text(l.name); k.byte(l.kismet_load); k.byte(l.kismet_visible);
        }
    } else k.word(0);
    if (const auto* graph = w.kismet()) k.blob(graph->checkpoint_capture());
    else k.blob({});
    s.kismet = std::move(k.bytes);
    return s;
}

CheckpointBootOrder read_boot_order(CheckpointReader& reader, const std::string& map) {
    if (reader.word() != 3) throw std::runtime_error("unsupported checkpoint runtime data");
    CheckpointBootOrder order;
    auto read_names = [&](auto& names) {
        for (auto count = reader.count(1024); count; --count) {
            auto name = reader.text();
            if (name.empty() || name.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos)
                throw std::runtime_error("invalid checkpoint package name");
            names.push_back(std::move(name));
        }
    };
    read_names(order.startup);
    read_names(order.loaded);
    if (order.startup.empty() || order.startup.front() != map)
        throw std::runtime_error("checkpoint startup level does not match BaseLevelName");
    return order;
}

} // namespace

void checkpoint_utc_date(int64_t seconds, uint32_t date[4]) {
    if (seconds < 0) return;
    const int64_t z = seconds / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153, month = mp < 10 ? mp + 3 : mp - 9;
    date[0] = uint32_t(yoe + era * 400 + (month <= 2));
    date[1] = uint32_t(month);
    date[2] = uint32_t(doy - (153 * mp + 2) / 5 + 1);
    date[3] = uint32_t(seconds % 86400);
}

CheckpointRuntime::CheckpointRuntime(std::string dir, Streaming* stream, CheckpointStore::Log log,
                                     std::string pack_id, std::function<int64_t()> utc_seconds)
    : store_(std::move(dir)), stream_(stream), log_(std::move(log)), pack_id_(std::move(pack_id)),
      utc_seconds_(std::move(utc_seconds)) {}

bool CheckpointRuntime::request(World& w, Object* controller) {
    const auto* wi = w.world_info();
    if (!wi || !wi->package || !controller) return false;
    const auto& map = wi->package->name();
    if (!checkpoint_supported_map(map)) return false;
    auto* pawn = w.get_object(controller, "Pawn");
    location_ = w.get_vec(pawn ? pawn : controller, "Location");
    auto* engine = w.game_engine();
    w.set_vec(engine, "PendingCheckpointLocation", location_);
    pending_ = 3; // SavePrepare (request flag 1)
    w.set_byte(engine, "PendingCheckpointActionFlag", 1);
    w.set_byte(engine, "PendingCheckpointAction", pending_);
    return true;
}

void CheckpointRuntime::poll_write(World& w) {
    // Report even while the death dialog pauses gameplay. A queued capture
    // alone does not make Continue eligible.
    if (store_.report(log_) && !pack_id_.empty()) w.checkpoint_available = true;
}

void CheckpointRuntime::end_tick(World& w) {
    if (!pending_) return;
    auto* engine = w.game_engine();
    if (pending_ == 5) {
        pending_ = 0;
    } else {
        const auto begin = std::chrono::steady_clock::now();
        pending_ = 4;
        w.set_byte(engine, "PendingCheckpointAction", pending_);
        try {
            const int64_t now = utc_seconds_ ? utc_seconds_() : int64_t(std::time(nullptr));
            auto record = capture(w, stream_, location_, now);
            record.core_revision = body_blob_revision();
            record.pack_id = pack_id_;
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - begin).count();
            if (log_) log_("checkpoint capture f" + std::to_string(w.frame()) + " " + record.map +
                           " actors " + std::to_string(record.actors.size()) + " graph " +
                           std::to_string(record.kismet.size()) + " bytes " + std::to_string(us) + " us");
            store_.submit(std::move(record));
            pending_ = 5; // accepted for publication, not necessarily on disk
        } catch (const std::exception& e) {
            if (log_) log_(std::string("checkpoint capture FAILED: ") + e.what());
            pending_ = 0;
        }
    }
    w.set_byte(engine, "PendingCheckpointAction", pending_);
}
void CheckpointRuntime::drain() { store_.drain(log_); }

CheckpointBootOrder checkpoint_boot_order(const CheckpointSnapshot& s) {
    CheckpointReader r{s.kismet};
    return read_boot_order(r, s.map);
}

void checkpoint_validate_runtime(Vm& vm, const CheckpointSnapshot& s) {
    auto& lk = vm.linker();
    const auto* manager = lk.find_class("AliceGame.AliceCheckPointManager");
    const auto* game = lk.find_class("AliceGame.AliceGameInfo");
    const auto* pc = lk.find_class("AliceGame.AlicePlayerController");
    const auto* pawn = lk.find_class("AliceGame.AlicePawn");
    CheckpointReader pm{s.manager}, pg{s.game}, cp{s.controller};
    checkpoint_validate_fields(pm, manager, manager_fields); pm.end();
    checkpoint_validate_fields(pg, game, game_fields); pg.end();
    if (cp.text().empty()) throw std::runtime_error("missing checkpoint controller identity");
    (void)cp.text();
    checkpoint_validate_fields(cp, pc, controller_fields);
    checkpoint_validate_fields(cp, pawn, pawn_progress);
    (void)read_wonderland_permissions(cp);
    std::unordered_set<std::string> actors;
    for (const auto& row : s.actors) {
        auto* type = lk.find_class(row.type);
        if (row.path.empty() || !actors.insert(row.path).second || !type || !type->cdo)
            throw std::runtime_error("invalid checkpoint actor identity");
        auto* fn = vm.find_function(type->cdo, names().make("ApplyCheckpointRecord"), true);
        auto* p = fn ? record_parm(fn) : nullptr;
        CheckpointReader r{row.data};
        checkpoint_validate_property(r, p);
        r.end();
    }
    CheckpointReader k{s.kismet};
    (void)read_boot_order(k, s.map);
    (void)k.count(INT32_MAX - 1);
    uint64_t time = k.word();
    time |= uint64_t(k.word()) << 32;
    double seconds;
    std::memcpy(&seconds, &time, sizeof seconds);
    if (!std::isfinite(seconds) || seconds < 0) throw std::runtime_error("invalid checkpoint clock");
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(k.real())) throw std::runtime_error("invalid checkpoint pose");
    for (int i = 0; i < 3; ++i) (void)k.word();
    (void)k.text();
    for (int i = 0; i < 2; ++i)
        for (auto n = k.count(8192); n; --n) (void)k.text();
    (void)k.text();
    checkpoint_validate_fields(k, pawn, pawn_motion);
    checkpoint_validate_fields(k, pc, controller_motion);
    for (auto n = k.count(1024); n; --n) {
        (void)k.text();
        if (k.byte() > 1 || k.byte() > 1) throw std::runtime_error("invalid streaming request");
    }
    Kismet::checkpoint_validate(lk, k.blob());
    k.end();
}

ChapterProgress capture_chapter_progress(World& w, const GameStartup& game) {
    auto* controller = game.player_controller;
    auto* pawn = w.get_object(controller, "Pawn");
    if (!controller || !pawn) return {};
    CheckpointWriter pg, pc;
    checkpoint_write_fields(pg, game.game, game_fields);
    const auto levels = persisted_weapon_levels(w, controller, pawn);
    checkpoint_write_fields(pc, controller, controller_fields, "WeaponLevel",
                            reinterpret_cast<const uint8_t*>(levels.data()));
    checkpoint_write_fields(pc, pawn, pawn_progress);
    write_wonderland_permissions(pc, w, pawn);
    return {std::move(pg.bytes), std::move(pc.bytes)};
}

void apply_chapter_progress(World& w, const GameStartup& game, const ChapterProgress& progress) {
    auto* controller = game.player_controller;
    auto* pawn = w.get_object(controller, "Pawn");
    if (!controller || !pawn || progress.controller.empty()) return;
    const auto resolve = [&](const std::string& path) { return w.linker().find(path); };
    CheckpointReader pg{progress.game}, pc{progress.controller};
    // The destination GameInfo has already created its pawn. Do not apply a
    // stale archetype identifier to it. SwitchLand owns any later replacement.
    const auto archetype = w.get_byte(game.game, "AliceArcheTypeID");
    checkpoint_read_fields(pg, game.game, game_fields, resolve);
    w.set_byte(game.game, "AliceArcheTypeID", archetype);
    pg.end();
    checkpoint_read_fields(pc, controller, controller_fields, resolve);
    checkpoint_read_fields(pc, pawn, pawn_progress, resolve);
    apply_wonderland_permissions(w, pawn, read_wonderland_permissions(pc));
    w.event(game.game, "PostApplyPersistentData");
    w.event(controller, "PostApplyPersistentData");
}

void checkpoint_apply_game(World& w, Object* game, const CheckpointSnapshot& s) {
    const auto resolve = [&](const std::string& path) { return w.linker().find(path); };
    CheckpointReader pm{s.manager}, pg{s.game};
    auto* manager = w.get_object(game, "MyCheckPointManager");
    checkpoint_read_fields(pm, manager, manager_fields, resolve);
    if (const auto* p = w.prop_of(manager, "AliceChapterLockState");
        p && p->pk == PropKind::Int && p->array_dim == int(s.chapter_locks.size()))
        std::memcpy(manager->props + p->offset, s.chapter_locks.data(), sizeof s.chapter_locks);
    pm.end();
    checkpoint_read_fields(pg, game, game_fields, resolve);
    pg.end();
    w.event(game, "PostApplyPersistentData");
}

int checkpoint_apply(World& w, Streaming* stream, const GameStartup& game, const CheckpointSnapshot& s,
                     const CheckpointStore::Log& log) {
    auto* controller = game.player_controller;
    auto* pawn = game.pawn;
    if (!controller || !pawn) throw std::runtime_error("checkpoint load could not create the local player");
    CheckpointReader pc{s.controller};
    const auto controller_path = pc.text(), pawn_path = pc.text();
    std::unordered_map<std::string, Object*> actors;
    for (auto* a : w.actors()) if (w.is_live(a)) actors.emplace(a->path(), a);
    actors[controller_path] = controller;
    if (!pawn_path.empty()) actors[pawn_path] = pawn;
    const auto resolve = [&](const std::string& path) -> Object* {
        const auto it = actors.find(path);
        if (it != actors.end()) return w.is_live(it->second) ? it->second : nullptr;
        auto* obj = w.linker().find(path);
        if (obj && obj->is_a(w.actor_class()) && !w.is_live(obj)) return nullptr;
        return obj;
    };

    checkpoint_read_fields(pc, controller, controller_fields, resolve);
    checkpoint_read_fields(pc, pawn, pawn_progress, resolve);
    const auto permissions = read_wonderland_permissions(pc);
    // A pawnless capture writes an empty identity and placeholder false bytes.
    if (!pawn_path.empty()) apply_wonderland_permissions(w, pawn, permissions);
    w.event(controller, "PostApplyPersistentData");
    if (log) log("checkpoint persistent progression applied");

    // Reconcile against the live, settled streaming actor set.
    const auto before = w.actors();
    size_t destroyed = 0, applied = 0, skipped = 0;
    for (auto* a : before)
        if (a != pawn && a != controller && in_class_list(w, a, "ActorClassesToDestroy") &&
            !in_class_list(w, a, "ActorClassesNotToDestroy") && w.destroy(a)) ++destroyed;
    w.event(checkpoint_default(w), "PreLoadCheckpoint");
    Vec3 safe_location = s.location;
    Rot3 safe_rotation = w.get_rot(pawn, "Rotation");
    for (const auto& row : s.actors) {
        auto it = actors.find(row.path);
        Object* a = it == actors.end() ? nullptr : it->second;
        if (a && (!w.is_live(a) || a->cls->path() != row.type)) a = nullptr;
        if (!a) {
            auto* cls = w.linker().find_class(row.type);
            auto* package_actor = w.linker().find(row.path);
            // Do not relocate cooked actors belonging to an unavailable
            // streamed level into the persistent level.
            const auto delimiter = row.path.rfind('.');
            if (cls && !package_actor && delimiter != std::string::npos &&
                row.path.substr(0, delimiter) == w.world_info()->outer->path()) {
                Object candidate;
                candidate.cls = cls;
                if (in_class_list(w, &candidate, "ActorClassesToRecord")) {
                    a = w.spawn(cls, nullptr, Name{}, {}, {}, nullptr, nullptr);
                    if (a) {
                        a->name = names().make_split(row.path.substr(delimiter + 1));
                        actors[row.path] = a;
                    }
                }
            }
        }
        if (!a || !in_class_list(w, a, "ActorClassesToRecord")) { ++skipped; continue; }
        const bool ok = w.event_parms(a, "ApplyCheckpointRecord", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = record_parm(fn)) {
                CheckpointReader r{row.data};
                checkpoint_read_property(r, p, parms + p->offset, resolve);
                r.end();
                if (a == controller) {
                    const auto* rec = prop_struct_type(p);
                    if (auto* field = rec->find_prop(names().make("Location")))
                        std::memcpy(&safe_location, parms + p->offset + field->offset, sizeof safe_location);
                    if (auto* field = rec->find_prop(names().make("Rotation")))
                        std::memcpy(&safe_rotation, parms + p->offset + field->offset, sizeof safe_rotation);
                }
            }
        });
        if (ok) ++applied;
        else ++skipped;
    }

    CheckpointReader k{s.kismet};
    (void)read_boot_order(k, s.map);
    const int frame = int(k.count(INT32_MAX - 1));
    uint64_t time = k.word();
    time |= uint64_t(k.word()) << 32;
    double seconds;
    std::memcpy(&seconds, &time, sizeof seconds);
    if (!std::isfinite(seconds) || seconds < 0) throw std::runtime_error("invalid checkpoint clock");
    w.restore_checkpoint_clock(frame, seconds);
    const Vec3 captured_pos{k.real(), k.real(), k.real()};
    const Rot3 captured_rot{int32_t(k.word()), int32_t(k.word()), int32_t(k.word())};
    const bool same_pose = !pawn_path.empty() &&
        captured_pos.x == safe_location.x && captured_pos.y == safe_location.y &&
        captured_pos.z == safe_location.z && captured_rot.pitch == safe_rotation.pitch &&
        captured_rot.yaw == safe_rotation.yaw && captured_rot.roll == safe_rotation.roll;
    const auto base = k.text();
    PawnContacts contacts;
    auto read_contacts = [&](auto& out) {
        for (auto n = k.count(8192); n; --n)
            if (auto* object = resolve(k.text())) out.push_back(object);
    };
    read_contacts(contacts.touching);
    read_contacts(contacts.volumes);
    contacts.physics_volume = resolve(k.text());
    w.set_bool(pawn, "bDesiredRotationSet", false);
    checkpoint_read_fields(k, same_pose ? pawn : nullptr, pawn_motion, resolve);
    checkpoint_read_fields(k, same_pose ? controller : nullptr, controller_motion, resolve);
    if (!same_pose) {
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Acceleration", {});
        w.set_vec(pawn, "Floor", {});
        w.set_byte(pawn, "Physics", 2); // PHYS_Falling settles at the new location
        w.set_rot(pawn, "DesiredRotation", safe_rotation);
        w.set_rot(controller, "Rotation", safe_rotation);
        contacts = {};
    }

    std::vector<CheckpointLevelState> requests;
    for (auto n = k.count(1024); n; --n)
        requests.push_back({k.text(), k.byte() != 0, k.byte() != 0});
    auto graph = k.blob();
    k.end();
    if (stream) stream->end_checkpoint_restore(requests);

    if (auto* sequence = w.kismet(); sequence && !graph.empty()) {
        sequence->checkpoint_restore(graph, resolve);
        sequence->checkpoint_post_load();
    }
    w.event(game.game, "PostLoadCheckpoint");
    w.event(checkpoint_default(w), "PostLoadCheckpoint");
    if (!s.cue.empty())
        if (auto* audio = audio_instance(); audio && audio->owns_world(w))
            audio->restore_checkpoint_music(w.linker().find(s.cue));
    // Cooked AliceCheckpoint.PostLoadCheckpoint performs this safe-location
    // move. Do not snap to the startup PlayerStart floor after it.
    w.set_vec(pawn, "Location", safe_location);
    w.set_rot(pawn, "Rotation", safe_rotation);
    auto* restored_base = same_pose && !base.empty() ? resolve(base) : nullptr;
    if (restored_base && !restored_base->is_a(w.actor_class())) restored_base = nullptr;
    update_actor_base(w, pawn, restored_base);
    restore_actor_contacts(w, pawn, contacts);
    if (log) log("checkpoint restored " + s.map + " f" + std::to_string(frame) + " actors " +
                 std::to_string(applied) + " skipped " + std::to_string(skipped) + " destroyed " +
                 std::to_string(destroyed));
    return frame;
}

} // namespace amr
