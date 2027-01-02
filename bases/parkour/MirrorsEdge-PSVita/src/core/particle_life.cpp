#include "animtree.h"
#include "host_checks.h"
#include "particle_life.h"
#include "particle_order.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <unordered_map>

#include "cache_hash.h"
#include "detmath.h"
#include "linker.h"
#include "natives_engine.h"
#include "actor_collision.h"
#include "audio_runtime.h"
#include "movement.h"
#include "natives_engine.h"
#include "package.h"
#include "particle_collision.h"
#include "particle_cylinder.h"
#include "particle_kill_box.h"
#include "particle_program.h"
#include "particle_source.h"
#include "ue_math.h"
#include "world.h"

namespace amr {
namespace {

using namespace particles;

constexpr uint64_t kPendingKill = 0x0000000002000000ull;  // this build's RF_PendingKill
constexpr float kWarmupStep = 0.032f;

Property* prop(const Object* o, const char* name) {
    return o && o->cls && o->props ? const_cast<Property*>(apt::find_property(o->cls, name)) : nullptr;
}
bool get_flag(const Object* o, const char* name) {
    const Property* p = prop(o, name);
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}
void set_flag(Object* o, const char* name, bool v) {
    const Property* p = prop(o, name);
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
float get_real(const Object* o, const char* name, float def = 0) {
    const Property* p = prop(o, name);
    if (!p || p->pk != PropKind::Float) return def;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void set_real(Object* o, const char* name, float v) {
    const Property* p = prop(o, name);
    if (p && p->pk == PropKind::Float) std::memcpy(o->props + p->offset, &v, 4);
}
int32_t get_int(const Object* o, const char* name, int32_t def = 0) {
    const Property* p = prop(o, name);
    if (!p || p->pk != PropKind::Int) return def;
    int32_t v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void set_int(Object* o, const char* name, int32_t v) {
    const Property* p = prop(o, name);
    if (p && p->pk == PropKind::Int) std::memcpy(o->props + p->offset, &v, 4);
}
uint8_t get_byte(const Object* o, const char* name) {
    const Property* p = prop(o, name);
    return p && p->pk == PropKind::Byte ? o->props[p->offset] : 0;
}
Object* get_ref(const Object* o, const char* name) {
    const Property* p = prop(o, name);
    if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component)) return nullptr;
    Object* v;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
void set_ref(Object* o, const char* name, Object* v) {
    const Property* p = prop(o, name);
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
        store_reference(o, p->offset, v);
}
ScriptArray* array_of(Object* o, const char* name, const Property** inner_out = nullptr) {
    const Property* p = prop(o, name);
    if (!p || p->pk != PropKind::Array) return nullptr;
    if (inner_out) *inner_out = prop_inner(p);
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}
std::vector<Object*> objects_in(Object* o, const char* name) {
    std::vector<Object*> out;
    const Property* inner = nullptr;
    ScriptArray* a = array_of(o, name, &inner);
    if (!a || !inner) return out;
    const int stride = prop_element_stride(inner);
    for (int i = 0; i < a->num; ++i) {
        Object* v;
        std::memcpy(&v, static_cast<uint8_t*>(a->data) + size_t(i) * stride, sizeof v);
        out.push_back(v);
    }
    return out;
}
void store_objects(Object* o, const char* name, const std::vector<Object*>& items) {
    const Property* inner = nullptr;
    ScriptArray* a = array_of(o, name, &inner);
    if (!a || !inner || (inner->pk != PropKind::Object && inner->pk != PropKind::Component)) return;
    const int stride = prop_element_stride(inner);
    array_resize(*a, int32_t(items.size()), stride);
    for (size_t i = 0; i < items.size(); ++i)
        std::memcpy(static_cast<uint8_t*>(a->data) + i * stride, &items[i], sizeof(Object*));
    for (Object* item : items) note_reference(o, item);
}

bool is_template_object(const Object* o) {
    for (; o; o = o->outer) {
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) return true;
        if (o->cls && o->cls->cdo == o) return true;
    }
    return false;
}

bool pending_kill(const Object* o) { return !o || !o->props || (o->flags & kPendingKill); }

uint32_t mix(uint32_t a, uint32_t b) {
    uint32_t h = a ^ (b + 0x9e3779b9u + (a << 6) + (a >> 2));
    h ^= h >> 16; h *= 0x85ebca6bu; h ^= h >> 13; h *= 0xc2b2ae35u; h ^= h >> 16;
    return h;
}

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 mul(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 mul(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 safe_normal(Vec3 a) {
    const float s = dot(a, a);
    if (s < 1e-8f) return {};
    return mul(a, 1.f / detmath::sqrt(s));
}

// Component LocalToWorld from the owner and the component's relative
// transform. AMR keeps no attachment transforms for sockets yet.
struct Pose {
    Vec3 origin{};
    Vec3 axes[3]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Vec3 scale{1, 1, 1};
    Vec3 normal(Vec3 v) const {  // TransformNormal: rotation and scale
        v = mul(v, scale);
        return add(add(mul(axes[0], v.x), mul(axes[1], v.y)), mul(axes[2], v.z));
    }
    Vec3 inverse_normal(Vec3 v) const {
        Vec3 l{dot(v, axes[0]), dot(v, axes[1]), dot(v, axes[2])};
        return {scale.x != 0 ? l.x / scale.x : 0, scale.y != 0 ? l.y / scale.y : 0,
                scale.z != 0 ? l.z / scale.z : 0};
    }
    Vec3 point(Vec3 v) const { return add(origin, normal(v)); }
    Vec3 inverse_point(Vec3 v) const { return inverse_normal(sub(v, origin)); }
};

void rotation_axes(Pose& p, Rot3 r) {
    float x[3], y[3], z[3];
    rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
    p.axes[0] = {x[0], x[1], x[2]};
    p.axes[1] = {y[0], y[1], y[2]};
    p.axes[2] = {z[0], z[1], z[2]};
}

} // namespace

struct ParticleLife::Instance {
    int lod = 0;
    float seconds = 0, time = 0, duration = 0, delay = 0, fraction = 0;
    int32_t loops = 0;
    bool halt = false, kill_on_deactivate = false, kill_on_completed = false, fov_marker = false;
    std::vector<float> durations;
    std::vector<std::vector<uint8_t>> fired;
    void reset_bursts() {
        for (auto& level : fired) std::fill(level.begin(), level.end(), 0);
    }
    struct Particle {
        float relative = 0, inv_life = 0;
        Vec3 location{}, velocity{}, base_velocity{}, acceleration{};
    };
    std::vector<Particle> live;
    // What only the particles that meet the world need, in the order of `live`.
    struct Meeting {
        Vec3 old{}, size{}, base_size{}, damping{}, damping_rotation{};
        uint32_t flags = 0;
        int32_t left = 0;
        float delay = 0;
    };
    std::vector<Meeting> meetings;
    void remove(size_t i) {  // the last one takes the place, as in KillParticles
        std::swap(live[i], live.back());
        live.pop_back();
        if (meetings.size() <= live.size()) return;
        std::swap(meetings[i], meetings[live.size()]);
        meetings.resize(live.size());
    }
    Vec3 location{}, old_location{};
    Random rng;
    std::vector<Random> module_streams;
    std::vector<uint32_t> sibling_cursor;
    Vec3 blade[2]{};
    bool blade_head = false;
};

struct ParticleLife::Record {
    uint32_t serial = 0;
    Object* component = nullptr;
    Object* owner = nullptr;  // the actor whose component tick runs this record
    Object* system = nullptr;
    std::shared_ptr<const Program> program;
    std::vector<std::unique_ptr<Instance>> instances;  // empty: EmitterInstances.Num()==0
    uint32_t generation = 0, finished = 0, dispatches = 0;
    uint32_t identity = 0;  // FNV-1a of the component path: stable across runs and load order
    float emitter_delay = 0, lod_check = 0, clock = 0;
    int lod = 0;
    bool has_been_activated = false, attached = false, unclassified_noted = false;
    Random rng;
    Pose pose;
    // A component can stay at the same relative rotation for thousands of
    // frames. Translation and scale still come from the live property blocks.
    Rot3 parent_rotation{}, local_rotation{};
    Vec3 translation{}, offset{};
    bool axes_valid = false, absolute_rotation = false, offset_valid = false;
    Object* visual_mesh = nullptr;
    Name visual_socket;
    VisualPose visual_offset;
    bool visual_published = false;
    bool visual_shown = true;  // what the visual side was told last
    bool visual_by_distance = false;
    float visual_fov = 0;
    std::vector<float> warmup_steps;
    std::vector<size_t> kill_calls;
};

struct ParticleLife::TrailNotifies {
    struct Clip {
        std::shared_ptr<const TrailSamples> samples;
        std::unordered_map<Object*,uint32_t> streams;
    };
    struct Binding {
        std::shared_ptr<const Program> program;
        std::shared_ptr<const apt::Image> image;
        uint32_t template_id = 0;
    };
    std::unordered_map<Object*,Clip> clips;
    std::unordered_map<Object*,Binding> templates;
    uint32_t next_stream = 0;
};

struct ParticleLife::Programs {
    std::unordered_map<const Object*, std::shared_ptr<const Program>> by_system;
    // The template that read_step is in the middle of.
    struct Reading {
        const Object* system = nullptr;
        std::unique_ptr<Decoder> decoder;
    } reading;
    std::unordered_map<const Object*, uint32_t> records;  // component -> serial
};

// A binding contains descriptors, not values. Script/native writes are
// visible on the very next read; absent fields keep their old defaults.
struct ParticleLife::TickProperties {
    explicit TickProperties(const Class* cls)
        : bIsActive(apt::find_property(cls, "bIsActive")),
          bAutoActivate(apt::find_property(cls, "bAutoActivate")),
          bWarmingUp(apt::find_property(cls, "bWarmingUp")),
          bOverrideLODMethod(apt::find_property(cls, "bOverrideLODMethod")),
          LODMethod(apt::find_property(cls, "LODMethod")),
          CustomTimeDilation(apt::find_property(cls, "CustomTimeDilation")),
          AccumTickTime(apt::find_property(cls, "AccumTickTime")),
          AbsoluteRotation(apt::find_property(cls, "AbsoluteRotation")),
          Rotation(apt::find_property(cls, "Rotation")),
          Translation(apt::find_property(cls, "Translation")),
          AbsoluteTranslation(apt::find_property(cls, "AbsoluteTranslation")),
          Location(apt::find_property(cls, "Location")),
          Scale(apt::find_property(cls, "Scale")),
          Scale3D(apt::find_property(cls, "Scale3D")),
          AbsoluteScale(apt::find_property(cls, "AbsoluteScale")),
          DrawScale3D(apt::find_property(cls, "DrawScale3D")),
          DrawScale(apt::find_property(cls, "DrawScale")),
          bSuppressSpawning(apt::find_property(cls, "bSuppressSpawning")),
          bJustAttached(apt::find_property(cls, "bJustAttached")),
          bWasCompleted(apt::find_property(cls, "bWasCompleted")),
          TimeDilation(apt::find_property(cls, "TimeDilation")),
          bHidden(apt::find_property(cls, "bHidden")),
          HiddenGame(apt::find_property(cls, "HiddenGame")),
          ReplayState(apt::find_property(cls, "ReplayState")),
          bWasDeactivated(apt::find_property(cls, "bWasDeactivated")) {}

    const Property* bIsActive;
    const Property* bAutoActivate;
    const Property* bWarmingUp;
    const Property* bOverrideLODMethod;
    const Property* LODMethod;
    const Property* CustomTimeDilation;
    const Property* AccumTickTime;
    const Property* AbsoluteRotation;
    const Property* Rotation;
    const Property* Translation;
    const Property* AbsoluteTranslation;
    const Property* Location;
    const Property* Scale;
    const Property* Scale3D;
    const Property* AbsoluteScale;
    const Property* DrawScale3D;
    const Property* DrawScale;
    const Property* bSuppressSpawning;
    const Property* bJustAttached;
    const Property* bWasCompleted;
    const Property* TimeDilation;
    const Property* bHidden;
    const Property* HiddenGame;
    const Property* ReplayState;
    const Property* bWasDeactivated;
};

namespace {
struct TickFields {
    Object* object;
    uint8_t* addr(const Property* p, PropKind kind) const {
        return p && p->pk == kind && object && object->props ? object->props + p->offset : nullptr;
    }
    bool has(const Property* p) const { return p && object && object->props; }
    template<class T> T read(const Property* p, PropKind kind, T fallback = {}) const {
        if (const auto* a = addr(p, kind)) std::memcpy(&fallback, a, sizeof fallback);
        return fallback;
    }
    bool flag(const Property* p) const {
        const auto* a = addr(p, PropKind::Bool);
        return a && bool_get(p, a);
    }
    float real(const Property* p, float fallback = 0.f) const {
        return read<float>(p, PropKind::Float, fallback);
    }
    uint8_t byte(const Property* p) const { return read<uint8_t>(p, PropKind::Byte); }
    void set_flag(const Property* p, bool value) const {
        if (auto* a = addr(p, PropKind::Bool)) bool_set(p, a, value);
    }
    void set_real(const Property* p, float value) const {
        if (auto* a = addr(p, PropKind::Float)) std::memcpy(a, &value, sizeof value);
    }
};
}

struct ParticleLife::TickCache {
    ParticleOrder order;
    uint64_t binding_revision = uint64_t(-1), generation = uint64_t(-1);
    std::unordered_map<const Class*, std::vector<int32_t>> components;  // offsets of the component fields
    // Component, owner and socket mesh are read together. Separate their
    // slots so a lookup cannot evict a descriptor still in use by this tick.
    struct Binding {
        const Class* cls = nullptr;
        std::optional<TickProperties> fields;
    };
    struct Row {
        Binding slots[8];
        unsigned next = 0;
    };
    Row properties[3];
};

bool particle_order_slow = std::getenv("ME_PARTICLE_ORDER_SLOW") != nullptr;
bool particle_hits_off = std::getenv("ME_NO_PARTICLE_HITS") != nullptr;
namespace particles {
namespace {
bool fluid_without(const char* part) {
    const char* off = std::getenv("ME_FLUID_OFF");
    return off && std::strstr(off, part);
}
}  // namespace
int fluid_steps = 1;
bool fluid_clock_off = fluid_without("clock"), fluid_move_off = fluid_without("move"), fluid_push_off = fluid_without("push"),
     fluid_limit_off = fluid_without("limit");
}  // namespace particles

ParticleLife::ParticleLife(World& world, Vm& vm, ParticleLifeConfig config)
    : world_(world), vm_(vm), config_(config), programs_(std::make_unique<Programs>()),
      tick_cache_(std::make_unique<TickCache>()) {}

ParticleLife::~ParticleLife() = default;

bool ParticleLife::owns(const Object* component) const {
    if (!component || !component->props || is_template_object(component)) return false;
    refresh_bindings();
    if (!component_class_) component_class_ = world_.linker().find_class("Engine.ParticleSystemComponent");
    return component_class_ && component->is_a(component_class_);
}

// The tape RNG stream of one emitter slot (0xffff: the component draw) for
// one activation generation.
uint32_t ParticleLife::stream_seed(const Record& r, uint32_t slot) const {
    return mix(mix(mix(config_.seed, r.identity), r.generation), slot);
}

ParticleLife::Record* ParticleLife::record(Object* component, bool create) {
    if (!owns(component)) return nullptr;
    auto it = programs_->records.find(component);
    if (it != programs_->records.end() && records_[it->second]) return records_[it->second].get();
    if (!create) return nullptr;
    auto r = std::make_unique<Record>();
    r->serial = uint32_t(records_.size());
    r->component = component;
    // Seeds come from the component's path, never its address or the order
    // in which levels attached their components.
    uint32_t h = 2166136261u;
    for (char ch : component->path()) h = (h ^ uint8_t(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch)) * 16777619u;
    r->identity = h;
    r->lod = std::max(0, get_int(component, "LODLevel"));
    programs_->records[component] = r->serial;
    records_.push_back(std::move(r));
    return records_.back().get();
}

const ParticleLife::Record* ParticleLife::find(const Object* component) const {
    auto it = programs_->records.find(component);
    return it != programs_->records.end() ? records_[it->second].get() : nullptr;
}

void ParticleLife::event(const Record* r, const char* what, const std::string& detail) {
    ++events_;
    if (!trace_) return;
    const std::string component = r && r->component ? r->component->path() : std::string("-");
    const std::string system = r && r->system ? r->system->path() : std::string("-");
    std::fprintf(trace_, "particle f%d %s psc=%s#%u tmpl=%s gen=%u%s%s\n", world_.frame(), what,
                 component.c_str(), r ? r->serial : 0u, system.c_str(), r ? r->generation : 0u,
                 detail.empty() ? "" : " ", detail.c_str());
}

void ParticleLife::set_program(const Object* system, Program program) {
    programs_->by_system[system] = std::make_shared<const Program>(std::move(program));
}

// The weapon classes load at startup and name effects that only the levels
// carry. The component keeps that name; the template behind it is looked up
// again for each use, because the level that holds it comes and goes.
Object* ParticleLife::loaded(Object* system) const { return world_.linker().loaded_copy(system, "ParticleSystem"); }

void ParticleLife::bind_template(Record& r, Object* system) {
    r.system = loaded(system);
    r.program = program(r.system);
}

std::shared_ptr<const Program> ParticleLife::program(Object* system) {
    if (!system) return nullptr;
    auto it = programs_->by_system.find(system);
    if (it != programs_->by_system.end()) return it->second;
    std::shared_ptr<const Program> result;
    // Cooked image of the package that exports the template. No index is
    // cached across calls: a streamed package's image is freed on unload and
    // a later image can reuse its address, so a pointer-keyed cache would go
    // stale and miss (W1 warm unloads and reloads levels). The program itself
    // is cached per template object and dropped in remove().
    if (const apt::Image* image = system->package && system->export_index >= 0
            ? world_.linker().particle_image(system->package) : nullptr) {
        const uint32_t export_number = uint32_t(system->export_index + 1);
        for (uint32_t id = 1; id <= image->count(apt::Templates); ++id)
            if (image->record(apt::Templates, id).u32() == export_number) {
                Program decoded = decode(*image, id);
                if (config_.visual) {
                    decoded.visual_image = world_.linker().share_particle_image(system->package);
                    decoded.visual_id = id;
                }
                result = std::make_shared<const Program>(std::move(decoded));
                break;
            }
    }
    if (!result) {
        result = std::make_shared<const Program>(config_.visual ? decode_with_visual(system) : decode(system));
    }
    programs_->by_system[system] = result;
    return result;
}

VisualCommand& ParticleLife::visual_command(const Record& r, VisualAction action) {
    auto& cmd = visual_commands_.emplace_back();
    cmd.action = action;
    cmd.component = r.serial;
    cmd.generation = r.generation;
    return cmd;
}

void ParticleLife::visual_parameters(const Record& r) {
    if (!r.visual_published) return;
    const auto list = apt::property(r.component, "InstanceParameters");
    auto& parameters = visual_command(r, VisualAction::Parameters).parameters;
    for (int i = 0; i < list.array().num; ++i) {
        const auto entry = list.element(i);
        const Name name = entry.field("Name").as<Name>(PropKind::Name);
        if (name.none()) continue;
        auto& param = parameters.emplace_back();
        param.key = NameTable::lower(names().str(name));
        param.type = entry.field("ParamType").as<uint8_t>(PropKind::Byte);
        if (param.type == 1) param.scalar = entry.field("Scalar").as<float>(PropKind::Float);
        if (param.type == 2) param.vector = entry.field("Vector").as<Vec3>(PropKind::Struct);
        if (param.type == 3) param.color = entry.field("Color").as<uint32_t>(PropKind::Struct);
        if (param.type == 4) {
            if (Object* actor = entry.field("Actor").object()) param.vector = world_.get_vec(actor, "Location");
        }
    }
}

void ParticleLife::visual_activate(Record& r) {
    if (!config_.visual || !r.program || (!r.program->visual_image && !r.program->visual)) return;
    auto& cmd = visual_command(r, VisualAction::Activate);
    cmd.program = r.program->visual;
    cmd.image = r.program->visual_image;
    cmd.template_id = r.program->visual_id;
    r.visual_published = r.visual_shown = true;
    r.visual_fov = get_real(r.component, "FOV");
    visual_parameters(r);
}

void ParticleLife::visual_remove(Record& r) {
    if (!r.visual_published) return;
    visual_command(r, VisualAction::Remove);
    r.visual_published = false;
}

TrailSamples load_anim_trail_samples(const Object* notify, float duration) {
    TrailSamples samples;
    const auto data = apt::property(notify,"TrailSampledData");
    for (int i = 0; i < data.array().num; ++i) {
        const auto sample = data.element(i);
        const float time = sample.field("RelativeTime").as<float>(PropKind::Float);
        // The final baked grid point can lie just past the authored end.
        // Deliver it with the closing window.
        samples.push_back({std::min(time,duration),
            {sample.field("FirstEdgeSample").as<Vec3>(PropKind::Struct),
             sample.field("SecondEdgeSample").as<Vec3>(PropKind::Struct)}});
    }
    return samples;
}

void ParticleLife::anim_trail(Object* notify, Object* node, Object* owner, Object* mesh,
                             float start, float from, float to) {
    if (!config_.visual || !owner || !mesh || !(to > from) || to < start) return;
    if (apt::property(notify,"bSkipIfOwnerIsHidden").flag() &&
        apt::property(owner,"bHidden").flag()) return;
    const float end = get_real(notify,"EndTime");
    if (from >= end || end <= start) return;
    if (!trail_notifies_) trail_notifies_ = std::make_unique<TrailNotifies>();
    auto& clip = trail_notifies_->clips[notify];
    if (!clip.samples) clip.samples = std::make_shared<const TrailSamples>(
        load_anim_trail_samples(notify,end-start));
    if (clip.samples->empty()) return;
    auto stream = clip.streams.find(node);
    const bool starts = from < start || (from == start && (start == 0 || stream == clip.streams.end()));
    if (!starts && stream == clip.streams.end()) return;
    VisualCommand command{};
    command.action = VisualAction::TrailWindow;
    if (starts) {
        Object* system = get_ref(notify,"PSTemplate");
        if (get_flag(notify,"UseAliceLevelDataParticle")) {
            Object* weapon = get_ref(owner,"Weapon");
            if (auto* override_template = get_ref(weapon,"TracePSCTemplate"))
                system = override_template;
        }
        if (!system) return;
        auto& binder = trail_notifies_->templates[system];
        if (!binder.program && !binder.image) {
            binder.image = world_.linker().share_particle_image(system->package);
            if (binder.image && system->export_index >= 0) {
                for (uint32_t id = 1; id <= binder.image->count(apt::Templates); ++id) {
                    if (binder.image->record(apt::Templates,id).u32() != uint32_t(system->export_index+1))
                        continue;
                    binder.template_id = id;
                    break;
                }
            }
            if (!binder.template_id) {
                binder.image.reset();
                binder.program = std::make_shared<const Program>(decode(system,true));
            }
        }
        command.program = binder.program;
        command.image = binder.image;
        command.template_id = binder.template_id;
        if (stream == clip.streams.end())
            stream = clip.streams.emplace(node,++trail_notifies_->next_stream).first;
    }
    command.component = stream->second;
    // The sample endpoints are already in the animating mesh's component
    // space. Applying a weapon socket here would transform them twice.
    Pose actor, component;
    rotation_axes(actor,world_.get_rot(owner,"Rotation"));
    rotation_axes(component,world_.get_rot(mesh,"Rotation"));
    for (Vec3& axis : component.axes) axis = actor.normal(axis);
    component.origin = add(world_.get_vec(owner,"Location"),actor.normal(world_.get_vec(mesh,"Translation")));
    const float scale = get_real(mesh,"Scale",1.f)*get_real(owner,"DrawScale",1.f);
    const Vec3 mesh_scale = apt::property(mesh,"Scale3D").as<Vec3>(PropKind::Struct,{1,1,1});
    const Vec3 owner_scale = apt::property(owner,"DrawScale3D").as<Vec3>(PropKind::Struct,{1,1,1});
    component.scale = mul(mul(mesh_scale,owner_scale),scale);
    command.pose = {component.origin,{component.axes[0],component.axes[1],component.axes[2]},component.scale};
    command.window = {clip.samples,from-start,std::min(to,end)-start,starts};
    visual_commands_.push_back(std::move(command));
}

// --- component operations -------------------------------------------------

void ParticleLife::reset_particles(Record& r, bool empty_instances) {
    visual_remove(r);
    set_flag(r.component, "bIsActive", false);
    if (empty_instances) r.instances.clear();
}

void ParticleLife::setup_duration(Record& r, Instance& e, size_t slot) {
    const Slot& s = r.program->slots[slot];
    e.durations.assign(s.lods.size(), 0.f);
    // SetupEmitterDuration overwrites CurrentDelay for every LOD, so the
    // emitter keeps the last LOD's delay whatever LOD is active; Tick uses it
    // and SetCurrentLODIndex does not recompute it. Delay and duration range
    // draws happen once per LOD on each call.
    for (size_t i = 0; i < s.lods.size(); ++i) {
        const Lod& lod = s.lods[i];
        e.delay = lod.delay + r.emitter_delay;
        if (lod.delay_range)
            e.delay = lod.delay_low + (lod.delay - lod.delay_low) * e.rng.draw() + r.emitter_delay;
        if (lod.duration_range) {
            const float d = lod.duration_low + (lod.duration - lod.duration_low) * e.rng.draw();
            e.durations[i] = d + e.delay;
        } else {
            e.durations[i] = lod.duration + e.delay;
        }
        if (e.loops == 1 && lod.delay_first && (lod.loops == 0 || lod.loops > 1))
            e.durations[i] -= e.delay;
    }
    e.duration = e.durations.empty() ? 0.f : e.durations[size_t(e.lod) < e.durations.size() ? e.lod : 0];
}

void ParticleLife::init_instance(Record& r, Instance& e, size_t slot) {
    const Slot& s = r.program->slots[slot];
    const Lod& lod = s.lods[size_t(e.lod)];
    e.fraction = 0;
    e.seconds = 0;
    e.location = e.old_location = r.pose.origin;
    e.loops = 0;
    e.kill_on_deactivate = lod.kill_on_deactivate;
    e.kill_on_completed = lod.kill_on_completed;
    e.fired.resize(s.lods.size());
    for (size_t i = 0; i < s.lods.size(); ++i) e.fired[i].assign(s.lods[i].bursts.size(), 0);
    // Seeded module streams (PrepPerInstanceBlock).
    e.module_streams.assign(lod.modules.size(), Random{});
    e.sibling_cursor.assign(lod.modules.size(), 0);
    const Parameters params{r.component};
    for (size_t i = 0; i < lod.modules.size(); ++i) {
        const Module& m = lod.modules[i];
        if (!m.seeded) continue;
        float value = 0;
        if (m.seed_from_instance && params.scalar(m.seed_parameter, &value)) {
            const int32_t n = int32_t(value);
            if (!m.seed_is_index) { e.module_streams[i].seed = uint32_t(n); continue; }
            if (n >= 0 && size_t(n) < m.seeds.size()) { e.module_streams[i].seed = uint32_t(m.seeds[n]); continue; }
        }
        size_t index = 0;
        if (m.random_seed && !m.seeds.empty())
            index = std::min(m.seeds.size() - 1, size_t(e.rng.draw() * float(m.seeds.size())));
        e.module_streams[i].seed = m.seeds.empty() ? 0u : uint32_t(m.seeds[index]);
    }
}

void ParticleLife::create_instance(Record& r, size_t slot) {
    auto e = std::make_unique<Instance>();
    e->rng.seed = stream_seed(r, uint32_t(slot));
    e->lod = 0;
    setup_duration(r, *e, slot);
    init_instance(r, *e, slot);
    r.instances[slot] = std::move(e);
}

void ParticleLife::init_particles(Record& r) {
    if (!r.program) return;
    r.clock = 0;  // the TIME_BOUND clock follows SecondsSinceCreation, reset by Init
    set_real(r.component, "WarmupTime", r.program->warmup);
    const size_t slots = r.program->slots.size();
    if (r.instances.empty()) {
        Object* owner = r.owner;
        const bool show = !get_flag(r.component, "HiddenGame") &&
            (!owner || !get_flag(owner, "bHidden") || get_flag(r.component, "bIgnoreOwnerHidden") ||
             get_flag(r.component, "bCastHiddenShadow"));
        if (!show) return;
        r.instances.resize(slots);
        for (size_t i = 0; i < slots; ++i)
            if (r.program->slots[i].present && !r.program->slots[i].lods.empty()) create_instance(r, i);
        set_flag(r.component, "bWasCompleted", false);
        return;
    }
    for (auto& e : r.instances) if (e) e->halt = false;
    if (r.instances.size() < slots) r.instances.resize(slots);
    int preferred = r.lod;
    for (size_t i = 0; i < r.instances.size(); ++i) {
        const bool present = i < slots && r.program->slots[i].present && !r.program->slots[i].lods.empty();
        if (r.instances[i]) {
            if (!present) { r.instances[i].reset(); continue; }
            Instance& e = *r.instances[i];
            e.rng.seed = stream_seed(r, uint32_t(i));
            e.lod = std::min<int>(e.lod, int(r.program->slots[i].lods.size()) - 1);
            setup_duration(r, e, i);
            init_instance(r, e, i);
            preferred = std::min(preferred, int(r.program->slots[i].lods.size()) - 1);
        } else if (present) {
            create_instance(r, i);
            preferred = std::min(preferred, int(r.program->slots[i].lods.size()) - 1);
        }
    }
    if (preferred != r.lod) {
        r.lod = std::max(preferred, 0);
        set_int(r.component, "LODLevel", r.lod);
    }
    // InitParticles assigns CurrentLODLevelIndex only. EmitterDuration keeps
    // the value SetupEmitterDuration chose for the previous index.
    for (size_t i = 0; i < r.instances.size(); ++i)
        if (r.instances[i]) r.instances[i]->lod = r.lod;
}

void ParticleLife::initialize_system(Record& r) {
    if (r.program) {
        r.emitter_delay = r.program->delay;
        if (r.program->delay_range)
            r.emitter_delay = r.program->delay_low + (r.program->delay - r.program->delay_low) * r.rng.draw();
    }
    init_particles(r);
    if (r.attached) {
        set_real(r.component, "AccumTickTime", 0);
        if (!get_flag(r.component, "bIsActive") && get_flag(r.component, "bAutoActivate") &&
            !get_flag(r.component, "bWasDeactivated"))
            set_active(r.component, true);
    }
}

void ParticleLife::activate(Object* component, bool just_attached) {
    Record* rp = record(component);
    if (!rp) return;
    Record& r = *rp;
    Object* c = r.component;
    if (!r.system || r.system->synthesized) bind_template(r, get_ref(c, "Template"));
    const bool direct = (get_flag(c, "bOverrideLODMethod") ? get_byte(c, "LODMethod")
                         : (r.program ? r.program->lod_method : 0)) == 1;  // PARTICLESYSTEMLODMETHOD_DirectSet
    // Automatic LOD reads the view distance. Until that is reverse engineered
    // the tape uses a provisional fixed LOD 0 on both hosts.
    if (direct) {
        if (config_.lod_bias > 0) set_lod(c, 0);
    } else if (r.lod != 0) {
        set_lod(c, 0);
    }
    r.visual_by_distance = config_.level_by_distance && !direct;
    if (just_attached) set_flag(c, "bJustAttached", true);
    set_flag(c, "bSuppressSpawning", false);
    set_flag(c, "bWasCompleted", false);
    set_flag(c, "bWasDeactivated", false);
    set_flag(c, "bIsActive", true);
    ++r.generation;
    r.rng.seed = stream_seed(r, 0xffffu);
    event(&r, "activate", just_attached ? "just_attached" : "");
    if (r.program && r.program->completion == apt::Completion::Unclassified && !r.unclassified_noted) {
        r.unclassified_noted = true;
        const std::string text = "particle template " + r.program->path +
            " is UNCLASSIFIED (" + r.program->diagnostic + "); completion runs the lifetime "
            "interpreter with the unresolved field as zero";
        event(&r, "unclassified", r.program->diagnostic);
        world_.note_once(text);
        if (config_.strict) throw std::runtime_error(text);
    }
    if (r.instances.empty() || !get_flag(c, "bAutoActivate") || r.has_been_activated)
        initialize_system(r);
    r.has_been_activated = true;
    if (!direct && r.lod != 0) set_lod(c, 0);
    visual_activate(r);
    const float warmup = get_real(c, "WarmupTime");
    r.warmup_steps.clear();
    if (warmup != 0.f) {
        const bool skip = get_flag(c, "bSkipUpdateDynamicDataDuringTick");
        set_flag(c, "bSkipUpdateDynamicDataDuringTick", true);
        set_flag(c, "bWarmingUp", true);
        for (auto& e : r.instances)
            if (e) e->reset_bursts();
        float step = kWarmupStep;
        const float rate = r.program ? r.program->warmup_rate : 0.f;
        if (rate > 0) step = rate <= warmup ? rate : warmup;
        for (float elapsed = 0.f; elapsed < warmup; elapsed += step) {
            r.warmup_steps.push_back(step);
            tick_component(r, step);
        }
        set_flag(c, "bWarmingUp", false);
        set_real(c, "WarmupTime", 0.f);
        set_flag(c, "bSkipUpdateDynamicDataDuringTick", skip);
    }
    set_real(c, "AccumTickTime", 0.f);
}

void ParticleLife::deactivate(Object* component) {
    Record* rp = record(component);
    if (!rp) return;
    set_flag(component, "bSuppressSpawning", true);
    set_flag(component, "bWasDeactivated", true);
    for (auto& e : rp->instances)
        if (e && e->kill_on_deactivate) e.reset();
    if (rp->visual_published) visual_command(*rp, VisualAction::Deactivate);
    event(rp, "deactivate");
}

static int change_of(const Object* component, bool active) {
    return particle_change(active, get_flag(component, "bIsActive"), get_flag(component, "bWasDeactivated"), get_flag(component, "bWasCompleted"));
}

void ParticleLife::set_active(Object* component, bool active) {
    if (!record(component)) return;
    const int change = change_of(component, active);
    if (change == 1) activate(component, false);
    if (change == 2) deactivate(component);
}

void ParticleLife::set_template(Object* component, Object* system) {
    Record* rp = record(component);
    if (!rp) return;
    Record& r = *rp;
    set_flag(component, "bWasCompleted", false);
    const bool was_active = get_flag(component, "bIsActive") && !get_flag(component, "bWasDeactivated");
    const bool changed = loaded(system) != r.system;
    reset_particles(r, changed);
    bind_template(r, system);
    set_ref(component, "Template", system);
    set_real(component, "WarmupTime", r.program ? r.program->warmup : 0.f);
    event(&r, "set_template", changed ? "changed" : "same");
    if (!system) return;
    if (get_flag(component, "bAutoActivate") || was_active) activate(component, false);
    else initialize_system(r);
}

// PC 0xd56660 -> 0x1092030. Rewind only the existing instance clocks and
// bursts. HideShellEject must leave the live particles and activation intact.
void ParticleLife::rewind_emitters(Object* component) {
    auto* r = record(component, false);
    if (!r) return;
    for (auto& instance : r->instances) {
        if (!instance) continue;
        instance->seconds = instance->time = 0.f;
        instance->loops = 0;
        instance->reset_bursts();
    }
    if (r->visual_published) visual_command(*r, VisualAction::Rewind);
    event(r, "rewind");
}

void ParticleLife::kill_forced(Object* component) {
    Record* rp = record(component);
    if (!rp) return;
    for (size_t i = 0; i < rp->instances.size(); ++i) {
        if (!rp->instances[i]) continue;
        rp->kill_calls.push_back(i);
        rp->instances[i]->live.clear();
    }
    if (rp->visual_published) visual_command(*rp, VisualAction::Kill);
    event(rp, "kill_forced");
}

void ParticleLife::set_instance_lod(Record& r, Instance& e, size_t slot, int lod) {
    const Slot& s = r.program->slots[slot];
    e.lod = size_t(lod) < s.lods.size() ? lod : 0;
    e.duration = e.durations.empty() ? 0.f : e.durations[size_t(e.lod)];
    const Lod& level = s.lods[size_t(e.lod)];
    e.kill_on_completed = level.kill_on_completed;
    e.kill_on_deactivate = level.kill_on_deactivate;
    if (e.fired.size() < s.lods.size()) e.fired.resize(s.lods.size());
    auto& fired = e.fired[size_t(e.lod)];
    if (fired.size() < level.bursts.size()) fired.resize(level.bursts.size(), 0);
    for (size_t b = 0; b < level.bursts.size(); ++b)
        if (level.delay + level.bursts[b].time < e.time) fired[b] = 1;
    if (!level.enabled) e.live.clear();
}

void ParticleLife::set_lod(Object* component, int32_t lod) {
    Record* rp = record(component);
    if (!rp || !rp->system || !rp->program) return;
    Record& r = *rp;
    int count = int(r.program->lod_count());
    if (count == 0) count = int(r.program->distances.size());
    const int selected = clamp_lod(lod, config_.lod_bias, std::max(count, 1));
    if (selected == r.lod) return;
    r.lod = selected;
    set_int(component, "LODLevel", selected);
    for (size_t i = 0; i < r.instances.size(); ++i)
        if (r.instances[i]) set_instance_lod(r, *r.instances[i], i, selected);
    event(&r, "set_lod", std::to_string(selected));
}

void ParticleLife::set_parameter(Object* component, Name name, uint8_t type, const void* value) {
    if (name.none() || !component || !component->props) return;
    const Property* ap = prop(component, "InstanceParameters");
    if (!ap || ap->pk != PropKind::Array) return;
    auto* arr = reinterpret_cast<ScriptArray*>(component->props + ap->offset);
    const Property* inner = prop_inner(ap);
    const Struct* s = inner ? prop_struct_type(inner) : nullptr;
    if (!s) return;
    const Property* np = apt::find_property(s, "Name");
    const Property* tp = apt::find_property(s, "ParamType");
    const Property* fp = apt::find_property(s, "Scalar");
    const Property* vp = apt::find_property(s, "Vector");
    const Property* cp = apt::find_property(s, "Color");
    const Property* op = apt::find_property(s, "Actor");
    if (!np || !tp) return;
    const int32_t es = prop_element_stride(inner);
    uint8_t* entry = nullptr;
    for (int32_t i = 0; i < arr->num && !entry; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        Name en;
        std::memcpy(&en, e + np->offset, sizeof en);
        if (en == name && e[tp->offset] == type) entry = e;
    }
    if (!entry) {
        array_resize(*arr, arr->num + 1, es);
        entry = static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(es);
        std::memset(entry, 0, size_t(es));
        std::memcpy(entry + np->offset, &name, sizeof name);
        entry[tp->offset] = type;
    }
    if (type == 1 && fp) std::memcpy(entry + fp->offset, value, 4);
    if (type == 2 && vp) std::memcpy(entry + vp->offset, value, 12);
    if (type == 3 && cp) std::memcpy(entry + cp->offset, value, 4);
    if (type == 4 && op) {
        std::memcpy(entry + op->offset, value, sizeof(Object*));
        note_store(component, op, entry + op->offset);
    }
    if (config_.visual)
        if (const Record* r = find(component)) visual_parameters(*r);
}

void ParticleLife::set_fov(Object* component, float fov) {
    Record* rp = record(component);
    if (!rp) return;
    set_real(component, "FOV", fov);
    rp->visual_fov = fov;
    if (fov == 0.f) return;  // both signed zeros skip the walk
    for (size_t i = 0; i < rp->instances.size(); ++i) {
        Instance* e = rp->instances[i].get();
        if (!e) continue;
        const Lod& lod = rp->program->slots[i].lods[size_t(e->lod)];
        if (lod.mesh) e->fov_marker = true;
    }
}

void ParticleLife::emitter_set_template(Object* emitter, Object* system, bool destroy_on_finish) {
    if (!emitter || !emitter->props) return;
    if (Object* psc = get_ref(emitter, "ParticleSystemComponent")) set_template(psc, system);
    set_flag(emitter, "bDestroyOnSystemFinish", destroy_on_finish);
}

void ParticleLife::set_particles_lighting(Object* breakable, Object* emitter) {
    if (!breakable || !emitter) return;
    Object* psc = get_ref(emitter, "ParticleSystemComponent");
    if (!psc) return;
    set_flag(psc, "bAcceptsLights", get_flag(breakable, "bParticlesAcceptLights"));
    set_flag(psc, "bAcceptsDynamicLights", get_flag(breakable, "bParticlesAcceptDynamicLights"));
    const Property* bc = prop(breakable, "ParticleLightingChannels");
    const Property* ec = prop(psc, "LightingChannels");
    if (!bc || bc->pk != PropKind::Struct) return;
    if (const Struct* s = prop_struct_type(bc))
        if (const Property* init = apt::find_property(s, "bInitialized"))
            if (init->pk == PropKind::Bool) bool_set(init, breakable->props + bc->offset + init->offset, true);
    if (ec && ec->pk == PropKind::Struct && ec->elem_size == bc->elem_size)
        std::memcpy(psc->props + ec->offset, breakable->props + bc->offset, size_t(bc->elem_size));
}

// --- pool ----------------------------------------------------------------

void ParticleLife::dispatch_finished(Object* component) {
    const char* names_tried[] = {"__OnSystemFinished__Delegate", "OnSystemFinished"};
    for (const char* n : names_tried) {
        const Property* p = prop(component, n);
        if (!p || p->pk != PropKind::Delegate) continue;
        ScriptDelegate d;
        std::memcpy(&d, component->props + p->offset, sizeof d);
        if (d.function.none()) return;
        Object* target = d.object ? d.object : component;
        if (!target->props) return;
        if (!world_.call_with_object(target, d.function, component, "OnSystemFinished"))
            world_.note_once("particle OnSystemFinished target " + names().str(d.function) + " not found");
        return;
    }
}

Object* ParticleLife::checkout(Object* pool, Object* system) {
    if (!pool || !pool->props) return nullptr;
    if (std::find(pools_.begin(), pools_.end(), pool) == pools_.end()) pools_.push_back(pool);
    auto valid = [](Object* c) { return c && !pending_kill(c); };
    std::vector<Object*> free_list = objects_in(pool, "PoolComponents");
    Object* result = nullptr;
    while (!free_list.empty() && !result) {
        Object* c = free_list.back();
        free_list.pop_back();
        if (valid(c)) result = c;
    }
    store_objects(pool, "PoolComponents", free_list);
    if (!result) {
        std::vector<Object*> active = objects_in(pool, "ActiveComponents");
        active.erase(std::remove_if(active.begin(), active.end(), [&](Object* c) { return !valid(c); }),
                     active.end());
        store_objects(pool, "ActiveComponents", active);
        const int32_t cap = get_int(pool, "MaxActiveEffects");
        if (cap > 0 && int32_t(active.size()) >= cap) {
            Object* oldest = active.front();
            Record* r = record(oldest);
            event(r, "pool_recycle", "active=" + std::to_string(active.size()));
            deactivate(oldest);
            const Property* dp = prop(oldest, "__OnSystemFinished__Delegate");
            if (dp && dp->pk == PropKind::Delegate) {
                ScriptDelegate d;
                std::memcpy(&d, oldest->props + dp->offset, sizeof d);
                if (!d.function.none() && d.object && d.object != pool) dispatch_finished(oldest);
                ScriptDelegate none;
                std::memcpy(oldest->props + dp->offset, &none, sizeof none);
            }
            active = objects_in(pool, "ActiveComponents");
            active.erase(std::remove(active.begin(), active.end(), oldest), active.end());
            store_objects(pool, "ActiveComponents", active);
            result = oldest;
        } else {
            Object* model = get_ref(pool, "PSCTemplate");
            if (!model || !model->cls) return nullptr;
            // ParticleSystemComponent_N with the class name's existing index:
            // no new name enters the table.
            result = vm_.new_object(model->cls, pool, Name{model->cls->name.index, int32_t(++pool_created_)},
                                     copy_slow ? nullptr : model);
            if (copy_slow)
                for (Property* p : model->cls->all_props)
                    prop_copy(p, result->props + p->offset, model->props + p->offset);
            result->archetype = model;
            vm_.note_lifetime(result);
            event(record(result), "pool_construct");
        }
    }
    Record* r = record(result);
    // The live Template property decides, as in retail; a script can assign
    // it without SetTemplate.
    Object* live = get_ref(result, "Template");
    if (r && loaded(live) != r->system) bind_template(*r, live);
    if (r && live == system && system) {
        // Same template: reset, force-kill, then reactivate as just attached.
        reset_particles(*r, false);
        kill_forced(result);
        set_flag(result, "bJustAttached", true);
        activate(result, false);
    } else if (r) {
        deactivate(result);
        set_template(result, nullptr);
        detach_record(*r);
        // ResetToDefaults: non-native, non-transient-duplicate, non-component
        // ActorComponent properties come back from the archetype.
        refresh_bindings();
        if (!actor_component_class_) actor_component_class_ = world_.linker().find_class("Engine.ActorComponent");
        Class* actor_component = actor_component_class_;
        if (Object* model = result->archetype; model && model->cls == result->cls && actor_component)
            for (Property* p : result->cls->all_props) {
                if (p->prop_flags & (CPF_Native | CPF_Component | 0x0000000000200000ull)) continue;
                const Object* declared = p->outer;
                if (!declared || declared->kind != ObjKind::Class) continue;
                if (!class_is_a(static_cast<const Class*>(declared), actor_component)) continue;
                prop_copy(p, result->props + p->offset, model->props + p->offset);
                note_store(result, p, result->props + p->offset);
            }
        set_template(result, system);
    }
    std::vector<Object*> active = objects_in(pool, "ActiveComponents");
    active.push_back(result);
    store_objects(pool, "ActiveComponents", active);
    event(r, "pool_checkout", "active=" + std::to_string(active.size()));
    return result;
}

void ParticleLife::give_back(Object* pool, Object* component) {
    if (!pool || !component || pending_kill(component)) return;
    Record* r = record(component);
    if (r) detach_record(*r);
    set_ref(component, "Owner", nullptr);
    set_flag(component, "bAttached", false);
    if (const Property* dp = prop(component, "__OnSystemFinished__Delegate"); dp && dp->pk == PropKind::Delegate) {
        ScriptDelegate none;
        std::memcpy(component->props + dp->offset, &none, sizeof none);
    }
    if (Object* env = get_ref(component, "LightEnvironment")) {
        (void)env;  // no light environment reference counting exists yet
        set_ref(component, "LightEnvironment", nullptr);
    }
    std::vector<Object*> free_list = objects_in(pool, "PoolComponents");
    free_list.push_back(component);
    store_objects(pool, "PoolComponents", free_list);
    event(r, "pool_return", "free=" + std::to_string(free_list.size()));
}

// --- attachment ------------------------------------------------------------

void ParticleLife::detach_record(Record& r) {
    if (!r.attached) return;
    visual_remove(r);
    if (get_flag(r.component, "bResetOnDetach")) reset_particles(r, false);
    r.attached = false;
    r.owner = nullptr;
    r.visual_mesh = nullptr;
    tick_cache_->order.owner_changed(r.serial);
}

void ParticleLife::attached(Object* component, Object* owner, Object* mesh, Name socket,
                            const particles::VisualPose& offset) {
    Record* rp = record(component);
    if (!rp) return;
    Record& r = *rp;
    if (r.owner != owner) tick_cache_->order.owner_changed(r.serial);
    r.owner = owner;
    r.attached = owner != nullptr;
    if (config_.visual && mesh) {
        r.visual_mesh = mesh;
        r.visual_socket = socket;
        r.visual_offset = offset;
    }
    if (!r.system) {
        if (Object* t = get_ref(component, "Template")) bind_template(r, t);
    }
    const bool auto_activate = get_flag(component, "bAutoActivate");
    if (r.system && auto_activate && (r.instances.empty() || get_flag(component, "bResetOnDetach")))
        initialize_system(r);
    if (r.system && !get_flag(component, "bIsActive") && auto_activate && !r.instances.empty() &&
        !get_flag(component, "bWasDeactivated"))
        set_active(component, true);
    if (!r.visual_published && get_flag(component, "bIsActive")) visual_activate(r);
    set_flag(component, "bJustAttached", true);
}

void ParticleLife::detached(Object* component) {
    if (Record* r = record(component, false)) detach_record(*r);
}

bool begin_slow = std::getenv("ME_BEGIN_SLOW") != nullptr;

bool templates_together = std::getenv("ME_TEMPLATES_TOGETHER") != nullptr;

bool ParticleLife::read_step(Object* system) {
    if (templates_together || world_.linker().particle_image(system->package)) {
        program(system);
        return true;
    }
    auto& r = programs_->reading;
    if (r.system != system) r = {system, std::make_unique<Decoder>(system, true, config_.visual)};
    if (!r.decoder->step()) return false;
    programs_->by_system[system] = std::make_shared<const Program>(r.decoder->take());
    r = {};
    return true;
}

bool ParticleLife::prepare(const std::vector<Object*>& objects, size_t& cursor, const std::function<bool()>& over) {
    while (cursor < objects.size()) {
        Object* o = objects[cursor];
        Object* system = !begin_slow && owns(o) ? loaded(get_ref(o, "Template")) : nullptr;
        bool look = false;
        if (system && !programs_->by_system.count(system)) {
            const bool done = read_step(system);
            cursor += done;
            // To read an emitter takes as long as to pass hundreds of objects, and the components of a level lie side by
            // side.
            look = !templates_together;
            if (!done) {
                if (over()) return false;
                continue;
            }
        } else ++cursor;
        if ((look || cursor % 16 == 0) && over()) return false;
    }
    return true;
}

VisualSimulator& ParticleLife::pictures() {
    if (!pictures_) pictures_ = std::make_unique<VisualSimulator>();
    return *pictures_;
}

std::vector<std::string> ParticleLife::picture_files() const {
    std::vector<std::string> files;
    for (const auto& [system, program] : programs_->by_system)
        if (program->visual)
            for (const auto& slot : program->visual->slots)
                for (const auto& lod : slot.lods)
                    if (lod.visual && !lod.visual->material.texture.empty()) files.push_back(lod.visual->material.texture);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

size_t ParticleLife::templates() const { return programs_->by_system.size(); }

const std::vector<int32_t>& ParticleLife::component_fields(const Class* cls) {
    refresh_bindings();
    auto [row, fresh] = tick_cache_->components.try_emplace(cls);
    if (!fresh && !begin_slow) return row->second;
    row->second.clear();
    for (const Property* p : cls->all_props)
        if (p->pk == PropKind::Component && p->array_dim == 1) row->second.push_back(p->offset);
    return row->second;
}

void ParticleLife::begin_actor(Object* actor) {
    if (!actor || !actor->cls || !actor->props || is_template_object(actor)) return;
    // The Components array and the component-valued properties: a cooked
    // level actor keeps its own instanced subobjects in the latter, while
    // AMR leaves class-default entries in the former.
    const size_t known = programs_->by_system.size();
    std::vector<Object*> found = objects_in(actor, "Components");
    for (const auto offset : component_fields(actor->cls)) {
        Object* c;
        std::memcpy(&c, actor->props + offset, sizeof c);
        found.push_back(c);
    }
    std::vector<Object*> seen;
    for (Object* c : found) {
        if (!c || std::find(seen.begin(), seen.end(), c) != seen.end()) continue;
        seen.push_back(c);
        if (owns(c)) attached(c, actor);
    }
    late_templates_ += programs_->by_system.size() - known;
}

void ParticleLife::actor_destroyed(Object* actor) {
    for (auto& r : records_)
        if (r && r->owner == actor) detach_record(*r);
}

void ParticleLife::remove(const ObjectSet& removed) {
    if (trail_notifies_) {
        for (auto it = trail_notifies_->templates.begin(); it != trail_notifies_->templates.end();)
            it = removed.count(it->first) ? trail_notifies_->templates.erase(it) : std::next(it);
        for (auto it = trail_notifies_->clips.begin(); it != trail_notifies_->clips.end();) {
            if (removed.count(it->first)) it = trail_notifies_->clips.erase(it);
            else {
                auto& streams = it->second.streams;
                for (auto node = streams.begin(); node != streams.end();)
                    node = removed.count(node->first) ? streams.erase(node) : std::next(node);
                ++it;
            }
        }
    }
    for (auto& r : records_) {
        if (!r) continue;
        if (removed.count(r->component)) {
            visual_remove(*r);
            programs_->records.erase(r->component);
            tick_cache_->order.owner_changed(r->serial);
            r.reset();
            continue;
        }
        if (removed.count(r->visual_mesh)) r->visual_mesh = nullptr;
        if (r->owner && removed.count(r->owner)) detach_record(*r);
        if (r->system && removed.count(r->system)) {
            visual_remove(*r);
            r->instances.clear();
            r->system = nullptr;
            r->program.reset();
        }
    }
    programs_->reading = {};
    for (auto it = programs_->by_system.begin(); it != programs_->by_system.end();)
        it = removed.count(const_cast<Object*>(it->first)) ? programs_->by_system.erase(it) : std::next(it);
    pools_.erase(std::remove_if(pools_.begin(), pools_.end(), [&](Object* p) { return removed.count(p) > 0; }),
                 pools_.end());
}

// --- tick ------------------------------------------------------------------

void ParticleLife::actor_moved(Object* actor, uint64_t revision) { tick_cache_->order.actor_moved(actor, revision); }

void ParticleLife::ensure_tick_order() {
    const auto owner_of = [&](uint32_t serial) { return records_[serial] ? records_[serial]->owner : nullptr; };
    const auto refresh = [&](ParticleOrder& order, bool rebuild) {
        order.refresh(world_.actors(), world_.actor_list_revision(), uint32_t(records_.size()), owner_of, rebuild);
    };
    refresh(tick_cache_->order, particle_order_slow);
#if ME_HOST_CHECKS
    // ME_CHECK_PARTICLE_ORDER=1: the same groups as the whole actor list gives.
    static struct Audit {
        bool on = std::getenv("ME_CHECK_PARTICLE_ORDER") != nullptr;
        unsigned long long ticks = 0, groups = 0, builds = 0;
        ~Audit() {
            if (on) std::fprintf(stderr, "ME_CHECK_PARTICLE_ORDER ticks=%llu groups=%llu builds=%llu differences=0\n",
                                 ticks, groups, builds);
        }
    } audit;
    if (!audit.on) return;
    ParticleOrder whole;
    refresh(whole, true);
    const auto &a = tick_cache_->order.groups(), &b = whole.groups();
    if (!std::equal(a.begin(), a.end(), b.begin(), b.end(),
                    [](const auto& x, const auto& y) { return x.actor == y.actor && *x.serials == *y.serials; })) {
        std::fprintf(stderr, "ME_CHECK_PARTICLE_ORDER another order at tick %llu\n", audit.ticks);
        std::abort();
    }
    ++audit.ticks;
    audit.groups += a.size();
    audit.builds = tick_cache_->order.builds();
#endif
}

void ParticleLife::refresh_bindings() const {
    auto& cache = *tick_cache_;
    const auto revision = world_.linker().binding_revision();
    const auto generation = linker_generation();
    if (cache.binding_revision == revision && cache.generation == generation) return;
    cache.generation = generation;
    cache.binding_revision = revision;
    component_class_ = actor_component_class_ = nullptr;
    cache.components.clear();
    for (auto& row : cache.properties)
        for (auto& entry : row.slots) entry.cls = nullptr;
}

const ParticleLife::TickProperties& ParticleLife::tick_properties(const Object* object, TickRole role) {
    refresh_bindings();
    static const TickProperties empty(nullptr);
    const Class* cls = object ? object->cls : nullptr;
    if (!cls) return empty;
    auto& row = tick_cache_->properties[size_t(role)];
    for (const auto& entry : row.slots)
        if (entry.cls == cls) return *entry.fields;
    auto& entry = row.slots[row.next++ % std::size(row.slots)];
    entry.fields.emplace(cls);
    entry.cls = cls;
    return *entry.fields;
}

void pool_follow_bases(World& w, Object* pool) {
    const Property* row = nullptr;
    auto* list = array_of(pool, "RelativePSCs", &row);
    if (!list || !list->num || !row) return;
    const int stride = prop_element_stride(row);
    const Property* deleted = w.prop("bDeleteMe");
    for (int n = 0; n < list->num;) {
        auto* at = static_cast<uint8_t*>(list->data) + size_t(n) * size_t(stride);
        const apt::Value info{row, at};
        auto* effect = info.field("PSC").as<Object*>(PropKind::Component);
        auto* base = info.field("Base").as<Object*>(PropKind::Object);
        if (!effect || !base || !deleted || bool_get(deleted, base->props + deleted->offset)) {
            std::memmove(at, at + stride, size_t(list->num - n - 1) * size_t(stride));
            array_resize(*list, list->num - 1, stride);
            continue;
        }
        const auto from = w.get_vec(base, "Location"), way = info.field("RelativeLocation").as<Vec3>(PropKind::Struct);
        const auto turned = w.get_rot(base, "Rotation"), turn = info.field("RelativeRotation").as<Rot3>(PropKind::Struct);
        w.set_vec(effect, "Translation", {way.x + from.x, way.y + from.y, way.z + from.z});
        w.set_rot(effect, "Rotation", {turned.pitch + turn.pitch, turned.yaw + turn.yaw, turned.roll + turn.roll});
        ++n;
    }
}

void ParticleLife::tick(float dt) {
    // Includes preparation of visual commands, but not render-owner simulation.
    perf::RootZone<perf::RootParticle> root;
    if (config_.visual) {
        Object* info = world_.world_info();
        visual_world_dilation_ = TickFields{info}.real(tick_properties(info, TickRole::Owner).TimeDilation, 1.f);
        if (trail_notifies_) {
            VisualCommand clock{};
            clock.action = VisualAction::TrailTick;
            clock.dt = dt;
            visual_commands_.push_back(std::move(clock));
        }
    }
    for (auto* pool : pools_) pool_follow_bases(world_, pool);
    ensure_tick_order();
    auto& order = tick_cache_->order.groups();
    // Eligibility is snapshotted before any component callback, as before.
    // Attachment/actor mutations only dirty the order for the next tick.
    for (auto& group : order) group.eligible = world_.ticks_actor(group.actor);
    // The PC does not draw a hidden effect, and a level that is not visible has no components at all. The clock of a
    // hidden effect goes on when its actor ticks.
    if (config_.visual) for (const auto& group : order) {
        // No callback since ticks_actor checked liveness and level visibility.
        // A static or tick-disabled actor can still be visible.
        const bool seen = group.eligible || world_.actor_render_visible(group.actor);
        for (uint32_t serial : *group.serials) {
            Record* r = records_[serial].get();
            if (!r || !r->visual_published || !r->owner || !world_.is_live(r->owner)) continue;
            const bool shown = seen && !TickFields{r->owner}.flag(tick_properties(r->owner, TickRole::Owner).bHidden) &&
                !TickFields{r->component}.flag(tick_properties(r->component, TickRole::Component).HiddenGame);
            if (shown == r->visual_shown) continue;
            r->visual_shown = shown;
            visual_command(*r, VisualAction::Show).shown = shown;
        }
    }
    for (const auto& group : order) {
        if (!group.eligible) continue;
        for (uint32_t serial : *group.serials) {
            Record* r = records_[serial].get();
            if (!r || !r->owner || !world_.is_live(r->owner)) continue;
            tick_component(*r, dt);
        }
    }
}

void ParticleLife::tick_component(Record& r, float dt) {
    Object* c = r.component;
    const TickFields component{c};
    const auto& cp = tick_properties(c, TickRole::Component);
    if (!component.flag(cp.bIsActive) && !component.flag(cp.bAutoActivate)) return;
    if (!r.system || !r.program || r.instances.empty() || r.program->slots.empty()) return;
    if (!component.flag(cp.bWarmingUp)) {
        r.lod_check += dt;
        if (r.lod_check > r.program->lod_interval) {
            r.lod_check = 0;
            const uint8_t method = component.flag(cp.bOverrideLODMethod) ? component.byte(cp.LODMethod)
                                                                      : r.program->lod_method;
            // Automatic LOD selects zero without a bias. Avoid looking up
            // this same record and walking the program to clamp zero again.
            if (method == 0 && (r.lod != 0 || config_.lod_bias != 0)) set_lod(c, 0);
        }
    }
    const TickFields owner{r.owner};
    const auto& op = tick_properties(r.owner, TickRole::Owner);
    float dilation = component.real(cp.CustomTimeDilation, 1.f);
    if (r.owner) dilation *= owner.real(op.CustomTimeDilation, 1.f);
    dt *= dilation;
    component.set_real(cp.AccumTickTime, component.real(cp.AccumTickTime) + dt);
    if (r.program->update_mode == 1 && r.program->update_delta > 0) dt = r.program->update_delta;
    // Pose for spatial templates and world-space interpolation.
    Vec3 owner_scale{1,1,1};
    const bool inherit_scale = !component.flag(cp.AbsoluteScale) && owner.has(op.DrawScale3D);
    if (inherit_scale)
        owner_scale = mul(owner.read<Vec3>(op.DrawScale3D, PropKind::Struct), owner.real(op.DrawScale, 1.f));
    if (r.owner) {
        auto& p = r.pose;
        Pose parent;
        const bool absolute = component.flag(cp.AbsoluteRotation);
        const auto rotation = owner.read<Rot3>(op.Rotation, PropKind::Struct);
        const auto local = component.read<Rot3>(cp.Rotation, PropKind::Struct);
        const bool translate = !component.flag(cp.AbsoluteTranslation);
        const bool rotated = !r.axes_valid || r.absolute_rotation != absolute ||
            std::memcmp(&r.local_rotation, &local, sizeof local) ||
            (!absolute && std::memcmp(&r.parent_rotation, &rotation, sizeof rotation));
        const auto translation = component.read<Vec3>(cp.Translation, PropKind::Struct);
        // Only the rotated offset is reusable. Read the owner's location on every step.
        // Compare bits so signed zero and NaN payloads cannot alias.
        const bool changed = translate && (rotated || !r.offset_valid ||
            std::memcmp(&r.translation, &translation, sizeof translation));
        if (!absolute && (changed || rotated)) rotation_axes(parent, rotation);
        if (rotated) {
            rotation_axes(p, local);
            for (Vec3& axis : p.axes) axis = parent.normal(axis);
            r.parent_rotation = rotation;
            r.local_rotation = local;
            r.absolute_rotation = absolute;
            r.axes_valid = true;
        }
        if (changed) {
            r.translation = translation;
            r.offset = parent.normal(translation);
        }
        r.offset_valid = translate;
        p.origin = translate ? add(owner.read<Vec3>(op.Location, PropKind::Struct), r.offset) : translation;
        const float s = component.real(cp.Scale, 1.f);
        p.scale = component.has(cp.Scale3D) ? mul(component.read<Vec3>(cp.Scale3D, PropKind::Struct), s) : Vec3{s, s, s};
        if (inherit_scale) p.scale = mul(p.scale, owner_scale);
    }
    const bool suppress = component.flag(cp.bSuppressSpawning);
    const bool just_attached = component.flag(cp.bJustAttached);
    if (r.visual_published) {
        auto& cmd = visual_command(r, VisualAction::Step);
        cmd.by_distance = r.visual_by_distance;
        cmd.pose = {r.pose.origin,{r.pose.axes[0],r.pose.axes[1],r.pose.axes[2]},r.pose.scale};
        cmd.owner_scale = owner_scale;
        if (r.visual_mesh) {
            Vec3 origin{};
            Rot3 rotation{};
            if (animtree_visual_socket(world_,r.visual_mesh,r.visual_socket,&origin,&rotation)) {
                const TickFields mesh_fields{r.visual_mesh};
                const auto& mp = tick_properties(r.visual_mesh, TickRole::Mesh);
                Pose mesh, parent, socket, relative;
                if (!mesh_fields.flag(mp.AbsoluteRotation))
                    rotation_axes(parent,owner.read<Rot3>(op.Rotation, PropKind::Struct));
                rotation_axes(mesh,mesh_fields.read<Rot3>(mp.Rotation, PropKind::Struct));
                for (Vec3& axis : mesh.axes) axis = parent.normal(axis);
                mesh.origin = mesh_fields.read<Vec3>(mp.Translation, PropKind::Struct);
                if (!mesh_fields.flag(mp.AbsoluteTranslation))
                    mesh.origin = add(owner.read<Vec3>(op.Location, PropKind::Struct),parent.normal(mesh.origin));
                const apt::Value mesh_scale{mp.Scale3D, mesh_fields.addr(mp.Scale3D, PropKind::Struct)};
                mesh.scale = mul(mesh_scale.as<Vec3>(PropKind::Struct, {1,1,1}),
                                 mesh_fields.real(mp.Scale,1.f));
                rotation_axes(socket,rotation);
                socket.origin = origin;
                socket.origin = socket.point(r.visual_offset.origin);
                Vec3 turned[3];
                for (size_t k = 0; k < 3; ++k) turned[k] = socket.normal(r.visual_offset.axes[k]);
                std::copy(turned,turned+3,socket.axes);
                socket.scale = r.visual_offset.scale;
                rotation_axes(relative,component.read<Rot3>(cp.Rotation, PropKind::Struct));
                relative.origin = component.read<Vec3>(cp.Translation, PropKind::Struct);
                const auto visual_pose = [](const Pose& p) {
                    return VisualPose{p.origin,{p.axes[0],p.axes[1],p.axes[2]},p.scale};
                };
                cmd.pose = visual_socket_attachment(visual_pose(mesh),visual_pose(socket),
                    visual_pose(relative),cmd.pose,component.flag(cp.AbsoluteTranslation),
                    component.flag(cp.AbsoluteRotation),component.flag(cp.AbsoluteScale));
            }
        }
        cmd.dt = dt;
        cmd.fov = r.visual_fov;
        cmd.mesh_marked = std::any_of(r.instances.begin(),r.instances.end(),
                                      [](const auto& e) { return e && e->fov_marker; });
        cmd.world_dilation = visual_world_dilation_;
        cmd.lod = r.lod;
        cmd.suppress = suppress;
        cmd.just_attached = just_attached;
        if (cmd.fov != 0.f) {
            const Object* owner = r.owner;
            // Guard against malformed owner cycles in data streamed into the world.
            for (unsigned depth = 0; owner && depth < 32; ++depth) {
                const Object* parent = get_ref(owner, "Owner");
                if (!parent) {
                    cmd.player_owned = apt::is_a(owner, "PlayerController");
                    break;
                }
                owner = parent;
            }
        }
    }
    for (size_t i = 0; i < r.instances.size() && i < r.program->slots.size(); ++i) {
        Instance* e = r.instances[i].get();
        if (!e) continue;
        if (!r.program->slots[i].lods[size_t(e->lod)].enabled) continue;
        const bool fluid = r.program->slots[i].lods[size_t(e->lod)].fluid.has_value();
        tick_instance(r, i, fluid ? particles::fluid_time(dt) : dt, suppress, just_attached);
    }
    r.clock += dt;
    component.set_flag(cp.bJustAttached, false);
    const bool done = completed(r, cp);
    if (done && !component.flag(cp.bWasCompleted)) {
        finish(r);
        set_flag(c, "bWasCompleted", done);  // the callback may have changed the binding
    } else {
        component.set_flag(cp.bWasCompleted, done);
    }
}

void ParticleLife::tick_instance(Record& r, size_t slot, float dt, bool suppress, bool just_attached) {
    Instance& e = *r.instances[slot];
    const Slot& s = r.program->slots[slot];
    const Lod& lod = s.lods[size_t(e.lod)];
    const bool first = !(e.seconds > 0.f);
    if (just_attached) {
        e.location = e.old_location = r.pose.origin;
    } else {
        e.old_location = e.location;
        e.location = r.pose.origin;
    }
    e.seconds += dt;
    bool looped = false;
    if (!lod.legacy) {
        e.time += dt;
        looped = e.duration > 0.f && e.time >= e.duration;
    } else {
        e.time = e.seconds;
        if (e.duration > 1e-4f) {
            e.time = std::fmod(e.seconds, e.duration);
            looped = (e.seconds - e.duration * float(e.loops)) >= e.duration;
        }
    }
    float delay = e.delay;
    if (looped) {
        ++e.loops;
        e.reset_bursts();
        if (!lod.legacy) e.time -= e.duration;
        if (lod.recalc || (lod.delay_first && e.loops == 1)) setup_duration(r, e, slot);
        for (size_t i = 0; i < lod.modules.size() && i < e.module_streams.size(); ++i) {
            const Module& m = lod.modules[i];
            if (!m.seeded || !m.reset_seed) continue;
            e.module_streams[i].seed = m.seeds.empty() ? 0u : uint32_t(m.seeds[0]);
        }
    }
    if (lod.delay_first && e.loops > 0) delay = 0;
    e.time -= delay;
    // KillParticles: swap the dead index to the back of the active list.
    for (size_t i = e.live.size(); i-- > 0;) {
        if (!(e.live[i].relative > 1.f)) continue;
        e.remove(i);
    }
    if (!e.halt && !suppress && e.time >= 0.f &&
        (lod.loops == 0 || e.loops < lod.loops || e.seconds < e.duration * float(lod.loops) || first))
        e.fraction = spawn(r, slot, dt);
    const bool spatial = r.program->completion == apt::Completion::FullScalar;
    for (auto& p : e.live) {
        if (spatial) p.velocity = p.base_velocity;
        p.relative += p.inv_life * dt;
    }
    if (spatial) spatial_update(r, slot, dt);
    e.time += delay;
}

float ParticleLife::spawn(Record& r, size_t slot, float dt) {
    Instance& e = *r.instances[slot];
    const Lod& lod = r.program->slots[slot].lods[size_t(e.lod)];
    if (!lod.has_spawn || lod.anim_trail) return e.fraction;  // AnimTrail births follow notify samples
    const Parameters params{r.component};
    const float scale = lod.rate_scale.valid() ? lod.rate_scale.scalar(e.time, e.rng, params) : 1.f;
    const float rate = std::max(0.f, lod.rate.scalar(e.time, e.rng, params) * scale);
    int32_t burst = 0;
    auto& fired = e.fired[size_t(e.lod)];
    for (size_t b = 0; b < lod.bursts.size() && b < fired.size(); ++b) {
        if (fired[b] || !(e.time >= lod.bursts[b].time)) continue;
        // GetCurrentBurstRateOffset takes DeltaTime by reference: the floor
        // also applies to the rate spawn below.
        if (dt < 0.00001f) dt = 0.00001f;
        int32_t count = lod.bursts[b].count;
        if (lod.bursts[b].low > -1)
            count = lod.bursts[b].low + ue_round(e.rng.draw() * float(lod.bursts[b].count - lod.bursts[b].low));
        burst += count;
        fired[b] = 1;
    }
    if (!(rate > 0.f) && burst <= 0) return e.fraction;
    float left = e.fraction + dt * rate;
    const float floor_left = std::floor(left);
    const int32_t number = floor_left < 2147483520.f ? int32_t(floor_left) : 0;
    const float increment = rate > 0.f ? 1.f / rate : 0.f;
    const float start = dt + e.fraction * increment - increment;
    left -= float(number);
    if (lod.trail.render_as_blade) {
        // Blade trails: births follow edge displacement past the distance gate.
        Vec3 edge[2];
        for (int k = 0; k < 2; ++k) {
            const auto& p = lod.trail.local_base_points[size_t(k)];
            edge[k] = r.pose.point({p[0], p[1], p[2]});
        }
        int requests = 0;
        if (!e.blade_head) {
            requests = 1;
        } else {
            const float d0 = detmath::sqrt(dot(sub(edge[0], e.blade[0]), sub(edge[0], e.blade[0])));
            const float d1 = detmath::sqrt(dot(sub(edge[1], e.blade[1]), sub(edge[1], e.blade[1])));
            if (blade_motion(d0, d1, lod.trail.min_particle_distance)) {
                const float interval = lod.trail.use_min_particle_distance ? lod.trail.min_particle_distance
                                                                          : lod.trail.min_tessellation_distance;
                requests = blade_requests(std::max(d0, d1), interval);
            }
        }
        if (requests > 0) {
            e.blade[0] = edge[0];
            e.blade[1] = edge[1];
            e.blade_head = true;
            const size_t cap = size_t(std::max(1u, lod.trail.max_trails)) *
                               size_t(std::max(1u, lod.trail.max_particles_per_trail));
            size_t drop = 0;
            const size_t admitted = blade_admit(e.live.size(), requests, cap, lod.trail.loop_spawn, &drop);
            e.live.erase(e.live.begin(), e.live.begin() + std::ptrdiff_t(drop));  // oldest first
            for (size_t k = 0; k < admitted; ++k) birth(r, slot, 0.f, 0.f);
        }
        return left;
    }
    for (int32_t i = 0; i < number; ++i)
        birth(r, slot, start - float(i) * increment, 1.f - float(i + 1) / float(number));
    for (int32_t i = 0; i < burst; ++i) birth(r, slot, 0.f, 0.f);
    return left;
}

void ParticleLife::birth(Record& r, size_t slot, float spawn_time, float interpolation) {
    Instance& e = *r.instances[slot];
    const Lod& lod = r.program->slots[slot].lods[size_t(e.lod)];
    const bool spatial = r.program->completion == apt::Completion::FullScalar;
    const Parameters params{r.component};
    Instance::Particle p;
    Instance::Meeting meeting;
    if (!lod.local) p.location = e.location;
    for (size_t i = 0; i < lod.modules.size(); ++i) {
        const Module& m = lod.modules[i];
        if (!spatial && m.kind != Kind::Lifetime) continue;
        Random& rng = m.seeded && i < e.module_streams.size() ? e.module_streams[i] : e.rng;
        switch (m.kind) {
        case Kind::Lifetime: {
            const float life = m.value.scalar(e.time, rng, params);
            if (p.inv_life > 0.f) p.inv_life = 1.f / (life + 1.f / p.inv_life);
            else p.inv_life = life > 0.f ? 1.f / life : 0.f;
            p.relative = spawn_time * p.inv_life;
            break;
        }
        case Kind::Location: {
            const Vec3 v = m.value.value(e.time, rng, params);
            p.location = add(p.location, lod.local ? v : r.pose.normal(v));
            break;
        }
        case Kind::Sphere: case Kind::Cylinder: {
            const Vec3 center = m.value.value(e.time, rng, params);
            Vec3 dir = primitive_direction(m.axes, rng);
            const float radius = m.extra.scalar(e.time, rng, params);
            Vec3 offset;
            if (m.kind == Kind::Sphere) {
                if (m.flag1 || dot(dir, dir) > 1.f) dir = safe_normal(dir);
                offset = add(center, mul(dir, radius));
                if (m.flag2) {
                    const Vec3 v = mul(sub(offset, center), m.third.scalar(e.time, rng, params));
                    const Vec3 w = lod.local ? v : r.pose.normal(v);
                    p.velocity = add(p.velocity, w);
                    p.base_velocity = add(p.base_velocity, w);
                }
            } else {
                const CylinderRules rules{std::min<unsigned>(m.mode, 2), m.flag1, m.flag3};
                offset = cylinder_offset(dir, center, radius, m.third.scalar(e.time, rng, params), rules);
                if (m.flag2 && m.visual) {
                    const Vec3 v = mul(cylinder_speed(lod.local ? offset : r.pose.normal(offset), center, rules),
                                       m.visual->cylinder_velocity.scalar(e.time, rng, params));
                    p.velocity = add(p.velocity, v);
                    p.base_velocity = add(p.base_velocity, v);
                }
            }
            p.location = add(p.location, lod.local ? offset : r.pose.normal(offset));
            break;
        }
        case Kind::Velocity: {
            const Vec3 from = safe_normal(sub(p.location, lod.local ? Vec3{} : e.location));
            Vec3 v = m.value.value(e.time, rng, params);
            if (m.flag2) v = mul(v, r.pose.scale);
            if (lod.local) { if (m.flag1) v = r.pose.inverse_normal(v); }
            else if (!m.flag1) v = r.pose.normal(v);
            v = add(v, mul(from, m.extra.scalar(e.time, rng, params)));
            p.velocity = add(p.velocity, v);
            p.base_velocity = add(p.base_velocity, v);
            break;
        }
        case Kind::Acceleration: {
            Vec3 a = m.value.value(e.time, rng, params);
            if (m.flag2) a = mul(a, r.pose.scale);
            if (lod.local) { if (m.flag1) a = r.pose.inverse_normal(a); }
            else if (!m.flag1) a = r.pose.normal(a);
            p.acceleration = add(p.acceleration, a);
            p.velocity = add(p.velocity, mul(a, spawn_time));
            p.base_velocity = add(p.base_velocity, mul(a, spawn_time));
            break;
        }
        case Kind::Size: {
            const Vec3 size = m.value.value(e.time, rng, params);
            meeting.size = add(meeting.size, size);
            meeting.base_size = add(meeting.base_size, size);
            break;
        }
        case Kind::Collision: {  // PC 0x00f6ad70
            const auto& c = *m.collision;
            meeting.damping = c.damping.value(e.time, rng, params);
            meeting.damping_rotation = c.damping_rotation.value(e.time, rng, params);
            meeting.left = int32_t(c.max.scalar(e.time, rng, params));
            meeting.delay = c.delay.scalar(e.time, rng, params);
            if (meeting.delay > spawn_time) meeting.flags |= kParticleCollisionWaits;
            break;
        }
        case Kind::Sibling: {
            for (size_t k = 0; !m.source.none() && k < r.instances.size(); ++k) {
                if (!r.instances[k] || r.program->slots[k].name != m.source) continue;
                const auto& source = r.instances[k]->live;
                if (source.empty()) break;
                size_t index;
                if (m.mode == 0) {  // ELESM_Random
                    index = std::min(source.size() - 1, size_t(rng.draw() * float(source.size())));
                } else {
                    index = e.sibling_cursor[i]++;
                    if (index >= source.size()) { index = 0; e.sibling_cursor[i] = 1; }
                }
                const auto& src = source[index];
                const bool src_local = r.program->slots[k].lods[size_t(r.instances[k]->lod)].local;
                Vec3 at = src.location;
                if (src_local && !lod.local) at = r.pose.point(at);
                else if (!src_local && lod.local) at = r.pose.inverse_point(at);
                p.location = at;
                if (m.flag1) {
                    p.velocity = add(p.velocity, mul(src.velocity, m.scale));
                    p.base_velocity = add(p.base_velocity, mul(src.velocity, m.scale));
                }
                break;
            }
            break;
        }
        default: break;
        }
    }
    if (!lod.local && dot(sub(e.old_location, e.location), sub(e.old_location, e.location)) > 1.f)
        p.location = add(p.location, mul(sub(e.old_location, e.location), interpolation));
    if (lod.collides) {
        meeting.old = p.location;  // PC 0x01093280
        e.meetings.resize(e.live.size());
        e.meetings.push_back(meeting);
    }
    p.location = add(p.location, mul(p.velocity, spawn_time));
    // Allocate only once an emitter actually births a particle. A modest
    // initial slab avoids repeated 1/2/4/8 growth on low-rate emitters.
    if (!e.live.capacity()) e.live.reserve(8);
    e.live.push_back(p);
}

void ParticleLife::spatial_update(Record& r, size_t slot, float dt) {
    Instance& e = *r.instances[slot];
    const Lod& lod = r.program->slots[slot].lods[size_t(e.lod)];
    const Parameters params{r.component};
    if (lod.collides) {
        e.meetings.resize(e.live.size());
        for (auto& meeting : e.meetings) meeting.size = meeting.base_size;
    }
    for (size_t i = 0; i < lod.modules.size(); ++i) {
        const Module& m = lod.modules[i];
        Random& rng = e.rng;
        switch (m.kind) {
        case Kind::KillHeight: {
            float height = m.value.scalar(e.time, rng, params);
            if (m.flag3) height *= r.pose.scale.z;
            if (!m.flag2) height += r.pose.origin.z;
            for (size_t k = e.live.size(); k-- > 0;) {
                const Vec3 at = lod.local ? r.pose.normal(e.live[k].location) : e.live[k].location;
                if (!killed_by_height(at.z, height, m.flag1)) continue;
                e.remove(k);
            }
            break;
        }
        case Kind::KillBox: {
            Vec3 low = m.value.value(e.time, rng, params), high = m.extra.value(e.time, rng, params);
            if (!m.flag2) low = add(low, r.pose.origin), high = add(high, r.pose.origin);
            for (size_t k = e.live.size(); k-- > 0;) {
                const Vec3 at = lod.local ? r.pose.normal(e.live[k].location) : e.live[k].location;
                if (box_kills(at, low, high, m.flag1)) e.remove(k);
            }
            break;
        }
        case Kind::SizeLife:
            for (size_t k = 0; k < e.meetings.size(); ++k) {
                const Vec3 v = m.value.value(e.live[k].relative, rng, params);
                e.meetings[k].size = mul(e.meetings[k].size, {m.flag1 ? v.x : 1, m.flag2 ? v.y : 1, m.flag3 ? v.z : 1});
            }
            break;
        case Kind::Collision: meet_world(r, slot, m, dt); break;
        case Kind::Acceleration:
            for (auto& p : e.live) {
                p.velocity = add(p.velocity, mul(p.acceleration, dt));
                p.base_velocity = add(p.base_velocity, mul(p.acceleration, dt));
            }
            break;
        case Kind::AccelerationOverLife:
            for (auto& p : e.live) {
                Vec3 a = m.value.value(p.relative, rng, params);
                if (!lod.local && !m.flag1) a = r.pose.normal(a);
                p.velocity = add(p.velocity, mul(a, dt));
                p.base_velocity = add(p.base_velocity, mul(a, dt));
            }
            break;
        case Kind::VelocityOverLife:
            for (auto& p : e.live) {
                Vec3 v = m.value.value(p.relative, rng, params);
                if (m.flag3) {
                    if (!lod.local && !m.flag1) v = r.pose.normal(v);
                    p.velocity = v;
                } else {
                    p.velocity = mul(p.velocity, v);
                }
            }
            break;
        case Kind::AttractorPoint:
            for (auto& p : e.live) {
                Vec3 at = m.value.value(e.time, rng, params);
                if (!lod.local) at = r.pose.point(at);
                const Vec3 dir = sub(at, p.location);
                const float distance = detmath::sqrt(dot(dir, dir));
                const float range = m.extra.scalar(e.time, rng, params);
                if (!(distance <= range)) continue;
                const float strength = m.third.scalar(m.flag3 ? (range > 0 ? (range - distance) / range : 0.f)
                                                              : e.time, rng, params);
                const Vec3 n = safe_normal(dir);
                p.velocity = add(p.velocity, mul(n, strength * dt));
            }
            break;
        default: break;
        }
    }
    if (!lod.collides) {
        for (auto& p : e.live) p.location = add(p.location, mul(p.velocity, dt));
        return;
    }
    for (size_t k = 0; k < e.live.size(); ++k) {  // PC 0x01093530
        auto& p = e.live[k];
        e.meetings[k].old = p.location;
        if (!(e.meetings[k].flags & (kParticleFrozen | kParticleKeepsPlace))) p.location = add(p.location, mul(p.velocity, dt));
    }
}

// --- particles that meet the world ------------------------------------------

namespace {

// UWorld::SingleLineCheck (PC 0x00c14910) with the flags of the module. Bit 0x20 lets the targets of a projectile through,
// before the blocking bit is looked at (AActor::ShouldTrace, 0x00b92180). Nothing moves between the particles of one tick:
// their rays share the list of the actors and the movers nearby.
struct ParticleRays {
    World& w;
    Object* source;
    ActorLineTrace policy{source, ActorTraceTargets::Projectile};
    CollisionActorFilter filter;
    std::vector<Object*> actors;
    uint64_t batch = 0;

    ParticleRays(World& world, Object* from, Vec3 low, Vec3 high) : w(world), source(from) {
        policy.flags = 0x20ff;
        filter = blocking_volume_trace_filter(source, policy.flags);
        // Two units more on each side than the rays need.
        actors = actor_trace_candidates(w, source, false, policy, mul(add(low, high), .5f), add(mul(sub(high, low), .5f), {2, 2, 2}));
        policy.among = &actors;
        if (auto* geometry = collision_world()) batch = geometry->next_sweep_batch();
    }
    ParticleRays(const ParticleRays&) = delete;

    bool check(Vec3 start, Vec3 end, CollisionHit* hit) {
        policy.latest = 1;
        bool found = false;
        if (auto* geometry = collision_world()) {
            auto query = policy.geometry_query();
            query.material = query.retail_kdop = query.nearby_movers = true;
            query.sweep_batch = batch;
            query.filter = filter ? &filter : nullptr;
            found = geometry->line_trace(start, end, {}, hit, nullptr, -2.f, false, SweepContact::Any, &query);
            if (found) {
                adjust_retail_trace_hit(*hit, start, end);
                policy.latest = hit->time;
                if (hit->source == CollisionSource::Bsp) hit->actor = w.world_info();
            }
        }
        CollisionHit other;
        if (actor_trace(w, source, start, end, {}, false, &other, &policy) && (!found || other.time <= hit->time)) {
            *hit = other;
            found = true;
        }
        return found;
    }
};

} // namespace

void ParticleLife::meet_world(Record& r, size_t slot, const Module& m, float dt) {
    const auto& c = *m.collision;
    if (!r.owner || (c.drop_detail && get_flag(world_.world_info(), "bDropDetail"))) return;
    Instance& e = *r.instances[slot];
    CollisionSpace space;
    space.local = r.program->slots[slot].lods[size_t(e.lod)].local;
    space.scale = r.pose.scale;
    if (space.local) {
        const Vec3 origin = r.pose.origin;
        for (int i = 0; i < 3; ++i) {
            const Vec3 axis = r.pose.axes[i];
            const float size = r.pose.scale.component(i), part = size != 0 ? 1.f / size : 0.f;
            const Vec3 row = mul(axis, size), column = mul(axis, part);
            for (int k = 0; k < 3; ++k) {
                space.world[i][k] = row.component(k);
                space.inverse[k][i] = column.component(k);
            }
            space.world[i][3] = space.inverse[i][3] = 0;
            space.world[3][i] = origin.component(i);
            space.inverse[3][i] = -dot(origin, column);
        }
        space.world[3][3] = space.inverse[3][3] = 1;
    }
    // First where each of them looks: no ray changes the next one.
    struct Asked {
        size_t at;
        CollidingParticle particle;
        CollisionRay ray;
    };
    std::vector<Asked> asked;
    Vec3 low{}, high{};
    for (size_t k = e.live.size(); k-- > 0;) {
        const auto& p = e.live[k];
        auto& meeting = e.meetings[k];
        Asked a{k, {}, {}};
        auto& now = a.particle;
        now.old = meeting.old, now.location = p.location, now.size = meeting.size;
        now.base_velocity = p.base_velocity, now.velocity = p.velocity;
        now.relative = p.relative, now.flags = meeting.flags;
        now.damping = meeting.damping, now.damping_rotation = meeting.damping_rotation;
        now.left = meeting.left, now.delay = meeting.delay;
        const bool asks = collision_ray(now, c.rules, space, dt, &a.ray);
        meeting.flags = now.flags;
        if (!asks) continue;
        if (asked.empty()) low = high = a.ray.from;
        for (const Vec3 end : {a.ray.from, a.ray.end}) {
            low = {std::min(low.x, end.x), std::min(low.y, end.y), std::min(low.z, end.z)};
            high = {std::max(high.x, end.x), std::max(high.y, end.y), std::max(high.z, end.z)};
        }
        asked.push_back(a);
    }
    if (asked.empty()) return;
    collision_rays_ += asked.size();
    ParticleRays rays(world_, r.owner, low, high);
    for (auto& [k, now, ray] : asked) {
        auto& p = e.live[k];
        auto& meeting = e.meetings[k];
        CollisionHit hit;
        if (!rays.check(ray.from, ray.end, &hit)) continue;
        if (c.sound)
            if (auto* cue = !hit.actor ? nullptr : landing_sound(world_, component_hit_physical_material(world_, hit),
                                                                 c.default_material.empty() ? nullptr : world_.linker().find(c.default_material), c.sound_kind)) {
                ++collision_sounds_;
                if (auto* audio = audio_instance(vm_))
                    audio->actor_play_sound(world_.world_info(), cue, &hit.location, true, nullptr, SoundTie::Loose);
            }
        const CollisionContact contact{hit.normal, hit.time, hit.actor && hit.actor->is_a(world_.pawn_class())};
        const auto result = collide(now, c.rules, space, ray, contact);
        if (result.killed) {
            e.remove(k);
            continue;
        }
        if (result.bounced && c.push && hit.component)
            world_.note_once("a particle would push what it hits: the engine has no AddImpulse on a component yet");
        p.location = now.location, p.velocity = now.velocity, p.base_velocity = now.base_velocity;
        meeting.flags = now.flags, meeting.left = now.left;
    }
}

// --- completion ------------------------------------------------------------

bool ParticleLife::completed(Record& r, const TickProperties& cp) {
    const TickFields component{r.component};
    if (component.byte(cp.ReplayState) != 0) return false;
    const bool deactivated = component.flag(cp.bWasDeactivated);
    const bool drain = deactivated && component.flag(cp.bSuppressSpawning);
    const bool time_bound = r.program && r.program->completion == apt::Completion::TimeBound;
    bool done = true, interpreted = true;
    for (size_t i = 0; i < r.instances.size(); ++i) {
        Instance* e = r.instances[i].get();
        if (!e || !r.program || i >= r.program->slots.size()) continue;
        const Lod& lod = r.program->slots[i].lods[size_t(e->lod)];
        if (lod.enabled) {
            if (lod.loops > 0) {
                if (drain) {
                    if (!e->live.empty()) done = interpreted = false;
                } else {
                    const bool clock = !(e->seconds < e->duration * float(lod.loops));
                    const bool drained = clock && e->live.empty();
                    const bool finished = time_bound ? clock : drained;
                    if (!drained) interpreted = false;
                    if (finished) {
                        if (e->kill_on_completed) r.instances[i].reset();
                    } else {
                        done = false;
                    }
                }
            } else if (!deactivated || !e->live.empty()) {
                done = interpreted = false;
            }
        } else if (lod.loops == 0 && !deactivated) {
            done = interpreted = false;
        }
    }
    // TIME_BOUND: the cook's T_done and the emitter clocks must agree, and the
    // lifetime drain must be over when the clock ends.
    if (time_bound && !drain && done) {
        const bool at_deadline = !(r.clock < r.program->deadline);
        if (!interpreted || !at_deadline) {
            event(&r, "time_bound_mismatch", "clock=" + std::to_string(r.clock) + " T_done=" +
                  std::to_string(r.program->deadline) + (interpreted ? "" : " live particles remain"));
            world_.note_once("particle TIME_BOUND template " + r.program->path +
                             " disagrees with its scalar drain or T_done");
            if (config_.strict) throw std::runtime_error("TIME_BOUND mismatch for " + r.program->path);
        }
    }
    return done;
}

bool ParticleLife::has_completed(Object* component) {
    Record* r = record(component, false);
    if (!r) return get_byte(component, "ReplayState") == 0;
    return completed(*r, tick_properties(r->component, TickRole::Component));
}

void ParticleLife::finish(Record& r) {
    Object* c = r.component;
    const bool first = r.finished != r.generation;
    if (first) {
        r.finished = r.generation;
        ++r.dispatches;
        event(&r, "finished");
        dispatch_finished(c);
    }
    // The retail continuation runs on this component after the callback,
    // whatever the callback did to it.
    if (get_flag(c, "bIsCachedInPool")) {
        detach_record(r);
        set_flag(c, "HiddenGame", true);
    } else {
        reset_particles(r, false);
    }
    deactivate(c);
}

// --- hashing and test hooks -----------------------------------------------

void ParticleLife::hash(CacheHash& h) const {
    auto put = [&](const auto& v) { h.update(&v, sizeof v); };
    auto put_vec = [&](Vec3 v) { put(v.x); put(v.y); put(v.z); };
    // Nothing until the first component or pool joins, so rows before the
    // first lifecycle event keep their particle_life 0 hash.
    if (records_.empty() && pools_.empty()) return;
    put(uint32_t(records_.size()));
    for (const auto& rp : records_) {
        if (!rp) { put(uint8_t(0)); continue; }
        const Record& r = *rp;
        put(uint8_t(1));
        put(r.serial);
        put(uint32_t(r.component->id));
        put(uint32_t(r.system ? r.system->id : 0));
        put(uint8_t(r.attached));
        put(r.generation); put(r.finished); put(r.dispatches); put(r.identity);
        put(r.emitter_delay); put(r.clock); put(r.lod); put(r.rng.seed);
        const Object* c = r.component;
        put(uint8_t(get_flag(c, "bIsActive") | get_flag(c, "bWasDeactivated") << 1 |
                    get_flag(c, "bWasCompleted") << 2 | get_flag(c, "bSuppressSpawning") << 3 |
                    get_flag(c, "bJustAttached") << 4));
        put(uint32_t(r.instances.size()));
        for (const auto& ep : r.instances) {
            if (!ep) { put(uint8_t(0)); continue; }
            const Instance& e = *ep;
            put(uint8_t(1));
            put(e.lod); put(e.seconds); put(e.time); put(e.duration); put(e.delay);
            put(e.fraction); put(e.loops); put(uint8_t(e.halt | e.fov_marker << 1));
            put(e.rng.seed);
            for (const auto& f : e.fired) { put(uint32_t(f.size())); if (!f.empty()) h.update(f.data(), f.size()); }
            put(uint32_t(e.live.size()));
            for (const auto& p : e.live) {
                put(p.relative); put(p.inv_life);
                put_vec(p.location); put_vec(p.velocity);
            }
        }
    }
    put(uint32_t(pools_.size()));
    for (Object* pool : pools_) {
        for (const char* list : {"PoolComponents", "ActiveComponents"}) {
            const auto items = objects_in(pool, list);
            put(uint32_t(items.size()));
            for (Object* item : items) {
                const Record* r = find(item);
                put(r ? r->serial + 1 : 0u);
            }
        }
    }
}

size_t ParticleLife::live_particles(const Object* component) const {
    size_t n = 0;
    if (const Record* r = find(component))
        for (const auto& e : r->instances) if (e) n += e->live.size();
    return n;
}
uint32_t ParticleLife::generation(const Object* component) const {
    const Record* r = find(component);
    return r ? r->generation : 0;
}
uint32_t ParticleLife::finished_generation(const Object* component) const {
    const Record* r = find(component);
    return r ? r->finished : 0;
}
uint32_t ParticleLife::finish_dispatches(const Object* component) const {
    const Record* r = find(component);
    return r ? r->dispatches : 0;
}
int ParticleLife::instance_lod(const Object* component, size_t slot) const {
    const Record* r = find(component);
    if (!r || slot >= r->instances.size() || !r->instances[slot]) return -1;
    return r->instances[slot]->lod;
}
size_t ParticleLife::instance_slots(const Object* component) const {
    const Record* r = find(component);
    return r ? r->instances.size() : 0;
}
bool ParticleLife::fov_marker(const Object* component, size_t slot) const {
    const Record* r = find(component);
    return r && slot < r->instances.size() && r->instances[slot] && r->instances[slot]->fov_marker;
}
const std::vector<float>& ParticleLife::warmup_steps(const Object* component) const {
    static const std::vector<float> none;
    const Record* r = find(component);
    return r ? r->warmup_steps : none;
}
const std::vector<size_t>& ParticleLife::kill_calls(const Object* component) const {
    static const std::vector<size_t> none;
    const Record* r = find(component);
    return r ? r->kill_calls : none;
}

int ParticleLife::distance_lod(const std::vector<float>& thresholds, float distance) {
    int index = 0;
    for (size_t i = 1; i < thresholds.size(); ++i)
        if (distance >= thresholds[i]) index = int(i);
    return index;
}

int ParticleLife::clamp_lod(int requested, int bias, int count) {
    const int adjusted = requested + bias;
    if (adjusted < 0) return 0;
    return std::min(adjusted, count - 1);
}

bool ParticleLife::killed_by_height(float z, float threshold, bool floor) {
    return floor ? z < threshold : z > threshold;
}

bool ParticleLife::blade_motion(float edge0, float edge1, float min_distance) {
    return edge0 > min_distance || edge1 > min_distance;
}

int ParticleLife::blade_requests(float distance, float interval) {
    // The new pair plus one intermediate per whole interval, only when the
    // displacement is strictly longer than the interval.
    if (!(interval > 0.f) || !(distance > interval)) return 1;
    return 1 + int(std::floor(distance / interval));
}

size_t ParticleLife::blade_admit(size_t live, int requests, size_t cap, bool loop, size_t* removed) {
    size_t drop = 0;
    if (loop && live + size_t(requests) > cap) drop = std::min(live, live + size_t(requests) + 1 - cap);
    live -= drop;
    size_t admitted = 0;
    for (int k = 0; k < requests && live + 1 < cap; ++k, ++live) ++admitted;
    if (removed) *removed = drop;
    return admitted;
}

// --- script natives ----------------------------------------------------------

namespace {

ParticleLife* life_of(Vm& vm) { return vm.world ? vm.world->particle_life() : nullptr; }

void n_activate(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool just_attached = vm.get_bool(f);
    if (!vm.last_parm_given()) just_attached = false;
    vm.finish(f);
    ParticleLife* life = life_of(vm);
    if (life && life->owns(self)) life->activate(self, just_attached);
    else particle_legacy_activate(self, just_attached);
}

void n_deactivate(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    ParticleLife* life = life_of(vm);
    if (life && life->owns(self)) life->deactivate(self);
    else particle_legacy_deactivate(self);
}

void n_set_active(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool now = vm.get_bool(f);
    vm.finish(f);
    particle_set_active(vm, self, now);
}

void n_set_template(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* system = vm.get_object(f);
    vm.finish(f);
    ParticleLife* life = life_of(vm);
    if (life && life->owns(self)) life->set_template(self, system);
    else particle_legacy_set_template(self, system);
}

void n_rewind_emitters(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (auto* life = life_of(vm)) life->rewind_emitters(self);
}

void n_kill_forced(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    ParticleLife* life = life_of(vm);
    if (life && life->owns(self)) life->kill_forced(self);
}

void n_set_lod(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const int32_t lod = vm.get_int(f);
    vm.finish(f);
    ParticleLife* life = life_of(vm);
    if (life && life->owns(self)) life->set_lod(self, lod);
}

void n_float_parameter(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name name = vm.get_name(f);
    const float value = vm.get_float(f);
    vm.finish(f);
    if (ParticleLife* life = life_of(vm)) life->set_parameter(self, name, 1, &value);
}

void n_vector_parameter(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name name = vm.get_name(f);
    Vec3 value{};
    vm.get_struct(f, &value, sizeof value);
    vm.finish(f);
    if (ParticleLife* life = life_of(vm)) life->set_parameter(self, name, 2, &value);
}

void n_color_parameter(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name name = vm.get_name(f);
    uint8_t value[4]{};
    vm.get_struct(f, value, sizeof value);
    vm.finish(f);
    if (ParticleLife* life = life_of(vm)) life->set_parameter(self, name, 3, value);
}

void n_actor_parameter(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name name = vm.get_name(f);
    Object* value = vm.get_object(f);
    vm.finish(f);
    if (ParticleLife* life = life_of(vm)) life->set_parameter(self, name, 4, &value);
}

void n_emitter_set_template(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* system = vm.get_object(f);
    bool destroy = vm.get_bool(f);
    if (!vm.last_parm_given()) destroy = false;
    vm.finish(f);
    if (!self || !self->props) return;
    ParticleLife* life = life_of(vm);
    Object* psc = get_ref(self, "ParticleSystemComponent");
    if (life && life->owns(psc)) {
        life->emitter_set_template(self, system, destroy);
        return;
    }
    particle_legacy_set_template(psc, system);
    set_flag(self, "bDestroyOnSystemFinish", destroy);
}

void n_get_pooled(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* system = vm.get_object(f);
    vm.finish(f);
    Object* result = nullptr;
    if (ParticleLife* life = life_of(vm)) result = life->checkout(self, system);
    if (r) put_object(r, result);
}

void n_return_to_pool(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    if (ParticleLife* life = life_of(vm)) life->give_back(self, component);
}

void n_set_fov(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float fov = vm.get_float(f);
    vm.finish(f);
    ParticleLife* life = life_of(vm);
    if (life && life->owns(self)) life->set_fov(self, fov);
    else if (self && self->props) set_real(self, "FOV", fov);
}

void n_set_particles_lighting(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* emitter = vm.get_object(f);
    vm.finish(f);
    if (ParticleLife* life = life_of(vm)) life->set_particles_lighting(self, emitter);
}

// UPrimitiveComponent::SetRotation: writes Rotation like SetTranslation does.
// EmitterPool.SpawnEmitter calls it between checkout and AttachComponent, so
// the pool path needs it once GetPooledComponent returns components. Bound
// with the particle natives only when no other registration exists.
void n_component_set_rotation(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Rot3 rotation{};
    vm.get_struct(f, &rotation, sizeof rotation);
    vm.finish(f);
    const Property* p = prop(self, "Rotation");
    if (p && p->pk == PropKind::Struct) std::memcpy(self->props + p->offset, &rotation, sizeof rotation);
}

} // namespace

// UParticleSystemComponent::SetActive (0x00d5d320).
void particle_set_active(Vm& vm, Object* component, bool active) {
    ParticleLife* life = life_of(vm);
    if (life && life->owns(component)) {
        life->set_active(component, active);
        return;
    }
    if (!component || !component->props) return;
    const int change = change_of(component, active);
    if (change == 1) particle_legacy_activate(component, false);
    if (change == 2) particle_legacy_deactivate(component);
}

void register_particle_natives(Vm& vm, World& world) {
    if (vm.world != &world) vm.log().push_back("particle natives bound to a different World than the Vm");
    struct Entry { const char* name; NativeFn fn; };
    static const Entry table[] = {
        {"ParticleSystemComponent.ActivateSystem", n_activate},
        {"ParticleSystemComponent.DeactivateSystem", n_deactivate},
        {"ParticleSystemComponent.SetActive", n_set_active},
        {"ParticleSystemComponent.SetTemplate", n_set_template},
        {"ParticleSystemComponent.RewindEmitterInstances", n_rewind_emitters},
        {"ParticleSystemComponent.KillParticlesForced", n_kill_forced},
        {"ParticleSystemComponent.SetLODLevel", n_set_lod},
        {"ParticleSystemComponent.SetFloatParameter", n_float_parameter},
        {"ParticleSystemComponent.SetVectorParameter", n_vector_parameter},
        {"ParticleSystemComponent.SetColorParameter", n_color_parameter},
        {"ParticleSystemComponent.SetActorParameter", n_actor_parameter},
        {"Emitter.SetTemplate", n_emitter_set_template},
        {"EmitterPool.GetPooledComponent", n_get_pooled},
        {"EmitterPool.ReturnToPool", n_return_to_pool},
        {"AliceParticleSystemComponent.SetFOV", n_set_fov},
        {"GameBreakableActor.SetParticlesLighting", n_set_particles_lighting},
    };
    for (const Entry& e : table) {
        bool bound = false;
        for (const char* package : {"Engine.", "AliceGame.", "GameFramework."})
            if (vm.register_native(std::string(package) + e.name, e.fn)) { bound = true; break; }
        if (!bound) vm.log().push_back(std::string("particle native not found: ") + e.name);
    }
    if (Object* fn = vm.linker().find("Engine.PrimitiveComponent.SetRotation", "Function"))
        if (!vm.native_of(static_cast<Function*>(fn)))
            vm.register_native("Engine.PrimitiveComponent.SetRotation", n_component_set_rotation);
}

} // namespace amr

