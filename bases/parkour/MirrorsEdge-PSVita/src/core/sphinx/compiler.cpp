#include "compiler.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "core/linker.h"
#include "core/props.h"

namespace amr::sphinx {
namespace {

template<class T>
T load(const uint8_t* src) {
    T value;
    std::memcpy(&value, src, sizeof(T));
    return value;
}

struct View {
    const Struct* type;
    const uint8_t* data;

    const Property& require(const char* name, PropKind kind) const {
        const auto* p = type->find_prop(names().make(name));
        if (!p || p->pk != kind || p->array_dim != 1)
            throw std::runtime_error(std::string("missing or incompatible field ") + name);
        return *p;
    }

    template<class T>
    T get(const char* name, PropKind kind) const {
        const auto& p = require(name, kind);
        if (p.elem_size != sizeof(T))
            throw std::runtime_error(std::string("incompatible field size ") + name);
        return load<T>(data + p.offset);
    }

    int32_t integer(const char* name) const { return get<int32_t>(name, PropKind::Int); }
    uint8_t byte(const char* name) const { return get<uint8_t>(name, PropKind::Byte); }
    float real(const char* name) const {
        const auto v = get<float>(name, PropKind::Float);
        if (!std::isfinite(v)) throw std::runtime_error(std::string("nonfinite field ") + name);
        return v;
    }

    bool flag(const char* name) const {
        const auto& p = require(name, PropKind::Bool);
        return bool_get(&p, data + p.offset);
    }

    View structure(const char* name) const {
        const auto& p = require(name, PropKind::Struct);
        auto* nested = prop_struct_type(&p);
        if (!nested) throw std::runtime_error(std::string("missing struct type for ") + name);
        return {nested, data + p.offset};
    }
};

struct ArrayView {
    const Property* inner;
    const uint8_t* data;
    uint32_t count;
    const uint8_t* at(uint32_t i) const { return data + size_t(i) * prop_element_stride(inner); }
};

ArrayView array_view(const Property& p, const uint8_t* data) {
    auto arr = load<ScriptArray>(data);
    const auto* inner = prop_inner(&p);
    if (!inner || arr.num < 0 || arr.num > arr.max ||
        (arr.num && (!arr.data || prop_element_stride(inner) <= 0)))
        throw std::runtime_error("invalid array " + names().str(p.name));
    return {inner, static_cast<const uint8_t*>(arr.data), uint32_t(arr.num)};
}

ArrayView array_view(View view, const char* name, PropKind element) {
    const auto& p = view.require(name, PropKind::Array);
    auto arr = array_view(p, view.data + p.offset);
    if (arr.inner->pk != element)
        throw std::runtime_error(std::string("wrong array element type in ") + name);
    return arr;
}

std::string_view type_name(const Object& object) {
    return names().text(object.cls->name.index);
}

bool config_type(std::string_view type) {
    return (type.substr(0, 6) == "Sphinx" || type.substr(0, 7) == "Kynapse") &&
        type != "KynapseGraph" && type != "KynapseMesh" && type != "KynapseUDG";
}

bool level_config(std::string_view type) {
    return type == "KynapseWorld" || type == "KynapseWorldServiceMapBuilder" ||
           type == "KynapseFpdDatabase" || type == "SphinxTeamContainer";
}

bool include_pawn_field(std::string_view name) {
    return name == "HealthMax" || name == "KynapseHandle" || name == "NPCAnimationParaConfigs" ||
           name == "TakeDamageAnimArray" || name == "WarningPackageAlternateArray" ||
           name == "WarningPackagePrimary" || name == "WarningPackageAlternate" ||
           name == "ConfigWarningAlternateIndex" || name == "MyTeam" ||
           name == "TeammateNotifyPackage" || name == "DeathIndex" ||
           name == "TauntIndex" || name == "SleepIndex" || name == "WakeIndex" ||
           name == "PathEndIndex" || name == "InterstingPointIndex" ||
           name.substr(0, 7) == "DeathBy" || name == "HitByDashPackage";
}

template<class T>
Range append(std::vector<T>& pool, const std::vector<T>& values) {
    const Range range{Id(pool.size()), uint32_t(values.size())};
    pool.insert(pool.end(), values.begin(), values.end());
    return range;
}

// Many config rows and unsupported actions have identical inherited values.
// Intern complete value/field sequences while preserving the ordered slots.
using RangeIndex = std::unordered_multimap<size_t, Range>;

bool equal(const Value& a, const Value& b) {
    return a.data == b.data && a.count == b.count && a.kind == b.kind;
}

bool equal(const Field& a, const Field& b) {
    return a.name == b.name && equal(a.value, b.value);
}

size_t hash(Value value) {
    return size_t(value.data) * 16777619u ^ (size_t(value.count) << 8) ^ size_t(value.kind);
}

size_t hash(const Field& field) {
    return (size_t(field.name) * 16777619u) ^ hash(field.value);
}

template<class T>
Range unique_range(std::vector<T>& pool, RangeIndex& index, const std::vector<T>& values) {
    if (values.empty()) return {};
    size_t digest = 0;
    for (const auto& value : values) digest = (digest * 16777619u) ^ hash(value);

    const auto choices = index.equal_range(digest);
    for (auto it = choices.first; it != choices.second; ++it) {
        const auto candidate = it->second;
        if (candidate.count == values.size() &&
            std::equal(values.begin(), values.end(), pool.begin() + candidate.first,
                       [](const T& a, const T& b) { return equal(a, b); }))
            return candidate;
    }
    const auto range = append(pool, values);
    index.emplace(digest, range);
    return range;
}

enum class RecordKind { Config, Pawn, Package, DecodedAction };

class Compiler {
public:
    Image::Tables compile(const Linker& linker, const Package& level, std::string_view family) {
        const auto* pawn_base = linker.find_class("AliceGame.AliceGameKynapsePawn");
        if (!pawn_base) throw std::runtime_error("AliceGameKynapsePawn class is unavailable");
        for (const auto* o : linker.objects()) {
            if (o && o->outer && o->kind == ObjKind::Object && o->cls &&
                !(o->flags & RF_ClassDefaultObject) && config_type(type_name(*o)))
                children_[o->outer].push_back(o);
        }

        for (size_t i = 0; i < level.exports().size(); ++i) {
            const auto* object = linker.resolve(&level, int32_t(i + 1));
            if (!object || object->kind != ObjKind::Object || !object->cls ||
                (object->flags & RF_ClassDefaultObject)) continue;
            try {
                const auto type = type_name(*object);
                if (object->is_a(pawn_base) && (family.empty() || family == type))
                    pawn(*object);
                else if (family.empty() && level_config(type))
                    record(*object, RecordKind::Config);
            } catch (const std::runtime_error& error) {
                throw std::runtime_error(object->path() + ": " + error.what());
            }
        }
        return std::move(t_);
    }

private:
    Id text(const std::string& value) {
        if (value.empty()) return 0;
        auto pair = text_ids_.emplace(value, Id(t_.text.size()));
        if (pair.second) t_.text.insert(t_.text.end(), value.c_str(), value.c_str() + value.size() + 1);
        return pair.first->second;
    }

    Id name(Name n) { return n.none() ? 0 : text(names().str(n)); }

    Id asset(const Object* object) {
        if (!object) return invalid_id;
        const auto index = Id(t_.assets.size());
        const auto pair = asset_ids_.emplace(object, index);
        if (!pair.second) return pair.first->second;
        if (object->package && object->export_index >= 0)
            t_.assets.push_back({text(object->package->name()), uint32_t(object->export_index + 1), 0});
        else
            t_.assets.push_back({0, 0, text(object->path())});
        return index;
    }

    View view(const Object& object) {
        if (!object.props || !object.cls)
            throw std::runtime_error("uninstantiated configuration " + object.path());
        return {object.cls, object.props};
    }

    Value aggregate(ValueKind kind, Range range) {
        if (range.count > UINT16_MAX) throw std::runtime_error("config array exceeds 65535 elements");
        return {range.first, uint16_t(range.count), kind};
    }

    Value reference(const Object* object, ValueKind kind) {
        const auto id = asset(object);
        if (object && object->props && object->cls && object->kind == ObjKind::Object &&
            !(object->flags & RF_ClassDefaultObject) && config_type(type_name(*object))) {
            const auto type = type_name(*object);
            if (type.substr(0, 20) == "SphinxScriptSequence") {
                package(*object);
            } else if (type.substr(0, 14) == "SphinxSequence") {
                action(*object);
            } else {
                record(*object, RecordKind::Config);
            }
        }
        return {id, 0, kind};
    }

    Value value(const Property& p, const uint8_t* data) {
        switch (p.pk) {
            case PropKind::Byte: return {load<uint8_t>(data), 0, ValueKind::Byte};
            case PropKind::Int: return {load<uint32_t>(data), 0, ValueKind::Int};
            case PropKind::Float: return {load<uint32_t>(data), 0, ValueKind::Float};
            case PropKind::Bool: return {bool_get(&p, data), 0, ValueKind::Bool};
            case PropKind::Name: return {name(load<Name>(data)), 0, ValueKind::Name};
            case PropKind::Str: return {text(str_get(load<ScriptArray>(data))), 0, ValueKind::String};
            case PropKind::Object: return reference(load<Object*>(data), ValueKind::Object);
            case PropKind::Class: return reference(load<Object*>(data), ValueKind::Class);
            case PropKind::Component:
                return reference(load<Object*>(data), ValueKind::Component);
            case PropKind::Struct: {
                auto* type = prop_struct_type(&p);
                if (!type) throw std::runtime_error("missing config struct type");
                return aggregate(ValueKind::Struct, fields({type, data}, RecordKind::Config, true));
            }
            case PropKind::Array: {
                const auto arr = array_view(p, data);
                if (arr.count > UINT16_MAX) throw std::runtime_error("config array exceeds 65535 elements");
                std::vector<Value> items;
                items.reserve(arr.count);
                for (uint32_t i = 0; i < arr.count; ++i)
                    items.push_back(value(*arr.inner, arr.at(i)));
                return aggregate(ValueKind::Array, unique_range(t_.values, arrays_, items));
            }
            case PropKind::Delegate: {
                const auto delegate = load<ScriptDelegate>(data);
                auto object = reference(delegate.object, ValueKind::Object);
                return aggregate(ValueKind::Delegate, unique_range(t_.values, arrays_, std::vector<Value>{
                    object, {name(delegate.function), 0, ValueKind::Name}}));
            }
            case PropKind::Interface:
                return reference(load<ScriptInterface>(data).object, ValueKind::Interface);
            default:
                throw std::runtime_error("unsupported config property kind " +
                                         std::string(prop_kind_name(p.pk)) + " in " + names().str(p.name));
        }
    }

    Range fields(View v, RecordKind kind, bool nested = false) {
        std::vector<Field> result;
        for (const auto* p : v.type->all_props) {
            if (v.type->find_prop(p->name) != p) continue;
            const auto field_name = names().str(p->name);
            if (field_name == "SequenceType") continue;
            if (kind == RecordKind::Pawn && !include_pawn_field(field_name)) continue;
            if (kind == RecordKind::Package && (field_name == "ScriptEvents" ||
                field_name == "EditorOnlyBackupScriptEvents" || field_name == "EventPackageNameTag")) continue;

            if (!nested && p->outer && p->outer->kind == ObjKind::Class) {
                const auto& owner = names().text(p->outer->name.index);
                if (owner == "Object" || owner == "Component" || owner == "ActorComponent" ||
                    owner == "Actor" || owner == "Info") continue;
            }
            const auto* data = v.data + p->offset;
            if (p->array_dim == 1) {
                result.push_back({text(field_name), value(*p, data)});
            } else {
                std::vector<Value> elements;
                for (int32_t i = 0; i < p->array_dim; ++i)
                    elements.push_back(value(*p, data + size_t(i) * p->elem_size));
                result.push_back({text(field_name), aggregate(ValueKind::Array, unique_range(t_.values, arrays_, elements))});
            }
        }
        return unique_range(t_.fields, field_lists_, result);
    }

    Id record(const Object& object, RecordKind kind) {
        const Id id = Id(t_.records.size());
        auto pair = records_.emplace(&object, id);
        if (!pair.second) return pair.first->second;

        t_.records.push_back({asset(&object), name(object.cls->name), asset(object.outer), {}});
        if (kind != RecordKind::DecodedAction) {
            const auto compiled = fields(view(object), kind);
            t_.records[id].fields = compiled;
        }
        if (kind == RecordKind::Config || kind == RecordKind::Pawn) {
            const auto it = children_.find(&object);
            if (it != children_.end())
                for (const auto* child : it->second) reference(child, ValueKind::Object);
        }
        return id;
    }

    void condition_action(View v, Action& a) {
        const auto arr = array_view(v, "Conditions", PropKind::Struct);
        const auto* type = prop_struct_type(arr.inner);
        if (!type) throw std::runtime_error("missing condition row type");
        const auto first = Id(t_.conditions.size());
        for (uint32_t i = 0; i < arr.count; ++i) {
            const View row{type, arr.at(i)};
            t_.conditions.push_back({Selector(row.byte("CheckCondition")), Comparison(row.byte("ExpressionType")),
                                    row.integer("AdditionPassParam"), row.integer("CheckParam")});
        }
        a.operand = {first, arr.count};
        a.argument = v.integer("FailJumpIndex");
    }

    Id action(const Object& object) {
        const auto id = Id(t_.actions.size());
        auto pair = actions_.emplace(&object, id);
        if (!pair.second) return pair.first->second;
        t_.actions.emplace_back();
        const auto v = view(object);
        Action a;
        a.opcode = Opcode(v.byte("SequenceType"));
        RecordKind kind = RecordKind::DecodedAction;
        switch (a.opcode) {
            case Opcode::ConditionJump: condition_action(v, a); break;
            case Opcode::RandomJump: {
                const auto arr = array_view(v, "RandomJumpIndexList", PropKind::Int);
                a.operand = {Id(t_.targets.size()), arr.count};
                for (uint32_t i = 0; i < arr.count; ++i) t_.targets.push_back(load<int32_t>(arr.at(i)));
                break;
            }
            case Opcode::RunAnotherPackage:
                a.operand.first = name(v.get<Name>("PackageName", PropKind::Name));
                a.argument = v.integer("PackageNameIndex");
                if (v.flag("PackageNameIndexInited")) a.flags |= UseCookedIndex;
                if (v.flag("NeedReturnToCurrentPackage")) a.flags |= SaveContext;
                break;
            case Opcode::ChangeFightConditionIndex:
                a.argument = v.integer("ConditionIndex");
                if (v.flag("ReturnPrevConditionIndex")) a.flags |= RestorePrevious;
                if (v.flag("bCleanOldInfo")) a.flags |= CleanOld;
                if (v.flag("bBreakCurrentPackage")) a.flags |= BreakPackage;
                break;
            case Opcode::WaitTime:
                a.operand.first = Id(t_.waits.size());
                t_.waits.push_back(v.real("WaitTime"));
                break;
            case Opcode::PlayAnim: {
                const auto rot = v.structure("PlayRotator");
                a.operand.first = Id(t_.animations.size());
                t_.animations.push_back({name(v.get<Name>("AnimName", PropKind::Name)), v.integer("AnimNameIndex"),
                    rot.integer("Pitch"), rot.integer("Yaw"), rot.integer("Roll"), v.integer("LockIndex"),
                    v.flag("EnableSwitchLockOnTarget"), v.flag("bCleanConditionHitPlayerInfo"),
                    v.flag("DoBreakWhenSwitchPackage")});
                break;
            }
            case Opcode::AttachAlice: {
                kind = RecordKind::Config;
                const auto rot = v.structure("PlayRotator");
                const auto animation = [&](const char* clip, const char* index) {
                    return Animation{name(v.get<Name>(clip, PropKind::Name)), v.integer(index),
                                     rot.integer("Pitch"), rot.integer("Yaw"), rot.integer("Roll")};
                };
                a.operand.first = Id(t_.attachments.size());
                t_.attachments.push_back({animation("AttachAnimName", "AttachAnimIndex"),
                                          animation("DetachAnimName", "DetachAnimIndex"), v.real("AttachTime")});
                break;
            }
            case Opcode::PreAttackDist:
                a.operand.first = Id(t_.approaches.size());
                t_.approaches.push_back({v.real("Dist"), v.real("Speed"), v.real("DefaultUpdateTime"),
                    v.real("UpdateTolerateRadius"), v.flag("bFacingAlice"), v.flag("bStopWhenMeetNPCBlock"),
                    v.flag("MoveIntoCameraDir")});
                break;
            case Opcode::Exit: break;
            default: kind = RecordKind::Config; break;
        }
        a.record = record(object, kind);
        t_.actions[id] = a;
        return id;
    }

    Id package(const Object& object) {
        const auto id = Id(t_.packages.size());
        auto pair = packages_.emplace(&object, id);
        if (!pair.second) return pair.first->second;
        t_.packages.emplace_back();

        const View v = view(object);
        const auto tag = text(str_get(v.get<ScriptArray>("EventPackageNameTag", PropKind::Str)));
        const auto arr = array_view(v, "ScriptEvents", PropKind::Object);
        std::vector<Id> slots;
        slots.reserve(arr.count);
        for (uint32_t i = 0; i < arr.count; ++i) {
            const auto* slot = load<Object*>(arr.at(i));
            slots.push_back(slot ? action(*slot) : invalid_id);
        }
        const auto record_id = record(object, RecordKind::Package);
        const auto range = append(t_.slots, slots);
        t_.packages[id] = {record_id, tag, range};
        return id;
    }

    Range package_list(ArrayView arr) {
        std::vector<Id> ids;
        ids.reserve(arr.count);
        for (uint32_t i = 0; i < arr.count; ++i) {
            const auto* object = load<Object*>(arr.at(i));
            ids.push_back(object ? package(*object) : invalid_id);
        }
        return append(t_.package_lists, ids);
    }

    void pawn(const Object& object) {
        const auto v = view(object);
        const auto ordinary = array_view(v, "EventPackages", PropKind::Object);
        const auto health = array_view(v, "HealthEventPackages", PropKind::Object);
        const auto* handle = v.get<Object*>("KynapseHandle", PropKind::Component);
        if (!ordinary.count && !health.count && !handle) return;
        const auto record_id = record(object, RecordKind::Pawn);
        const auto packages = package_list(ordinary);
        const auto health_packages = package_list(health);
        t_.pawns.push_back({record_id, name(object.cls->name), packages, health_packages});
    }

    Image::Tables t_;
    RangeIndex arrays_, field_lists_;
    std::unordered_map<std::string, Id> text_ids_;
    std::unordered_map<const Object*, Id> asset_ids_, records_, actions_, packages_;
    std::unordered_map<const Object*, std::vector<const Object*>> children_;
};

}  // namespace

CompileResult compile_level(const Linker& linker, const Package& level, std::string_view pawn_class) {
    try {
        return {std::make_shared<const Image>(Compiler().compile(linker, level, pawn_class)), {}};
    } catch (const std::runtime_error& error) {
        return {nullptr, error.what()};
    }
}

}  // namespace amr::sphinx
