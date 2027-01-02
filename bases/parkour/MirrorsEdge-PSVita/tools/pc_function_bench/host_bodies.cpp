// Two bodies that touch. The numbers come from the row, the decisions are those of the runtime.
#include <cstring>
#include <string>

#include "core/me_force_field.h"
#include "core/me_rigid_body.h"
#include "host.h"

// The clock of the world, for a case that names it "now".
template<auto Member> struct OpenTouchClock {
    friend double& touch_clock(amr::World& w) { return w.*Member; }
};
double& touch_clock(amr::World& w);
template struct OpenTouchClock<&amr::World::time_>;

namespace {
using namespace amr;
using pcbench::Bench;

Vec3 vec(Bench& b, const std::string& key, int first = 0) {
    return {b.number(key + "+" + std::to_string(first)), b.number(key + "+" + std::to_string(first + 4)), b.number(key + "+" + std::to_string(first + 8))};
}
Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 speed(Bench& b, int side) {
    const auto n = std::to_string(side);
    const Vec3 point = vec(b, "touch", side ? 0x28 : 0x1C);
    return b.loose("has" + n) ? me_contact_speed(vec(b, "body" + n, 0x50), point) : point;
}

std::function<void()> heard(Bench& b, int side) {
    return [&b, side] {
        const float closing = me_closing_speed(speed(b, 0), speed(b, 1), vec(b, "touch", 12));
        if (me_script_hears(b.world.get_float(b.object(side ? "mesh1" : "mesh0"), "ScriptRigidBodyCollisionThreshold"), closing)) b.loose("event.script") = 1;
        b.loose("event.level") = 1;
        b.number("event.speed") = closing;
    };
}

std::function<void()> prop(Bench& b, int side) {
    b.counted = {"SetFloatParameter", "ActivateSystem", "Play", "FadeIn"};
    static uint32_t last;  // a part is told its number and then starts
    b.seen = [&b](const char*) { b.loose("event.trail") = b.loose("event.trail") * 32 + 8 + last; };
    b.heard = [&b](const std::string& name, Object* self, const Bench::Write& fill) {
        const char* parts[] = {"sparks", "sound", "sound2", "trail", "hiss"};
        uint32_t part = 0;
        while (part < 5 && b.object(parts[part]) != self) ++part;
        const uint32_t what = name == "SetFloatParameter" ? 0 : 2;
        last = part == 2 ? 1 : part;
        b.loose("event.trail") = b.loose("event.trail") * 32 + what * 8 + last;
        if (what) return;
        auto* fn = b.world.linker().find_function(self->cls, names().make(name.c_str()));
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        fill(fn, parms.data());
        Name which;
        uint32_t value = 0;
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            if (p->pk == PropKind::Name) std::memcpy(&which, parms.data() + p->offset, sizeof which);
            if (p->pk == PropKind::Float) std::memcpy(&value, parms.data() + p->offset, sizeof value);
        }
        b.loose(names().str(which) == "ImpactVel" ? "event.hit" : "event.slide") = value;
    };
    return [&b, side] {
        const auto turn = [&](int n) { return b.loose("has" + std::to_string(n)) ? vec(b, "spin" + std::to_string(n)) : Vec3{}; };
        const Vec3 normal = vec(b, "touch", 12);
        touch_clock(b.world) = b.number("now");
        me_prop_heard(b.world, b.object("self"), me_prop_contact(minus(speed(b, 1), speed(b, 0)), minus(turn(1), turn(0)), normal), vec(b, "touch"), normal, !side);
        touch_clock(b.world) = 0.;
    };
}

template<class Field> void answer(Bench& b, const Field& field) {
    Vec3 push;
    b.loose("ret") = me_field_push(field, vec(b, "place"), vec(b, "speed"), &push);
    const float* p = &push.x;
    for (int k = 0; k < 3; ++k) b.number("push+" + std::to_string(4 * k)) = p[k];
}
const pcbench::Register field_cylinder("field_cylinder", [](Bench& b) {
    return [&b] {
        answer(b, MeCylinderField{vec(b, "field", 4), vec(b, "field", 16), b.number("field+28"), b.number("field+48"), b.number("field+32"), b.number("field+36"),
                                  b.number("field+40"), b.number("field+52"), b.number("field+44"), b.loose("field+56") != 0});
    };
});
const pcbench::Register field_round("field_round", [](Bench& b) {
    return [&b] { answer(b, MeRoundField{vec(b, "origin"), b.number("field+8"), b.number("field+12"), b.number("field+16"), b.loose("field+24") == 1}); };
});
const pcbench::Register contact_first("contact_first", [](Bench& b) { return heard(b, 0); });
const pcbench::Register contact_second("contact_second", [](Bench& b) { return heard(b, 1); });
const pcbench::Register prop_first("prop_contact_first", [](Bench& b) { return prop(b, 0); });
const pcbench::Register prop_second("prop_contact_second", [](Bench& b) { return prop(b, 1); });
}  // namespace
