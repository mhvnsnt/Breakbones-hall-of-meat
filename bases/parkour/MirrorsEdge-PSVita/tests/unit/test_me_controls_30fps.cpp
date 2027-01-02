#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

#include "automation/me_route.h"
#include "core/actor_collision.h"
#include "core/me_sp01.h"
#include "core/props.h"
#include "core/ue_math.h"
#include "vita/me_pad_replay.h"
#include "test.h"

using namespace amr;

namespace {
int angle_delta(int current, int previous) {
    return ((current - previous + 32768) & 65535) - 32768;
}

struct Reading {
    uint64_t timeStamp;
    uint32_t buttons;
    int lx = 128, ly = 128, rx = 128, ry = 128;
};

TEST(me_controls_replay_input_and_bounds) {
    using namespace amr::vita;
    const auto path = std::filesystem::temp_directory_path() / ("me-pad-" + std::to_string(::getpid()));
    const auto name = path.string();
    MePadReplay source(0xba987654);
    CHECK(!source.save(name.c_str()));
    auto add = [&](uint32_t buttons, unsigned ticks) {
        return source.append(128, 0, 205, 170, buttons, ticks);
    };
    CHECK(!add(me_key::start | me_key::select, 1000));
    CHECK(!add(0x10000, 2000));
    CHECK(!add(0, 3001));
    CHECK(!add(0, 249));
    CHECK(add(me_key::start, 2000));
    CHECK(add(0, 2000));
    CHECK(add(me_key::cross, 0));
    CHECK(add(me_key::l | me_key::cross | me_key::right, 1000));
    CHECK(add(me_key::r | me_key::left | me_key::circle | me_key::square | me_key::triangle, 1500));
    CHECK(source.save(name.c_str()));
    MePadReplay replay;
    CHECK(replay.load(name.c_str()));
    CHECK_EQ(replay.seed(), 0xba987654u);
    CHECK_EQ(replay.size(), 5u);
    MePad<Reading> pad;
    MeProfile profile;
    profile.invert_y = true;
    bool paused = false;
    int menu_keys = 0;
    auto step = [&]() {
        float dt = .036f;
        Reading sample{};
        CHECK(pad.input.poll(sample, [&](Reading* out, int) { return int(replay.next(*out, dt)); }));
        const bool before = paused;
        pad.menu(before, [&](MeHudKey key) {
            CHECK(key == (before ? MeHudKey::Cross : MeHudKey::Start));
            paused = !before;
            ++menu_keys;
        });
        return pad.gameplay(dt, paused, before, &profile);
    };
    CHECK_EQ(step().dt, 1.f / 30.f);
    CHECK(!paused);
    CHECK_EQ(step().dt, 1.f / 30.f);
    CHECK(paused);
    const auto resume = step();
    CHECK_EQ(resume.dt, .036f);
    CHECK_EQ(resume.buttons, 0u);
    CHECK(!paused);
    const auto jump = step();
    CHECK_EQ(jump.buttons, uint32_t(MeL1 | MeR1));
    CHECK_EQ(jump.dt, 1.f / 60.f);
    CHECK(jump.ry < 128 && jump.rx > 128 && jump.ly == 0);
    CHECK_EQ(step().buttons, uint32_t(MeL2 | MeR2 | MeCircle | MeSquare | MeTriangle));
    CHECK_EQ(menu_keys, 2);
    Reading end{};
    float dt = 0;
    CHECK(!replay.next(end, dt));
    auto corrupt = [&](unsigned offset, uint8_t value) {
        CHECK(source.save(name.c_str()));
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(offset);
        f.put(char(value));
        f.close();
        CHECK(!replay.load(name.c_str()));
        CHECK_EQ(replay.size(), 0u);
    };
    corrupt(0, 0);      // magic
    corrupt(11, 0xff);  // huge frame count
    corrupt(8, 3);      // excess data
    corrupt(8, 6);      // truncated payload
    corrupt(16, 9);     // physical abort chord
    corrupt(19, 255);   // dt outside simulation range
    CHECK(!source.set_checkpoint("a/b"));
    CHECK(!source.set_checkpoint(std::string(kMeCheckpointNameMax + 1, 'a')));
    CHECK(source.set_checkpoint("SWAT_Response2"));
    CHECK(source.save(name.c_str()));
    CHECK(replay.load(name.c_str()));
    CHECK(replay.checkpoint() == "SWAT_Response2" && replay.size() == 5);
    CHECK(replay.next(end, dt) && end.buttons == me_key::start);
    corrupt(12, 0);      // empty name
    corrupt(12, 255);    // excessive length
    corrupt(13, 0);      // embedded terminator
    corrupt(11, 0xff);   // invalid count after a valid checkpoint
    CHECK(replay.checkpoint().empty());
    CHECK(source.set_checkpoint(""));
    CHECK(source.save(name.c_str()) && replay.load(name.c_str()));
    CHECK(replay.checkpoint().empty());
    std::filesystem::remove(path);
}

TEST(me_controls_swapped_sticks_keep_the_options_on_the_one_that_looks) {
    amr::vita::MePad<Reading> pad;
    MeProfile profile;
    profile.invert_y = true;
    profile.look_sensitivity = .5f;
    pad.input.last.lx = 200, pad.input.last.ly = 40, pad.input.last.rx = 128, pad.input.last.ry = 90;
    const auto plain = pad.gameplay(.03f, false, false, &profile);
    std::swap(pad.input.last.lx, pad.input.last.rx);
    std::swap(pad.input.last.ly, pad.input.last.ry);
    const auto swapped = pad.gameplay(.03f, false, false, &profile, true);
    CHECK(plain.lx == 200 && plain.ly == 40 && plain.ry > 128);
    CHECK(plain.lx == swapped.lx && plain.ly == swapped.ly && plain.rx == swapped.rx && plain.ry == swapped.ry);
}

TEST(me_controls_history_preserves_quick_release_and_jump_press) {
    using namespace amr::vita;
    MePad<Reading> pad;
    Reading sample{};
    const Reading history[] = {{100, 0}, {101, me_key::select}, {102, me_key::l}, {103, 0}};
    int count = 0;
    for (int i = 0; i < 3; ++i) {
        CHECK(pad.input.poll(sample, [&](Reading* out, int n) {
            const int length = std::min(n, 4);
            std::copy_n(history, length, out);
            return length;
        }));
        pad.menu(false, [&](MeHudKey key) {
            CHECK(key == MeHudKey::Select);
            ++count;
        });
        CHECK_EQ(pad.gameplay(1.f / 30, false, false, nullptr).buttons, i == 1 ? uint32_t(MeL1) : 0u);
    }
    CHECK_EQ(count, 1);
}

TEST(me_controls_detect_stationary_footing_changes) {
    for (int hz : {30, 60}) {
        vita::MeStallMonitor stalls;
        PadSample sample{};
        sample.dt = 1.f / hz;
        sample.ly = 0;
        // A 0.25 unit oscillation between a slanted face and a vertical
        // side used to reset the detector on every single frame.
        int alerts = 0;
        Vec3 pos{2800, -7003, 5409};
        for (int i = 0; i < hz; ++i) {
            const int mode = 1 + (i & 1);
            Vec3 to{pos.x, pos.y, 5409.f + .25f * (i & 1)};
            alerts += stalls.update(sample, pos, to, mode, mode, true);
            pos = to;
        }
        CHECK_EQ(alerts, 1);
        CHECK(stalls.longest > .9f);
        for (int i = 0; i < hz; ++i) {
            Vec3 to{pos.x, pos.y, pos.z - 1.f};
            CHECK(!stalls.update(sample, pos, to, 2, 2, true));
            pos = to;
        }
        for (int i = 0; i < hz; ++i)
            CHECK(!stalls.update(sample, pos, pos, 1, 1, false));
        sample.ly = 128;
        for (int i = 0; i < hz; ++i)
            CHECK(!stalls.update(sample, pos, pos, 1, 1, true));
        CHECK_EQ(stalls.held, 0.f);
    }
}

TEST(me_controls_30fps_history) {
    MeLivePad<Reading> pad;
    Reading level{};
    auto poll = [&](std::initializer_list<Reading> samples) {
        return pad.poll(level, [&](Reading* out, int count) {
            if (samples.size() == 0) return -1;
            if (count == 1) {
                *out = *(samples.end() - 1);
                return 1;
            }
            std::copy(samples.begin(), samples.end(), out);
            return int(samples.size());
        });
    };
    CHECK(poll({{UINT64_MAX - 2, 0}}));
    // Newest first across a wrap, then the same overlapping peek oldest first.
    CHECK(poll({{0, 0, 255}, {UINT64_MAX, MeL2}, {UINT64_MAX - 1, 0}}));
    CHECK_EQ(level.lx, 255);
    CHECK_EQ(level.buttons, 0u);
    CHECK_EQ(pad.gameplay(false, false), MeL2);
    CHECK(poll({{UINT64_MAX, MeL2}, {0, 0, 255}}));
    CHECK_EQ(pad.gameplay(false, false), 0u);
    CHECK(poll({{1, MeL1}, {1, 0, 64}}));
    CHECK_EQ(level.lx, 64);
    CHECK_EQ(pad.gameplay(false, false), 0u);
    CHECK(poll({{1, MeL2}}));
    CHECK_EQ(pad.gameplay(false, false), MeL2);
    for (int i = 1; i <= 3; ++i) {
        CHECK(!poll({}));
        CHECK_EQ(pad.gameplay(false, false), i == 3 ? 0u : uint32_t(MeL2));
    }
    CHECK_EQ(level.lx, 128);
    CHECK(poll({{0, MeL1}}));
    CHECK_EQ(pad.gameplay(false, false), MeL1);
}

// The driver keeps 64 samples, one per refresh. A tap inside a frame of 20 refreshes is 12 samples back.
TEST(me_controls_30fps_tap_in_a_long_frame) {
    std::vector<Reading> driver;
    const auto peek = [&](Reading* out, int count) {
        const int n = std::min(count, int(driver.size()));
        std::copy(driver.end() - n, driver.end(), out);
        return n;
    };
    driver = {{1, 0}};
    MeLivePad<Reading> pad;
    Reading level{};
    CHECK(pad.poll(level, peek));
    CHECK_EQ(pad.gameplay(false, false), 0u);
    for (uint64_t at = 2; at <= 21; ++at) driver.push_back({at, at == 8 || at == 9 ? uint32_t(MeL1) : 0u});
    CHECK(pad.poll(level, peek));
    CHECK_EQ(level.buttons, 0u);
    CHECK_EQ(pad.gameplay(false, false), uint32_t(MeL1));
    CHECK(pad.poll(level, peek));
    CHECK_EQ(pad.gameplay(false, false), 0u);  // once
}

TEST(me_controls_30fps_gameplay_edges) {
    MeLivePad<Reading> pad;
    MeParkourInput input;
    std::vector<std::string> events;
    uint64_t stamp = 0;
    bool paused = false;
    auto frame = [&](std::initializer_list<uint32_t> levels, bool menu = false, uint32_t consumed = 0) {
        Reading level{};
        CHECK(pad.poll(level, [&](Reading* out, int count) {
            CHECK(int(levels.size()) <= count);
            for (auto mask : levels) *out++ = Reading{++stamp, mask};
            return int(levels.size());
        }));
        pad.menu_consumed |= consumed;
        const auto buttons = pad.gameplay(menu, paused);
        paused = menu;
        if (!menu) input.update(buttons, [&](const char* command) { events.emplace_back(command); }, pad.again);
        return buttons;
    };
    frame({MeL2});
    frame({MeL2}, true);
    frame({MeL2 | MeCross}, false, MeCross);
    frame({MeCross});
    frame({0});
    CHECK(events == std::vector<std::string>({"Crouch", "StopCrouch"}));
    events.clear();
    constexpr uint32_t chord = MeL1 | MeL2 | MeSquare;
    static_assert(chord == 82);
    frame({chord});
    frame({chord});
    frame({0, chord});  // let go and pressed again: one tick gets both, as the PC does
    CHECK_EQ(events.size(), size_t(9));
    CHECK_EQ(frame({chord}), chord);
    CHECK_EQ(events.size(), size_t(9));
    frame({0});
    CHECK(events == std::vector<std::string>({"Jump", "Crouch", "AttackPress",
          "StopJump", "StopCrouch", "AttackRelease", "Jump", "Crouch", "AttackPress",
          "StopJump", "StopCrouch", "AttackRelease"}));
    events.clear();
    frame({MeL1 | MeL2});
    frame({0}, true);
    frame({MeL1 | MeL2}, true);
    frame({MeL1 | MeL2 | MeCircle}, false, MeCircle);
    frame({MeL1 | MeL2 | MeCircle});
    frame({0});
    CHECK(events == std::vector<std::string>({"Jump", "Crouch", "StopJump", "StopCrouch",
          "Jump", "Crouch", "StopJump", "StopCrouch"}));
    events.clear();
    frame({MeL2, 0}, true);
    frame({0}, true);
    frame({0});
    CHECK(events.empty());
    // Releasing and re-pressing a consumed menu key restores gameplay.
    frame({0}, true);
    frame({MeCross}, false, MeCross);
    frame({0, MeCross});
    frame({0});
    CHECK(events == std::vector<std::string>({"UsePress", "UseRelease"}));
}

TEST(me_controls_30fps_look_round_trip) {
    for (float sensitivity : {.5f, 1.f, 2.f}) for (bool invert : {false, true}) {
        for (int x : {0, 38, 64, 109, 128, 147, 192, 218, 255}) {
            for (int y : {0, 38, 64, 109, 128, 147, 192, 218, 255}) {
                const auto raw = me_stick(pad_binding_axis(x, false, 0).raw,
                                          pad_binding_axis(y, invert, 0).raw);
                const float scale = sensitivity / std::max(1.f, sensitivity * std::hypot(raw[0], raw[1]));
                int rx = x, ry = y;
                shape_look_stick(rx, ry, sensitivity, invert);
                CHECK(rx >= 0 && rx <= 255 && ry >= 0 && ry <= 255);
                const auto out = me_stick(pad_binding_axis(rx, false, 0).raw,
                                          pad_binding_axis(ry, false, 0).raw);
                CHECK_NEAR(out[0], scale * raw[0], .006f);
                CHECK_NEAR(out[1], scale * raw[1], .006f);
            }
        }
    }
}

TEST(me_controls_30fps_vita_stick_response) {
    for (int i = 0; i < 360; ++i) {
        const float angle = i * 6.283185307f / 360.f;
        const float x = std::cos(angle), y = std::sin(angle);
        float previous = 0;
        for (float r : {0.f, .1f, .25f, .5f, .75f, 1.f}) {
            const auto v = me_stick(r*x, r*y);
            const float length = std::hypot(v[0], v[1]);
            CHECK_NEAR(length, std::max(0.f, (r - .15f) / .85f), 1.e-6);
            CHECK_NEAR(v[0]*y - v[1]*x, 0.f, 1.e-6);
            if (r >= .25f) CHECK(length > previous);
            previous = length;
        }
    }
    const auto corner = me_stick(-1, 1);
    CHECK_NEAR(std::hypot(corner[0], corner[1]), 1.f, 1.e-6);
    CHECK(corner[0] < 0 && corner[1] > 0);
    // The stick that walks leaves a pushed corner to the script, which asks for .96 on one axis before it shortens the pair.
    const auto pushed = me_walk_stick(.9921f, .4062f);
    CHECK(pushed[0] == .9921f && pushed[1] == .4062f);
    for (float r : {.1f, .5f, .95f}) CHECK(me_walk_stick(.8f*r, -.6f*r) == me_stick(.8f*r, -.6f*r));
    // Standalone bindings retain their specified axial cut and Y convention.
    CHECK_EQ(float(pad_binding_axis(160, false, .3f)), 0.f);
    CHECK_EQ(float(pad_binding_axis(0, true, .3f)), 1.f);
}

// A route compared with a recording of the PC: the script has to get the values of the PC, a cut of 30% on each axis.
TEST(me_controls_30fps_route_stick_as_on_pc) {
    const auto on_pc = [](int v) {
        const float raw = (v - 128) / 128.f;
        return std::abs(raw) <= .3f ? 0.f : std::copysign((std::abs(raw) - .3f) / .7f, raw);
    };
    float without = 0;
    for (int x = 0; x < 256; ++x) for (int y = 0; y < 256; ++y) {
        const float want_x = on_pc(x), want_y = on_pc(y);
        const bool corner = std::hypot(want_x, want_y) > 1.f;
        PadSample pad{};
        pad.lx = pad.rx = x;
        pad.ly = pad.ry = y;
        const auto got = [](int bx, int by, bool walks = true) {
            return (walks ? me_walk_stick : me_stick)(pad_binding_axis(bx, false, 0).raw, pad_binding_axis(by, false, 0).raw);
        };
        const auto plain = got(pad.lx, pad.ly);
        if (!corner) without = std::max(without, std::hypot(plain[0] - want_x, plain[1] - want_y));
        vita::stick_as_on_pc(pad);
        const auto walk = got(pad.lx, pad.ly);
        CHECK_NEAR(walk[0], want_x, .007f);
        CHECK_NEAR(walk[1], want_y, .007f);
        if (corner) continue;  // the stick that looks stays inside the unit circle
        const auto look = got(pad.rx, pad.ry, false);
        CHECK_NEAR(look[0], want_x, .007f);
        CHECK_NEAR(look[1], want_y, .007f);
    }
    CHECK(without > .15f);  // the same bytes give another walk without it
}

// Use the same physical samples and script path in both maps. UE3 measures
// rotation in 65536 units per revolution and truncates each tick to an int.
template<class Tick>
void exercise_sticks(World& w, Tick tick) {
    auto* player = w.local_player();
    auto* pc = player->controller();
    auto* input = player->player_input();
    auto* pawn = w.get_object(pc, "Pawn");
    auto rotation = [&] { return w.get_rot(pc, "Rotation"); };
    auto location = [&] { return w.get_vec(pawn, "Location"); };
    CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_byte(pc, "bIgnoreLookInput"));
    CHECK(!w.get_bool(pc, "bCinematicMode"));
    // PlayerInput scales look by GetFOVAngle. After_Intro replaces the
    // pawn and its first camera update changes the default lens to 85.
    tick(PadSample{1.f / 30});
    std::array<float, 4> yaw_rate{}, pitch_rate{};
    for (int hz : {60, 30}) {
        PadSample idle;
        idle.dt = 1.f / hz;
        float last_forward = 0, last_strafe = 0, last_turn = 0, last_look = 0;
        for (int i = 0; i < 4; ++i) {
            const int deflection = 32 * (i + 1);
            for (int side : {0, 1}) {
                PadSample pad = idle;
                if (side) pad.lx = pad.ry = 128 - deflection;
                else pad.ly = pad.rx = 128 - deflection;
                for (int frame = 0; frame < 4; ++frame) {
                    const auto before = rotation();
                    tick(pad);
                    const auto after = rotation();
                    const float raw = w.get_float(input, side ? "RawJoyRight" : "RawJoyUp");
                    const float look = w.get_float(input, side ? "RawJoyLookUp" : "RawJoyLookRight");
                    const float move = w.get_float(input, side ? "aStrafe" : "aForward");
                    const float delta = w.get_float(input, side ? "aLookUp" : "aTurn");
                    CHECK_NEAR(raw, (side ? -1 : 1) * ((i+1)*.25f - .15f) / .85f, 1.e-5);
                    CHECK_NEAR(look, -std::fabs(raw), 1.e-5);
                    CHECK_NEAR(move, raw, 1.e-5);
                    CHECK(side ? angle_delta(after.pitch, before.pitch) > 0
                               : angle_delta(after.yaw, before.yaw) < 0);
                    auto& rate = side ? pitch_rate[i] : yaw_rate[i];
                    if (hz == 60 && !frame) rate = delta * hz;
                    CHECK_NEAR(delta * hz, rate, .1f);
                    if (!frame) {
                        auto& prev_move = side ? last_strafe : last_forward;
                        auto& prev_look = side ? last_look : last_turn;
                        CHECK(std::fabs(move) > prev_move && std::fabs(delta) > prev_look);
                        prev_move = std::fabs(move);
                        prev_look = std::fabs(delta);
                    }
                }
                // Reverse both sticks, keeping the probes on the same roof.
                pad = idle;
                (side ? pad.ry : pad.rx) = std::min(255, 128 + deflection);
                (side ? pad.lx : pad.ly) = std::min(255, 128 + deflection);
                for (int n = 0; n < 4; ++n) tick(pad);
                for (int n = 0; n < hz / 2; ++n) tick(idle);
            }
        }
    }

    PadSample pad;
    pad.dt = 1.f / 30;
    pad.rx = 255;
    int turned = 0;
    for (int i = 0; i < 240 && turned < 65536; ++i) {
        const auto before = rotation();
        tick(pad);
        const int change = angle_delta(rotation().yaw, before.yaw);
        CHECK(change > 0 && change < 2048);
        turned += change;
    }
    CHECK(turned >= 65536);
    pad.rx = 128;
    // Alternate opposing directions to stay clear of parapets.
    for (int i : {0, 4, 2, 6, 1, 5, 3, 7}) {
        const float angle = i * .785398163f;
        const float forward = std::cos(angle), right = std::sin(angle);
        const auto start = location();
        float x[3], y[3], z[3];
        rot_axes(0, rotation().yaw, 0, x, y, z);
        pad.ly = 128 - int(std::round(80 * forward));
        pad.lx = 128 + int(std::round(80 * right));
        for (int n = 0; n < 6; ++n) tick(pad);
        const auto end = location();
        const float along = (end.x-start.x)*(forward*x[0] + right*y[0]) +
                            (end.y-start.y)*(forward*x[1] + right*y[1]);
        if (along <= 3.f)
            std::printf("    heading %d travel %.1f from %.1f %.1f to %.1f %.1f\n",
                        i, along, start.x, start.y, end.x, end.y);
        CHECK(along > 3.f);
        pad.ly = pad.lx = 128;
        for (int n = 0; n < 24; ++n) tick(pad);
    }
    CHECK(w.get_object(pc, "Pawn") == pawn);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(me_controls_30fps_sp00_intro_and_gap) {
    const char* pack = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!pack || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(pack, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn) throw std::runtime_error("SP00 start " + game.error);
    auto* pc = game.player_controller;
    auto track = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    auto rotation = [&] { return w.get_rot(pc, "Rotation"); };
    auto location = [&] { return w.get_vec(w.get_object(pc, "Pawn"), "Location"); };
    auto view = [&] {
        PlayerCameraPOV pov;
        if (!session.player_view(pov, why)) throw std::runtime_error(why);
        return pov;
    };
    double ms = 0;
    auto tick = [&](const PadSample& pad) {
        ms += pad.dt * 1000.;
        hud.tick(uint32_t(ms));
        ms -= uint32_t(ms);
        if (!session.tick_pad(pad)) throw std::runtime_error("lost SP00 gameplay tick");
    };
    auto hold = [&](int count, int ly = 128, int rx = 128, uint32_t buttons = 0) {
        PadSample pad;
        pad.dt = 1.f / 30;
        pad.ly = ly;
        pad.rx = rx;
        pad.buttons = buttons;
        for (int i = 0; i < count; ++i) tick(pad);
    };
    for (int i = 0; i < 600 && hud.state().prompt.find("[L]") == std::string::npos; ++i) hold(1);
    CHECK_EQ(track(), 36);
    CHECK_EQ(w.get_byte(pc, "bIgnoreMoveInput"), 1);
    const auto start = location();
    const int yaw = rotation().yaw;
    hold(12, 0, 255);
    CHECK(w.get_byte(pc, "bIgnoreMoveInput") && !w.get_byte(pc, "bIgnoreLookInput"));
    CHECK_EQ(w.get_float(game.player_input, "RawJoyUp"), 1.f);
    CHECK_EQ(w.get_float(game.player_input, "aForward"), 0.f);
    CHECK(angle_delta(rotation().yaw, yaw) > 0);
    hold(12, 0, 0);
    hold(4500, 0);
    CHECK_NEAR(location().x, start.x, 1.f);
    CHECK_NEAR(location().y, start.y, 1.f);
    CHECK_EQ(track(), 36);
    hold(6, 128, 128, MeL1);
    hold(60);
    CHECK(hud.state().prompt.find("[R]") != std::string::npos);
    // OnPlayerSetMove reapplies the walkthrough lock on landing. GOG
    // reaches two here, then StopMove clears it for the next transition.
    CHECK_EQ(w.get_byte(pc, "bIgnoreMoveInput"), 2);
    hold(12, 128, 128, MeL2);
    CHECK_EQ(w.get_byte(pc, "bDuck"), 1);
    hold(15);
    CHECK_EQ(w.get_byte(pc, "bDuck"), 0);
    CHECK_EQ(w.get_byte(pc, "bIgnoreMoveInput"), 1);
    CHECK(hud.state().prompt.find("[SELECT]") != std::string::npos);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK_EQ(track(), 0);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    hold(12);
    CHECK_EQ(track(), 1);
    CHECK(!w.get_byte(pc, "bIgnoreMoveInput"));

    // Reach the first checkpoint before requesting the light restart.
    hold(100, 0);
    CHECK(w.get_object(game.game, "LastCheckPoint"));
    CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    session.press_hud(MeHudKey::Down);
    CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    hold(12, 0);
    CHECK_EQ(w.get_byte(pc, "bIgnoreMoveInput"), 0);
    CHECK_EQ(w.get_byte(pc, "bIgnoreLookInput"), 0);
    CHECK_EQ(w.get_float(game.player_input, "aForward"), 1.f);
    hold(1);
    CHECK_EQ(w.get_float(game.player_input, "aForward"), 0.f);

    // Run off the lip. The trim of the far wall is out of her reach (me_fall_death_sp00_first_gap has the numbers of the PC),
    // so nothing stops the fall. The log's -3324 is the eye, not the pawn origin. Let ResetPlayer
    // restore both rotations once, then ensure idle never resets control.
    hold(1, 128, 167);
    bool fell = false, respawned = false, hung = false;
    for (int n = 0; n < 500 && !respawned; ++n) {
        hold(1, fell ? 128 : 0);
        const auto pos = location();
        hung = hung || w.get_byte(game.pawn, "MovementState") == 3;
        if (pos.z < 5300) fell = true;
        respawned = fell && std::fabs(pos.x + 3332.3f) < 2 && pos.z > 5840;
    }
    CHECK(!hung);
    CHECK(fell && respawned);
    if (!respawned) return;
    // Allow the 0.2 s fallinguncontrolled blend-out to settle after respawn.
    hold(10);
    CHECK_EQ(w.get_byte(pc, "bIgnoreMoveInput"), 0);
    CHECK_EQ(w.get_byte(pc, "bIgnoreLookInput"), 0);
    CHECK_EQ(w.get_byte(pc, "bDuck"), 0);
    const auto eye = view().location;
    CHECK_NEAR(eye.x, -3328, 10);
    CHECK_NEAR(eye.y, -7914.6f, 4);
    CHECK_NEAR(eye.z, 5915, 6);
    CHECK_EQ(track(), 1);
    // At owner frames 7201 and 7501 the animated eye moves away from
    // neutral and back. Sample the controller independently throughout.
    const auto spawn = rotation();
    int max_idle_pitch = 0;
    for (int i = 0; i < 1365; ++i) {
        hold(1);
        const auto control = rotation();
        // Ignore at most 2 Unreal rotation units (~0.01 deg) of exponential
        // post-fall pitch decay toward zero while still catching real drift.
        if (angle_delta(control.yaw, spawn.yaw) || std::abs(angle_delta(control.pitch, spawn.pitch)) > 2)
            throw std::runtime_error("SP00 idle changed control rotation");
        max_idle_pitch = std::max(max_idle_pitch, std::abs(angle_delta(view().rotation.pitch, control.pitch)));
    }
    std::printf("    SP00 respawn eye %.1f %.1f %.1f idle pitch excursion %d\n",
                eye.x, eye.y, eye.z, max_idle_pitch);
    PadSample look;
    look.dt = 1.f / 30;
    look.rx = 192;
    look.ry = 64;
    const auto before = rotation();
    for (int i = 0; i < 15; ++i) tick(look);
    const auto aimed = rotation();
    CHECK(angle_delta(aimed.yaw, before.yaw) > 0 && angle_delta(aimed.pitch, before.pitch) > 0);
    for (int i = 0; i < 300; ++i) {
        hold(1);
        CHECK_EQ(angle_delta(rotation().yaw, aimed.yaw), 0);
        CHECK_EQ(angle_delta(rotation().pitch, aimed.pitch), 0);
    }
    const auto camera = view().rotation;
    CHECK_NEAR(angle_delta(camera.yaw, aimed.yaw), 0, 50);
    CHECK_NEAR(angle_delta(camera.pitch, aimed.pitch), 0, 50);
    exercise_sticks(w, tick);

    // Owner frames 1378 and 1395: the chord gives way to Triangle.
    // Keep forward held across the release, then return both axes to rest.
    hold(1, 0, 128, MeL1 | MeL2 | MeSquare);
    CHECK_EQ(w.get_byte(pc, "bDuck"), 1);
    hold(1, 0, 128, MeTriangle);
    CHECK_EQ(w.get_byte(pc, "bDuck"), 0);
    CHECK_EQ(w.get_float(game.player_input, "RawJoyUp"), 1.f);
    hold(60);
    CHECK_EQ(w.get_float(game.player_input, "aBaseY"), 0.f);
    CHECK_EQ(w.get_float(game.player_input, "aStrafe"), 0.f);
    CHECK_EQ(w.get_float(game.player_input, "aForward"), 0.f);
    CHECK(!w.get_bool(game.player_input, "bEdgeForward"));
    CHECK_EQ(w.get_byte(pc, "bIgnoreMoveInput"), 0);
    CHECK_EQ(w.get_byte(pc, "bIgnoreLookInput"), 0);

    // GOG v536 uses reference-counted PlayerController functions. A global
    // flatten-to-bool workaround would prematurely release another owner.
    for (const char* kind : {"Move", "Look"}) {
        const std::string fn = std::string("Ignore") + kind + "Input";
        const std::string flag = "b" + fn, param = std::string("bNew") + kind + "Input";
        auto ignore = [&](bool on) {
            CHECK(w.event_parms(pc, fn.c_str(), [&](Function* f, uint8_t* args) {
                auto* p = f->find_prop(names().make(param.c_str()));
                if (!p || p->pk != PropKind::Bool) throw std::runtime_error("unexpected " + fn);
                bool_set(p, args + p->offset, on);
            }));
        };
        ignore(true);
        ignore(true);
        CHECK_EQ(w.get_byte(pc, flag.c_str()), 2);
        ignore(false);
        CHECK_EQ(w.get_byte(pc, flag.c_str()), 1);
        CHECK(w.event(pc, "ResetPlayerMovementInput"));
        CHECK_EQ(w.get_byte(pc, flag.c_str()), 0);
        ignore(false);
        CHECK_EQ(w.get_byte(pc, flag.c_str()), 0);
    }
}

TEST(me_controls_30fps_sp01_after_intro) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    std::string why;
    if (!session.advance_to_playable_start(why)) throw std::runtime_error(why);
    CHECK(session.active_checkpoint() == "After_Intro");
    exercise_sticks(session.scene.world, [&](const PadSample& pad) {
        if (!session.tick(pad)) throw std::runtime_error("lost SP01 gameplay tick");
    });
}
}  // namespace
