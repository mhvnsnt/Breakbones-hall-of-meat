// The inputs, the clock and the events of a SeqAct_Interp.
#include "core/matinee.h"
#include "core/me_fade.h"
#include "core/particle_life.h"
#include "core/me_matinee.h"
#include "core/kismet.h"
#include "core/props.h"
#include "host.h"

#include <cmath>

namespace pcbench {
using namespace amr;
namespace {
struct Side {
    Bench& b;
    Object* op;
    MatineeClock clock;
    MatineeClock::Rules rules;
    unsigned pulses = 0;
    explicit Side(Bench& bench) : b(bench), op(b.object("self")) {
        auto& w = b.world;
        const auto flag = [&](const char* k) { return w.get_bool(op, k); };
        clock.position = w.get_float(op, "Position");
        clock.playing = flag("bIsPlaying"), clock.paused = flag("bPaused"), clock.reverse = flag("bReversePlayback");
        rules = {flag("bLooping"), flag("bRewindOnPlay"), flag("bNoResetOnRewind"), flag("bRewindIfAlreadyPlaying"), flag("bForceStartPos"),
                 w.get_float(op, "ForceStartPosition"), w.get_float(b.object("data"), "InterpLength"), w.get_float(op, "PlayRate")};
        for (int i = 0; i < 5; ++i)
            if (b.loose("in+" + std::to_string(32 * i + 12)) & 1) pulses |= 1u << i;
    }
    void operator()(MatineeClock::Act how, float to) {
        const auto n = std::to_string(b.loose("event.moves")++);
        if (n.size() > 1 || n[0] > '5') return;
        b.loose("event.how" + n) = how == MatineeClock::Act::Rebase ? 3 : how == MatineeClock::Act::Jump ? 2 : 1;
        if (how != MatineeClock::Act::Rebase) b.number("event.to" + n) = to;
    }
    void keep() {
        b.world.set_float(op, "Position", clock.position);
        b.world.set_bool(op, "bIsPlaying", clock.playing);
        b.world.set_bool(op, "bPaused", clock.paused);
        b.world.set_bool(op, "bReversePlayback", clock.reverse);
    }
};
const Register start("matinee_start", [](Bench& b) {
    return [&b] {
        Side s(b);
        s.clock.activated(s.pulses, s.rules, s);
        s.keep();
    };
});
const Register update("matinee_update", [](Bench& b) {
    return [&b] {
        Side s(b);
        const bool given = s.clock.input(s.pulses, s.rules, s), on = given || s.clock.playing;
        if (on) s.clock.step(b.number("dt"), s.rules, s);
        s.keep();
        b.loose("ret") = !on;
    };
});
const Register end("matinee_end", [](Bench& b) {
    return [&b] {
        Side s(b);
        const int out = s.clock.output(s.rules.length);
        if (out < 0) return;
        auto& pin = b.loose(out ? "out+68" : "out+24");
        if (!(pin & 2)) pin |= 1;  // Kismet::fire_output leaves a disabled one alone
    };
});
// The three keys of a curve, copied to the track of the case.
void give_keys(Bench& b, const char* name, int size) {
    auto* track = b.object("self");
    auto* p = track->cls->find_prop(names().make(name));
    auto* type = prop_struct_type(p);
    auto* points = type->find_prop(names().make("Points"));
    auto& keys = *reinterpret_cast<ScriptArray*>(track->props + p->offset + points->offset);
    if (prop_element_stride(prop_inner(points)) != size) throw std::runtime_error("another shape of key");
    const int count = int(b.loose("curve+4"));
    array_resize(keys, count, size);
    for (int i = 0; i < count * size; i += 4)
        std::memcpy(static_cast<uint8_t*>(keys.data) + i, &b.loose("keys+" + std::to_string(i)), 4);
}
const Register curve_float("curve_float", [](Bench& b) {
    return [&b] {
        give_keys(b, "FloatTrack", 20);
        b.number("ret") = b.world.kismet()->matinee()->eval_float_curve(b.object("self"), "FloatTrack", b.number("at"));
    };
});
const Register curve_vector("curve_vector", [](Bench& b) {
    return [&b] {
        give_keys(b, "VectorTrack", 44);
        const Vec3 v = b.world.kismet()->matinee()->eval_vector_curve(b.object("self"), "VectorTrack", b.number("at"));
        b.number("place+0") = v.x, b.number("place+4") = v.y, b.number("place+8") = v.z;
    };
});
const Register colour("colour_bytes", [](Bench& b) {
    return [&b] {
        const uint8_t bytes[4] = {me_colour_byte(b.number("light+8")), me_colour_byte(b.number("light+4")), me_colour_byte(b.number("light+0")), 255};
        std::memcpy(&b.loose("bytes+0"), bytes, 4);
    };
});
const Register fade("fade_track", [](Bench& b) {
    return [&b] {
        auto* who = b.world.get_object(b.object("inst"), "GroupActor");
        me_track_camera_fade(b.world, who == b.object("pc") ? who : nullptr, b.number("curve"));
    };
});
const Register fade_end("fade_track_end", [](Bench& b) {
    return [&b] {
        auto* who = b.world.get_object(b.object("inst"), "GroupActor");
        me_end_camera_fade(b.world, who == b.object("pc") ? who : nullptr, b.world.get_bool(b.object("self"), "bPersistFade"));
    };
});
const Register events("matinee_events", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* track = b.object("self");
        const auto flag = [&](const char* k) { return w.get_bool(track, k); };
        for (int n = 0; n < 3; ++n)
            if (matinee_event_due(b.number("keys+" + std::to_string(12 * n)), w.get_float(b.object("at"), "LastUpdatePosition"), b.number("time"),
                                  w.get_float(b.object("data"), "InterpLength"), w.get_bool(b.object("op"), "bReversePlayback"), b.loose("jump") != 0,
                                  flag("bFireEventsWhenForwards"), flag("bFireEventsWhenBackwards"), flag("bFireEventsWhenJumpingForwards")))
                b.loose("event.fired") |= 1u << n;
    };
});
MatineePlace place_of(Bench& b, const std::string& k) {
    const auto at = [&](int n) { return k + "+" + std::to_string(n); };
    return {{b.number(at(0)), b.number(at(4)), b.number(at(8))}, {int32_t(b.loose(at(12))), int32_t(b.loose(at(16))), int32_t(b.loose(at(20)))}};
}
// A rotation as a quaternion, with the formula of the other side of the bench.
void keep_turn(Bench& b, Rot3 r) {
    const double unit = 3.14159265358979323846 / 65536;
    const double sp = std::sin(r.pitch * unit), cp = std::cos(r.pitch * unit), sy = std::sin(r.yaw * unit), cy = std::cos(r.yaw * unit), sr = std::sin(r.roll * unit), cr = std::cos(r.roll * unit);
    b.number("event.q0") = float(cr * sp * sy - sr * cp * cy);
    b.number("event.q1") = float(-cr * sp * cy - sr * cp * sy);
    b.number("event.q2") = float(cr * cp * sy - sr * sp * cy);
    b.number("event.q3") = float(cr * cp * cy + sr * sp * sy);
}
const Register quat_turn("matinee_quat_turn", [](Bench& b) {
    return [&b] {
        int keys = 0;
        while (b.given("turns+" + std::to_string(44 * keys))) ++keys;
        keep_turn(b, matinee_rotation_by_quat(keys, b.number("time"), [&](int n) {
            const auto at = [&](int k) { return b.number("turns+" + std::to_string(44 * n + k)); };
            return MatineeTurnKey{at(0), {at(4), at(8), at(12)}};
        }));
    };
});
const Register move_place("matinee_move_place", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto place = place_of(b, "key");
        if (w.get_byte(b.object("self"), "MoveFrame") == 1) place = matinee_place_from_start(place, place_of(b, "start"), place_of(b, "first"));
        if (w.get_byte(b.object("self"), "RotMode") == 1) place.rot = matinee_look_at(w.get_vec(b.object("actor"), "Location"), w.get_vec(b.object("target"), "Location"));
        b.number("loc+0") = place.loc.x, b.number("loc+4") = place.loc.y, b.number("loc+8") = place.loc.z;
        keep_turn(b, place.rot);
    };
});
void start_sound(Bench& b) {
    const auto at = [&](int n) { return b.number("keys+" + std::to_string(n)); };
    const float last = b.world.get_float(b.object("inst"), "LastUpdatePosition"), now = b.number("time");
    if (b.loose("jump") || now <= last) return;
    for (int n = 0; n < 3; ++n) {
        if (!matinee_sound_due(at(16 * n), last, now)) continue;
        const bool curve = b.given("curve+4");
        const auto level = matinee_sound_level({at(16 * n + 4), at(16 * n + 8)}, curve, curve ? Vec3{b.number("curve+4"), b.number("curve+8"), b.number("curve+12")} : Vec3{});
        b.loose("event.starts") = 1;
        b.world.set_float(b.object("sound"), "VolumeMultiplier", level.volume);
        b.world.set_float(b.object("sound"), "PitchMultiplier", level.pitch);
    }
}
const Register sound("matinee_sound", [](Bench& b) { return [&b] { start_sound(b); }; });
const Register sound_no_curve("matinee_sound_no_curve", [](Bench& b) { return [&b] { start_sound(b); }; });
const Register toggle("matinee_toggle", [](Bench& b) {
    return [&b] {
        const float now = b.number("time");
        if (b.loose("jump") || now <= b.world.get_float(b.object("inst"), "LastUpdatePosition")) return;
        const int rules = matinee_key_before(3, now, [&](int n) { return b.number("keys+" + std::to_string(8 * n)); });
        if (rules >= 0) b.loose("event.asked") = 1 + ((b.loose("keys+" + std::to_string(8 * rules + 4)) & 0xFF) == 1);
    };
});
const Register set_active("particle_set_active", [](Bench& b) {
    return [&b] {
        const auto flag = [&](const char* k) { return b.world.get_bool(b.object("self"), k); };
        b.loose("event.switched") = particle_change(b.loose("on") != 0, flag("bIsActive"), flag("bWasDeactivated"), flag("bWasCompleted"));
    };
});
}  // namespace
}  // namespace pcbench

// The events of a clip that a scene moves from one time to another.
namespace {
const pcbench::Register scene_clip("scene_clip", [](pcbench::Bench& b) {
    return [&b] {
        const auto at = [&](const char* block, int n) { return b.number(std::string(block) + "+" + std::to_string(4 * n)); };
        amr::MeClipEvents events;
        events.length = b.world.get_float(b.object("clip"), "SequenceLength");
        for (int n = 0; n < 5; ++n) events.list.push_back({at("times", n), nullptr});
        const uint32_t flags = b.loose("keys+24");
        const amr::MeSceneClip clip{at("keys", 0), at("keys", 3), at("keys", 4), at("keys", 5), (flags & 1) != 0, (flags & 2) != 0};
        std::vector<int> out;
        const float from = std::max(b.number("from"), clip.start), to = b.number("to");
        if (to > from) clip.between(events, from, to, out);
        uint32_t trail = 0;
        for (int n : out) trail = trail * 7 + uint32_t(n) + 1;
        b.loose("event.trail") = trail;
        b.loose("event.count") = uint32_t(out.size());
    };
});
}  // namespace
