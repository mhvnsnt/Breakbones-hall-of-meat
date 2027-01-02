// The effects of a hit on the screen: each write into a material is recorded, in its order.
#include <string>

#include "core/me_fade.h"
#include "core/names.h"
#include "host.h"
namespace amr {
inline void given_scalar(Object* instance, Name parameter, float value) {
    auto& b = *pcbench::current;
    const std::string call = "scalar" + std::to_string(b.loose("event.scalars")++);
    if (b.objects.count("dying")) {
        uint32_t which = 0;
        for (const char* label : {"material", "dying", "health", "slow"}) {
            if (instance == b.object(label)) b.loose(call + ".on") = which;
            ++which;
        }
        const auto& text = names().str(parameter);  // the names that the function makes itself
        const auto own = text == "DeathAmount" ? 0x51u : text == "Health" ? 0x52u : text == "FXFScreen_PlayerAimingDistance" ? 0x53u : 0u;
        b.loose(call + ".name") = own ? own : uint32_t(parameter.index);
        b.number(call) = value;
        return;
    } else if (instance != b.object("material")) {
        throw std::runtime_error("another material");
    }
    // The PC makes this name from a text, the case gives it a number.
    b.loose(call + ".name") = parameter == names().make("Health") ? 0x1FFFu : uint32_t(parameter.index);
    b.number(call) = value;
}
inline float given_amount(World&, Object* instance, const char*) {
    auto& b = *pcbench::current;
    return instance == b.object("dying") ? b.number("death") : 0.f;
}
}  // namespace amr
#define me_material_scalar given_amount
#define me_set_material_scalar given_scalar
#include "core/me_hud_effects.cpp"
#undef me_set_material_scalar
#undef me_material_scalar

using namespace amr;
using pcbench::Bench;
namespace {
const pcbench::Register start("hud_start", [](Bench& b) {
    return [&b] { me_start_hud_effect(b.world, b.object("self"), b.number("strength"), b.number("second")); };
});
const pcbench::Register tick("hud_step", [](Bench& b) {
    return [&b] { me_step_hud_effect(b.world, b.object("self"), b.number("dt")); };
});
const pcbench::Register saturation("hud_saturation", [](Bench& b) {
    return [&b] { me_step_saturation_effect(b.world, b.object("self"), b.number("dt")); };
});
Vec3 way(Bench& b) { return {b.number("dir+0"), b.number("dir+4"), b.number("dir+8")}; }
const pcbench::Register from("hit_side", [](Bench& b) {
    return [&b] { b.number("ret") = me_hit_side(b.world, b.object("pawn"), way(b)); };
});
const pcbench::Register hit("display_hit", [](Bench& b) {
    return [&b] {
        const float side = me_hit_side(b.world, b.object("pawn"), way(b));
        const auto order = me_start_hit(b.world, b.object("self"), int(b.loose("damage")), uint8_t(b.loose("kind")), side);
        if (order.view) {
            b.event("view");
            b.number("view.side") = order.taser ? .5f : side;
            b.loose("view.taser") = order.taser;
        }
        if (order.particles) b.event("particles");
        if (order.black) b.event("black");
    };
});
const pcbench::Register manager("hud_manager", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        w.set_float(b.object("lens")->cls->cdo, "FocusDistance", w.get_float(b.object("rest"), "FocusDistance"));
        me_step_hud_effects(w, b.object("hud"), b.number("dt"), b.number("real"));
    };
});
}  // namespace

// Every full-screen effect of the manager in one tick.
namespace {
const pcbench::Register all("hud_effects", [](Bench& b) {
    return [&b] { me_step_hud_effects(b.world, b.object("hud"), b.number("dt"), b.number("real")); };
});
}  // namespace
