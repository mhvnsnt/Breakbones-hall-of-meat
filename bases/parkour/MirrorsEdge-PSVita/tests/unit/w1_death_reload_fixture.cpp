// Real W1 checkpoint 484, cooked Alice death, and two HUD-driven restarts.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unistd.h>

#include "core/checkpoint_store.h"
#include "core/game.h"
#include "core/natives_gfx.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/ui_bridge.h"
#include "core/world.h"

using namespace amr;
namespace fs = std::filesystem;

namespace {
struct Host final : ScenarioHost {
    int writes = 0, loads = 0, clean_lanes = 0, no_reopens = 0, manifests = 0;
    bool bad = false;

    double now_ms() override {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        return Package::load_file(path, stream ? Package::Mode::kStream : Package::Mode::kWhole, error);
    }
    bool file_exists(const std::string& path) override { return fs::exists(path); }
    void log(const std::string& line) override {
        writes += line.find("checkpoint write OK ") == 0;
        loads += line.find("checkpoint restored Chapter1_W1_P f1931 ") == 0;
        manifests += line.find("native retention: ") == 0 &&
                     line.find("/Chapter1_W1_P.nrm") != std::string::npos;
        clean_lanes += line == "script error groups 0";
        no_reopens += line == "gameplay package reopens 0";
        if (line.find("checkpoint ") == 0 || line.find("Checkpoint restart: ") == 0 ||
            line.find("script error groups ") == 0 || line.find("gameplay package reopens ") == 0 ||
            line.find("native retention: ") == 0)
            std::cout << line << '\n';
    }
    void error(const std::string& line) override { std::cerr << line << '\n'; }
    bool check(bool ok, const char* message) {
        if (!ok) {
            bad = true;
            error(message);
        }
        return ok;
    }
};

int health(World& world, Object* pawn, const int* replacement = nullptr) {
    const auto* prop = world.prop_of(pawn, "Health");
    if (!prop || prop->pk != PropKind::Int || !pawn->props) return -1;
    auto* field = pawn->props + prop->offset;
    if (replacement) std::memcpy(field, replacement, sizeof(int));
    int value;
    std::memcpy(&value, field, sizeof value);
    return value;
}

bool show_death() {
    for (const auto& [call, count] : gfx_stats().action_script)
        if (count && call.find("|_root.showDeath") != std::string::npos) return true;
    return false;
}
}

int main(int argc, char** argv) {
    const bool release = argc == 2 && std::string(argv[1]) == "--release-packages";
    if (argc != (release ? 2 : 1)) return 2;
    const char* packages = std::getenv("AMR_W1_FIGHT_PACKAGES");
    const char* config = std::getenv("AMR_W1_COALESCED");
    const char* collision = std::getenv("AMR_W1_COOKED_COLLISION_CACHE");
    const char* manifest = std::getenv("AMR_W1_NATIVE_RETENTION");
    if (!packages || !config || !collision || (release && !manifest)) {
        std::cout << "W1 fight packages, config, collision cache and (released mode) NRM1 are required\n";
        return 77;
    }
    std::string directory = (fs::temp_directory_path() / "amr-death-reload-XXXXXX").string();
    if (!mkdtemp(directory.data())) return 1;
    struct Cleanup {
        const std::string& path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{directory};

    std::cout << std::unitbuf;
    Host host;
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = config;
    opt.level_collision_cache_dir = collision;
    opt.level_collision = 2;
    opt.collision_cooked_flags = true;
    opt.levels = {"Chapter1_W1_P"};
    opt.start = "w1_blade_approach";
    opt.save_dir = directory;
    opt.release_packages = release;
    if (release) opt.native_retention_file = manifest;
    opt.ticks = 2450;
    const auto tape_path = fs::path(AMR_SOURCE_DIR) / "tests/replays/w1-shell-wave2-natural.input";
    std::ifstream tape(tape_path);
    std::string input, why;
    if (!std::getline(tape, input) || !parse_input_schedule(input, &opt.inputs, &why)) return 2;
    // Replay the authored approach through checkpoint 484, not the combat tape
    // following it.
    opt.inputs.erase(std::remove_if(opt.inputs.begin(), opt.inputs.end(),
        [](const InputRange& range) { return range.first >= 2000; }), opt.inputs.end());

    constexpr int saved_hp = 43;
    constexpr int zero = 0;
    constexpr int capture_frame = 1931;
    constexpr std::array abilities{"bCanDoubleJump", "bCanFloat", "bCanSprint", "bCanCombat",
        "bCanShrink", "bCanLockon", "bCanAiming", "bCanShowPath", "bCanShowCat", "bCanEnableSonar",
        "bCanClockBomb", "bCanHysteria", "bCanBlock", "bCanDeflect", "bCanDodge"};
    std::array<bool, abilities.size()> saved_permissions{};
    CheckpointSnapshot snapshot;
    Vec3 saved_pose{};
    uint32_t generation = 0;
    int lane = -1, confirm = 0, restarts = 0, end_frames = 0;
    bool killed = false, sampled_permissions = false;
    opt.frames.ui_input = [&](const ScenarioFrame& frame) {
        auto& world = *frame.world;
        if (world.generation() != generation) {
            generation = world.generation();
            ++lane;
            killed = false;
            confirm = 0;
            if (lane == 0) return host.check(!world.checkpoint_available, "initial slot was not empty");
            if (!host.check(lane <= 2 && lane == restarts && host.loads == lane,
                            "unexpected world generation or checkpoint restore frame")) return false;
            auto* pawn = frame.game->pawn;
            auto* pc = frame.game->player_controller;
            const auto pose = world.get_vec(pawn, "Location");
            auto* stream = streaming_instance();
            if (!host.check(world.checkpoint_available && pawn && pc && world.is_live(pawn) &&
                            world.get_object(pc, "Pawn") == pawn && health(world, pawn) == saved_hp &&
                            world.get_bool(pawn, "bCollideActors") &&
                            !world.get_bool(pawn, "bHidden") && !world.ui().runtime().captures() &&
                            world.frame() == capture_frame && stream &&
                            pose.x == saved_pose.x && pose.y == saved_pose.y &&
                            pose.z == saved_pose.z, "checkpoint did not restore the live pawn")) return false;
            for (size_t i = 0; i < abilities.size(); ++i)
                if (!host.check(world.get_bool(pawn, abilities[i]) == saved_permissions[i] &&
                    world.get_bool(pawn, (std::string(abilities[i]) + "BackupWonderLand").c_str()) ==
                        saved_permissions[i], "checkpoint did not restore Wonderland permissions")) return false;
            for (const auto& level : snapshot.levels)
                if (!host.check(stream->state().is_loaded(level.name) == level.load &&
                    stream->state().is_visible(level.name) == level.visible, "checkpoint did not restore streaming")) return false;
            std::cout << "restored generation " << generation << " world f" << world.frame()
                      << " health " << health(world, pawn) << " permissions " << abilities.size()
                      << " levels " << snapshot.levels.size() << '\n';
        }
        if (killed && confirm == 0 && world.ui().runtime().captures() && show_death()) {
            auto* hud = world.get_object(frame.game->game, "GFxHUDMenu");
            if (!host.check(hud && world.ui().focused() == hud, "showDeath did not focus the HUD"))
                return false;
            confirm = 1;
            world.ui().set_buttons(ui_button(UiButton::Accept));
            std::cout << "showDeath and Confirm down at world f" << world.frame() << '\n';
        } else if (confirm == 1) {
            confirm = 2;
            world.ui().set_buttons(0);
        }
        return true;
    };
    opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
        if (!frame.gameplay_tick) return true;
        auto& world = *frame.world;
        auto* pawn = frame.game->pawn;
        if (lane == 0 && world.frame() == capture_frame) {
            world.set_bool(pawn, "bCanShowCat", true);
            return host.check(health(world, pawn, &saved_hp) == saved_hp,
                              "could not set checkpoint health");
        }
        if (lane >= 2 || killed || frame.frame < (lane == 0 ? 2000 : 20) ||
            !world.checkpoint_available || !host.writes) return true;
        if (lane == 0 && !host.check(sampled_permissions &&
            read_checkpoint(directory, snapshot, why) && !snapshot.levels.empty(),
            "authored checkpoint was not saved to disk")) return false;
        // Inject a lethal outcome at the cooked Pawn.Died boundary. The state,
        // timers, particles, HUD and deathRestartGame run without test stubs.
        world.set_bool(pawn, "bCanShowCat", !saved_permissions[8]);
        killed = true;
        std::cout << "cooked Died at world f" << world.frame() << " generation " << generation << '\n';
        return host.check(health(world, pawn, &zero) == 0 && world.event(pawn, "Died"),
                          "could not enter cooked Alice death");
    };
    opt.frames.end = [&](const ScenarioFrame& frame, double) {
        ++end_frames;
        auto& world = *frame.world;
        if (lane == 0 && world.frame() == capture_frame) {
            // The archive header location comes from Save before movement.
            // The controller actor record restores the end-of-tick pose.
            for (size_t i = 0; i < abilities.size(); ++i)
                saved_permissions[i] = world.get_bool(frame.game->pawn, abilities[i]);
            saved_pose = world.get_vec(frame.game->pawn, "Location");
            sampled_permissions = true;
        }
        if (confirm == 2) {
            if (!host.check(world.ui().title_continue() && !world.ui().runtime().captures(),
                            "HUD Confirm did not reach LoadLastCheckpointFromTitleMenu")) return false;
            ++restarts;
            std::cout << "deathRestartGame requested travel at world f" << world.frame() << '\n';
        }
        return true;
    };
    ScenarioStats stats;
    const int rc = run_scenario(host, opt, &stats);
    std::cout << "death reload receipt writes=" << host.writes << " reloads=" << host.loads
              << " confirms=" << restarts << " clean_lanes=" << host.clean_lanes
              << " no_reopens=" << host.no_reopens << " manifests=" << host.manifests
              << " total_ticks=" << end_frames << " final_ticks=" << stats.ticks_done << '\n';
    return !(rc == 0 && !host.bad && host.writes == 1 && restarts == 2 && host.loads == 2 &&
             host.clean_lanes == 3 && host.no_reopens == 3 && host.manifests == (release ? 3 : 0) &&
             end_frames == opt.ticks && stats.ticks_done >= 60);
}
