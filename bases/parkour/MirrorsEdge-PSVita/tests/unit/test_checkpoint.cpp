#include "core/checkpoint.h"
#include "core/checkpoint_reflection.h"
#include "core/checkpoint_runtime.h"
#include "core/game.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/names.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/player.h"
#include "core/props.h"
#include "core/world.h"
#include "core/streaming.h"
#include "test.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <map>
#include <fstream>
#include <thread>
#include <unistd.h>

using namespace amr;

namespace {

std::vector<std::pair<std::string, int32_t>> rebuilt_weapons;
void record_weapon_rebuild(Vm& vm, Frame& frame, Object*, uint8_t*) {
    auto* weapon = vm.get_object(frame);
    const auto level = vm.get_int(frame);
    vm.finish(frame);
    rebuilt_weapons.emplace_back(weapon ? weapon->path() : "", level);
}

CheckpointSnapshot snapshot() {
    CheckpointSnapshot s;
    s.map = "Chapter1_W1_P";
    s.date[0] = 2026;
    s.date[1] = 12;
    s.date[2] = 2;
    s.date[3] = 42;
    s.location = {-150300.f, -87900.f, -131050.f};
    s.levels = {{"VoT_05", true, true}, {"VoT_06", true, false}, {"Undiscovered", false, false}};
    s.actors = {{"Chapter1_W1_P.TheWorld.PersistentLevel.Trigger_9", "Engine.Trigger", {1, 2, 3}}};
    s.manager = {1};
    s.game = {2};
    s.controller = {3};
    s.chapter_locks[69] = 7;
    s.kismet = {123, 42};
    s.cue = "Music.Cue";
    return s;
}

uint32_t crc32(const CheckpointBytes& data) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < data.size(); ++i) {
        crc ^= i >= 20 && i < 24 ? 0 : data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

} // namespace

TEST(checkpoint_persistent_chapter_identifier_is_not_a_package_path) {
    for (const char* map : {"Chapter2_W2_P", "Chapter2_W3_P", "Chapter3_L1_P"})
        CHECK(checkpoint_supported_map(map));
    for (const char* map : {"AliceEntry", "Chapter2_W0_P", "Chapter2_W2_Cin_232",
                            "Chapter2_W2_P.upk", "../Chapter2_W2_P", "Chapter2/W2_P", "Chapter2_W"})
        CHECK(!checkpoint_supported_map(map));
}

TEST(checkpoint_tv0029_prefix_snapshot_version_and_crc) {
    const auto src = snapshot();
    const auto bytes = encode_checkpoint(src);
    CHECK_EQ(kCheckpointOffset, size_t(102400));
    CheckpointReader header{bytes};
    CHECK_EQ(header.word(), 49u);
    CHECK_EQ(header.word(), 61967u);
    CHECK_EQ(header.word(), 0x43524d41u); // AMRC
    CHECK_EQ(header.word(), 3u);
    CheckpointReader tail{bytes, kCheckpointOffset};
    CHECK_EQ(tail.word(), 3u);
    CHECK_EQ(tail.word(), 61967u);
    CHECK(tail.text() == src.map);
    CHECK_EQ(tail.byte(), 1);
    for (auto v : src.date) CHECK_EQ(tail.word(), v);
    CHECK_EQ(tail.real(), src.location.x);
    CHECK_EQ(tail.real(), src.location.y);
    CHECK_EQ(tail.real(), src.location.z);
    CHECK_EQ(tail.word(), 3u);
    for (const auto& l : src.levels) {
        CHECK(tail.text() == l.name);
        CHECK_EQ(tail.byte(), l.load);
        CHECK_EQ(tail.byte(), l.visible);
    }
    CHECK_EQ(tail.word(), 1u);
    CHECK(tail.text() == src.actors[0].path);
    CHECK(tail.text() == src.actors[0].type);
    CHECK(tail.blob() == src.actors[0].data);
    CHECK(tail.blob() == src.kismet);
    CHECK_EQ(tail.word(), 1u);
    CHECK(tail.text() == src.cue);
    tail.end();

    CheckpointSnapshot dst;
    std::string err;
    CHECK(decode_checkpoint(bytes, dst, err));
    CHECK(encode_checkpoint(dst) == bytes);

    for (auto version : {2, 3, 4}) {
        auto wrong = bytes;
        wrong[kCheckpointOffset] = uint8_t(version);
        const auto crc = crc32(wrong);
        for (unsigned i = 0; i < 4; ++i) wrong[20 + i] = uint8_t(crc >> (8 * i));
        CHECK_EQ(decode_checkpoint(wrong, dst, err), version == 3);
    }
    auto legacy = bytes;
    legacy[12] = 2;
    const auto legacy_crc = crc32(legacy);
    for (unsigned i = 0; i < 4; ++i) legacy[20 + i] = uint8_t(legacy_crc >> (8 * i));
    CHECK(!decode_checkpoint(legacy, dst, err));
    CHECK(err == "unsupported checkpoint header");
    auto wrong = bytes;
    wrong.back() ^= 1;
    CHECK(!decode_checkpoint(wrong, dst, err));
    wrong.pop_back();
    CHECK(!decode_checkpoint(wrong, dst, err));
    CHECK(encode_checkpoint(dst) == bytes);
}

TEST(checkpoint_tv0029_streaming_name_and_finished_gates) {
    StreamingState stream;
    stream.add_level("VoT_06", "VoT_06");
    stream.add_level("VoT_05", "VoT_05");
    stream.add_level("Other", "Other", true);
    for (const auto& l : snapshot().levels) stream.checkpoint_request(l);
    CHECK(stream.wants_loaded("VoT_05") && stream.wants_visible("VoT_05"));
    CHECK(stream.wants_loaded("VoT_06") && !stream.wants_visible("VoT_06"));
    CHECK(stream.wants_loaded("Other") && stream.wants_visible("Other"));
    CHECK(!stream.find("Undiscovered"));

    CHECK(!checkpoint_can_finish(0, 20.f, 20.f, 0));
    CHECK(checkpoint_can_finish(0, 20.f, 20.01f, 0));
    CHECK(!checkpoint_can_finish(3, 20.f, 21.f, 0));
    CHECK(!checkpoint_can_finish(4, 20.f, 21.f, 0));
    CHECK(checkpoint_can_finish(5, 20.f, 21.f, 0));
    CHECK(!checkpoint_can_finish(5, 20.f, 21.f, 1));
}

namespace {
struct SaveDirectory {
    std::string path = (std::filesystem::temp_directory_path() / "amr-save-XXXXXX").string();
    SaveDirectory() {
        if (!mkdtemp(path.data())) throw std::runtime_error("cannot create checkpoint fixture");
    }
    ~SaveDirectory() { std::error_code ec; std::filesystem::remove_all(path, ec); }
};
} // namespace

TEST(checkpoint_worker_atomically_replaces_slot_and_ignores_temp_files) {
    SaveDirectory dir;
    const auto& temp = dir.path;
    const auto path = temp + "/" + kCheckpointFilename;
    std::ofstream(path + ".tmp", std::ios::binary).put('x');
    CheckpointSnapshot found;
    std::string why, log;
    CHECK(!read_checkpoint(temp, found, why));
    for (unsigned i = 0; i < 2; ++i) {
        auto s = snapshot();
        s.chapter_locks[0] = i + 1;
        CheckpointStore store(temp);
        store.submit(s);
        store.drain([&](const std::string& line) { log = line; });
        CHECK(log.find("checkpoint write OK ") == 0);
        CHECK(read_checkpoint(temp, found, why));
        CHECK(encode_checkpoint(s) == encode_checkpoint(found));
    }
    std::filesystem::copy_file(path, path + ".bak");
    std::ofstream(path, std::ios::binary | std::ios::trunc).put('x');
    CHECK(read_checkpoint(temp, found, why));
    CHECK_EQ(found.chapter_locks[0], 2u);
}

TEST(checkpoint_worker_reports_failed_publish_and_preserves_backup) {
    SaveDirectory dir;
    const auto& temp = dir.path;
    const auto path = temp + "/" + kCheckpointFilename;
    const auto bytes = encode_checkpoint(snapshot());
    std::ofstream(path + ".bak", std::ios::binary).write(
        reinterpret_cast<const char*>(bytes.data()), bytes.size());
    // A directory at the slot blocks the real host rename after a full write.
    CHECK(std::filesystem::create_directory(path));
    std::string log, why;
    CheckpointStore store(temp);
    auto newer = snapshot();
    ++newer.difficulty;
    store.submit(newer);
    store.drain([&](const std::string& line) { log = line; });
    CHECK(!store.report({}));
    CHECK(log.find("checkpoint write FAILED " + std::to_string(bytes.size()) + " bytes ") == 0);
    CHECK(log.find("stage=rename-primary rc=0x") != std::string::npos);
    CHECK(std::filesystem::is_directory(path));
    for (const auto& entry : std::filesystem::directory_iterator(temp))
        CHECK(entry.path() == path || entry.path() == path + ".bak");
    CheckpointSnapshot found;
    CHECK(read_checkpoint(temp, found, why));
    CHECK(encode_checkpoint(found) == bytes);
}

TEST(checkpoint_worker_reports_success_and_failure_between_polls) {
    SaveDirectory dir;
    CheckpointStore store(dir.path);
    // Observe both renames without consuming the receipts. Before the worker
    // picks a job up, a newer submission may legitimately replace it.
    const auto path = dir.path + "/" + kCheckpointFilename;
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (int i = 0; i < 2; ++i) {
        store.submit(snapshot());
        while (!std::filesystem::exists(path) && std::chrono::steady_clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(std::filesystem::exists(path));
        if (!i) std::filesystem::rename(path, path + ".bak");
    }
    auto invalid = snapshot();
    invalid.map.clear();
    store.submit(invalid);
    std::vector<std::string> log;
    store.drain([&](const std::string& line) { log.push_back(line); });
    CHECK_EQ(log.size(), size_t(2));
    if (log.size() != 2) return;
    CHECK(log[0].find("checkpoint write OK ") == 0);
    CHECK(log[0].find(" count=2") != std::string::npos);
    CHECK(log[1].find("checkpoint write FAILED") == 0);
    CHECK(store.report([&](const std::string&) { CHECK(false); }));
}

TEST(checkpoint_temp_write_closes_once_and_reports_short_write_sync_and_close_faults) {
    const CheckpointBytes bytes{1, 2, 3, 4, 5};
    const int sync_error = int(0x80020002u);
    for (const std::string fault : {"none", "full", "zero", "sync", "close", "sync+close"}) {
        CheckpointBytes data;
        int syncs = 0, closes = 0;
        const CheckpointWriteOps file{
            [&](const uint8_t* src, size_t remaining) {
                CHECK(src == bytes.data() + data.size());
                CHECK_EQ(remaining, bytes.size() - data.size());
                if (!data.empty() && fault == "full") return -ENOSPC;
                if (!data.empty() && fault == "zero") return 0;
                const int n = int(std::min<size_t>(remaining, 2));
                data.insert(data.end(), src, src + n);
                return n;
            },
            [&] {
                ++syncs;
                CHECK(data == bytes);
                CHECK_EQ(closes, 0);
                return fault == "sync" || fault == "sync+close" ? sync_error : 0;
            },
            [&] { ++closes; return fault == "close" || fault == "sync+close" ? -EIO : 0; }
        };
        std::string error = "stale";
        CHECK_EQ(checkpoint_write_temp(bytes, file, error), fault == "none");
        CHECK_EQ(error.empty(), fault == "none");
        CHECK_EQ(closes, 1);
        const bool short_write = fault == "full" || fault == "zero";
        CHECK_EQ(syncs, short_write ? 0 : 1);
        if (short_write) {
            CHECK(error.find("stage=write-temp ") == 0);
            CHECK(error.find(" written=2") != std::string::npos);
        }
        if (fault == "sync" || fault == "sync+close")
            CHECK(error.find("stage=sync-fd rc=0x80020002") == 0);
        if (fault == "close" || fault == "sync+close")
            CHECK(error.find("stage=close-temp ") != std::string::npos);
    }
}

TEST(checkpoint_tv0029_cooked_controller_and_encounter_filters) {
    const char* configured = std::getenv("AMR_PACKAGE_DIR");
    const std::string dir = configured ? configured :
        std::string(AMR_SOURCE_DIR) + "/../../packages";
    if (!std::filesystem::exists(dir + "/AliceGame.upk")) {
        amrtest::skip("checkpoint controller needs the AliceGame packages");
        return;
    }
    Linker linker;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                             "AliceGame", "Chapter1_L1_P"}) {
        auto pkg = Package::load_file(dir + "/" + name + ".upk", &error);
        CHECK(pkg != nullptr);
        if (!pkg) return;
        linker.add_package(std::move(pkg));
    }
    if (std::filesystem::exists(dir + "/Chapter1_W2_P.upk")) {
        auto w2 = Package::load_file(dir + "/Chapter1_W2_P.upk", &error);
        CHECK(w2 != nullptr);
        if (w2) linker.add_package(std::move(w2));
    }
    linker.link();
    InstanceStats instances;
    instantiate_all(linker, &instances);
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.register_natives();
    register_engine_actor_natives(vm, world);
    register_checkpoint_natives(vm);
    CHECK(world.adopt_levels({"Chapter1_L1_P"}, &error));
    auto make = [&](const char* type, const char* name) {
        return vm.new_object(linker.find_class(type), world.world_info()->outer, names().make(name));
    };
    auto* player = world.spawn(linker.find_class("AliceGame.AlicePlayerController"),
                               nullptr, {}, {}, {}, nullptr, &error);
    auto* player_pawn = make("AliceGame.AlicePawn", "CheckpointFixturePawn");
    auto* game = make("AliceGame.AliceGameInfo", "CheckpointFixtureGame");
    auto* manager = make("AliceGame.AliceCheckPointManager", "CheckpointFixtureManager");
    CHECK(player && player_pawn && game && manager);
    world.set_object(player, "WorldInfo", world.world_info());
    world.set_object(player_pawn, "WorldInfo", world.world_info());
    world.set_object(player, "Pawn", player_pawn);
    world.set_object(player, "MyAlicePawn", player_pawn);
    world.set_object(world.world_info(), "Game", game);
    world.set_object(game, "MyCheckPointManager", manager);
    world.set_byte(game, "AliceArcheTypeID", 1);

    const auto set_health = [&](int32_t value) {
        auto* p = world.prop_of(player_pawn, "Health");
        std::memcpy(player_pawn->props + p->offset, &value, sizeof value);
    };
    const auto health = [&]() {
        int32_t result;
        auto* p = world.prop_of(player_pawn, "Health");
        std::memcpy(&result, player_pawn->props + p->offset, sizeof result);
        return result;
    };
    const Vec3 safe{-150246.875f, -88005.9375f, -131047.578125f};
    const Rot3 safe_rot{0, 32768, 0};
    for (bool use_safe : {true, false}) {
        const Vec3 loc = use_safe ? Vec3{-150300, -87900, -131050} : Vec3{10, 20, 30};
        const Rot3 rot = use_safe ? Rot3{0, 12000, 0} : Rot3{10, 8192, 0};
        const int h = use_safe ? 19 : 40;
        world.set_bool(manager, "bHaveSafeSaveLocation", use_safe);
        world.set_vec(manager, "SafeSaveLocation", safe);
        world.set_rot(manager, "SafeSaveRotation", safe_rot);
        world.set_vec(player_pawn, "Location", loc);
        world.set_rot(player_pawn, "Rotation", rot);
        set_health(h);
        CHECK(world.event_parms(player, "CreateCheckpointRecord", {}, [&](Function* fn, const uint8_t* v) {
            const auto* p = fn->find_prop(names().make("Record"));
            CheckpointWriter w;
            checkpoint_write_property(w, p, v + p->offset);
            CheckpointReader r{w.bytes};
            const auto xyz = use_safe ? safe : loc;
            const auto orientation = use_safe ? safe_rot : rot;
            CHECK_EQ(r.real(), xyz.x); CHECK_EQ(r.real(), xyz.y); CHECK_EQ(r.real(), xyz.z);
            CHECK_EQ(int32_t(r.word()), orientation.pitch);
            CHECK_EQ(int32_t(r.word()), orientation.yaw);
            CHECK_EQ(int32_t(r.word()), orientation.roll);
            CHECK_EQ(int32_t(r.word()), h);
            CHECK_EQ(r.word(), 0u); // Objectives
            CHECK_EQ(r.byte(), 1);
            CHECK_EQ(r.byte(), 0);
            r.end();
        }));
        CHECK(!world.get_bool(manager, "bHaveSafeSaveLocation"));
    }
    for (int32_t saved : {0, 19, 24, 40}) {
        set_health(99);
        world.event_parms(player, "ApplyCheckpointRecord", [&](Function* fn, uint8_t* v) {
            auto* p = fn->find_prop(names().make("Record"));
            const auto* h = prop_struct_type(p)->find_prop(names().make("Health"));
            std::memcpy(v + p->offset + h->offset, &saved, sizeof saved);
        });
        CHECK_EQ(health(), std::max(24, saved));
    }

    auto* slots = world.prop_of(player, "WeaponLevel");
    CHECK(slots && slots->array_dim == 4);
    if (slots) {
        const int32_t levels[] = {1, 0, 0, 2};
        std::memcpy(player->props + slots->offset, levels, sizeof levels);
        auto* add = vm.find_function(player, names().make("AddNewAliceWeapon"));
        CHECK(add != nullptr);
        if (add) {
            // Observe the cooked post-apply routine's calls without needing
            // an inventory manager or weapon packages in this synthetic PC.
            const auto flags = add->func_flags;
            add->func_flags |= FUNC_Native;
            CHECK(vm.register_native(add->path(), record_weapon_rebuild));
            rebuilt_weapons.clear();
            CHECK(world.event(player, "ResetWeaponCurrentWeaponLevel"));
            const std::vector<std::pair<std::string, int32_t>> expected = {
                {"AliceGame.VorpalBlade", 1}, {"AliceGame.EyeStaff", 2}};
            CHECK(rebuilt_weapons == expected);
            add->func_flags = flags;
        }
    }

    if (auto* cp = linker.find("Chapter1_W2_P.TheWorld.PersistentLevel.Main_Sequence."
                               "Checkpoints.SeqAct_Checkpoint_7")) {
        // TV-0029's two-second delay is on the remote event's output pin,
        // not an offset added to the checkpoint's state machine.
        auto* remote = linker.resolve(cp->package, 689);
        CHECK_EQ(cp->export_index + 1, 534);
        CHECK(remote && names().str(world.get_name(remote, "EventName")) == "Smelt02HCombatDone");
        auto* outputs = world.prop_of(remote, "OutputLinks");
        CHECK(outputs != nullptr);
        if (outputs) {
            const auto& arr = *reinterpret_cast<const ScriptArray*>(remote->props + outputs->offset);
            const auto* type = prop_struct_type(prop_inner(outputs));
            auto* delay = type->find_prop(names().make("ActivateDelay"));
            auto* links = type->find_prop(names().make("Links"));
            CHECK(arr.num >= 1 && delay && links);
            if (arr.num >= 1 && delay && links) {
                const auto* data = static_cast<const uint8_t*>(arr.data);
                float secs = 0;
                std::memcpy(&secs, data + delay->offset, 4);
                CHECK_EQ(secs, 2.f);
                const auto& pins = *reinterpret_cast<const ScriptArray*>(data + links->offset);
                const auto* pin = prop_struct_type(prop_inner(links));
                auto* linked = pin->find_prop(names().make("LinkedOp"));
                auto* input = pin->find_prop(names().make("InputLinkIdx"));
                CHECK(pins.num >= 1 && linked && input);
                if (pins.num >= 1 && linked && input) {
                    const auto* edge = static_cast<const uint8_t*>(pins.data);
                    Object* target = nullptr;
                    int32_t index = -1;
                    std::memcpy(&target, edge + linked->offset, sizeof target);
                    std::memcpy(&index, edge + input->offset, 4);
                    CHECK(target == cp);
                    CHECK_EQ(index, 0);
                }
            }
        }
    }

    auto* defaults = linker.find_class("AliceGame.AliceCheckpoint")->cdo;
    const auto contains = [&](const char* field, const char* cls) {
        auto* p = world.prop_of(defaults, field);
        const auto& arr = *reinterpret_cast<const ScriptArray*>(defaults->props + p->offset);
        const auto* classes = static_cast<Object* const*>(arr.data);
        return std::find(classes, classes + arr.num, linker.find_class(cls)) != classes + arr.num;
    };
    for (const auto* cls : {"AliceGame.AlicePlayerController", "Engine.LevelStreamingVolume"}) {
        CHECK(contains("ActorClassesToRecord", cls));
        CHECK(!contains("ActorClassesToDestroy", cls));
    }
    for (const auto* cls : {"AliceGame.AliceGameKynapsePawn", "AliceGame.AliceGameKynapseAIController",
                             "AliceGame.AliceClonePawn", "AliceGame.AliceXPPickupFactory"}) {
        CHECK(!contains("ActorClassesToRecord", cls));
        CHECK(contains("ActorClassesToDestroy", cls));
    }

    auto spawn = [&](const char* type, const char* name) {
        auto* actor = world.spawn(linker.find_class(type), nullptr, {}, {}, {}, nullptr, &error);
        if (actor) actor->name = names().make(name);
        return actor;
    };
    actor_collision_reset();
    actor_collision_bind(linker);
    struct CollisionCleanup { ~CollisionCleanup() { actor_collision_reset(); } } collision_cleanup;
    auto* trigger = spawn("Engine.Trigger", "CheckpointFixtureTrigger");
    auto* volume = spawn("Engine.PhysicsVolume", "CheckpointFixtureVolume");
    Object* deleted = nullptr;
    for (auto* a : world.actors()) {
        if (a->package && trigger && a->is_a(trigger->cls) && linker.find(a->path()) == a) {
            deleted = a; // cooked export is still found by path once marked deleted
            break;
        }
    }
    CHECK(trigger != nullptr);
    if (trigger) {
        PawnContacts saved;
        saved.touching.push_back(trigger);
        restore_actor_contacts(world, player_pawn, saved);
        const auto contacts = actor_contacts(world, player_pawn);
        CHECK_EQ(contacts.touching.size(), size_t(1));
        auto contains_object = [&](Object* owner, const char* field, Object* wanted) {
            const auto* p = world.prop_of(owner, field);
            if (!p) return false;
            const auto* arr = reinterpret_cast<const ScriptArray*>(owner->props + p->offset);
            const auto* objects = static_cast<Object* const*>(arr->data);
            for (int i = 0; objects && i < arr->num; ++i) if (objects[i] == wanted) return true;
            return false;
        };
        CHECK(contains_object(player_pawn, "Touching", trigger));
        CHECK(contains_object(trigger, "Touching", player_pawn));
        CHECK(update_actor_base(world, player_pawn, trigger));
        CHECK(contains_object(trigger, "Attached", player_pawn));
        CHECK(update_actor_base(world, player_pawn, nullptr));
        CHECK(!contains_object(trigger, "Attached", player_pawn));
        restore_actor_contacts(world, player_pawn, {});
        CHECK(!contains_object(trigger, "Touching", player_pawn));
    }

    LocalPlayer local(world, vm);
    const bool created = local.create(player, &error);
    CHECK(created);
    if (created) {
        std::string dir = (std::filesystem::temp_directory_path() / "amr-no-pawn-XXXXXX").string();
        if (mkdtemp(dir.data())) {
            world.set_object(player, "Pawn", nullptr);
            world.set_vec(player, "Location", {1.f, 2.f, 3.f});
            const auto save = [&] {
                CheckpointRuntime runtime(dir, nullptr, {}, "unit");
                CHECK(runtime.request(world, player));
                runtime.end_tick(world);
                runtime.drain();
            };
            save();
            CheckpointSnapshot result;
            CHECK(read_checkpoint(dir, result, error));
            CHECK_EQ(result.location.x, 1.f);
            CHECK_EQ(result.location.y, 2.f);
            CHECK_EQ(result.location.z, 3.f);
            CHECK(!result.controller.empty());
            if (!result.controller.empty()) {
                CheckpointReader controller{result.controller};
                CHECK(controller.text() == player->path());
                CHECK(controller.text().empty());
            }
            CHECK(volume && deleted);
            if (trigger && volume && deleted) {
                GameStartup startup;
                startup.game = game;
                startup.player_controller = player;
                startup.pawn = player_pawn;
                world.set_object(player, "Pawn", player_pawn);
                const Vec3 loc{100, 200, 300};
                const Rot3 rot{0, 2048, 0};
                for (bool relocated : {false, true}) {
                    world.set_vec(player_pawn, "Location", loc);
                    world.set_rot(player_pawn, "Rotation", rot);
                    world.set_vec(player_pawn, "Velocity", {10, 20, 30});
                    world.set_vec(player_pawn, "Acceleration", {40, 50, 60});
                    world.set_bool(manager, "bHaveSafeSaveLocation", relocated);
                    world.set_vec(manager, "SafeSaveLocation", safe);
                    world.set_rot(manager, "SafeSaveRotation", safe_rot);
                    update_actor_base(world, player_pawn, trigger);
                    CHECK(world.get_object(player_pawn, "Base") == trigger);
                    world.set_bool(deleted, "bDeleteMe", false);
                    restore_actor_contacts(world, player_pawn, {{trigger, deleted}, {volume}, volume});
                    save();
                    CheckpointSnapshot loaded;
                    const bool found = read_checkpoint(dir, loaded, error);
                    CHECK(found);
                    if (!found) break;
                    CHECK_EQ(loaded.location.x, loc.x); // save request sampled the pawn
                    CHECK(update_actor_base(world, player_pawn, nullptr));
                    restore_actor_contacts(world, player_pawn, {});
                    world.set_bool(deleted, "bDeleteMe", true);
                    CHECK(!world.is_live(deleted));
                    world.set_vec(player_pawn, "Velocity", {-1, -2, -3});
                    world.set_vec(player_pawn, "Acceleration", {-4, -5, -6});
                    checkpoint_apply(world, nullptr, startup, loaded, {});
                    CHECK_EQ(world.get_vec(player_pawn, "Location").x, relocated ? safe.x : loc.x);
                    CHECK_EQ(world.get_rot(player_pawn, "Rotation").yaw, relocated ? safe_rot.yaw : rot.yaw);
                    CHECK_EQ(world.get_vec(player_pawn, "Velocity").x, relocated ? 0.f : 10.f);
                    CHECK_EQ(world.get_vec(player_pawn, "Acceleration").x, relocated ? 0.f : 40.f);
                    CHECK(world.get_object(player_pawn, "Base") == (relocated ? nullptr : trigger));
                    const auto contacts = actor_contacts(world, player_pawn);
                    CHECK(contacts.touching == (relocated ? std::vector<Object*>{} : std::vector<Object*>{trigger}));
                    CHECK(contacts.volumes == (relocated ? std::vector<Object*>{} : std::vector<Object*>{volume}));
                    CHECK(contacts.physics_volume == (relocated ? nullptr : volume));
                }
            }
            std::filesystem::remove_all(dir);
        } else CHECK(false);
    }

}

TEST(checkpoint_tv0047_persistent_wonderland_permissions) {
    const char* configured = std::getenv("AMR_PACKAGE_DIR");
    const std::string packages = configured ? configured :
        std::string(AMR_SOURCE_DIR) + "/../../packages";
    if (!std::filesystem::exists(packages + "/AliceGame.upk")) {
        amrtest::skip("Wonderland permission checks need the AliceGame packages");
        return;
    }
    Linker linker;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                             "AliceGame", "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"}) {
        auto pkg = Package::load_file(packages + "/" + name + ".upk", &error);
        CHECK(pkg != nullptr);
        if (!pkg) return;
        linker.add_package(std::move(pkg));
    }
    linker.link();
    instantiate_all(linker, nullptr);
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.register_natives();
    register_engine_actor_natives(vm, world);
    register_checkpoint_natives(vm);
    if (!world.adopt_levels({"Chapter1_L1_P"}, &error)) { CHECK(false); return; }

    auto make = [&](const char* type, const char* name) {
        return vm.new_object(linker.find_class(type), world.world_info()->outer, names().make(name));
    };
    GameStartup startup;
    auto* player = startup.player_controller = world.spawn(
        linker.find_class("AliceGame.AlicePlayerController"), nullptr, {}, {}, {}, nullptr, &error);
    auto* pawn = startup.pawn = make("AliceGame.AlicePawn", "WonderlandPermissionPawn");
    auto* game = startup.game = make("AliceGame.AliceGameInfo", "WonderlandPermissionGame");
    auto* manager = make("AliceGame.AliceCheckPointManager", "WonderlandPermissionManager");
    CHECK(player && pawn && game && manager);
    if (!player || !pawn || !game || !manager) return;
    world.set_object(player, "WorldInfo", world.world_info());
    world.set_object(pawn, "WorldInfo", world.world_info());
    world.set_object(player, "Pawn", pawn);
    world.set_object(player, "MyAlicePawn", pawn);
    world.set_object(world.world_info(), "Game", game);
    world.set_object(game, "MyCheckPointManager", manager);
    world.set_byte(game, "AliceArcheTypeID", 1);

    LocalPlayer local(world, vm);
    if (!local.create(player, &error)) { CHECK(false); return; }
    std::string dir = (std::filesystem::temp_directory_path() / "amr-tv0047-XXXXXX").string();
    if (!mkdtemp(dir.data())) { CHECK(false); return; }
    struct Cleanup {
        std::string dir;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
    } cleanup{dir};

    // Independent wire-order oracle. Bits in a mask describe expected bytes,
    // not the archive representation. 0x213 has indices 1, 2, 5 and 10 set.
    const std::array<const char*, 15> order{
        "bCanDoubleJump", "bCanFloat", "bCanSprint", "bCanCombat", "bCanShrink", "bCanLockon",
        "bCanAiming", "bCanShowPath", "bCanShowCat", "bCanEnableSonar", "bCanClockBomb",
        "bCanHysteria", "bCanBlock", "bCanDeflect", "bCanDodge"
    };
    const auto key = [&](size_t i, bool backup) {
        return std::string(order[i]) + (backup ? "BackupWonderLand" : "");
    };
    for (size_t i = 0; i < order.size(); ++i)
        for (bool backup : {false, true}) {
            const auto* field = world.prop_of(pawn, key(i, backup).c_str());
            CHECK(field && field->pk == PropKind::Bool);
        }
    const auto set_mask = [&](Object* target, bool backup, unsigned mask) {
        for (size_t i = 0; i < order.size(); ++i)
            world.set_bool(target, key(i, backup).c_str(), (mask >> i) & 1);
    };
    const auto check_mask = [&](Object* target, bool backup, unsigned mask) {
        for (size_t i = 0; i < order.size(); ++i)
            CHECK_EQ(world.get_bool(target, key(i, backup).c_str()), (mask >> i) & 1);
    };
    const auto form = [&](Object* target, bool wonderland, bool london) {
        world.set_bool(target, "bArchetypeWonderLand", wonderland);
        world.set_bool(target, "bInLondon", london);
    };
    const auto save = [&] {
        CheckpointRuntime runtime(dir, nullptr, {}, "unit");
        CHECK(runtime.request(world, player));
        runtime.end_tick(world);
        runtime.drain();
        CheckpointSnapshot s;
        CHECK(read_checkpoint(dir, s, error));
        return s;
    };
    const auto check_bytes = [&](const CheckpointSnapshot& s, unsigned mask) {
        // Find the controller blob by walking the whole archive prefix.
        const auto archive = encode_checkpoint(s);
        CheckpointReader prefix{archive, 24};
        (void)prefix.text(); (void)prefix.text();
        (void)prefix.blob(); (void)prefix.blob();
        const auto controller = prefix.blob();
        CHECK(controller.size() >= order.size());
        if (controller.size() < order.size()) return;
        CheckpointReader r{controller, controller.size() - order.size()};
        for (size_t i = 0; i < order.size(); ++i) CHECK_EQ(r.byte(), (mask >> i) & 1);
        r.end();
        CHECK_EQ(prefix.word(), s.chapter_locks[0]);
        CHECK(prefix.pos < kCheckpointOffset);
    };
    const auto apply = [&](const CheckpointSnapshot& s, unsigned live, unsigned backup) {
        // The archetype gate shares a reflected bool word with permissions.
        const bool wonderland = world.get_bool(startup.pawn, "bArchetypeWonderLand");
        checkpoint_apply(world, nullptr, startup, s, {});
        CHECK_EQ(world.get_bool(startup.pawn, "bArchetypeWonderLand"), wonderland);
        check_mask(startup.pawn, false, live);
        check_mask(startup.pawn, true, backup);
    };

    constexpr unsigned earned = 0x213;
    // save-samples-live-abilities, with no acquired-name history.
    form(pawn, true, false);
    set_mask(pawn, false, earned);
    set_mask(pawn, true, 0);
    const auto w1 = save();
    check_bytes(w1, earned);
    check_mask(pawn, false, earned);
    check_mask(pawn, true, earned);

    // The London placement substitutes the cooked London template on a
    // Wonderland-spawned pawn. Its actual permission gate must follow suit.
    CheckpointStart london_start;
    london_start.prepared = true;
    CHECK(checkpoint_place_pawn(world, london_start, pawn, &error));
    CHECK(world.get_bool(pawn, "bInLondon"));
    CHECK(!world.get_bool(pawn, "bArchetypeWonderLand"));
    check_mask(pawn, true, earned);

    // save-other-form-keeps-backup / load-non-wonderland-keeps-live-form.
    // Exercise both London and non-London forms with the archetype flag clear.
    for (bool london : {true, false}) {
        form(pawn, false, london);
        set_mask(pawn, false, 0);
        const auto other = save();
        check_bytes(other, earned);
        check_mask(pawn, true, earned);
        check_mask(pawn, false, 0);
        set_mask(pawn, true, 0);
        apply(other, 0, earned);
    }

    // late-load-restores-earned-abilities, without any reliance on map/pose.
    // A London flag deliberately left set must not veto an actual W1 archetype.
    form(pawn, true, true);
    set_mask(pawn, false, 0);
    apply(w1, earned, earned);

    // load-cleared-values-overwrites-live (including a clear on SAVE).
    form(pawn, true, false);
    set_mask(pawn, false, 3);
    const auto cleared = save();
    check_bytes(cleared, 3);
    check_mask(pawn, true, 3);
    set_mask(pawn, false, earned);
    apply(cleared, 3, 3);

    // real-swap-uses-carried-backup: exercise the permission handoff through
    // storage into a new Wonderland pawn. The port has no actor-swap native.
    form(pawn, false, true);
    set_mask(pawn, false, 0);
    set_mask(pawn, true, earned);
    const auto carried = save();
    auto* next = make("AliceGame.AlicePawn", "WonderlandPermissionReplacement");
    CHECK(next != nullptr);
    if (!next) return;
    form(next, true, false);
    set_mask(next, false, 0);
    set_mask(next, true, 0);
    startup.pawn = next;
    world.set_object(player, "Pawn", next);
    world.set_object(player, "MyAlicePawn", next);
    world.set_object(next, "WorldInfo", world.world_info());
    apply(carried, earned, earned);
    check_mask(pawn, false, 0);

    // position-alone-does-not-infer-grant. Use the same placement helper as
    // w1_blade_approach and an acquired Shrink name, but no loaded archive.
    auto* history = world.prop_of(player, "AbilityGot");
    CHECK(history && history->pk == PropKind::Array && prop_inner(history) &&
          prop_inner(history)->pk == PropKind::Str);
    if (!history || history->pk != PropKind::Array || !prop_inner(history) ||
        prop_inner(history)->pk != PropKind::Str) return;
    auto& names_array = *reinterpret_cast<ScriptArray*>(player->props + history->offset);
    const std::string shrink = "Shrink";
    array_resize(names_array, 1, prop_element_stride(prop_inner(history)));
    str_set(*static_cast<ScriptArray*>(names_array.data), shrink);
    set_mask(next, false, 0);
    set_mask(next, true, 0);
    CheckpointStart marker;
    marker.prepared = true;
    marker.location = {-150246.875f, -88005.9375f, -131047.578125f};
    CHECK(w1_combat_checkpoint_place_pawn(world, marker, next, &error));
    CHECK_EQ(world.get_vec(next, "Location").x, marker.location.x);
    check_mask(next, false, 0);
    check_mask(next, true, 0);

    // Four bit planes give every byte a unique signature and exercise true
    // and false for each slot on both write and read, with history present.
    for (unsigned plane = 0; plane < 4; ++plane) {
        unsigned mask = 0;
        for (size_t i = 0; i < order.size(); ++i) mask |= (((i + 1) >> plane) & 1) << i;
        set_mask(next, false, mask);
        set_mask(next, true, mask ^ 0x7fff);
        const auto ordered = save();
        check_bytes(ordered, mask);
        CHECK_EQ(names_array.num, 1);
        set_mask(next, false, mask ^ 0x7fff);
        array_free(*static_cast<ScriptArray*>(names_array.data));
        array_resize(names_array, 0, prop_element_stride(prop_inner(history)));
        apply(ordered, mask, mask);
        CHECK_EQ(names_array.num, 1);
        CHECK(names_array.num == 1 && str_get(*static_cast<const ScriptArray*>(names_array.data)) == shrink);
    }

    checkpoint_validate_runtime(vm, cleared);
    for (int corruption : {0, 1, 2}) {
        auto broken = cleared;
        if (corruption == 0) broken.controller.pop_back();
        if (corruption == 1) broken.controller.back() = 2;
        if (corruption == 2) broken.controller.push_back(1);
        CheckpointSnapshot resealed;
        CHECK(decode_checkpoint(encode_checkpoint(broken), resealed, error));
        bool rejected = false;
        try {
            checkpoint_validate_runtime(vm, resealed);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        CHECK(rejected);
    }
}

namespace {
struct Rotation {
    std::map<std::string, int> files{{"slot", 1}, {"tmp", 2}};
    std::string fault, error;
    int syncs = 0;
    CheckpointRenameOps ops{
        [this](const std::string& p) {
            if (fault == (p == "slot" ? "stat-primary" : "stat-backup")) return -EIO;
            return int(files.count(p));
        },
        [this](const std::string& p) {
            return fault == "read-primary" ? -EIO : int(files.at(p) > 0);
        },
        [this](const std::string& p) {
            if (fault == (p == "slot" ? "remove-invalid" : "remove-backup")) return -EACCES;
            return files.erase(p) ? 0 : -ENOENT;
        },
        [this](const std::string& a, const std::string& b) {
            if (fault == (a == "tmp" ? "rename-primary" : "rename-backup")) return -EIO;
            if (files.count(b)) return -EEXIST;
            if (!files.count(a)) return -ENOENT;
            files[b] = files.at(a);
            files.erase(a);
            return 0;
        },
        [this] {
            ++syncs;
            return fault == (files.count("tmp") ? "sync-backup" : "sync-primary") ? -EIO : 0;
        }
    };
    bool commit() { return checkpoint_rotate("slot", "tmp", ops, error); }
};
} // namespace

TEST(checkpoint_rotation_handles_no_overwrite_rename_and_interrupted_commit) {
    Rotation r;
    CHECK_EQ(r.ops.rename("tmp", "slot"), -EEXIST); // old strategy loses the second save
    CHECK(r.commit());
    CHECK_EQ(r.files.at("slot"), 2);
    CHECK_EQ(r.files.at("slot.bak"), 1);
    CHECK_EQ(r.syncs, 2);
    r.files["tmp"] = 3;
    r.fault = "rename-primary";
    CHECK(!r.commit());
    CHECK(!r.files.count("slot"));
    CHECK_EQ(r.files.at("slot.bak"), 2);
    r.fault.clear();
    CHECK(r.commit());
    CHECK(r.error.empty());
    CHECK_EQ(r.files.at("slot"), 3);
    r.files["slot"] = 0;
    r.files["tmp"] = 4;
    CHECK(r.commit());
    CHECK_EQ(r.files.at("slot"), 4);
    CHECK_EQ(r.files.at("slot.bak"), 2);
}

TEST(checkpoint_rotation_faults_preserve_last_good_slot_and_report_stage) {
    for (const std::string fault : {"stat-primary", "read-primary", "stat-backup", "remove-backup",
                                    "rename-backup", "sync-backup", "rename-primary", "sync-primary",
                                    "remove-invalid"}) {
        Rotation r;
        r.files["slot.bak"] = 9;
        if (fault == "remove-invalid") r.files["slot"] = 0;
        r.fault = fault;
        const auto before = r.files;
        CHECK(!r.commit());
        CHECK(r.error.find("stage=" + fault + " rc=0x") == 0);
        if (fault == "sync-primary") {
            CHECK_EQ(r.files.at("slot"), 2);
            CHECK_EQ(r.files.at("slot.bak"), 1);
            CHECK(!r.files.count("tmp"));
        } else if (fault == "sync-backup" || fault == "rename-primary") {
            CHECK(!r.files.count("slot"));
            CHECK_EQ(r.files.at("slot.bak"), 1);
            CHECK_EQ(r.files.at("tmp"), 2);
        } else if (fault == "rename-backup") {
            CHECK_EQ(r.files.at("slot"), 1);
            CHECK_EQ(r.files.at("tmp"), 2);
        } else {
            CHECK(r.files == before);
        }
    }
}

TEST(checkpoint_reflection_rejects_missing_array_element_descriptor) {
    Property array;
    array.pk = PropKind::Array;
    uint8_t bytes[sizeof(ScriptArray)]{};
    const ScriptArray value{};
    std::memcpy(bytes, &value, sizeof value);
    CheckpointWriter w;
    checkpoint_write_property(w, &array, bytes);
    CheckpointReader r{w.bytes};
    bool rejected = false;
    try {
        checkpoint_read_property(r, &array, bytes, [](const std::string&) { return nullptr; });
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    CHECK(rejected);
}

TEST(checkpoint_travel_distinguishes_reused_world_addresses) {
    Linker lk;
    Vm vm(lk);
    alignas(World) uint8_t memory[sizeof(World)];
    auto* a = new (memory) World(lk, vm);
    const auto generation = a->generation();
    a->~World();
    auto* b = new (memory) World(lk, vm);
    CHECK(static_cast<void*>(b) == static_cast<void*>(memory));
    CHECK(b->generation() != generation);
    b->~World();
}

TEST(checkpoint_utc_date_matches_gmtime) {
    for (int64_t seconds : {int64_t(0), int64_t(951782399), int64_t(951782400), int64_t(1709164800),
                            int64_t(1709251199), int64_t(1798761599), int64_t(4107542400), int64_t(4102444799)}) {
        uint32_t date[4]{};
        checkpoint_utc_date(seconds, date);
        const auto now = std::time_t(seconds);
        const auto* t = std::gmtime(&now);
        CHECK(t != nullptr);
        if (!t) continue;
        CHECK_EQ(date[0], uint32_t(t->tm_year + 1900));
        CHECK_EQ(date[1], uint32_t(t->tm_mon + 1));
        CHECK_EQ(date[2], uint32_t(t->tm_mday));
        CHECK_EQ(date[3], uint32_t(t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec));
    }
}
