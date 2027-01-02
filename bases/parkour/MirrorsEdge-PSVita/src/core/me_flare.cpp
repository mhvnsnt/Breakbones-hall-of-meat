#include "core/me_flare.h"
#include "core/me_flare_proxy.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/field_row.h"
#include "core/world.h"

namespace amr {
bool lens_flares = false;

// MirrorsEdge.exe RVA 0x009a1690 (VA 0x00da1690). Called on level
// adoption, spawn or template replacement, before any script can turn it off.
void me_attach_flare(World& w, Object* component) {
    if (!component || !component->props) return;
    auto* look = w.get_object(component, "Template");
    if (!look || !look->props) return;
    constexpr const char* fields[] = {"OuterCone", "InnerCone", "ConeFudgeFactor", "Radius"};
    flare::Template source{w.get_byte(look, "ReflectionsDPG"), {}};
    for (size_t i = 0; i < source.cone.size(); ++i) source.cone[i] = w.get_float(look, fields[i]);
    flare::Component state{};
    state.flags = unsigned(w.get_bool(component, "bAutoActivate")) |
                  (unsigned(w.get_bool(component, "bIsActive")) << 1);
    flare::attach(state, &source);
    w.set_byte(component, "DepthPriorityGroup", state.depth_group);
    for (size_t i = 0; i < state.cone.size(); ++i) w.set_float(component, fields[i], state.cone[i]);
    w.set_bool(component, "bIsActive", (state.flags & 2) != 0);
}

void me_flares(World& w, std::vector<MeFlare>& out) {
    size_t count = 0;
    auto* type = w.linker().find_class("Engine.LensFlareSource");
    if (!type || !lens_flares) { out.clear(); return; }
    enum { Component, Location, Rotation, Hidden };
    static FieldRows<4> actors{{{{"LensFlareComp", PropKind::Object}, {"Location", PropKind::Struct},
                                 {"Rotation", PropKind::Struct}, {"bHidden", PropKind::Bool}}}};
    enum { Template, Active, Color, Outer, Inner, Fudge, Radius, Hide };
    static FieldRows<8> parts{{{{"Template", PropKind::Object}, {"bIsActive", PropKind::Bool}, {"SourceColor", PropKind::Struct},
                                {"OuterCone", PropKind::Float}, {"InnerCone", PropKind::Float},
                                {"ConeFudgeFactor", PropKind::Float}, {"Radius", PropKind::Float},
                                {"HiddenGame", PropKind::Bool}}}};
    size_t cursor = 0;
    while (auto* actor = w.next_actor_of_class(type, &cursor)) {
        if (!w.is_live(actor)) continue;
        const FieldView<4> a(actors, w, actor, false);
        auto* component = a.link(Component);
        if (!component || !component->props || a.flag(Hidden)) continue;
        const FieldView<8> c(parts, w, component, false);
        auto* look = c.link(Template);
        if (!look || !c.flag(Active) || c.flag(Hide)) continue;
        // Highest retail setting (DefaultCompat.ini, AppCompatBucket5).
        if (!flare::shown(w.get_byte(component, "DetailMode"), lens_flares, 3)) continue;
        if (count == out.size()) out.emplace_back();
        auto& flare = out[count++];
        if (look->name.number) flare.look = names().str(look->name);
        else flare.look.assign(names().view(look->name.index));
        flare.owner = component;
        flare.at = a.place(Location);
        const auto turn = a.turn(Rotation);
        const float unit = 3.14159265358979323846f / 32768, pitch = turn.pitch * unit, yaw = turn.yaw * unit, roll = turn.roll * unit;
        flare.facing = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
        flare.up = {-std::cos(roll) * std::sin(pitch) * std::cos(yaw) - std::sin(roll) * std::sin(yaw),
                    -std::cos(roll) * std::sin(pitch) * std::sin(yaw) + std::sin(roll) * std::cos(yaw),
                    std::cos(roll) * std::cos(pitch)};
        std::fill_n(flare.color, 4, 1.f);
        apt::Value color = apt::property(component, "SourceColor");
        if (color.data && color.property->elem_size >= int(sizeof flare.color))
            std::memcpy(flare.color, color.data, sizeof flare.color);
        flare.outer_cone = c.number(Outer);
        flare.inner_cone = c.number(Inner);
        flare.cone_fudge = c.number(Fudge);
        flare.radius = c.number(Radius);
    }
    out.resize(count);
}
}  // namespace amr
