// Reproduce a live SP00 route using only physical controls. No teleportation,
// script dispatch, pawn property writes or camera corrections.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/audio_runtime.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "vita/me_pad_replay.h"

using namespace amr;
using namespace amr::vita;
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

struct Options {
    unsigned seed = 0;
    int hz = 30;
    bool jitter = false, restart = false, realtime = false, trace = false, stairs = false, fall_frame = false;
    float wobble = 0;  // milliseconds a frame may be longer or shorter
    float lane = 0, jump = -940, slide = 842, rail = 2790, shelf = -6410, lip = -5445;
    const char* output = nullptr;
    const char* input = nullptr;
    const char* goal = "meet";
};

struct Reading {
    uint64_t timeStamp = 0;
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
};

uint8_t axis(float x) { return uint8_t(std::clamp(int(std::round(x)), 0, 255)); }
int delta(int a, int b) { return ((a - b + 32768) & 65535) - 32768; }

struct Run {
    const Options& opt;
    MeWorld& scene;
    World& w;
    MeHud& hud;
    GameStartup game;
    MePad<Reading> pad;
    MePadReplay tape;
    PlayerCameraPOV eye{};
    Object* pawn;
    Object* pc;
    Object* checkpoint = nullptr;
    unsigned random, frame = 0;
    MeStallMonitor stalls;
    float elapsed = 0;
    double hud_ms = 0;
    int track = -1, move = -1, phys = -1, lock = -1, yaw = 0, alerts = 0;
    Vec3 pos{}, vel{};
    bool moves[256]{}, tracks[256]{};
    const char* stage = "intro";

    Run(const Options& o, MeWorld& session, MeHud& h)
        : opt(o), scene(session), w(scene.world), hud(h), game(session.start()), tape(o.seed),
          pawn(game.pawn), pc(game.player_controller), random(o.seed) {
        require(game.error.empty() && pawn && pc && game.player_input, "startup " + game.error);
        PadSample neutral;
        neutral.dt = 1.f / 60.f;
        scene.tick_pad(neutral);
        std::string error;
        if (!scene.player_view(eye, error)) throw std::runtime_error(error);
        pos = w.get_vec(pawn, "Location");
    }

    int vary(int amplitude) {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return random ? int(random % (2 * amplitude + 1)) - amplitude : 0;
    }

    void mark(const char* label) const {
        const auto& p = pad.input.last;
        const auto cp = checkpoint ? checkpoint->path() : std::string();
        std::printf("%s f=%u t=%.3f phase=%s track=%d m=%d ph=%d ign=%d "
                    "pos=%.2f,%.2f,%.2f vel=%.2f,%.2f,%.2f yaw=%d eye=%.2f,%.2f,%.2f "
                    "pad=%u,%u,%u,%u,%u cp=%s\n", label, frame, elapsed, stage, track, move, phys, lock,
                    pos.x, pos.y, pos.z, vel.x, vel.y, vel.z, yaw, eye.location.x, eye.location.y, eye.location.z,
                    unsigned(p.lx), unsigned(p.ly), unsigned(p.rx), unsigned(p.ry), unsigned(p.buttons),
                    cp.empty() ? "-" : cp.c_str() + (cp.rfind('.') + 1));
    }

    void tick(Reading next, float dt) {
        ++frame;
        require(pad.input.poll(next, [&](Reading* out, int) { *out = next; return 1; }), "bad pad");
        const bool before = hud.state().menu != MeHudMenu::None;
        pad.menu(before, [&](MeHudKey key) {
            const auto action = scene.press_hud(key);
            require(action != MeHudAction::QuitToMenu && action != MeHudAction::Restart, "scene exit");
        });
        const bool paused = hud.state().menu != MeHudMenu::None;
        const auto sample = pad.gameplay(dt, paused, before, hud.profile());
        elapsed += sample.dt;
        hud_ms += double(sample.dt) * 1000.;
        auto ms = uint32_t(hud_ms);
        hud_ms -= ms;
        hud.tick(ms);
        if (!paused) scene.tick_pad(sample);
        std::string error;
        if (!scene.player_view(eye, error)) throw std::runtime_error(error);
        pawn = w.get_object(pc, "Pawn");
        require(pawn && w.is_live(pawn), "pawn unavailable");
        const int old_track = track, old_move = move, old_lock = lock;
        const auto last = pos;
        pos = w.get_vec(pawn, "Location");
        vel = w.get_vec(pawn, "Velocity");
        yaw = delta(w.get_rot(pc, "Rotation").yaw, 0);
        move = w.get_byte(pawn, "MovementState");
        phys = w.get_byte(pawn, "Physics");
        lock = w.get_byte(pc, "bIgnoreMoveInput");
        track = w.get_byte(game.game, "ActiveMovementChallenge");
        auto* next_cp = w.get_object(game.game, "LastCheckPoint");
        if (next_cp != checkpoint) {
            checkpoint = next_cp;
            mark("checkpoint");
        }
        if (old_track != track) hud.tutorial_challenge_started(uint8_t(track));
        moves[move] = true;
        tracks[track] = true;
        require(std::isfinite(pos.x + pos.y + pos.z + vel.x + vel.y + vel.z + eye.location.x +
                              eye.location.y + eye.location.z + eye.fov), "non-finite player state");
        if (opt.trace || old_move != move || old_track != track || old_lock != lock || frame % opt.hz == 0)
            mark("step");

        if (stalls.update(sample, last, pos, move, phys, !paused && !lock)) {
            ++alerts;
            mark("stationary");
        }
    }

    void step(unsigned buttons = 0, int lx = 128, int ly = 128, int rx = 128, int ry = 128) {
        const auto ticks = unsigned((60000 + (opt.jitter ? vary(7200) : 0)) / opt.hz + (opt.wobble > 0 ? vary(int(opt.wobble * 60)) : 0));
        require(tape.append(axis(lx), axis(ly), axis(rx), axis(ry), buttons, opt.realtime ? 0u : ticks),
                "input duration or count out of range");
        Reading raw;
        float dt = float(ticks) / 60000.f;
        require(tape.next(raw, dt), "missing recorded input");
        tick(raw, dt);
    }

    void hold(float seconds, unsigned buttons = 0, int lx = 128, int ly = 128, int rx = 128) {
        const float end = elapsed + seconds - .5f / opt.hz;
        do step(buttons, lx, ly, rx); while (elapsed < end);
    }

    template<class Until, class Input>
    void drive(const char* name, float limit, Until until, Input input) {
        stage = name;
        const float end = elapsed + limit;
        while (!until() && elapsed < end) input();
        mark("waypoint");
        require(until(), std::string("timeout at ") + stage);
    }

    void intro() {
        auto prompt = [&](const char* text) {
            drive(text, 24, [&]{ return hud.state().prompt.find(text) != std::string::npos; }, [&]{ step(); });
        };
        prompt("[L]");
        hold(.4f + .01f * vary(20));
        hold(.2f + .01f * vary(10), me_key::l);
        prompt("[R]");
        hold(.55f + .01f * vary(18));
        hold(.48f + .01f * vary(15), me_key::r);
        hold(.3f);
        prompt("[SELECT]");
        step(me_key::select);
        step();
        require(hud.state().menu == MeHudMenu::Objectives, "objectives unavailable");
        hold(.36f + .01f * vary(25));
        step(me_key::select);
        hold(.4f);
        require(hud.state().menu == MeHudMenu::None && track == 1 && !lock, "objectives did not unlock");
        if (opt.restart) {
            stage = "restart";
            if (opt.seed & 1)
                drive("restart", 6, [&]{ return checkpoint && pos.x > -2600.f; }, [&]{ step(0, 128, 0); });
            else hold(2.4f, 0, 128, 0);
            step(me_key::start);
            hold(.2f);
            step(me_key::down);
            hold(.2f);
            step(me_key::cross);
            hold(.4f);
            require(hud.state().menu == MeHudMenu::None && track == 1 && !lock, "checkpoint did not unlock");
        }
        std::fill(std::begin(moves), std::end(moves), false);
        mark("start");
    }

    // Aim the left stick at a rolling point on the desired line. Resolve the
    // direction in the current camera frame, as on a physical controller.
    void forward(float lane, bool north, unsigned buttons = 0) {
        const float side = north ? pos.x - lane : lane - pos.y;
        const float aim = (north ? 16384.f : 0.f) - yaw;
        const float angle = aim * (3.14159265f / 32768.f) + std::atan2(std::clamp(side, -260.f, 260.f), 365.f);
        step(buttons, axis(128.f + 128.f * std::sin(angle) + vary(5)),
             axis(128.f - 128.f * std::cos(angle) + vary(2)), 128 + vary(11), 128 + vary(7));
    }

    bool goal(const char* g) const { return std::strcmp(g, opt.goal) == 0; }

    void route() {
        intro();
        if (goal("intro")) return;
        const float lane = -7904.f + opt.lane;
        float offset = vary(58);
        drive("run", 9, [&]{ return pos.x >= opt.jump; }, [&] {
            if (frame % opt.hz == 0) offset = vary(65);
            forward(lane + (pos.x < -1600 ? offset : 0.f), false);
        });
        const float jump_end = elapsed + .2f + .01f * vary(12);
        stage = "jump";
        do forward(lane, false, me_key::l); while (elapsed < jump_end);
        require(moves[11] && track == 1, "no takeoff");
        if (goal("fall")) {
            const auto glide = elapsed + 2.5f;
            drive("drop", 15, [&]{ return moves[72] && move == 1 && !lock; }, [&] {
                if (move == 3) step(me_key::r);
                else step(0, 128, elapsed < glide ? 0 : 128);
            });
            hold(.4f);
            require(moves[72] && !lock && pos.x < -2600 && track == 1 && move == 1, "no fall recovery");
            const auto x = pos.x;
            hold(1.0f, 0, 128, 0);
            require(pos.x >= x + 120.f && !lock, "no control after death");
            return;
        }
        drive("gap", 4, [&]{return track == 2 && move == 1;}, [&]{forward(lane, false);});
        require(!moves[72] && pos.x > -380, "missed first gap");
        if (goal("gap")) return;
        const float pipe = lane + vary(25);
        drive("pipe", 3, [&]{return pos.x >= opt.slide;}, [&]{forward(pipe, false);});
        const float release = 1305.f + vary(64);
        drive("slide", 2, [&]{return pos.x >= release;}, [&]{forward(pipe, false, me_key::r);});
        require(moves[16], "missed slide");
        drive("rise", 3, [&]{return track == 3 && move == 1;}, [&]{forward(pipe, false);});
        if (goal("slide")) {
            hold(.7f);
            return;
        }

        // Turn using the right stick. The first-person camera may still be
        // catching up on the last few frames before the rail.
        drive("approach", 4, [&]{return pos.x >= opt.rail - 115.f;}, [&]{forward(pipe, false);});
        hold(.73f);
        drive("turn", 2, [&]{return std::abs(delta(16384, yaw)) < 450;}, [&]{
            const int error = delta(16384, yaw);
            const int amount = std::clamp(int(std::abs(error) * opt.hz / 330.f), 43, 127);
            step(0, 128, 128, 128 + (error > 0 ? amount : -amount));
        });
        hold(.35f);
        const auto rail = opt.rail;
        if (opt.stairs) {
            // Require contact with the sloped treads between the posts.
            bool on_steps = false;
            drive("stairs", 4, [&]{return pos.y >= -7000.f && move == 1;}, [&]{
                forward(rail, true);
                const auto& info = pawn_movement_info(pawn);
                on_steps |= pos.y > -7550 && pos.y < -7100 && info.on_floor && info.floor_normal.z < .9f;
            });
            require(on_steps && !moves[9] && track == 3, "missed stair opening");
        } else {
            const float launch = -7660.f + vary(18);
            drive("planks", 3, [&]{return pos.y >= launch;}, [&]{forward(rail, true);});
            const float leave = elapsed + .36f + .01f * vary(9);
            // The fall from the rail may end on the planks or hanging
            // from their lip. Wait out the hang animation before a fresh
            // L press. A short approach can also land below the planks.
            bool pulled = false, retried = false;
            drive("rail", 9, [&]{return pos.y >= -7000.f && pos.z > 5360 && move == 1;}, [&]{
                if (move == 3 && !pulled) {
                    hold(1.5f);
                    hold(.25f, me_key::l, 128, 0);
                    pulled = true;
                } else if (move == 1 && pos.z < 5110.f && !retried) {
                    hold(.53f, 0, 128, 255);
                    hold(.44f, 0, 128, 0);
                    hold(.35f, me_key::l, 128, 0);
                    retried = true;
                } else forward(rail, true, elapsed < leave ? me_key::l : 0);
            });
            require(moves[9] && track == 3, "no rail vault");
        }
        if (goal("rail")) return;
        const float second = 2845.f + vary(52);
        // The intermediate roof narrows near the left lane. Run or
        // jump across the step before lining up the last takeoff.
        if (opt.shelf < 0.f) {
            drive("step", 3, [&]{return pos.y >= opt.shelf;}, [&]{forward(second, true);});
            const float jump = elapsed + .25f + .01f * vary(8);
            do forward(second, true, me_key::l); while (elapsed < jump);
        }
        drive("shelf", 5, [&]{return pos.y >= opt.lip;}, [&]{forward(second, true);});
        require(move == 1 && track == 3 && std::abs(pos.z - 5132) < 10, "missed second takeoff");
        const float release2 = elapsed + .31f + .01f * vary(14);
        drive("landing", 4, [&]{return track == 5;},
              [&]{ forward(second, true, elapsed < release2 ? me_key::l : 0); });
        require(tracks[2] && tracks[3] && !moves[72], "unexpected death");
        stage = "celeste";
        hold(17.8f);
        require(!lock && !w.get_byte(pc, "bIgnoreLookInput"), "input locked after cutscene");
        mark("control");
    }

    void run() {
        if (opt.input) {
            stage = "replay";
            require(tape.load(opt.input), "invalid replay");
            Reading raw;
            float dt = 1.f / opt.hz;
            while (tape.next(raw, dt)) {
                tick(raw, dt);
                dt = 1.f / opt.hz;
            }
        } else {
            route();
        }
    }

    void result(const char* status) {
        mark(status);
        std::printf("result seed=%u hz=%d jitter=%d restart=%d lane=%.0f jump=%.0f slide=%.0f rail=%.0f "
                    "lip=%.0f status=%s phase=%s frames=%u track=%d max_still=%.3f alerts=%d shelf=%.0f stairs=%d\n",
                    tape.seed(), opt.hz, int(opt.jitter), int(opt.restart), opt.lane, opt.jump, opt.slide,
                    opt.rail, opt.lip, status, stage, frame, track, stalls.longest, alerts, opt.shelf, int(opt.stairs));
        if (opt.output) require(tape.save(opt.output), "could not save replay");
    }
};

float number(const char* text) {
    char* end = nullptr;
    float n = std::strtof(text, &end);
    require(text != end && !*end && std::isfinite(n) && std::abs(n) < 1.e7f, "invalid number");
    return n;
}

Options parse(int argc, char** argv) {
    Options o;
    bool custom_rail = false;
    for (int i = 1; i < argc; ++i) {
        std::string key = argv[i];
        auto value = [&]() {
            require(i + 1 < argc, "missing " + key);
            return argv[++i];
        };
        if (key == "--seed") {
            const float seed = number(value());
            require(seed >= 0 && seed == std::floor(seed), "expected nonnegative integer seed");
            o.seed = unsigned(seed);
        } else if (key == "--hz") o.hz = int(number(value()));
        else if (key == "--lane") o.lane = number(value());
        else if (key == "--jump") o.jump = number(value());
        else if (key == "--slide") o.slide = number(value());
        else if (key == "--rail") { o.rail = number(value()); custom_rail = true; }
        else if (key == "--stairs") o.stairs = true;
        else if (key == "--shelf") o.shelf = number(value());
        else if (key == "--lip") o.lip = number(value());
        else if (key == "--out") o.output = value();
        else if (key == "--in") o.input = value();
        else if (key == "--goal") o.goal = value();
        else if (key == "--restart") o.restart = true;
        else if (key == "--jitter") o.jitter = true;
        else if (key == "--realtime") o.realtime = true;
        else if (key == "--trace") o.trace = true;
        else if (key == "--fall-frame") o.fall_frame = true;
        else if (key == "--wobble") o.wobble = number(value());
        else throw std::runtime_error("unknown option " + key);
    }
    if (o.stairs && !custom_rail) o.rail = 2950.f;
    require(o.hz == 30 || o.hz == 40 || o.hz == 60, "expected --hz 30, 40 or 60");
    require(o.wobble >= 0 && o.wobble <= 8, "expected --wobble 0 to 8 ms");
    const std::string goal = o.goal;
    require(goal == "intro" || goal == "fall" || goal == "gap" || goal == "slide" ||
            goal == "rail" || goal == "meet", "expected --goal intro|fall|gap|slide|rail|meet");
    return o;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const auto opt = parse(argc, argv);
        const auto* pack = std::getenv("ME_SIM_PERF_PACK");
        const auto* alc = std::getenv("ME_SIM_PERF_ALC");
        require(pack && alc, "set ME_SIM_PERF_PACK and ME_SIM_PERF_ALC to private staged data");
        if (const auto* audio = std::getenv("ME_AUDIO_BANKS")) {
            AudioRuntimeOptions options;
            options.asset_dir = std::string(audio) + "/FRA";
            audio_set_options(options);
        }
        // The console steps her fall at 60 Hz whatever it draws. --fall-frame is the PC at --hz.
        me_fall_step = opt.fall_frame ? 0.f : 1.f / 60;
        MeRuntime runtime;
        require(runtime.boot(pack, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld), "SP00 boot");
        MeProfile profile = default_me_profile();
        MeWorld scene(runtime);
        std::string error;
        if (!scene.prepare(alc, error)) throw std::runtime_error(error);
        scene.world.configure_touch_broadphase(TouchBroadphaseMode::On);
        auto& hud = scene.enable_hud(MeHudLanguage::FRA);
        hud.bind_profile(&profile);
        hud.set_chapter_id("SP00");
        hud.set_resume_only(false);
        Run run(opt, scene, hud);
        try {
            run.run();
        } catch (...) {
            run.result("failed");
            throw;
        }
        run.result(opt.input ? "replayed" : "ok");
        return 0;
    } catch (const VmError& error) {
        std::fprintf(stderr, "VM error: %s\n", error.message.c_str());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "me_course: %s\n", error.what());
    }
    return 1;
}
