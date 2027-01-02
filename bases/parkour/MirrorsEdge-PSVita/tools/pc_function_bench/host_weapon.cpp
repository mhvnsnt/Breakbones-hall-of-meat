// The weapon's own tick. The impacts and the materials of the case are blocks of the PC side, laid out here as ours.
#include "core/me_weapon_tick.h"
#include "core/particle_source.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
constexpr int kImpact = 0x4C, kDistance = 0x48;  // the size of a PendingImpact on the PC, and its TracedDistance

uint8_t* row(Object* gun, int i, const char* field, const char* inner = nullptr) {
    const auto* list = apt::find_property(gun->cls, "PendingImpacts");
    const auto* type = prop_struct_type(prop_inner(list));
    auto& all = *reinterpret_cast<ScriptArray*>(gun->props + list->offset);
    const auto* p = apt::find_property(type, field);
    size_t at = size_t(i) * prop_element_stride(prop_inner(list)) + p->offset;
    if (inner) at += apt::find_property(prop_struct_type(p), inner)->offset;
    return static_cast<uint8_t*>(all.data) + at;
}

ScriptArray& resize(Object* gun, const char* name, int n) {
    const auto* list = apt::find_property(gun->cls, name);
    auto& all = *reinterpret_cast<ScriptArray*>(gun->props + list->offset);
    array_resize(all, n, prop_element_stride(prop_inner(list)));
    return all;
}

std::function<void()> weapon(Bench& b, bool tick) {
    return [&b, tick] {
        auto* gun = b.object("self");
        const auto key = [](int at) { return "list+" + std::to_string(at); };
        const auto field = [](int at) { return "gun+" + std::to_string(at); };
        const std::pair<int, const char*> times[] = {
            {0x5a4, "LOIDisplayEffectTime"}, {0x5a0, "LOILastUpdateEffectAmount"}, {0x5b0, "LOIOriginalDisplayEffectTime"}};
        // The case compares the numbers of its block, so the gun itself ends as it began.
        float before[3];
        for (int i = 0; i < 3; ++i) {
            before[i] = b.world.get_float(gun, times[i].second);
            b.world.set_float(gun, times[i].second, b.number(field(times[i].first)));
        }
        const uint32_t nothing = b.loose("order");
        auto& mats = resize(gun, "LOIMaterialInstances", int(b.loose(field(0x598))));
        for (int i = 0; i < mats.num; ++i) static_cast<Object**>(mats.data)[i] = b.object("mat");
        auto& hits = resize(gun, "PendingImpacts", tick ? int(b.loose(field(0x568))) : 0);
        for (int i = 0; i < hits.num; ++i) {
            std::memcpy(row(gun, i, "TimeToImpact"), &b.loose(key(i * kImpact)), 4);
            std::memcpy(row(gun, i, "Impact", "TracedDistance"), &b.loose(key(i * kImpact + kDistance)), 4);
        }
        b.heard = [&](const std::string& name, Object* self, const std::function<void(Function*, uint8_t*)>& fill) {
            auto* fn = b.world.linker().find_function(self->cls, names().make(name.c_str()));
            std::vector<uint8_t> parms(size_t(fn->props_size));
            fill(fn, parms.data());
            const bool red = name == "SetScalarParameterValue";
            const auto* p = apt::find_property(fn, red ? "Value" : "Impact");
            if (red) return void(std::memcpy(&b.loose("red"), parms.data() + p->offset, 4));
            uint32_t id;
            std::memcpy(&id, parms.data() + p->offset + apt::find_property(prop_struct_type(p), "TracedDistance")->offset, 4);
            b.loose("order") = (b.loose("order") == nothing ? 0 : b.loose("order")) * 8 + id;
        };
        if (tick) me_tick_weapon(b.world, gun, b.number("dt"));
        else me_weapon_loi_notify(b.world, gun, b.loose("on"));
        b.heard = {};
        for (int i = 0; i < 3; ++i) {
            b.number(field(times[i].first)) = b.world.get_float(gun, times[i].second);
            b.world.set_float(gun, times[i].second, before[i]);
        }
        if (!tick) return;
        b.loose(field(0x568)) = uint32_t(hits.num);
        for (int i = 0; i < 3; ++i) {
            const bool there = i < hits.num;
            std::memset(&b.loose(key(i * kImpact)), 0, 4);
            std::memset(&b.loose(key(i * kImpact + kDistance)), 0, 4);
            if (!there) continue;
            std::memcpy(&b.loose(key(i * kImpact)), row(gun, i, "TimeToImpact"), 4);
            std::memcpy(&b.loose(key(i * kImpact + kDistance)), row(gun, i, "Impact", "TracedDistance"), 4);
        }
    };
}

const pcbench::Register tick("weapon_tick", [](Bench& b) { return weapon(b, true); });
const pcbench::Register notify("weapon_red", [](Bench& b) { return weapon(b, false); });
}  // namespace
