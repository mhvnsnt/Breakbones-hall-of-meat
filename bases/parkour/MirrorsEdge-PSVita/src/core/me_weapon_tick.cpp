#include "me_weapon_tick.h"

#include <cmath>
#include <cstring>
#include <vector>

#include "field_row.h"
#include "particle_source.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {
void put_red(World& w, Object* weapon, float amount) {
    const Name parameter = w.get_name(weapon, "LOIparameter");
    const auto instances = apt::property(weapon, "LOIMaterialInstances");
    for (int i = 0; i < instances.array().num; ++i)
        if (auto* instance = instances.element(i).object()) w.event_parms(instance, "SetScalarParameterValue", [&](Function* fn, uint8_t* p) {
            std::memcpy(p + apt::find_property(fn, "ParameterName")->offset, &parameter, sizeof parameter);
            std::memcpy(p + apt::find_property(fn, "Value")->offset, &amount, sizeof amount);
        }, {}, true);
}

// 0x0120c770. The red stays strong and falls fast at the end of its time.
void fade_red(World& w, Object* weapon, float dt) {
    float left = w.get_float(weapon, "LOIDisplayEffectTime");
    if (!(left > 0.f) || !(w.get_float(weapon, "LOILastUpdateEffectAmount") > 0.f)) return;
    left -= dt;
    w.set_float(weapon, "LOIDisplayEffectTime", left);
    if (!(left > 0.f)) return me_weapon_loi_notify(w, weapon, false);
    const double whole = w.get_float(weapon, "LOIOriginalDisplayEffectTime");
    const float amount = float(1. - std::pow((whole - left) / whole, 3.));
    w.set_float(weapon, "LOILastUpdateEffectAmount", amount);
    put_red(w, weapon, amount);
}
}  // namespace

void me_weapon_loi_notify(World& w, Object* weapon, bool on) {
    if (!apt::property(weapon, "LOIMaterialInstances").array().num) w.event(weapon, "InitLOIMtrlInstances");
    put_red(w, weapon, on ? 1.f : 0.f);
    w.set_float(weapon, "LOILastUpdateEffectAmount", on ? 1.f : 0.f);
}

float me_weapon_red(World& w, Object* weapon) {
    // The PC gives this same number to every material instance of the weapon's mesh. Here GetNumElements says 0
    // and the script makes no instance, so the number comes from the weapon.
    const float amount = w.get_float(weapon, "LOILastUpdateEffectAmount");
    return amount > 0.f ? amount < 1.f ? amount : 1.f : 0.f;  // ConstantClamp of the material
}

void me_tick_weapon(World& w, Object* weapon, float dt) {
    // Most guns have no red to fade and no bullet on its way.
    static FieldRows<2> rows{{{{"LOIDisplayEffectTime", PropKind::Float}, {"PendingImpacts", PropKind::Array}}}};
    if (const auto* at = rows.of(w, weapon, world_ticks_slow))
        if (!(at[0].number(weapon) > 0.f) && at[1].read<ScriptArray>(weapon).num <= 0) return;
    if (w.get_float(weapon, "LOIDisplayEffectTime") > 0.f) fade_red(w, weapon, dt);
    const auto* list = apt::find_property(weapon->cls, "PendingImpacts");
    const auto* row = prop_inner(list);
    const auto* time = apt::find_property(prop_struct_type(row), "TimeToImpact");
    const auto* impact = apt::find_property(prop_struct_type(row), "Impact");
    const int stride = prop_element_stride(row);
    // The effects can register another impact, so the list is read again after each of them.
    auto& pending = *reinterpret_cast<ScriptArray*>(weapon->props + list->offset);
    const auto at = [&](int i) { return static_cast<uint8_t*>(pending.data) + size_t(i) * stride; };
    std::vector<uint8_t> hit;
    for (int i = 0; i < pending.num;) {
        float left = 0.f;
        std::memcpy(&left, at(i) + time->offset, sizeof left);
        left -= dt;
        std::memcpy(at(i) + time->offset, &left, sizeof left);
        if (!(left <= 0.f)) {
            ++i;
            continue;
        }
        hit.assign(at(i) + impact->offset, at(i) + impact->offset + impact->size());
        w.event_parms(weapon, "PlayImpactEffects", [&](Function* fn, uint8_t* p) {
            std::memcpy(p + apt::find_property(fn, "Impact")->offset, hit.data(), hit.size());
        });
        if (!w.is_live(weapon)) return;
        std::memmove(at(i), at(i + 1), size_t(pending.num - i - 1) * stride);
        array_resize(pending, pending.num - 1, stride);
    }
}

}  // namespace amr
