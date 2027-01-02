#pragma once
// Looks that a baked material can take in the game: a scalar parameter that Kismet sets, and the
// Runner Vision paint. One image holds one look, so the cook bakes the others next to it.

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

#include "me_diffuse_material.h"
#include "../src/core/me_matinee.h"
#include "../src/vita/me_scene_material.h"

namespace amr::me {

// Values that the Kismet of the loaded maps gives to each instance, by lower-case parameter name.
struct Settable {
    std::set<float> values;
    bool moves = false;  // a variable gives the value: anything between those of the maps
};
using SettableScalars = std::map<Object*, std::map<std::string, Settable>>;

// The variables that are linked to a property of an operation. An external one stands for those that the
// operation around its sequence links under its name.
inline std::vector<Object*> linked_variables(Object* op, const char* property, Name external = {}, int depth = 0) {
    std::vector<Object*> out;
    const auto links = apt::property(op, "VariableLinks");
    for (int i = 0; i < links.array().num && depth < 8; ++i) {
        const auto link = links.element(i);
        const auto name = link.field(external == Name{} ? "PropertyName" : "LinkVar").as<Name>(PropKind::Name);
        if (external == Name{} ? !(name == names().make(property)) : !(name == external)) continue;
        const auto variables = link.field("LinkedVariables");
        for (int j = 0; j < variables.array().num; ++j) {
            auto* var = variables.element(j).object();
            if (!var || !var->cls || !var->props) continue;
            if (!apt::is_a(var, "SeqVar_External")) { out.push_back(var); continue; }
            auto* around = apt::property(var, "ParentSequence").object();
            if (!around || !around->props) continue;
            for (auto* v : linked_variables(around, property, var->name, depth + 1)) out.push_back(v);
        }
    }
    return out;
}

// Full paths and values survive the destruction of each checkpoint's linker.
using ScalarWrites = std::map<std::string, SettableScalars::mapped_type>;

inline void collect_scalar_writes(Linker& lk, ScalarWrites& writes) {
    // A forced export may occur in both a sequence package and an art
    // package. MeMaterialParams publishes by full object path, so collect
    // all writes to that path before binding the individual providers.
    for (auto* op : lk.objects()) {
        if (!op || !op->cls || !op->props || !apt::is_a(op, "SeqAct_SetMatInstScalarParam")) continue;
        std::vector<Object*> instances;
        for (auto* var : linked_variables(op, "MatInst"))
            if (auto* o = apt::is_a(var, "SeqVar_Object") ? apt::property(var, "ObjValue").object() : nullptr) instances.push_back(o);
        if (instances.empty()) instances.push_back(apt::property(op, "MatInst").object());
        const auto name = apt::property(op, "ParamName").as<Name>(PropKind::Name);
        const float value = apt::property(op, "ScalarValue").as<float>(PropKind::Float);
        if (name == Name{} || !std::isfinite(value)) continue;
        const bool moves = !linked_variables(op, "ScalarValue").empty();
        for (auto* instance : instances) {
            if (!instance) continue;
            auto& known = writes[instance->path()][NameTable::lower(names().str(name))];
            known.values.insert(value);
            known.moves |= moves;
        }
    }
}

inline SettableScalars settable_scalars(Linker& lk, const ScalarWrites& writes) {
    SettableScalars out;
    if (writes.empty()) return out;
    for (auto* obj : lk.objects()) {
        if (!obj || !obj->cls || !obj->props || !apt::is_a(obj, "MaterialInstanceConstant")) continue;
        const auto it = writes.find(obj->path());
        if (it != writes.end()) out.emplace(obj, it->second);
    }
    return out;
}

inline SettableScalars settable_scalars(Linker& lk) {
    ScalarWrites writes;
    collect_scalar_writes(lk, writes);
    return settable_scalars(lk, writes);
}

// Colours that the scenes and the Kismet of the loaded maps give to each instance. A ramp stands for values a quarter of its
// largest one apart.
using SettableColours = std::map<Object*, std::map<std::string, std::set<std::array<float, 3>>>>;
using ScalarTracks = std::map<Object*, std::set<std::string>>;
inline SettableColours settable_colours(Linker& lk, ScalarTracks* scalars = nullptr) {
    SettableColours out;
    const auto name_of = [](Object* o) { return NameTable::lower(names().str(apt::property(o, "ParamName").as<Name>(PropKind::Name))); };
    for (auto* op : lk.objects()) {
        if (!op || !op->cls || !op->props || (op->flags & RF_ArchetypeObject)) continue;
        if (apt::is_a(op, "SeqAct_SetMatInstVectorParam")) {
            const auto v = apt::property(op, "VectorValue").as<std::array<float, 4>>(PropKind::Struct);
            if (auto* instance = apt::property(op, "MatInst").object()) out[instance][name_of(op)].insert({v[0], v[1], v[2]});
        }
        if (!apt::is_a(op, "SeqAct_Interp")) continue;
        const auto links = apt::property(op, "VariableLinks");
        const auto actors = me_group_actors(op);
        for (int i = 0; i < links.array().num; ++i) {
            const auto variables = links.element(i).field("LinkedVariables");
            for (int j = 0; j < variables.array().num; ++j) {
                auto* data = variables.element(j).object();
                if (!data || !data->props || !apt::is_a(data, "InterpData")) continue;
                const auto groups = apt::property(data, "InterpGroups");
                for (int g = 0; g < groups.array().num; ++g) {
                    auto* group = groups.element(g).object();
                    if (!group || !group->props) continue;
                    const auto bound = actors.find(NameTable::lower(names().str(apt::property(group, "GroupName").as<Name>(PropKind::Name))));
                    const auto tracks = apt::property(group, "InterpTracks");
                    for (int t = 0; bound != actors.end() && t < tracks.array().num; ++t) {
                        auto* track = tracks.element(t).object();
                        if (!track || !track->props) continue;
                        if (scalars && apt::is_a(track, "InterpTrackFloatMaterialParam")) {
                            for (auto* actor : bound->second)
                                if (apt::is_a(actor, "MaterialInstanceActor"))
                                    if (auto* instance = apt::property(actor, "MatInst").object())
                                        (*scalars)[instance].insert(name_of(track));
                        }
                        if (!apt::is_a(track, "InterpTrackVectorMaterialParam")) continue;
                        std::set<std::array<float, 3>> values;
                        std::array<float, 3> last{};
                        const auto points = apt::property(track, "VectorTrack").field("Points");
                        for (int k = 0; k < points.array().num; ++k) {
                            const auto now = points.element(k).field("OutVal").as<std::array<float, 3>>(PropKind::Struct);
                            float way = 0, most = 0;
                            for (int c = 0; k && c < 3; ++c) {
                                way = std::max(way, std::abs(now[c] - last[c]));
                                most = std::max({most, std::abs(now[c]), std::abs(last[c])});
                            }
                            const int steps = most > 0 ? std::max(1, int(std::ceil(4 * way / most - .01f))) : 1;
                            for (int s = 1; s <= steps; ++s) {
                                std::array<float, 3> v;
                                for (int c = 0; c < 3; ++c) v[c] = k ? last[c] + (now[c] - last[c]) * float(s) / float(steps) : now[c];
                                values.insert(v);
                            }
                            last = now;
                        }
                        for (auto* actor : bound->second)
                            if (auto* instance = actor && apt::is_a(actor, "MaterialInstanceActor") ? apt::property(actor, "MatInst").object() : nullptr)
                                out[instance][name_of(track)].insert(values.begin(), values.end());
                    }
                }
            }
        }
    }
    return out;
}

// A unit scalar on the final Multiply can be applied after sampling, with
// the same straight-alpha uniform as the other translucent surfaces. Reject
// nested/nonlinear uses and parameters that also change the colour.
inline std::string opacity_track(Object* instance, const ScalarTracks& tracks) {
    const auto found = tracks.find(instance);
    if (found == tracks.end()) return {};
    diffuse::Inputs inputs(instance);
    auto* root = inputs.pin(inputs.base, "Opacity");
    if (!apt::is_a(root, "MaterialExpressionMultiply")) return {};
    for (auto* side : {"A", "B"}) {
        auto* factor = inputs.pin(root, side);
        if (!apt::is_a(factor, "MaterialExpressionScalarParameter")) continue;
        const Name parameter = apt::property(factor, "ParameterName").as<Name>(PropKind::Name);
        if (parameter == Name{}) continue;
        const auto key = NameTable::lower(names().str(parameter));
        if (!found->second.count(key) ||
            inputs.value(factor, "ScalarParameterValues", "DefaultValue").as<float>(PropKind::Float) != 1.f) continue;
        std::set<Object*> seen;
        const auto independent = [&](auto& visit, Object* node) -> bool {
            if (!node || !seen.insert(node).second) return true;
            if (!node->cls || !node->props) return false;
            if (apt::is_a(node, "MaterialExpressionScalarParameter") &&
                apt::property(node, "ParameterName").as<Name>(PropKind::Name) == parameter) return false;
            for (const auto* field : node->cls->all_props) {
                if (field->pk != PropKind::Struct) continue;
                const apt::Value pin{field, node->props + field->offset};
                if (!visit(visit, pin.field("Expression").object())) return false;
            }
            return true;
        };
        if (independent(independent, inputs.pin(root, side[0] == 'A' ? "B" : "A")) &&
            independent(independent, inputs.pin(inputs.base, "EmissiveColor")) &&
            independent(independent, inputs.pin(inputs.base, "DiffuseColor"))) return key;
    }
    return {};
}

struct MaterialState {
    vita::MeMaterialLook look;
    graph::Program program;
};

// Every other look of a compiled material. `base` is its authored look without the paint. Empty
// when there is none, or when there are more than `most`.
inline std::vector<MaterialState> material_states(Object* obj, MaterialBlend blend, const graph::Program& base,
        const std::map<std::string, Settable>* settable, bool runner, size_t most = 8, const graph::Settings& from = {},
        const std::map<std::string, std::set<std::array<float, 3>>>* colours = nullptr) {
    std::vector<vita::MeMaterialLook> looks;
    const bool paint = runner && base.runner && (base.glow >= 0 || base.emission >= 0);
    const auto combine = [&](bool steps) {
        looks.assign(1, {});
        for (const auto& [name, authored] : base.scalars) {
            if (!settable) break;
            const auto it = settable->find(name);
            if (it == settable->end()) continue;
            auto values = it->second.values;
            values.insert(authored);
            const float low = *values.begin(), high = *values.rbegin();
            for (int i = 1; steps && it->second.moves && i < 8; ++i) values.insert(low + (high - low) * float(i) / 8.f);
            values.erase(authored);
            std::vector<vita::MeMaterialLook> next;
            for (auto look : looks) {
                look.scalars.push_back({name, authored, authored});
                next.push_back(look);
                for (float v : values) {
                    look.scalars.back().value = v;
                    next.push_back(look);
                }
            }
            looks = std::move(next);
        }
        for (const auto& [name, authored] : base.colours) {
            const auto it = colours ? colours->find(name) : decltype(colours->end()){};
            if (!colours || it == colours->end()) continue;
            std::vector<vita::MeMaterialLook> next;
            for (auto look : looks) {
                for (int k = 0; k < 3; ++k) look.scalars.push_back({name + '.' + "rgb"[k], authored[k], authored[k]});
                next.push_back(look);
                for (const auto& v : it->second) {
                    if (std::equal(v.begin(), v.end(), authored.begin())) continue;
                    for (int k = 0; k < 3; ++k) look.scalars[look.scalars.size() - 3 + k].value = v[k];
                    next.push_back(look);
                }
            }
            looks = std::move(next);
        }
    };
    combine(true);
    if (looks.size() * (paint ? 2 : 1) > most + 1) combine(false);
    // The paint of a plain surface is a tint at run time. A surface that glows adds it in its graph.
    if (paint)
        for (size_t i = 0, n = looks.size(); i < n; ++i) {
            looks.push_back(looks[i]);
            looks.back().runner = true;
        }
    std::vector<MaterialState> out;
    if (looks.size() > most + 1) return out;
    for (size_t i = 1; i < looks.size(); ++i) {
        graph::Settings settings = from;
        for (const auto& s : looks[i].scalars) {
            const auto dot = s.name.rfind('.');
            if (dot == std::string::npos || !base.colours.count(s.name.substr(0, dot))) { settings.scalars[s.name] = s.value; continue; }
            auto& colour = settings.colours.try_emplace(s.name.substr(0, dot), base.colours.at(s.name.substr(0, dot))).first->second;
            colour[std::string("rgb").find(s.name[dot + 1])] = s.value;
        }
        settings.runner = looks[i].runner ? 1.f : 0.f;
        settings.keep_dark = true;
        auto p = graph::Compiler(obj, settings).compile(blend);
        if (p.complete() && (p.glow >= 0) == (base.glow >= 0)) out.push_back({looks[i], std::move(p)});
    }
    return out;
}

}  // namespace amr::me
