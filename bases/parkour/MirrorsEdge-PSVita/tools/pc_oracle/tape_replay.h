// Plays a recorder tape on our engine. Shared by pc_oracle_host_trace and the
// unit test that compares us with the recorded PC runs. The tape format is
// described at the top of tapes/sp00_stairs.tape.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/props.h"

namespace amr {
struct TapeStep {
    std::string op, label;
    std::vector<float> v;
    float at(size_t i) const { return i < v.size() ? v[i] : 0.f; }
};

inline std::vector<TapeStep> read_tape(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::vector<TapeStep> tape;
    for (std::string line; std::getline(in, line);) {
        std::istringstream text(line.substr(0, line.find('#')));
        TapeStep s;
        if (!(text >> s.op >> s.label)) continue;
        for (float x; text >> x;) s.v.push_back(x);
        tape.push_back(std::move(s));
    }
    return tape;
}

inline bool use_story_rules(World& w) {
    for (auto& file : const_cast<ConfigDb*>(w.game_config())->files)
        for (auto& section : file.sections) {
            const auto* map = section.find("FileName");
            if (!map || map->value != "Tutorial_p") continue;
            for (auto& key : section.keys)
                if (key.key == "GameMode") return key.value = "TdGame.TdSPStoryGame", true;
        }
    throw std::runtime_error("no GameMode for Tutorial_p");
}

// Boxes from the tape stand alone in their own collision world: they are far
// above the map, so the level cannot be in reach. Brush is the source of a
// BlockingVolume, and it carries the PC game's contact pull-back.
struct TapeBoxes {
    struct Box { Object* actor; Vec3 lo{}, hi{}; bool on = false; };
    std::vector<Box> all;
    CollisionWorld* level = collision_world();
    std::unique_ptr<GeometryCollisionWorld> scene;

    Box& of(Object* actor) {
        for (auto& b : all)
            if (b.actor == actor) return b;
        return all.emplace_back(Box{actor});
    }
    void rebuild() {
        auto next = std::make_unique<GeometryCollisionWorld>();
        for (const auto& b : all)
            if (b.on) next->geometry.add_box({(b.lo.x + b.hi.x) / 2, (b.lo.y + b.hi.y) / 2, (b.lo.z + b.hi.z) / 2},
                {(b.hi.x - b.lo.x) / 2, (b.hi.y - b.lo.y) / 2, (b.hi.z - b.lo.z) / 2}, b.actor, nullptr, CollisionSource::Brush);
        next->geometry.finalize();
        set_collision_world(next.get());
        scene = std::move(next);
    }
    ~TapeBoxes() { set_collision_world(level); }
};

struct TapeReplay {
    MeWorld& session;
    World& w;
    // The recorder opens the map directly, so the PC plays it with the default
    // story rules. The tutorial rules would lock the stick between lessons.
    bool story_rules = use_story_rules(session.world);
    MeHud& hud = session.enable_hud(MeHudLanguage::FRA);  // also runs the level script's input locks
    GameStartup game = session.start();
    bool write_pose = false;
    std::function<void(const char* label, int index, float forward, float strafe, Vec3 before)> sample;
    unsigned frame = 0;
    uint32_t held = 0;  // MeButton bits
    Vec3 anchor{};
    std::unique_ptr<TapeBoxes> boxes{};
    float dt = 1.f / 30;

    Vec3 vec(const char* name) { return w.get_vec(game.pawn, name); }

    static int stick(float axis) { return std::clamp(128 + int(std::lround(axis * 128)), 0, 255); }

    // turn: the raw aTurn of a `drive`, and the yaw it gave on the PC. Beyond a full stick ours turns less, but the script
    // slows her down by the same amount.
    struct Turn { float raw; int yaw; };
    void tick(const char* label, int index, float forward, float strafe, Turn turn = {}) {
        PadSample pad{};
        pad.dt = dt;
        pad.lx = stick(strafe);
        pad.ly = stick(-forward);
        pad.buttons = held;
        if (turn.raw != 0) pad.rx = turn.raw > 0 ? 255 : 0;
        const Vec3 pre = vec("Location");
        hud.tick(uint32_t(dt * 1000.f));
        if (!session.tick_pad(pad)) throw std::runtime_error("tape replay paused");
        ++frame;
        if (turn.raw != 0) for (auto* turned : {game.pawn, game.player_controller}) {
            auto rot = w.get_rot(turned, "Rotation");
            rot.yaw = turn.yaw;
            w.set_rot(turned, "Rotation", rot);
        }
        if (label && sample) sample(label, index, forward, strafe, pre);
    }

    void face(int yaw) {
        const Rot3 rot{0, yaw, 0};
        w.set_rot(game.pawn, "Rotation", rot);
        w.set_rot(game.pawn, "DesiredRotation", rot);
        w.set_rot(game.player_controller, "Rotation", rot);
    }

    Object* actor(const std::string& name) {
        if (name == "base") return w.get_object(game.pawn, "Base");
        auto* found = w.linker().find("Tutorial_p.TheWorld.PersistentLevel." + name);
        if (!found) throw std::runtime_error("no actor " + name);
        return found;
    }

    void stop_at(Vec3 p) {
        w.set_vec(game.pawn, "Location", p);
        w.set_vec(game.pawn, "Velocity", {});
        w.set_vec(game.pawn, "Acceleration", {});
    }

    void place(Vec3 p) {
        if (write_pose) w.set_vec(game.pawn, "Location", p);
        else w.event_parms(game.pawn, "SetLocation", [&](Function* fn, uint8_t* parms) {
            for (auto* prop : fn->own_props)
                if (prop->pk == PropKind::Struct && (prop->prop_flags & CPF_Parm))
                    std::memcpy(parms + prop->offset, &p, sizeof p);
        });
        w.set_vec(game.pawn, "Velocity", {});
        w.set_vec(game.pawn, "Acceleration", {});
    }

    void run(const TapeStep& s) {
        if (s.op == "ready") {
            // The same condition as the recorder, so both wait for the intro.
            int quiet = 0;
            for (int i = 0; quiet < int(s.at(1)) && i < int(s.at(0)); ++i) {
                tick(nullptr, 0, 0, 0);
                const Vec3 v = vec("Velocity");
                const bool idle = w.get_byte(game.pawn, "Physics") == PHYS_Walking && w.get_byte(game.pawn, "MovementState") == 1 &&
                    !w.get_byte(game.player_controller, "bIgnoreMoveInput") && v.x == 0 && v.y == 0;
                quiet = idle ? quiet + 1 : 0;
            }
            if (quiet < int(s.at(1))) throw std::runtime_error("the player never got control");
        } else if (s.op == "allow") {
            if (w.get_byte(game.player_controller, "bIgnoreMoveInput"))
                w.set_byte(game.player_controller, "bIgnoreMoveInput", 0);
        } else if (s.op == "place") {
            face(int(s.at(3)));
            place({s.at(0), s.at(1), s.at(2)});
        } else if (s.op == "anchor") {
            anchor = vec("Location");
        } else if (s.op == "restore") {
            face(w.get_rot(game.pawn, "Rotation").yaw);
            place(anchor);
        } else if (s.op == "ticks" || s.op == "pad") {
            for (int i = 0; i < int(s.at(0)); ++i) {
                tick(s.label.c_str(), i, s.at(1), s.at(2));
                const float y = vec("Location").y;
                if (s.at(4) != 0 && (s.at(4) > 0 ? y >= s.at(3) : y <= s.at(3))) break;
            }
        } else if (s.op == "drive") {
            tick(s.label.c_str(), 0, s.at(1), s.at(2), {s.at(5), int(s.at(4))});
        } else if (s.op == "until") {
            for (int i = 0; i < int(s.at(0)); ++i) {
                tick(s.label.c_str(), i, s.at(1), s.at(2));
                if (w.get_byte(game.pawn, "MovementState") == int(s.at(3))) break;
            }
        } else if (s.op == "put" || s.op == "raw") {
            if (s.v.size() > 3) face(int(s.at(3)));
            if (s.op == "put") {
                pawn_set_slide_base(w, game.pawn, nullptr, {0, 0, 1});
                w.set_vec(game.pawn, "Floor", {0, 0, 1});
                w.set_bool(game.pawn, "bJustTeleported", true);
            }
            stop_at({s.at(0), s.at(1), s.at(2)});
        } else if (s.op == "vel") {
            w.set_vec(game.pawn, "Velocity", {s.at(0), s.at(1), s.at(2)});
        } else if (s.op == "press" || s.op == "release") {
            // The keys the recorder sends: LeftShoulder, LeftTrigger, RightShoulder.
            const uint32_t button = s.label == "jump" ? MeL1 : s.label == "crouch" ? MeL2 : s.label == "turn" ? MeR1 : 0;
            if (!button) throw std::runtime_error("unknown button " + s.label);
            held = s.op == "press" ? held | button : held & ~button;
        } else if (s.op == "setf") {
            w.set_float(game.pawn, s.label.c_str(), s.at(0));
        } else if (s.op == "setb") {
            w.set_bool(game.pawn, s.label.c_str(), s.at(0) != 0);
        } else if (s.op == "box" || s.op == "hide") {
            if (!boxes) boxes = std::make_unique<TapeBoxes>();
            auto* owner = actor(s.label);
            auto& b = boxes->of(owner);
            if (s.op == "hide") b.on = s.at(0) == 0;
            else if (s.v.size() < 9) b.on = false;  // parked out of reach
            else {
                b = {owner, {s.at(3), s.at(4), s.at(5)}, {s.at(6), s.at(7), s.at(8)}, true};
                w.set_vec(owner, "Location", {s.at(0), s.at(1), s.at(2)});
            }
            boxes->rebuild();
        } else if (s.op == "phys") {
            for (int i = 0; i < int(s.at(0)); ++i) {
                const Vec3 pre = vec("Location");
                w.set_vec(game.pawn, "Acceleration", {s.at(1), s.at(2), s.at(3)});
                tick_pawn(w, game.pawn, dt);
                if (sample) sample(s.label.c_str(), i, 0, 0, pre);
            }
        } else if (s.op != "status") throw std::runtime_error("unknown tape op " + s.op);
    }
};
}  // namespace amr
