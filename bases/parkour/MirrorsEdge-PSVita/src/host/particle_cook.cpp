#include "core/mesh.h"
#include "meshoptimizer.h"
#include "particle_cook.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <unordered_map>

#include "particle_material.h"
#include "particle_source.h"

namespace amr::apt {
namespace {

float number(const Object* object, const char* name) {
    return property(object, name).as<float>(PropKind::Float);
}

int32_t integer(const Object* object, const char* name) {
    return property(object, name).as<int32_t>(PropKind::Int);
}

bool enabled(const Object* object) { return object && property(object, "bEnabled").flag(true); }

// Two leading floats describe the range. Each following scalar entry is a
// literal sample or an endpoint of a random pair. Only evaluate baked tables
// with known scalar packing; parameter-backed distributions take another path.
std::optional<float> max_scalar(Value raw) {
    const auto table = raw.field("LookupTable");
    const int32_t count = table.array().num;
    const auto stride = raw.field("LookupTableChunkSize").as<uint8_t>(PropKind::Byte);
    const auto op = raw.field("Op").as<uint8_t>(PropKind::Byte);
    if (raw.field("Distribution").object()) return {};
    if (!stride || stride > 2 || !op || op > 3 || count < 2 + stride || (count - 2) % stride)
        return {};
    float maximum = 0;
    for (int32_t i = 2; i < count; ++i) {
        const float value = table.element(i).as<float>(PropKind::Float, NAN);
        if (!std::isfinite(value) || value < 0) return {};
        maximum = std::max(maximum, value);
    }
    return maximum;
}

bool is_spawn_parameter(Value raw) {
    return type_name(raw.field("Distribution").object()) == "DistributionFloatParticleParameter";
}

bool raw_draws(Value raw) {
    const auto op = raw.field("Op").as<uint8_t>(PropKind::Byte);
    const auto type = type_name(raw.field("Distribution").object());
    if (!type.empty())
        return type == "DistributionFloatUniform" || type == "DistributionFloatUniformCurve";
    return op == 2 || op == 3;
}

bool known_scalar(Value raw) {
    const auto type = type_name(raw.field("Distribution").object());
    if (!type.empty())
        return is_spawn_parameter(raw) || type == "DistributionFloatConstant" ||
               type == "DistributionFloatConstantCurve" ||
               type == "DistributionFloatUniform" || type == "DistributionFloatUniformCurve";
    if (!raw.field("LookupTable").array().num) return false;
    return raw.field("Op").as<uint8_t>(PropKind::Byte) <= 2;
}

void add_reason(std::string& list, const std::string& reason) {
    if (reason.empty() || list == reason) return;
    if (!list.empty()) list += "; ";
    list += reason;
}

struct TemplateDelay {
    float high = 0;
    float low = 0;
    bool use_range = false;
};

Deadline lod_deadline(const Object* lod, TemplateDelay template_delay = {}) {
    const Object* required = property(lod, "RequiredModule").object();
    const Object* spawn = property(lod, "SpawnModule").object();
    const Object* type = property(lod, "TypeDataModule").object();
    const Value modules = property(lod, "Modules");
    if (!required || !required->props) return {Completion::Unclassified, 0, 0, "RequiredModule"};
    const int32_t loops = integer(required, "EmitterLoops");
    if (!enabled(lod)) return {loops == 0 ? Completion::NeverUnlessDeactivated :
                               Completion::TimeBound, 0, 0, {}};
    uint32_t draws = 0;
    std::string full, unknown;
    if (is_a(type, "ParticleModuleTypeDataTrail2"))
        full = property(type, "RenderAsTrailOfBlade").flag()
            ? "ParticleModuleTypeDataTrail2.MinParticleDistance (edge displacement)"
            : "ParticleModuleTypeDataTrail2 (trail source motion)";
    const bool anim_trail = is_a(type, "ParticleModuleTypeDataAnimTrail");
    if (type && !anim_trail && !is_a(type, "ParticleModuleTypeDataMesh") && full.empty())
        unknown = "TypeDataModule=" + type_name(type);

    if (property(required, "bEmitterDurationUseRange").flag()) draws |= DrawDuration;
    if (property(required, "bEmitterDelayUseRange").flag()) draws |= DrawDelay;
    if (loops < 0) add_reason(unknown, "ParticleModuleRequired.EmitterLoops");

    if (!anim_trail && !spawn) add_reason(unknown, "SpawnModule");
    const auto rate = property(spawn, "Rate");
    const auto scale = property(spawn, "RateScale");
    const Value bursts = property(spawn, "BurstList");
    // AnimTrail births use ordered notify samples instead of rate or bursts.
    if (!anim_trail && spawn) {
        if (raw_draws(rate)) draws |= DrawRate;
        if (raw_draws(scale)) draws |= DrawRateScale;
        if (!known_scalar(rate)) add_reason(unknown, "ParticleModuleSpawn.Rate");
        // No override/table means the retail default scale.
        if ((scale.field("Distribution").object() || scale.field("LookupTable").array().num) &&
            !known_scalar(scale)) add_reason(unknown, "ParticleModuleSpawn.RateScale");
        for (int32_t i = 0; i < bursts.array().num; ++i)
            if (bursts.element(i).field("CountLow").as<int32_t>(PropKind::Int, -1) >= 0)
                draws |= DrawBurstCount;
    }

    bool bounded_lifetime = true;
    float lifetime = 0;
    for (int32_t i = 0; i < modules.array().num; ++i) {
        const Object* module = modules.element(i).object();
        if (!enabled(module)) continue;
        const auto cls = type_name(module);
        if (is_a(module, "ParticleModuleKillHeight") ||
            is_a(module, "ParticleModuleLocationEmitter") ||
            is_a(module, "ParticleModuleCollision") ||
            is_a(module, "ParticleModuleSpawnPerUnit") ||
            cls == "ParticleModuleKillBox" || cls == "ParticleModuleLocationEmitterDirect") {
            add_reason(full, cls);
            continue;
        }
        if (cls == "ParticleModuleLifetime" || cls == "ParticleModuleLifetime_Seeded") {
            const Value raw = property(module, "Lifetime");
            if (raw_draws(raw)) draws |= DrawLifetime;
            if (!known_scalar(raw)) add_reason(unknown, cls + ".Lifetime");
            const auto upper = max_scalar(raw);
            if (!upper) bounded_lifetime = false;
            else lifetime += *upper;
            continue;
        }
        static constexpr const char* visual[] = {
            "ParticleModuleAcceleration", "ParticleModuleAccelerationOverLifetime",
            "ParticleModuleAttractorPoint", "ParticleModuleColor", "ParticleModuleColorOverLife",
            "ParticleModuleColorScaleOverLife", "ParticleModuleLocation",
            "ParticleModuleLocationPrimitiveCylinder", "ParticleModuleLocationPrimitiveSphere",
            "ParticleModuleMeshRotation", "ParticleModuleMeshRotationRate", "ParticleModuleOrbit",
            "ParticleModuleParameterDynamic", "ParticleModuleRotation", "ParticleModuleRotationRate",
            "ParticleModuleRotationRateMultiplyLife",
            "ParticleModuleSize", "ParticleModuleSizeMultiplyLife", "ParticleModuleSizeScale",
            "ParticleModuleSizeScaleByTime", "ParticleModuleSubUV", "ParticleModuleVelocity",
            "ParticleModuleVelocityOverLifetime"
        };
        if (std::find(std::begin(visual), std::end(visual), cls) == std::end(visual))
            add_reason(unknown, cls);
    }

    if (!full.empty()) {
        if (!unknown.empty()) add_reason(full, "also unresolved: " + unknown);
        return {Completion::FullScalar, 0, draws, std::move(full)};
    }
    if (!unknown.empty()) return {Completion::Unclassified, 0, draws, std::move(unknown)};
    if (!loops) return {Completion::NeverUnlessDeactivated, 0, draws,
                        anim_trail ? "EmitterLoops=0; AnimTrail notify supplies birth times" :
                                     "ParticleModuleRequired.EmitterLoops=0"};
    const Deadline scalar{Completion::LifetimeScalar, 0, draws,
        anim_trail ? "AnimTrail notify supplies birth times" :
        (is_spawn_parameter(rate) || is_spawn_parameter(scale)) ? "ParticleModuleSpawn parameter input" : ""};
    const float duration = number(required, "EmitterDuration");
    const float delay = number(required, "EmitterDelay") + template_delay.high;
    if (anim_trail || !bounded_lifetime || !std::isfinite(duration) || !std::isfinite(delay) ||
        !(duration > 0) || !(delay >= 0) || template_delay.use_range ||
        (draws & (DrawDuration | DrawDelay))) return scalar;
    if (spawn && !(max_scalar(rate) == 0 || max_scalar(scale) == 0)) return scalar;
    for (int32_t i = 0; i < bursts.array().num; ++i) {
        const float time = bursts.element(i).field("Time").as<float>(PropKind::Float, NAN);
        constexpr float scheduler_margin = 2.0f / 30.0f;
        if (!(time >= 0 && time + lifetime + scheduler_margin < duration) || lifetime == 0)
            return scalar;
    }
    const float first_duration = duration + delay;
    float done = first_duration * float(loops);
    if (loops > 1 && delay != 0 && property(required, "bDelayFirstLoopOnly").flag()) {
        // After the first rollover, retail subtracts the combined delay from
        // EmitterDuration and compares age against that duration times loops.
        // Bursts can keep the emitter alive across the shortened gate, and
        // subsequent recalculations can restore the original gate.
        if (bursts.array().num || property(required, "bDurationRecalcEachLoop").flag())
            return scalar;
        done = std::max(first_duration, (first_duration - delay) * float(loops));
    }
    return std::isfinite(done) ? Deadline{Completion::TimeBound, done, draws, {}} : scalar;
}

void write_trail2(Writer& w, const Object* type) {
    const bool present = is_a(type, "ParticleModuleTypeDataTrail2");
    w.u32(present);
    if (!present) return;
    w.u32(uint32_t(property(type, "RenderAsTrailOfBlade").flag()) |
          (uint32_t(property(type, "bUseMinParticleDistanceForTessellation").flag()) << 1) |
          (uint32_t(property(type, "bUseLoopSpawn").flag()) << 2));
    Value point = property(type, "LocalBasePoints");
    if (!point.data || point.property->array_dim != 2)
        throw std::runtime_error(type->path() + ": invalid LocalBasePoints");
    for (int i = 0; i < 2; ++i) {
        for (auto* axis : {"X", "Y", "Z"})
            w.f32(point.field(axis).as<float>(PropKind::Float, NAN));
        point.data += prop_element_stride(point.property);
    }
    w.f32(number(type, "MinParticleDistance"));
    w.f32(number(type, "MinTessellationDistance"));
    w.u32(uint32_t(integer(type, "MaxTrailCount")));
    w.u32(uint32_t(integer(type, "MaxParticleInTrailCount")));
}

// Use the original retail flags and Linked reflection values, including CDO
// and archetype inheritance. Name/asset/table IDs are local to this image.
class Cook {
public:
    Cook(Linker& linker, const Package& package, std::map<Object*, ParticleMaterial>& materials)
        : linker_(linker), package_(package), materials_(materials) {}

    CookedPackage run();

private:
    uint32_t add(Section section, Writer writer);
    uint32_t pool(Section section, Writer writer);
    uint32_t string(const std::string& value);
    uint32_t asset(const Object* object);
    uint32_t texture(Object* object);
    uint32_t material(Object* object);
    uint32_t operation(const Object* object);
    uint32_t lod(const Object* object);
    uint32_t slot(const Object* object);
    void system(const Object* object);
    void collect_omissions();

    void fields(Writer& writer, const Struct* type, const uint8_t* data,
                bool system, unsigned depth, const uint8_t* defaults = nullptr);
    void value(Writer& writer, Value value, unsigned depth);
    uint32_t lookup(Value table);
    uint32_t parameters(const Object* object, bool system = false);

    Linker& linker_;
    const Package& package_;
    std::map<Object*, ParticleMaterial>& materials_;
    Records records_;
    std::array<std::map<Bytes, uint32_t>, SectionCount> pools_;
    std::map<std::pair<const Struct*, bool>, uint32_t> defaults_;
    std::map<const Object*, uint32_t> assets_, textures_, material_ids_, operations_, lods_, slots_;
    CookedPackage result_;
};

uint32_t Cook::add(Section section, Writer writer) {
    records_[section].push_back(std::move(writer.bytes));
    return uint32_t(records_[section].size());
}

uint32_t Cook::pool(Section section, Writer writer) {
    auto entry = pools_[section].try_emplace(writer.bytes, uint32_t(records_[section].size() + 1));
    if (entry.second) add(section, std::move(writer));
    return entry.first->second;
}

uint32_t Cook::string(const std::string& value) {
    if (value.empty()) return 0;
    Writer w;
    w.bytes.assign(value.begin(), value.end());
    return pool(Strings, std::move(w));
}

uint32_t Cook::asset(const Object* object) {
    if (!object || !object->package || object->export_index < 0) return 0;
    const auto cached = assets_.find(object);
    if (cached != assets_.end()) return cached->second;
    Writer w;
    w.u32(string(object->package->name()));
    w.u32(uint32_t(object->export_index + 1));
    w.u32(string(object->path()));
    return assets_[object] = add(Assets, std::move(w));
}

uint32_t Cook::texture(Object* object) {
    const auto cached = textures_.find(object);
    if (cached != textures_.end()) return cached->second;
    Writer w;
    w.u32(asset(object));
    w.u32(texture_cap(object));
    result_.textures.insert(object);
    return textures_[object] = add(Textures, std::move(w));
}

uint32_t Cook::material(Object* object) {
    if (!object) return 0;
    const auto cached = material_ids_.find(object);
    if (cached != material_ids_.end()) return cached->second;
    auto found = materials_.find(object);
    if (found == materials_.end())
        found = materials_.emplace(object, resolve_particle_material(linker_, object)).first;
    const auto& value = found->second;
    Writer w;
    w.u32(asset(object));
    w.u32(asset(value.root));
    w.u32(uint32_t(value.blend) | (uint32_t(value.lighting) << 8) |
          (uint32_t(value.two_sided) << 16) | (uint32_t(value.distortion) << 17) |
          (uint32_t(value.sub_uv) << 18) | (uint32_t(value.resource_read) << 19));
    w.u32(string(value.status));
    w.u32(uint32_t(value.textures.size()));
    for (Object* t : value.textures) w.u32(texture(t));
    return material_ids_[object] = add(Materials, std::move(w));
}

uint32_t Cook::lookup(Value table) {
    if (!table.array().num) return 0;
    Writer w;
    w.u32(uint32_t(table.array().num));
    for (int32_t i = 0; i < table.array().num; ++i)
        w.f32(table.element(i).as<float>(PropKind::Float));
    return pool(Tables, std::move(w));
}

void Cook::fields(Writer& w, const Struct* type, const uint8_t* data,
                  bool system, unsigned depth, const uint8_t* defaults) {
    Writer entries;
    uint32_t count = 0;
    if (type && data) for (const Property* p : type->all_props) {
        if (p->offset < 0 || prop_element_stride(p) <= 0 ||
            (p->outer && p->outer->path() == "Core.Object")) continue;
        const std::string name = names().str(p->name);
        if (system && (name == "Emitters" || name == "WarmupTime" || name == "LODDistances"))
            continue;
        Writer values;
        const size_t stride = size_t(prop_element_stride(p));
        for (int32_t i = 0; i < p->array_dim; ++i)
            value(values, {p, data + p->offset + size_t(i) * stride}, depth);
        if (defaults) {
            Writer base;
            for (int32_t i = 0; i < p->array_dim; ++i)
                value(base, {p, defaults + p->offset + size_t(i) * stride}, depth);
            if (values.bytes == base.bytes) continue;
        }
        entries.u32(string(name));
        entries.u32(uint32_t(p->array_dim));
        entries.append(values.bytes);
        ++count;
    }
    w.u32(count);
    w.append(entries.bytes);
}

void Cook::value(Writer& w, Value v, unsigned depth) {
    if (depth > 24) throw std::runtime_error("particle parameter recursion");
    const auto kind = v.property->pk;
    w.u8(uint8_t(kind));
    switch (kind) {
    case PropKind::Byte: w.u8(v.as<uint8_t>(kind)); break;
    case PropKind::Bool: w.u8(v.flag()); break;
    case PropKind::Int: w.u32(uint32_t(v.as<int32_t>(kind))); break;
    case PropKind::Float: w.f32(v.as<float>(kind)); break;
    case PropKind::Name: w.u32(string(names().str(v.as<Name>(kind)))); break;
    case PropKind::Str: w.u32(string(str_get(v.as<ScriptArray>(kind)))); break;
    case PropKind::Object: case PropKind::Component: case PropKind::Class: {
        const auto* object = v.object();
        w.u32(asset(object));
        w.u32(object ? string(object->path()) : 0);
        break;
    }
    case PropKind::Struct: {
        const auto* type = prop_struct_type(v.property);
        const std::string name = type ? names().str(type->name) : std::string();
        w.u32(string(name));
        if (name == "RawDistributionFloat" || name == "RawDistributionVector") {
            w.u8(1);
            const uint32_t table = lookup(v.field("LookupTable"));
            w.u32(table);
            w.u8(v.field("Type").as<uint8_t>(PropKind::Byte));
            w.u8(v.field("Op").as<uint8_t>(PropKind::Byte));
            w.u8(v.field("LookupTableNumElements").as<uint8_t>(PropKind::Byte));
            w.u8(v.field("LookupTableChunkSize").as<uint8_t>(PropKind::Byte));
            w.f32(v.field("LookupTableTimeScale").as<float>(PropKind::Float));
            w.f32(v.field("LookupTableStartTime").as<float>(PropKind::Float));
            const Object* source = v.field("Distribution").object();
            w.u32(string(type_name(source)));
            fields(w, source ? source->cls : nullptr, source ? source->props : nullptr, false, depth + 1);
        } else {
            w.u8(0);
            fields(w, type, v.data, false, depth + 1);
        }
        break;
    }
    case PropKind::Array: {
        const auto array = v.array();
        w.u32(uint32_t(array.num));
        for (int32_t i = 0; i < array.num; ++i) {
            const Value element = v.element(i);
            if (!element.property) throw std::runtime_error("invalid particle parameter array");
            value(w, element, depth + 1);
        }
        break;
    }
    default:
        throw std::runtime_error("unsupported particle property " + v.property->path());
    }
}

uint32_t Cook::parameters(const Object* object, bool system) {
    const auto* cls = object->cls;
    const auto* cdo = cls->cdo;
    const auto* defaults = cdo ? cdo->props : nullptr;
    uint32_t base = 0;
    if (defaults) {
        const auto key = std::make_pair(static_cast<const Struct*>(cls), system);
        auto cached = defaults_.find(key);
        if (cached == defaults_.end()) {
            Writer original;
            original.u32(0);
            fields(original, cls, defaults, system, 0);
            cached = defaults_.emplace(key, pool(Parameters, std::move(original))).first;
        }
        base = cached->second;
    }
    Writer params;
    params.u32(base);
    fields(params, cls, object->props, system, 0, defaults);
    return pool(Parameters, std::move(params));
}

uint32_t Cook::operation(const Object* object) {
    if (!object) return 0;
    const auto cached = operations_.find(object);
    if (cached != operations_.end()) return cached->second;
    if (!object->props) throw std::runtime_error("missing module properties: " + object->path());
    Writer w;
    w.u32(string(type_name(object)));
    w.u32(parameters(object));
    return operations_[object] = pool(Operations, std::move(w));
}

// Keep compact LOD0 geometry in the optional visual tail. APT1 images
// without the tail still load and keep their original completion program.
size_t write_particle_mesh(Writer& out, const RenderMesh& mesh) {
    constexpr size_t limit = mesh_triangle_limit * 3;
    const auto& original = mesh.indices;
    if (original.empty() || mesh.vertices.empty()) return 0;
    std::vector<uint32_t> reduced;
    const std::vector<uint32_t>* indices = &original;
    if (original.size() > limit) {
        reduced.resize(original.size());
        const float* positions = &mesh.vertices[0].pos.x;
        size_t count = meshopt_simplify(reduced.data(), original.data(), original.size(),
                                       positions, mesh.vertices.size(), sizeof(RenderVertex), limit, 1.f);
        if (count > limit) {
            count = meshopt_simplifySloppy(reduced.data(), original.data(), original.size(),
                                           positions, mesh.vertices.size(), sizeof(RenderVertex), limit, 1.f);
        }
        if (!count || count > limit) {
            // The very small target can collapse a thin shell entirely.
            // Sample across the original triangle order in that case.
            count = limit;
            for (size_t t = 0; t < limit/3; ++t)
                std::copy_n(original.begin()+3*(t*(original.size()/3)/(limit/3)),3,reduced.begin()+3*t);
        }
        reduced.resize(count);
        indices = &reduced;
    }
    out.u32(uint32_t(indices->size()/3));
    for (uint32_t index : *indices) {
        const auto& v = mesh.vertices[index];
        for (float axis : {v.pos.x,v.pos.y,v.pos.z,v.u,v.v}) out.f32(axis);
    }
    return indices->size()/3;
}

uint32_t Cook::lod(const Object* object) {
    if (!object) return 0;
    const auto cached = lods_.find(object);
    if (cached != lods_.end()) return cached->second;
    const auto* required = property(object, "RequiredModule").object();
    const auto* type = property(object, "TypeDataModule").object();
    Writer w;
    const uint32_t detail = property(object, "DetailMode").as<uint8_t>(PropKind::Byte, 0xff);
    w.u32((uint32_t(integer(object, "Level")) & 0xffff) | (uint32_t(enabled(object)) << 16) |
          (detail << 24));
    w.u32(operation(required));
    w.u32(operation(property(object, "SpawnModule").object()));
    w.u32(operation(type));
    Object* mesh_asset = property(type, "Mesh").object();
    Object* authored = property(required, "Material").object();
    Object* surface = authored;
    RenderMesh mesh;
    if (mesh_asset && load_static_mesh(linker_, mesh_asset, &mesh, nullptr))
        for (size_t part = 0; part < mesh.sections.size(); ++part) {
            const auto& section = mesh.sections[part];
            Object* const worn = section.index_count ? mesh_material(object, type, int(part), section.material) : nullptr;
            if (worn) {
                surface = worn;
                break;
            }
        }
    if (surface != authored) material(authored); // preserve the authored binding in the audit
    w.u32(material(surface));
    w.u32(asset(mesh_asset));
    const Value modules = property(object, "Modules");
    w.u32(uint32_t(modules.array().num));
    for (int32_t i = 0; i < modules.array().num; ++i)
        w.u32(operation(modules.element(i).object()));
    w.u32(lod_deadline(object).draws);
    write_trail2(w, type);
    if (mesh_asset) {
        const size_t triangles = mesh.ok ? write_particle_mesh(w,mesh) : 0;
        result_.mesh_triangles.emplace(mesh_asset->path(),
            std::pair{mesh.indices.size()/3,triangles});
    }
    return lods_[object] = add(Lods, std::move(w));
}

uint32_t Cook::slot(const Object* object) {
    // A null slot stays in the template's slot list. A cooked-out export
    // retains its identity and class even though its LOD array was stripped.
    if (!object) return 0;
    const auto cached = slots_.find(object);
    if (cached != slots_.end()) return cached->second;
    const Value levels = property(object, "LODLevels");
    const bool stripped = property(object, "bCookedOut").flag() || !levels.array().num;
    Writer w;
    w.u32(asset(object));
    w.u32(stripped);
    w.u32(string(names().str(property(object, "EmitterName").as<Name>(PropKind::Name))));
    w.u32(string(type_name(object)));
    w.u32(uint32_t(levels.array().num));
    for (int32_t i = 0; i < levels.array().num; ++i)
        w.u32(lod(levels.element(i).object()));
    return slots_[object] = add(Slots, std::move(w));
}

void Cook::system(const Object* object) {
    if (!object->props) throw std::runtime_error("missing template properties: " + object->path());
    const int32_t export_id = object->export_index + 1;
    const Deadline completion = classify_template(object);
    result_.templates.emplace(export_id, completion);
    Writer w;
    w.u32(uint32_t(export_id));
    w.u32(string(object->path()));
    w.f32(number(object, "WarmupTime"));
    w.u32(uint32_t(completion.completion));
    w.f32(completion.seconds);
    w.u32(parameters(object, true));
    const Value distances = property(object, "LODDistances");
    w.u32(uint32_t(distances.array().num));
    for (int32_t i = 0; i < distances.array().num; ++i)
        w.f32(distances.element(i).as<float>(PropKind::Float));
    const Value emitters = property(object, "Emitters");
    w.u32(uint32_t(emitters.array().num));
    for (int32_t i = 0; i < emitters.array().num; ++i) {
        const Object* emitter = emitters.element(i).object();
        w.u32(slot(emitter));
        const Value levels = property(emitter, "LODLevels");
        for (int32_t j = 0; j < levels.array().num; ++j) {
            const Object* lod = levels.element(j).object();
            const Object* required = property(lod, "RequiredModule").object();
            if (Object* m = property(required, "Material").object())
                result_.template_materials[export_id].insert(m);
        }
    }
    w.u32(completion.draws);
    w.u32(string(completion.reason));
    add(Templates, std::move(w));
}

void Cook::collect_omissions() {
    // Limit removal to exports owned by a cooked template. Defaults and
    // external distribution archetypes retain their ordinary loader behavior.
    for (size_t i = 0; i < package_.exports().size(); ++i) {
        const Object* object = linker_.resolve(&package_, int32_t(i + 1));
        if (!object || (object->flags & RF_ClassDefaultObject)) continue;
        const std::string type = type_name(object);
        if (!(type == "ParticleSpriteEmitter" || type == "ParticleEmitter" ||
              type == "ParticleLODLevel" || type.find("ParticleModule") == 0 ||
              type.find("Distribution") == 0)) continue;
        for (const Object* outer = object->outer; outer && outer->package == &package_;
             outer = outer->outer) {
            if (!result_.templates.count(outer->export_index + 1)) continue;
            Writer w;
            w.u32(uint32_t(i + 1));
            add(Omitted, std::move(w));
            break;
        }
    }
}

CookedPackage Cook::run() {
    for (size_t i = 0; i < package_.exports().size(); ++i) {
        const Object* object = linker_.resolve(&package_, int32_t(i + 1));
        if (!object || (object->flags & RF_ClassDefaultObject) ||
            type_name(object) != "ParticleSystem") continue;
        system(object);
    }
    // An empty image is still required by the streaming loader for packages
    // with no ParticleSystem exports (for example the combat arena geometry).
    if (!result_.templates.empty()) collect_omissions();
    result_.tables = records_[Tables].size();
    result_.omitted = records_[Omitted].size();
    result_.bytes = encode(source_key(package_), records_);
    if (result_.bytes.empty()) throw std::runtime_error("APT1 image exceeds size limit");
    return std::move(result_);
}

} // namespace

Deadline classify_template(const Object* system) {
    const Value emitters = property(system, "Emitters");
    const TemplateDelay delay{number(system, "Delay"), number(system, "DelayLow"),
                              property(system, "bUseDelayRange").flag()};
    Deadline result{Completion::TimeBound, 0, delay.use_range ? uint32_t(DrawDelay) : 0u, {}};
    bool scalar = delay.use_range, never = false;
    std::string full, unknown, timed_reason;
    if (delay.use_range && (!std::isfinite(delay.low) || !std::isfinite(delay.high)))
        unknown = "ParticleSystem.Delay/DelayLow is not finite";
    for (int32_t i = 0; i < emitters.array().num; ++i) {
        const Object* emitter = emitters.element(i).object();
        if (!emitter || property(emitter, "bCookedOut").flag()) continue;
        const Value lods = property(emitter, "LODLevels");
        bool emitter_never = lods.array().num > 0;
        scalar |= lods.array().num > 1;
        for (int32_t j = 0; j < lods.array().num; ++j) {
            const Object* lod = lods.element(j).object();
            if (!lod) {
                emitter_never = false;
                continue;
            }
            const auto d = lod_deadline(lod, delay);
            result.draws |= d.draws;
            emitter_never &= integer(property(lod, "RequiredModule").object(), "EmitterLoops") == 0;
            scalar |= d.completion == Completion::LifetimeScalar ||
                      d.completion == Completion::NeverUnlessDeactivated;
            if (d.completion == Completion::Unclassified || d.completion == Completion::FullScalar) {
                const auto where = "slot " + std::to_string(i) + " LOD " + std::to_string(j);
                add_reason(d.completion == Completion::Unclassified ? unknown : full,
                           where + ": " + d.reason);
            } else if (!d.reason.empty() && timed_reason.find(d.reason) == std::string::npos) {
                add_reason(timed_reason, d.reason);
            }
            result.seconds = std::max(result.seconds, d.seconds);
        }
        never |= emitter_never;
    }
    if (!full.empty()) {
        result.completion = Completion::FullScalar;
        if (!unknown.empty()) add_reason(full, "also unresolved: " + unknown);
        result.reason = std::move(full);
    } else if (!unknown.empty()) {
        result.completion = Completion::Unclassified;
        result.reason = std::move(unknown);
    } else if (never) {
        result.completion = Completion::NeverUnlessDeactivated;
        result.reason = std::move(timed_reason);
    } else if (scalar) {
        result.completion = Completion::LifetimeScalar;
        result.reason = std::move(timed_reason);
    }
    if (result.completion != Completion::TimeBound) result.seconds = 0;
    return result;
}

uint32_t texture_cap(const Object* texture) {
    const int32_t largest = std::max(integer(texture, "SizeX"), integer(texture, "SizeY"));
    return largest <= 256 ? 128 : 256;
}

CookedPackage cook_package(Linker& linker, const Package& package,
                           std::map<Object*, ParticleMaterial>& materials) {
    return Cook(linker, package, materials).run();
}

} // namespace amr::apt
