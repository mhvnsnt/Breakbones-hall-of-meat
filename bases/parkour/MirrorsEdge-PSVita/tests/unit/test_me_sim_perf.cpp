// SP00 live simulation performance replay. The data-dependent case is
// opt-in because the GOG packages and cooked ALC3 images are private.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/cache_hash.h"
#include "core/kismet.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/perf.h"
#include "core/player.h"
#include "core/props.h"
#include "test.h"

using namespace amr;

namespace {

bool enabled(const char* name) {
    const char* value = std::getenv(name);
    return value && *value && std::strcmp(value, "0") != 0;
}

void hash_one(CacheHash& hash, const void* data, size_t size) {
    hash.update(data, size);
    const uint8_t end = 0xa7;
    hash.update(&end, sizeof end);
}

template<class T>
void hash_value(CacheHash& hash, const T& value) {
    hash_one(hash, &value, sizeof value);
}

struct PerfReplay {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    MeHud* hud = nullptr;
    CacheHash pawn_hash, camera_hash, challenge_hash, vm_hash;
    perf::RootTick total{};
    uint64_t tick_ns = 0;
    uint64_t states_seen = 0;
    int rows = 0;

    void hash_tick() {
        auto& w = session->world;
        auto* pawn = game.pawn;
        const auto pos = w.get_vec(pawn, "Location");
        const auto vel = w.get_vec(pawn, "Velocity");
        const auto acc = w.get_vec(pawn, "Acceleration");
        const auto rot = w.get_rot(pawn, "Rotation");
        const uint8_t physics = w.get_byte(pawn, "Physics");
        const uint8_t move = w.get_byte(pawn, "MovementState");
        hash_value(pawn_hash, pos);
        hash_value(pawn_hash, vel);
        hash_value(pawn_hash, acc);
        hash_value(pawn_hash, rot);
        hash_value(pawn_hash, physics);
        hash_value(pawn_hash, move);
        states_seen |= 1ull << std::min<unsigned>(move, 63);

        PlayerCameraPOV view;
        std::string why;
        if (!session->player_view(view, why)) throw std::runtime_error(why);
        hash_value(camera_hash, view.location);
        hash_value(camera_hash, view.rotation);
        hash_value(camera_hash, view.fov);

        auto* game_info = w.get_object(w.world_info(), "Game");
        const uint8_t track = w.get_byte(game_info, "ActiveMovementChallenge");
        const int activations = w.kismet()->activations();
        const int frame = w.kismet()->frame();
        hash_value(challenge_hash, track);
        hash_value(challenge_hash, activations);
        hash_value(challenge_hash, frame);

        const auto vm_stats = runtime.vm->stats();
        hash_value(vm_hash, vm_stats.steps);
        hash_value(vm_hash, vm_stats.calls);
        hash_value(vm_hash, vm_stats.native_calls);
        ++rows;
    }

    bool tick(uint32_t buttons = 0, int ly = 128, int rx = 128, bool measure = false) {
        PadSample pad{};
        pad.dt = .025f;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.rx = rx;
        if (hud) hud->tick(25);
        perf::RootTick sample{};
        const auto begin = std::chrono::steady_clock::now();
        bool gameplay = false;
        {
            perf::RootTickScope scope(measure ? &sample : nullptr);
            gameplay = session->tick_pad(pad);
        }
        const auto end = std::chrono::steady_clock::now();
        if (measure) {
            tick_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count());
            for (int phase = 0; phase < perf::RootCount; ++phase) {
                total.ns[phase] += sample.ns[phase];
                total.calls[phase] += sample.calls[phase];
            }
            hash_tick();
        }
        return gameplay;
    }
};

std::string env_path(const char* key, const std::string& fallback) {
    if (const char* value = std::getenv(key); value && *value) return value;
    return fallback;
}

TEST(me_sim_perf_sp00_live_replay) {
    if (!enabled("ME_SIM_PERF_REPLAY")) {
        amrtest::skip("set ME_SIM_PERF_REPLAY=1 plus ME_DATA_ROOT or ME_SIM_PERF_DATA");
        return;
    }
    const char* root_env = std::getenv("ME_SIM_PERF_DATA");
    if (!root_env || !*root_env) root_env = std::getenv("ME_DATA_ROOT");
    if (!root_env || !*root_env) throw std::runtime_error("ME_SIM_PERF_DATA or ME_DATA_ROOT is required");
    const std::string root = root_env;
    const std::string pack = env_path("ME_SIM_PERF_PACK", root + "/me-course7-pack");
    const std::string alc = env_path("ME_SIM_PERF_ALC", root + "/me-course7-alc");

    PerfReplay replay;
    std::string why;
    if (!replay.runtime.boot(pack, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 runtime boot failed");
    replay.session = std::make_unique<MeWorld>(replay.runtime);
    if (!replay.session->prepare(alc, why)) throw std::runtime_error(why);
    replay.session->world.configure_touch_broadphase(TouchBroadphaseMode::On);
    replay.hud = &replay.session->enable_hud(MeHudLanguage::FRA);
    replay.game = replay.session->start();
    if (!replay.game.error.empty() || !replay.game.pawn || !replay.game.player_input)
        throw std::runtime_error("SP00 startup failed: " + replay.game.error);
    for (int i = 0; i < 60; ++i) replay.tick();

    auto& w = replay.session->world;
    auto& hud = *replay.hud;
    int guard = 0;
    while (hud.state().prompt.find("[L]") == std::string::npos && ++guard <= 720) replay.tick();
    if (hud.state().prompt.find("[L]") == std::string::npos)
        throw std::runtime_error("SP00 intro did not reach the jump prompt");
    for (int i = 0; i < 30; ++i) replay.tick();
    for (int i = 0; i < 8; ++i) replay.tick(MeL1);
    for (int i = 0; i < 100; ++i) replay.tick();
    if (hud.state().prompt.find("[R]") == std::string::npos)
        throw std::runtime_error("SP00 jump did not reach the crouch prompt");
    for (int i = 0; i < 20; ++i) replay.tick(MeL2);
    for (int i = 0; i < 12; ++i) replay.tick();
    if (hud.state().prompt.find("[SELECT]") == std::string::npos)
        throw std::runtime_error("SP00 crouch did not reach the objectives prompt");
    if (replay.session->press_hud(MeHudKey::Select) != MeHudAction::Objectives ||
        replay.session->press_hud(MeHudKey::Select) != MeHudAction::Resume)
        throw std::runtime_error("SP00 objectives did not resume gameplay");
    for (int i = 0; i < 12; ++i) replay.tick();
    auto* game_info = w.get_object(w.world_info(), "Game");
    if (w.get_byte(game_info, "ActiveMovementChallenge") != 1)
        throw std::runtime_error("SP00 first course did not unlock");
    auto* celeste = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.SkeletalMeshActor_0");
    if (!celeste || w.get_bool(celeste, "bHidden"))
        throw std::runtime_error("SP00 Celeste was not revealed before the measured replay");

    const bool profile = enabled("ME_SIM_PERF_PROFILE");
    if (profile) {
        perf::reset();
        perf::on = true;
    }
    bool jump_started = false, slide_started = false;
    int jump_hold = 0, slide_hold = 0;
    for (int i = 0; i < 600; ++i) {
        const auto pos = w.get_vec(replay.game.pawn, "Location");
        // Take off near the ramp lip. The earlier input landed back on
        // the approach after the gravity correction.
        if (!jump_started && pos.x >= -950.f) {
            jump_started = true;
            jump_hold = 12;
        }
        if (!slide_started && pos.x >= 815.f) {
            slide_started = true;
            slide_hold = 34;
        }
        uint32_t buttons = 0;
        if (jump_hold) {
            buttons |= MeL1;
            --jump_hold;
        }
        if (slide_hold) {
            buttons |= MeL2;
            --slide_hold;
        }
        if (!replay.tick(buttons, 0, 128, true))
            throw std::runtime_error("SP00 measured replay lost gameplay ticks");
    }

    if (profile) {
        perf::on = false;
        for (int c = 0; c < perf::kCategoryCount; ++c) {
            const auto& row = perf::rows[c];
            if (!row.calls) continue;
            std::printf("ME_SIM_PERF_CAT %-22s calls=%.2f us=%.2f\n", perf::name(perf::Category(c)),
                        row.calls / 600., row.us / 600.);
        }
        std::vector<const perf::NativeRow*> natives;
        for (const auto& row : perf::natives)
            if (row.calls) natives.push_back(&row);
        std::sort(natives.begin(), natives.end(), [](const perf::NativeRow* a, const perf::NativeRow* b) {
            return a->us > b->us;
        });
        for (size_t i = 0; i < natives.size() && i < 25; ++i)
            std::printf("ME_SIM_PERF_NATIVE %-64s calls=%.2f us=%.2f\n", natives[i]->path.c_str(),
                        natives[i]->calls / 600., natives[i]->us / 600.);
    }

    const auto pos = w.get_vec(replay.game.pawn, "Location");
    const auto vel = w.get_vec(replay.game.pawn, "Velocity");
    const auto ms = [&](perf::RootPhase phase) { return replay.total.ns[phase] / 600.e6; };
    std::printf("ME_SIM_PERF ticks=600 tick_ms=%.6f world_ms=%.6f collision_ms=%.6f anim_ms=%.6f "
                "script_ms=%.6f kismet_ms=%.6f\n",
                replay.tick_ns / 600.e6, ms(perf::RootWorld), ms(perf::RootCollision),
                ms(perf::RootAnimTree), ms(perf::RootScript), ms(perf::RootKismet));
    std::printf("ME_SIM_PERF_CALLS world=%.3f collision=%.3f anim=%.3f script=%.3f kismet=%.3f\n",
                replay.total.calls[perf::RootWorld] / 600., replay.total.calls[perf::RootCollision] / 600.,
                replay.total.calls[perf::RootAnimTree] / 600., replay.total.calls[perf::RootScript] / 600.,
                replay.total.calls[perf::RootKismet] / 600.);
    std::printf("ME_SIM_PERF_HASH rows=%d pawn=%016llx camera=%016llx challenge=%016llx vm=%016llx\n",
                replay.rows,
                (unsigned long long)replay.pawn_hash.digest(),
                (unsigned long long)replay.camera_hash.digest(),
                (unsigned long long)replay.challenge_hash.digest(),
                (unsigned long long)replay.vm_hash.digest());
    std::printf("ME_SIM_PERF_STATE pos=%.9g,%.9g,%.9g vel=%.9g,%.9g,%.9g move=%u phys=%u "
                "track=%u states=%llx jump=%d slide=%d errors=%zu missing=%zu\n",
                pos.x, pos.y, pos.z, vel.x, vel.y, vel.z,
                unsigned(w.get_byte(replay.game.pawn, "MovementState")),
                unsigned(w.get_byte(replay.game.pawn, "Physics")),
                unsigned(w.get_byte(game_info, "ActiveMovementChallenge")),
                (unsigned long long)replay.states_seen, int(jump_started), int(slide_started),
                w.event_errors().size(), replay.runtime.vm->missing_natives().size());
    CHECK(jump_started);
    CHECK(slide_started);
    CHECK((replay.states_seen & (1ull << 11)) != 0);
    CHECK((replay.states_seen & (1ull << 16)) != 0);
    CHECK(w.get_byte(game_info, "ActiveMovementChallenge") == 3);
    CHECK(pos.x > 1450.f);
    CHECK(w.event_errors().empty());
    CHECK(replay.runtime.vm->missing_natives().empty());
}

}  // namespace
