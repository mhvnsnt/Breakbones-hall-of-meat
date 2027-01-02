// Tests for the shared scenario's front-end parsing and its failure paths.
// The full run needs the game's packages; the host amr_world and the Vita3K run
// exercise it (REPORT-M).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "core/game.h"
#include "core/natives_gfx.h"
#include "core/package.h"
#include "core/package_load_context.h"
#include "core/native_retention.h"
#include "core/cache_hash.h"
#include "pkg_builder.h"
#include <unistd.h>
#include "core/scenario.h"
#include "core/ui_bridge.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

class FakeHost : public ScenarioHost {
public:
    double now_ms() override { return 1.0; }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        (void)stream;
        (void)error;
        ++loads;
        last_path = path;
        if (disk) return Package::load_file(path, error);
        return nullptr;
    }
    bool file_exists(const std::string&) override { return false; }
    void log(const std::string& line) override { lines.push_back(line); }
    void error(const std::string& text) override { errors.push_back(text); }

    bool disk = false;
    int loads = 0;
    std::string last_path;
    std::vector<std::string> lines;
    std::vector<std::string> errors;
};

}  // namespace

// The replay harness provides the real W1 archive it just captured. Exercise
// the same platform instance and process-wide GFx tables across both travels.
TEST(scenario_checkpoint_title_continue_twice_in_one_process) {
    const char* saves = std::getenv("AMR_W1_TITLE_SAVE_FIXTURE");
    if (!saves) return; // driven by w1_checkpoint_replay, after capture
    const char* packages = std::getenv("AMR_W1_FIGHT_PACKAGES");
    const char* coalesced = std::getenv("AMR_W1_COALESCED");
    CHECK(packages && coalesced);
    if (!packages || !coalesced) return;

    class FileHost : public FakeHost {
    public:
        std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                               std::string* error) override {
            return Package::load_file(path, stream ? Package::Mode::kStream : Package::Mode::kWhole,
                                      error);
        }
        bool file_exists(const std::string& path) override {
            return std::filesystem::exists(path);
        }
    } host;
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.save_dir = saves;
    opt.levels = {"AliceEntry"};
    opt.start = "playerstart";
    opt.release_packages = true;
    opt.ticks = 54;
    std::string why;
    CHECK(parse_input_schedule("ui_accept:40-41", &opt.inputs, &why));
    std::vector<uint32_t> generations;
    std::vector<Vec3> positions;
    std::vector<uint32_t> rng_draws;
    constexpr char stale_movie[] = "CheckpointFixture.TitleOnly";
    for (int run = 0; run < 2; ++run) {
        uint32_t title = 0, chapter = 0;
        host.lines.clear();
        host.errors.clear();
        opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
            const auto& map = frame.world->world_info()->package->name();
            if (map == "AliceEntry") {
                if (!title) {
                    title = frame.world->generation();
                    generations.push_back(title);
                }
                gfx_movies()[stale_movie].open = true;
                core_natives_seed(uint32_t(run + 1));
            } else if (!chapter) {
                CHECK(map == "Chapter1_W1_P");
                chapter = frame.world->generation();
                generations.push_back(chapter);
                rng_draws.push_back(core_natives_random_draw());
                CHECK(gfx_movies().count(stale_movie) == 0);
                CHECK(frame.game && frame.game->pawn);
                if (frame.game && frame.game->pawn) {
                    positions.push_back(frame.world->get_vec(frame.game->pawn, "Location"));
                }
            }
            return true;
        };
        CHECK_EQ(run_scenario(host, opt, nullptr), 0);
        CHECK(host.errors.empty());
        CHECK(title != 0 && chapter != 0);
        CHECK(std::find(host.lines.begin(), host.lines.end(),
                        "Title Continue: restoring Chapter1_W1_P") != host.lines.end());
    }
    CHECK_EQ(generations.size(), size_t(4));
    CHECK(std::adjacent_find(generations.begin(), generations.end(),
                             [](uint32_t a, uint32_t b) { return a >= b; }) == generations.end());
    CHECK_EQ(positions.size(), size_t(2));
    if (positions.size() == 2) {
        CHECK_EQ(positions[0].x, positions[1].x);
        CHECK_EQ(positions[0].y, positions[1].y);
        CHECK_EQ(positions[0].z, positions[1].z);
    }
    CHECK_EQ(rng_draws.size(), size_t(2));
    if (rng_draws.size() == 2) CHECK_EQ(rng_draws[0], rng_draws[1]);
    core_natives_seed(0x12345678u);
}

TEST(scenario_parses_the_input_schedule) {
    std::vector<InputRange> ranges;
    std::string why;
    CHECK(parse_input_schedule("forward:30-150", &ranges, &why));
    CHECK_EQ(ranges.size(), size_t(1));
    if (ranges.size() == 1) {
        CHECK(ranges[0].axis == "aBaseY");
        CHECK_EQ(ranges[0].first, 30);
        CHECK_EQ(ranges[0].last, 150);
        CHECK_NEAR(ranges[0].value, 1.0, 1e-6);
    }

    ranges.clear();
    CHECK(parse_input_schedule("back:1-2:0.5,turnkey:3-4", &ranges, &why));
    CHECK_EQ(ranges.size(), size_t(2));
    if (ranges.size() == 2) {
        CHECK(ranges[0].axis == "aBaseY");
        CHECK_NEAR(ranges[0].value, -0.5, 1e-6);
        CHECK(ranges[1].axis == "aBaseX");
        CHECK_EQ(ranges[1].value, 1.f);
    }

    ranges.clear();
    CHECK(!parse_input_schedule("sideways:1-2", &ranges, &why));
    CHECK(why.find("unknown input axis") != std::string::npos);
    CHECK(!parse_input_schedule("forward", &ranges, &why));
    CHECK(why.find("no frame range") != std::string::npos);
}

TEST(scenario_frame_preserves_duplicate_axes_buttons_and_empty_names) {
    const std::vector<InputRange> rows{
        {InputButton::None, "aBaseY", 1, 2, -0.f},
        {InputButton::None, "", 2, 2, 3.f},
        {InputButton::None, "ui_start", 2, 2, 1.f},
        {InputButton::None, "ui_back", 2, 2, -1.f},
        {InputButton::None, "aBaseY", 2, 3, 0.75f},
        {InputButton::None, "alternate_axis_longer_than_inline_storage", 2, 2, 4.f},
        {InputButton::Context, "aBaseY", 2, 2},
        {InputButton::Jump, "", 2, 2},
        {InputButton::Accept, "", 2, 2},
    };
    const auto at = frame_input(rows, 2);
    CHECK(at.context && at.jump && !at.lockon);
    CHECK_EQ(at.ui_buttons, ui_button(UiButton::Start) | ui_button(UiButton::Accept));
    CHECK_EQ(at.axes.size(), size_t(4));
    if (at.axes.size() != 4) return;
    CHECK(at.axes[0].first == "aBaseY" && at.axes[0].second == 0.f && std::signbit(at.axes[0].second));
    CHECK(at.axes[1].first.empty() && at.axes[1].second == 3.f);
    CHECK(at.axes[2].first == "aBaseY" && at.axes[2].second == 0.75f);
    CHECK(at.axes[3].first == rows[5].axis && at.axes[3].second == 4.f);
    const auto end = frame_input(rows, 4);
    CHECK(end.axes.empty() && !end.context && !end.jump && !end.ui_buttons);
}

TEST(scenario_parses_the_vita_run_config) {
    RunConfig cfg;
    std::string why;
    CHECK(parse_run_config("# a comment\n\n ticks 300\ninput forward:30-150,turn:60-90\n"
                           "every 30\ndt 0.02\n",
                           &cfg, &why));
    CHECK_EQ(cfg.ticks, 300);
    CHECK_EQ(cfg.every, 30);
    CHECK_NEAR(cfg.dt, 0.02, 1e-6);
    CHECK(cfg.input == "forward:30-150,turn:60-90");

    RunConfig defaults;
    CHECK(parse_run_config("", &defaults, &why));
    CHECK_EQ(defaults.ticks, 900);
    CHECK_EQ(defaults.every, 0);
    CHECK_NEAR(defaults.dt, 1.0 / 30.0, 1e-6);
    CHECK(defaults.input == "forward:30-150");

    CHECK(!parse_run_config("tick 900\n", &cfg, &why));
    CHECK(why.find("unknown key") != std::string::npos);
    CHECK(!parse_run_config("ticks many\n", &cfg, &why));
    CHECK(why.find("bad value") != std::string::npos);
}

TEST(scenario_stops_at_the_first_package_failure) {
    FakeHost host;
    ScenarioOptions opt;
    opt.package_dir = "missing";
    ScenarioStats st;
    const int rc = run_scenario(host, opt, &st);
    CHECK_EQ(rc, 1);
    CHECK_EQ(st.exit_code, 1);
    CHECK_EQ(st.packages_loaded, 0);
    CHECK_EQ(st.packages_failed, 1);
    CHECK_EQ(host.loads, 1);
    CHECK(host.last_path == "missing/Core.upk");
    CHECK_EQ(host.errors.size(), size_t(1));
    CHECK(host.errors[0].find("Core:") == 0);
    CHECK(host.lines.empty());  // nothing is printed before the load completes
}

TEST(scenario_reports_every_failed_package) {
    FakeHost host;
    ScenarioOptions opt;
    opt.package_dir = "missing";
    opt.continue_on_package_error = true;
    ScenarioStats st;
    const int rc = run_scenario(host, opt, &st);
    CHECK_EQ(rc, 1);
    CHECK_EQ(st.packages_failed, 9);  // seven script packages + the two levels
    CHECK_EQ(host.loads, 9);
    CHECK_EQ(host.errors.size(), size_t(10));  // nine package lines, then "no package loaded"
    if (!host.errors.empty())
        CHECK(host.errors.back() == "no package loaded");
}

TEST(run_config_collision_verify_is_explicit_and_off_by_default) {
    RunConfig cfg;std::string why;
    CHECK(parse_run_config("",&cfg,&why));CHECK(!cfg.collision_verify);
    CHECK(parse_run_config("collision_verify 1\n",&cfg,&why));CHECK(cfg.collision_verify);
    CHECK(parse_run_config("collision_verify 0\n",&cfg,&why));CHECK(!cfg.collision_verify);
    CHECK(!parse_run_config("collision_verify 2\n",&cfg,&why));
}

TEST(scenario_headless_startup_set_and_profile_config) {
    RunConfig cfg; std::string why;
    CHECK(parse_run_config("level Chapter1_W1_P\nlevel Chapter1_W1_VoT_06_NPC\nmemory 1\nexclusive_profile 1\n", &cfg, &why));
    CHECK_EQ(cfg.levels.size(), size_t(2)); CHECK(cfg.memory_report); CHECK(cfg.exclusive_profile);
    CHECK(!parse_run_config("level ../escape\n", &cfg, &why));
    CHECK(!parse_run_config("exclusive_profile yes\n", &cfg, &why));
    CHECK(parse_run_config("ticks 120\n", &cfg, &why));
    CHECK(cfg.levels.empty()); CHECK(!cfg.memory_report); CHECK(!cfg.exclusive_profile);
}

TEST(perf_exclusive_children_are_not_double_counted) {
    perf::reset_exclusive(); perf::exclusive_on = true;
    const auto before = perf::exclusive_now();
    {
        perf::ExclusiveZone outer(perf::kTick);
        { perf::ExclusiveZone child(perf::kVmDispatch); }
        { perf::ExclusiveZone child(perf::kVmDispatch); }
        CHECK(perf::exclusive_top == &outer);
    }
    const auto after = perf::exclusive_now();
    perf::exclusive_on = false;
    CHECK(perf::exclusive_top == nullptr);
    CHECK_EQ(perf::exclusive_rows[perf::kTick].calls, uint64_t(1));
    CHECK_EQ(perf::exclusive_rows[perf::kVmDispatch].calls, uint64_t(2));
    CHECK(perf::exclusive_rows[perf::kTick].ns + perf::exclusive_rows[perf::kVmDispatch].ns <= after - before);
    perf::reset_exclusive();
}

TEST(scenario_parses_begin_route_and_rejects_unknown_policy) {
    RunConfig cfg; std::string why;
    CHECK(cfg.begin_route == "original");
    CHECK(ScenarioOptions{}.begin_route == "original");
    CHECK(parse_run_config("begin_route original", &cfg, &why)); CHECK(cfg.begin_route == "original");
    CHECK(parse_run_config("begin_route legacy", &cfg, &why)); CHECK(cfg.begin_route == "legacy");
    CHECK(!parse_run_config("begin_route mixed", &cfg, &why));
}

TEST(scenario_collision_source_is_explicit_and_legacy_by_default) {
    RunConfig cfg; std::string why;
    CHECK(parse_run_config("", &cfg, &why)); CHECK(!cfg.collision_cooked_flags);
    CHECK(parse_run_config("collision_source cooked_flags", &cfg, &why)); CHECK(cfg.collision_cooked_flags);
    CHECK(parse_run_config("collision_source legacy", &cfg, &why)); CHECK(!cfg.collision_cooked_flags);
    CHECK(!parse_run_config("collision_source guessed", &cfg, &why));
}

TEST(scenario_accepts_the_w1_fight_start_in_run_cfg) {
    RunConfig cfg;
    std::string why;
    CHECK(parse_run_config("level Chapter1_W1_P\nstart w1_blade_approach\n"
                           "level_collision 2\ncollision_source cooked_flags\n", &cfg, &why));
    CHECK(cfg.start == "w1_blade_approach");
    CHECK(cfg.levels == std::vector<std::string>{"Chapter1_W1_P"});
    CHECK(cfg.level_collision == 2);
    CHECK(cfg.collision_cooked_flags);
}

// Every committed replay tape and qualification input parses with the shared
// grammar, and frame_input gives each frame the state its ranges describe. The
// Vita build compiles the same parse_input_schedule and frame_input, with no
// host-only branch, so the host and the console read a tape the same way.
TEST(replay_tapes_parse_and_sample_identically_on_every_build) {
    struct Tape { std::string name, text; };
    std::vector<Tape> tapes;
    const std::filesystem::path dir = std::filesystem::path(AMR_SOURCE_DIR) / "tests" / "replays";
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".input") continue;
        std::ifstream file(entry.path());
        std::stringstream text;
        text << file.rdbuf();
        std::string body = text.str();
        while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.pop_back();
        tapes.push_back({entry.path().filename().string(), body});
    }
    // The W1 qualification arms' run.cfg inputs.
    tapes.push_back({"qualification forward", "forward:30-150"});
    tapes.push_back({"qualification exit", "forward:30-1770,turn:30-47:1"});
    CHECK(tapes.size() >= 9);
    const std::map<std::string, std::string> axes{
        {"forward", "aBaseY"}, {"back", "aBaseY"}, {"strafe", "aStrafe"}, {"turn", "aTurn"},
        {"turnkey", "aBaseX"}, {"lookup", "aLookUp"}, {"up", "aUp"}, {"mousex", "aMouseX"},
        {"mousey", "aMouseY"}};
    for (const Tape& tape : tapes) {
        std::vector<InputRange> ranges;
        std::string why;
        CHECK(parse_input_schedule(tape.text, &ranges, &why));
        if (!why.empty()) std::printf("    %s: %s\n", tape.name.c_str(), why.c_str());
        // An independent reading of the text, item by item.
        struct Item { std::string name; int first, last; float value; bool has_value; };
        std::vector<Item> items;
        std::stringstream list(tape.text);
        std::string token;
        int last_frame = 0;
        while (std::getline(list, token, ',')) {
            if (token.empty()) continue;
            Item item{};
            const size_t c1 = token.find(':');
            item.name = token.substr(0, c1);
            std::string rest = token.substr(c1 + 1);
            const size_t c2 = rest.find(':');
            item.has_value = c2 != std::string::npos;
            item.value = item.has_value ? std::stof(rest.substr(c2 + 1)) : 1.f;
            rest = rest.substr(0, c2);
            item.first = std::stoi(rest.substr(0, rest.find('-')));
            item.last = std::stoi(rest.substr(rest.find('-') + 1));
            last_frame = std::max(last_frame, item.last);
            items.push_back(item);
        }
        CHECK_EQ(ranges.size(), items.size());
        size_t mismatches = 0;
        for (int frame = 0; frame <= last_frame + 1; ++frame) {
            FrameInput want;
            for (const Item& item : items) {
                if (frame < item.first || frame > item.last) continue;
                if (item.name == "lockon") want.lockon = true;
                else if (item.name == "vorpal") want.vorpal = true;
                else if (item.name == "jump") want.jump = true;
                else if (item.name == "accept" || item.name == "ui_accept") want.ui_buttons |= ui_button(UiButton::Accept);
                else if (item.name == "circle" || item.name == "ui_back") want.ui_buttons |= ui_button(UiButton::Back);
                else if (item.name == "ui_start") want.ui_buttons |= ui_button(UiButton::Start);
                else want.axes.emplace_back(axes.at(item.name), item.name == "back" ? -item.value : item.value);
            }
            const FrameInput got = frame_input(ranges, frame);
            if (got.axes != want.axes || got.ui_buttons != want.ui_buttons || got.lockon != want.lockon ||
                got.vorpal != want.vorpal || got.jump != want.jump) ++mismatches;
        }
        if (mismatches) std::printf("    %s: %zu frames differ\n", tape.name.c_str(), mismatches);
        CHECK_EQ(mismatches, size_t(0));
    }
    // Spot frames on the natural fight tape.
    for (const Tape& tape : tapes) {
        if (tape.name != "w1-shell-wave2-natural.input") continue;
        std::vector<InputRange> ranges;
        std::string why;
        CHECK(parse_input_schedule(tape.text, &ranges, &why));
        CHECK_EQ(frame_input(ranges, 800).ui_buttons, ui_button(UiButton::Accept));
        CHECK_EQ(frame_input(ranges, 801).ui_buttons, 0u);
        CHECK(frame_input(ranges, 1531).lockon);
        CHECK(frame_input(ranges, 1603).vorpal);
        CHECK(!frame_input(ranges, 1605).vorpal);
    }
}

TEST(scenario_native_retention_rejects_bad_identity_and_only_falls_back_when_absent) {
    // Scenario sets the process owner stamp; leave it and its bounded
    // AMB1 diagnostic buffer as they were for the remaining unit cases.
    struct RestorePackageIdentity {
        PackageLoadContext& ctx = owner_package_context();
        std::string pack_id = ctx.pack_id;
        BodyBlobCounters blobs = ctx.blobs;
        ~RestorePackageIdentity() {
            ctx.pack_id = std::move(pack_id);
            ctx.blobs = std::move(blobs);
        }
    } restore;
    auto root = (std::filesystem::temp_directory_path() / "amr-nrm-scenario-XXXXXX").string();
    const auto* dir = mkdtemp(root.data());
    CHECK(dir != nullptr);
    if (!dir) return;
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    } cleanup{root};
    const std::string data = root + "/packages";
    std::filesystem::create_directory(data);
    auto write = [&](const std::string& path, const std::vector<uint8_t>& bytes) {
        std::ofstream out(path, std::ios::binary);
        CHECK(bool(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
    };

    ScenarioOptions opt;
    opt.package_dir = data;
    opt.packages = opt.levels = {"RetentionMap"};
    opt.release_packages = true;
    opt.coalesced = root + "/Coalesced_INT.bin";
    opt.native_retention_file = root + "/explicit.nrm";
    auto attempt = [&](int loads, const std::string& reason) {
        FakeHost host;
        host.disk = true;
        CHECK_EQ(run_scenario(host, opt, nullptr), 1);
        CHECK_EQ(host.loads, loads);
        CHECK(!host.errors.empty() && host.errors.back().find(reason) != std::string::npos);
    };

    attempt(0, "manifest not found");
    opt.native_retention_file.clear();
    attempt(1, "RetentionMap:"); // Missing default reaches the legacy load path.
    opt.native_retention_file = root + "/explicit.nrm";

    PkgBuilder pb;
    const auto core = pb.import("Core", "Package", 0, "Core");
    const auto obj = pb.import("Core", "Class", core, "Object");
    const auto instance = pb.add_export(obj, 0, 0, "Instance");
    pb.body(instance).i32(0);
    pb.put_name(pb.body(instance), "None");
    const auto package_bytes = pb.build();
    std::string error;
    auto p = Package::load("RetentionMap", package_bytes, &error);
    CHECK(p);
    if (!p) return;
    write(data + "/RetentionMap.upk", package_bytes);
    write(opt.coalesced, {0, 0, 0, 0});
    NativeRetention manifest;
    manifest.level = p->name();
    manifest.pack_id.assign(64, 'a');
    manifest.packages[p->name()] = {p->file_size(), p->summary().guid,
                                    uint32_t(p->exports().size()), {}};

    auto encoded = encode_native_retention(manifest);
    encoded[8] ^= 1; // Change only revision, not the integrity check.
    Sha256 hash;
    hash.update(encoded.data(), encoded.size() - 32);
    const auto digest = hash.digest();
    std::copy(digest.begin(), digest.end(), encoded.end() - 32);
    write(opt.native_retention_file, encoded);
    attempt(0, "core revision mismatch");

    write(opt.native_retention_file, encode_native_retention(manifest));
    attempt(0, "pack-id absent/mismatch");
    auto stamp = manifest.pack_id + "\n";
    write(root + "/pack-id", {stamp.begin(), stamp.end()});
    attempt(1, "Coalesced config identity mismatch");
}
