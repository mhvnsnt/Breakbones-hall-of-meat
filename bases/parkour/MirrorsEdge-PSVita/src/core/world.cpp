#include "arrival_timing.h"
#include "activation_timing.h"
#include "world.h"
#include "me_weapon_tick.h"
#include "script_profile.h"
#include "core/sphinx/world_service.h"
#include "actor_collision.h"
#include "animtree.h"
#include "face_anim.h"
#include "audio_runtime.h"
#include "exit_step.h"
#include "natives_gfx.h"
#include "natives_kynapse.h"
#include "kismet.h"
#include "matinee.h"
#include "me_matinee.h"
#include "me_native_gaps.h"
#include "me_navigation.h"
#include "me_parkour.h"
#include "me_sp01.h"
#include "me_ai.h"
#include "crowd.h"
#include "me_helicopter.h"
#include "me_voice.h"
#include "me_world.h"
#include "particle_life.h"
#include "me_decal_marks.h"
#include "natives_engine.h"
#include "npc_notifies.h"
#include "npc_projectile.h"
#include "clock_bomb.h"
#include "host_checks.h"
#include "weapon_contact.h"
#include "projectile.h"
#include "perf.h"
#include "streaming.h"
#include "template_copy.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "movement.h"
#include "player.h"

namespace amr {
const bool host_trace = std::getenv("DW_HOST_TRACE") != nullptr;

namespace {

// Native-only Engine.Level has no linked properties in this runtime, but the
// cooked script reads the world through `Outer.WorldInfo` (emitted as
// Engine.Actor.WorldInfo) and BSP floor/wall/trace hits surface the level
// object in Actor slots such as Pawn.Base. Give each level object a full
// Engine.Actor-sized zeroed buffer, store WorldInfo there, and mark
// bWorldGeometry true (matching UE3's WorldInfo actor on BSP hits) so Actor
// property reads such as Base.bWorldGeometry and Base.Velocity stay in bounds.
void set_level_world_info(Class* actor_class, Object* level, Object* world_info) {
    if (!level || !level->cls || !actor_class || !world_info) return;
    // Only the native-only Level class needs this: a class with a linked
    // WorldInfo property keeps its own storage.
    if (level->cls->find_prop(names().make("WorldInfo"))) return;
    Property* p = actor_class->find_prop(names().make("WorldInfo"));
    if (!p || p->pk != PropKind::Object) return;
    const int32_t have = std::max(level->props_size, std::max(level->cls->props_size, 0));
    const int32_t need = std::max(p->offset + int32_t(sizeof(Object*)),
                                  std::max(actor_class->props_size, 0));
    const int32_t alloc = std::max(have, need);
    uint8_t* buf = static_cast<uint8_t*>(std::calloc(1, size_t(alloc)));
    if (!buf) return;
    if (level->props && have > 0) std::memcpy(buf, level->props, size_t(have));
    std::free(level->props);
    level->props = buf;
    level->props_size = alloc;
    store_reference(level, p->offset, world_info);
    if (Property* world_geom = actor_class->find_prop(names().make("bWorldGeometry"));
        world_geom && world_geom->pk == PropKind::Bool &&
        world_geom->offset >= 0 && world_geom->offset + world_geom->size() <= alloc) {
        bool_set(world_geom, buf + world_geom->offset, true);
    }
}

}  // namespace

namespace {
// Parameter block of one host-driven call: events take a float, an object or
// a name, so the block stays on the stack; a large one falls back to a heap
// buffer. Each call owns its frame, so a nested event cannot move a running
// callee's parameters.
struct ParmBuf {
    alignas(ScriptArray) uint8_t small[256];
    std::vector<uint8_t> heap;
    uint8_t* data = small;
    const Function* fn;
    explicit ParmBuf(const Function* function) : fn(function) {
        const size_t need = size_t(std::max(fn->props_size, 16));
        if (need <= sizeof small) {
            std::memset(small, 0, need);
        } else {
            heap.assign(need, 0);
            data = heap.data();
        }
    }
    ParmBuf(const ParmBuf&) = delete;
    ParmBuf& operator=(const ParmBuf&) = delete;

    // Vm::call leaves the whole event frame with its caller, including local
    // strings and any out or return values. Release them before the storage
    // goes away, including on an error or an early exit from a timer.
    ~ParmBuf() {
        for (Property* p : fn->own_props)
            if (prop_owns_memory(p)) prop_destroy(p, data + p->offset);
    }
};

// Class ancestry is immutable after linking, so an iterator's per-actor test
// can be bound per (class, base) pair instead of walking the super chain once
// per actor per scan. A destroyed linker frees its classes and a new one can
// reuse those addresses with another layout, so the table never survives a
// generation change.
struct AncestryEntry {
    const Class* cls = nullptr;
    const Class* base = nullptr;
    uint8_t result = 0;
};
AncestryEntry g_ancestry[512];
uint64_t g_ancestry_generation = ~0ull;
// Worlds alive in this process. The host and the Vita run one at a time; unit
// tests can hold a fixture world while a test builds and drops another.
int g_live_worlds = 0;
}  // namespace

bool class_is_a(const Class* cls, const Class* base) {
    if (!cls || !base) return false;
    const uint64_t generation = linker_generation();
    if (g_ancestry_generation != generation) {
        for (AncestryEntry& e : g_ancestry) e = AncestryEntry{};
        g_ancestry_generation = generation;
    }
    const uintptr_t key = ((uintptr_t(cls) >> 4) * 2654435761u) ^ (uintptr_t(base) >> 4);
    AncestryEntry& e = g_ancestry[(key ^ (key >> 9)) & 511];
    if (e.cls == cls && e.base == base) return e.result != 0;
    bool result = false;
    for (const Class* k = cls; k; k = k->super_class())
        if (k == base) { result = true; break; }
    e.cls = cls;
    e.base = base;
    e.result = result ? 1 : 0;
    return result;
}

static std::atomic<uint32_t> next_world_generation{1};
World::World(Linker& lk, Vm& vm) : ui_(*this), lk_(lk), vm_(vm) {
    generation_ = next_world_generation.fetch_add(1, std::memory_order_relaxed);
    actor_class_ = lk.find_class("Engine.Actor");
    pawn_class_ = lk.find_class("Engine.Pawn");
    camera_class_ = lk.find_class("Engine.Camera");
    vm.world = this;
    if (lk.profile() == GameProfile::MirrorsEdge) decal_marks_ = std::make_unique<DecalMarks>(*this);
    // The properties the every-actor paths read, resolved once: the class
    // layout never changes after linking. The kind check keeps the fast paths
    // below equivalent to get_bool/get_float (which reject a different kind).
    auto pick = [&](const char* n, PropKind k) {
        Property* p = prop(n);
        return p && p->pk == k ? p : nullptr;
    };
    delete_me_ = pick("bDeleteMe", PropKind::Bool);
    tick_disabled_ = pick("bTickIsDisabled", PropKind::Bool);
    stasis_prop_ = pick("bStasis", PropKind::Bool);
    life_span_ = pick("LifeSpan", PropKind::Float);
    timers_prop_ = prop("Timers");
    static_prop_ = pick("bStatic", PropKind::Bool);
    collision_props_ = {prop("bCollideActors"), prop("bWorldGeometry"), prop("CollisionComponent")};
    filter_static_ = lk.profile() == GameProfile::MirrorsEdge;
    no_delete_prop_ = pick("bNoDelete", PropKind::Bool);
    Object* ts = lk.find("Engine.Actor.TimerData", "ScriptStruct");
    if (ts && ts->kind == ObjKind::ScriptStruct) {
        timer_struct_ = static_cast<Struct*>(ts);
        auto f = [&](const char* n) { return timer_struct_->find_prop(names().make(n)); };
        t_loop_ = f("bLoop");
        t_paused_ = f("bPaused");
        t_func_ = f("FuncName");
        t_rate_ = f("Rate");
        t_count_ = f("Count");
        t_dilation_ = f("TimerTimeDilation");
        t_obj_ = f("TimerObj");
    }
    // Vm::unload_objects calls this with the final removal set, after the
    // level's script notifications and before anything is freed.
    unload_listener_ = vm_.add_unload_listener([this](const auto& removed) {
        forget_unloaded_objects(removed);
    });
    ++g_live_worlds;
    animtree_attach_world(*this);
}

// ---------------------------------------------------------------------------
// Property helpers
// ---------------------------------------------------------------------------
void World::clear_property_cache() {
    prop_generation_ = linker_generation();
    prop_revision_ = lk_.binding_revision();
    props_.clear();
    std::fill(fields_.begin(), fields_.end(), FieldSlot{});
    for (auto& set : prop_of_cache_)
        for (auto& entry : set.ways)
            for (auto& binding : entry.classes) binding = {};
}

Property* World::prop(const char* name) {
    refresh_property_cache();
    FieldSlot& slot = field_slot(actor_class_, name);
    if (slot.name == name && slot.cls == actor_class_) return slot.prop;
    auto it = props_.find(name);
    if (it == props_.end() || it->second.text != name) {
        Property* p = actor_class_ ? actor_class_->find_prop(names().make(name)) : nullptr;
        it = props_.insert_or_assign(name, PropMemo{name, p}).first;
    }
    if (is_literal(name)) {
        slot = FieldSlot{};
        slot.name = name;
        slot.cls = actor_class_;
        slot.prop = it->second.prop;
    }
    return it->second.prop;
}

#if ME_HOST_CHECKS
// ME_CHECK_NAMES=1: no typed access takes the short way, and each one compares its slot with the
// Property.
static const bool check_slots = std::getenv("ME_CHECK_NAMES") != nullptr;
#else
static constexpr bool check_slots = false;
#endif
constexpr unsigned kSlotChecked = 32;  // added to the kind of a slot by the check
static unsigned slot_kind(const Property* p) {  // a component is read as an object
    return unsigned(p->pk == PropKind::Component ? PropKind::Object : p->pk);
}

// An object with a buffer has a class whose layout is final. Without one the offset may still
// change, and the slot leaves the Property to answer.
void World::fill_slot(FieldSlot& slot, const Object* o, const char* name, Property* p) {
    slot = FieldSlot{};
    slot.name = name;
    slot.cls = o->cls;
    slot.prop = p;
    if (!p || !o->props || uint32_t(p->offset) >= 1u << 20) return;
    unsigned bit = 0;
    if (p->pk == PropKind::Bool) {
        while (bit < 32 && p->bool_mask != 1u << bit) ++bit;
        if (bit == 32) return;
    }
    slot.offset = uint32_t(p->offset);
    slot.bit = bit;
    slot.watched = p->watched;
    slot.kind = slot_kind(p) | (check_slots ? kSlotChecked : 0);
}

// The slot of a literal already seen on this class with this kind, for an object with a buffer.
inline const World::FieldSlot* World::known_field(const Object* o, const char* name, PropKind kind) {
    if (!o || !o->cls || !o->props || property_cache_stale()) return nullptr;
    const FieldSlot& slot = field_slot(o->cls, name);
    if (slot.name != name || slot.cls != o->cls || slot.kind != unsigned(kind)) return nullptr;
    if (perf::on) perf::bump(perf::kPropOf);
    return &slot;
}

// The short way stays free of calls: everything else is behind one call at the end.
template<class T>
inline T World::read_field(Object* o, const char* name, PropKind kind) {
    if (const FieldSlot* slot = known_field(o, name, kind)) {
        T value;
        std::memcpy(&value, o->props + slot->offset, sizeof value);
        return value;
    }
    return read_slow<T>(o, name, kind);
}
template<class T>
[[gnu::noinline]] T World::read_slow(Object* o, const char* name, PropKind kind) {
    T value{};
    if (const uint8_t* a = field(o, name, kind)) std::memcpy(&value, a, sizeof value);
    return value;
}
template<class T>
inline void World::write_field(Object* o, const char* name, PropKind kind, const T& value) {
    if (const FieldSlot* slot = known_field(o, name, kind)) {
        std::memcpy(o->props + slot->offset, &value, sizeof value);
        if (slot->watched) field_stored(o, slot->prop);
    } else if (uint8_t* a = field(o, name, kind)) {
        std::memcpy(a, &value, sizeof value);
        stored(o, prop_of(o, name));
    }
}

uint8_t* World::field(Object* o, const char* name, PropKind kind) {
    Property* p = prop_of(o, name);
    if (!o || !o->props || !p) return nullptr;
    if (check_slots) check_slot(o, name, p);
    // UComponentProperty stores an object reference too. In particular,
    // a CollisionComponent swap must reach set_object's invalidation.
    if (p->pk != kind && !(kind == PropKind::Object && p->pk == PropKind::Component)) return nullptr;
    return o->props + p->offset;
}

void World::check_slot(const Object* o, const char* name, const Property* found) {
    const FieldSlot& slot = field_slot(o->cls, name);
    if (slot.name != name || slot.cls != o->cls || !slot.kind) return;
    const Property* p = o->cls->find_prop(names().make(name));
    static struct Audit {
        unsigned long long hits = 0;
        ~Audit() { std::fprintf(stderr, "ME_CHECK_NAMES field slots=%llu differences=0\n", hits); }
    } audit;
    ++audit.hits;
    if (p != found || p != slot.prop || (slot_kind(p) | kSlotChecked) != slot.kind ||
        uint32_t(p->offset) != slot.offset || (p->pk == PropKind::Bool && p->bool_mask != 1u << slot.bit))
        throw std::logic_error(std::string("stale field slot: ") + name);
}

// Engine.Actor's layout is shared by every actor, but properties declared by a
// subclass (Pawn.GroundSpeed, PlayerController.PlayerInput, ...) only exist on
// that class's objects, so look them up on the object's own class. The class
// chain puts a property at the same offset on every class that inherits it.
Property* World::prop_of(Object* o, const char* name) {
    if (perf::on) perf::bump(perf::kPropOf);
    if (!o || !o->cls) return nullptr;
    refresh_property_cache();
    FieldSlot& slot = field_slot(o->cls, name);
    if (slot.name == name && slot.cls == o->cls && (slot.kind || !slot.prop)) return slot.prop;
    Property* p = lookup_prop_of(o->cls, name);
    if (is_literal(name)) fill_slot(slot, o, name, p);
    return p;
}

Property* World::lookup_prop_of(const Class* cls, const char* name) {
    const uint32_t key = uint32_t(reinterpret_cast<uintptr_t>(name));
    auto& set = prop_of_cache_[(key * 2654435761u) >> 23];
    const unsigned way = set.ways[0].name == name ? 0 : set.ways[1].name == name ? 1 : set.victim;
    set.victim = way ^ 1;
    auto& e = set.ways[way];
    if (e.name != name || std::strcmp(e.text.c_str(), name) != 0) {
        e.name = name;
        e.text = name;
        e.interned = names().make(name);
        for (auto& binding : e.classes) binding = {};
        e.next = 0;
    }
    for (const auto& binding : e.classes)
        if (binding.cls == cls) return binding.prop;
    Property* p = cls->find_prop(e.interned);
    e.classes[e.next++ & 3] = {cls, p};
    return p;
}

bool World::get_bool(Object* o, const char* n) {
    if (const FieldSlot* slot = known_field(o, n, PropKind::Bool)) {
        uint32_t word;
        std::memcpy(&word, o->props + slot->offset, 4);
        return (word >> slot->bit) & 1;
    }
    return slow_bool(o, n);
}
[[gnu::noinline]] bool World::slow_bool(Object* o, const char* n) {
    const uint8_t* a = field(o, n, PropKind::Bool);
    return a && bool_get(prop_of(o, n), a);
}
void World::set_bool(Object* o, const char* n, bool v) {
    Property* p = prop_of(o, n);
    if (!o || !o->props || !p || p->pk != PropKind::Bool) return;
    if (bool_get(p, o->props + p->offset) == v) return;
    bool_set(p, o->props + p->offset, v);
    stored(o, p);
    // The touch and motion snapshots share these eligibility flags.
    static const uint32_t collide = names().make("CollideActors").index;
    static const uint32_t bcollide = names().make("bCollideActors").index;
    static const uint32_t geometry = names().make("bWorldGeometry").index;
    if (p->name.index == collide || p->name.index == bcollide || p->name.index == geometry)
        actor_collision_note_write();
}
uint8_t World::get_byte(Object* o, const char* n) {
    return read_field<uint8_t>(o, n, PropKind::Byte);
}
void World::set_byte(Object* o, const char* n, uint8_t v) {
    write_field(o, n, PropKind::Byte, v);
}
float World::get_float(Object* o, const char* n) {
    return read_field<float>(o, n, PropKind::Float);
}
void World::set_float(Object* o, const char* n, float v) {
    write_field(o, n, PropKind::Float, v);
}
Object* World::get_object(Object* o, const char* n) {
    return read_field<Object*>(o, n, PropKind::Object);
}
void World::set_object(Object* o, const char* n, Object* v) {
    auto* p = prop_of(o, n);
    if (o && o->props && p && (p->pk == PropKind::Object || p->pk == PropKind::Component)) {
        uint8_t* a = o->props + p->offset;
        if (vm_.me_state && (n[0] | 32) == 'b' && (n[1] | 32) == 'a') {
            static const Name base = names().make("Base");
            if (p->name == base && kismet_ && kismet_->matinee() && std::memcmp(a, &v, sizeof v) != 0) {
                Object* from = nullptr;
                std::memcpy(&from, a, sizeof from);
                kismet_->matinee()->base_changes(o, from);
            }
        }
        std::memcpy(a, &v, sizeof v);
        note_reference(o, v);
        stored(o, p);
        if ((n[0] | 32) == 'c' && (n[1] | 32) == 'o') {
            static const uint32_t component = names().make("CollisionComponent").index;
            if (p->name.index == component) actor_collision_note_write();
        }
    }
}
Name World::get_name(Object* o, const char* n) {
    return read_field<Name>(o, n, PropKind::Name);
}
void World::set_name(Object* o, const char* n, Name v) {
    write_field(o, n, PropKind::Name, v);
}
Vec3 World::get_vec(Object* o, const char* n) {
    return read_field<Vec3>(o, n, PropKind::Struct);
}
void World::set_vec(Object* o, const char* n, const Vec3& v) {
    write_field(o, n, PropKind::Struct, v);
}
Rot3 World::get_rot(Object* o, const char* n) {
    return read_field<Rot3>(o, n, PropKind::Struct);
}
void World::set_rot(Object* o, const char* n, const Rot3& v) {
    write_field(o, n, PropKind::Struct, v);
}

bool World::event(Object* o, const char* name, void (*fill)(Function*, uint8_t*, const void*),
                  const void* arg) {
    if (!o) return false;
    Function* fn = vm_.find_function(o, names().make(name));
    if (!fn) return false;
    return dispatch_event(o, fn, name, fill, arg);
}

bool World::dispatch_event(Object* o, Function* fn, const char* name,
                           void (*fill)(Function*, uint8_t*, const void*), const void* arg) {
    if (host_trace && (!std::strcmp(name,"PreBeginPlay") ||
        !std::strcmp(name,"PostBeginPlay") || !std::strcmp(name,"SetInitialState")))
        std::fprintf(stderr,"DW_HOST\t%s\t%s\t%s\n",name,o->path().c_str(),o->cls->path().c_str());
    ParmBuf parms(fn);
    if (fill) fill(fn, parms.data, arg);
    bool ok = true;
    try {
        vm_.call(o, fn, parms.data);
    } catch (const VmError& e) {
        ok = false;
        // Keep the failing bytecode location for PC startup diagnostics.
        const auto end = lk_.profile() == GameProfile::MirrorsEdge ? std::string::npos : e.message.find(" in ");
        std::string key = std::string(name) + ": " + e.message.substr(0, end);
        ++event_errors_[key];
    }
    return ok;
}

std::vector<std::string> World::script_errors() const {
    std::vector<std::string> out;
    for (const auto& [text, times] : event_errors_) out.push_back(text);
    for (const auto& path : vm_.missing_natives()) out.push_back("native not implemented: " + path);
    return out;
}

std::vector<std::string> World::take_script_errors() {
    std::vector<std::string> out;
    if (!vm_.strict())  // else they end the view
        for (const auto& text : take_native_export_errors()) ++event_errors_[text];
    if (event_errors_.size() + vm_.missing_natives().size() == told_errors_.size()) return out;
    for (auto& text : script_errors())
        if (told_errors_.insert(text).second) out.push_back(std::move(text));
    return out;
}

bool World::event_parms(Object* o, const char* name,
                        const std::function<void(Function*, uint8_t*)>& fill,
                        const std::function<void(Function*, const uint8_t*)>& read, bool native_buffer) {
    if (!o) return false;
    // The memo of names keeps every address for good: only one of the program itself goes there.
    Function* fn = vm_.find_function(o, is_literal(name) ? names().make(name) : names().make(std::string(name)));
    if (!fn) return false;
    ParmBuf parms(fn);
    if (fill) fill(fn, parms.data);
    bool ok = true;
    try {
        vm_.call(o, fn, parms.data, native_buffer);
    } catch (const VmError& e) {
        ok = false;
        std::string key = std::string(name) + ": " + e.message.substr(0, e.message.find(" in "));
        ++event_errors_[key];
        if (kismet_ && kismet_->trace_enabled())
            kismet_->trace_line("f" + std::to_string(frame()) + " script error " + e.message);
    }
    if (ok && read) read(fn, parms.data);
    return ok;
}

static void fill_first_float(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float) {
            std::memcpy(parms + p->offset, arg, 4);
            return;
        }
}
static void fill_first_object(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object) {
            std::memcpy(parms + p->offset, arg, sizeof(Object*));
            return;
        }
}

// ---------------------------------------------------------------------------
// Level and lifetime
// ---------------------------------------------------------------------------
const std::vector<Class*>& World::actor_classes() const {
    if (actor_classes_.size() != actors_.size()) {
        actor_classes_.resize(actors_.size());
        for (size_t i = 0; i < actors_.size(); ++i)
            actor_classes_[i] = actors_[i] ? actors_[i]->cls : nullptr;
    }
    return actor_classes_;
}

bool World::adopt_levels(const std::vector<std::string>& packages, std::string* err) {
    if (!actor_class_) {
        if (err) *err = "Engine.Actor not loaded";
        return false;
    }
    Class* wi_class = lk_.find_class("Engine.WorldInfo");
    for (const std::string& pkg : packages) {
        for (Object* o : lk_.objects()) {
            if (!o || o->kind != ObjKind::Object || !o->props || !o->package) continue;
            if (o->package->name() != pkg || (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) continue;
            if (!o->is_a(actor_class_)) continue;
            if (!world_info_ && wi_class && o->is_a(wi_class)) world_info_ = o;
            prepare_breakable_mesh_bounds(o);
            actors_.push_back(o);
            actor_class_slots_.clear();
            ++actor_list_revision_;
            if (actor_classes_.capacity() < actors_.capacity())
                actor_classes_.reserve(actors_.capacity());
            actor_classes_.push_back(o->cls);
        }
    }
    if (!world_info_) {
        if (err) *err = "no WorldInfo in the level packages";
        return false;
    }
    // ULevel::WorldInfo is a transient native field set at level load; the
    // cooked export leaves it None. Every level object an adopted actor lives
    // in gets the pointer, so `Outer.WorldInfo` reads resolve.
    std::vector<Object*> levels;
    Class* level_class = world_info_->outer ? world_info_->outer->cls : nullptr;
    for (Object* a : actors_) {
        Object* level = a ? a->outer : nullptr;
        if (!level || !level->cls || level == world_info_) continue;
        if (level_class && level->cls != level_class) continue;
        if (std::find(levels.begin(), levels.end(), level) == levels.end()) levels.push_back(level);
    }
    for (Object* level : levels) {
        set_level_world_info(actor_class_, level, world_info_);
        std::vector<Object*> members;
        for (Object* a : actors_) if (a->outer == level) members.push_back(a);
        level_routes_.push_back({level, original_begin_route ? cooked_actors(level, members) : members});
    }
    // Synthetic worlds can have actors with no ULevel outer.
    std::vector<Object*> unlevelled;
    for (Object* a : actors_)
        if (std::find(levels.begin(), levels.end(), a->outer) == levels.end()) unlevelled.push_back(a);
    for (Object* a : unlevelled) {
        auto route = std::find_if(level_routes_.begin(), level_routes_.end(),
            [&](const LevelRoute& entry) { return entry.level == a->outer; });
        if (route == level_routes_.end()) level_routes_.push_back({a->outer, {a}});
        else route->actors.push_back(a);
    }
    if (original_begin_route) {
        actors_.clear();
        for (const auto& route : level_routes_)
            for (Object* a : route.actors) if (a) actors_.push_back(a);
        actor_classes_.clear();
        actor_class_slots_.clear();
        ++actor_list_revision_;
    }
    for (Object* a : actors_) set_object(a, "WorldInfo", world_info_);
    if (lens_flares) {
        auto* source = lk_.find_class("Engine.LensFlareSource");
        for (auto* a : actors_)
            if (source && a->is_a(source)) me_attach_flare(*this, get_object(a, "LensFlareComp"));
    }
    for (const auto& route : level_routes_) me_link_navigation(*this, route.level, route.actors);
    return true;
}

void World::capture_level_actor_arrays(const std::vector<Object*>& objects, bool prepare_native) {
    Class* level_class = original_begin_route ? lk_.find_class("Engine.Level") : nullptr;
    const auto* interp_actor = prepare_native ? lk_.find_class("Engine.InterpActor") : nullptr;
    for (Object* o : objects) {
        if (!o || o->kind != ObjKind::Object) continue;
        prepare_puzzle_board_bounds(o);
        if (prepare_native) {
            prepare_breakable_collision_assets(lk_, o);
            if (interp_actor && o->is_a(interp_actor)) {
                const auto read_component = [&](const char* name) {
                    Object* component = nullptr;
                    if (auto* data = field(o, name, PropKind::Component))
                        std::memcpy(&component, data, sizeof component);
                    return component;
                };
                auto* component = read_component("StaticMeshComponent");
                if (!component) component = read_component("CollisionComponent");
                (void)static_mesh_first_material(lk_, get_object(component, "StaticMesh"));
            }
            (void)terrain_alpha_maps(o);
        } else if (actor_class_ && o->is_a(actor_class_)) {
            capture_actor_brush_bounds(o);
        }
        if (level_class && o->is_a(level_class) &&
            !(o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)))
            cooked_actors(o, {});
    }
}

// ULevel's native tail begins with TTransArray<AActor*>: owner, count, refs. Read only
// that array, while the package is open; keep null slots and reject bad refs.
std::vector<Object*> World::cooked_actors(Object* level, const std::vector<Object*>& fallback) {
    if (!level || !level->package || level->export_index < 0) return fallback; // synthetic fixture
    Package& pkg = *level->package;
    auto cached = cooked_actor_refs_.find(level);
    if (cached != cooked_actor_refs_.end()) {
        std::vector<Object*> result;
        result.reserve(cached->second.size());
        for (int32_t ref : cached->second) result.push_back(lk_.resolve(&pkg, ref));
        return result;
    }
    const auto& ex = pkg.exports()[size_t(level->export_index)];
    Reader tags = pkg.export_reader(size_t(level->export_index));
    const auto& format = pkg.summary();
    if (format.has_state_frame(level->flags)) {
        const int32_t node = tags.i32(); tags.i32(); tags.u64(); tags.skip(format.latent_bytes());
        const int32_t stack = tags.i32();
        if (stack < 0 || stack > 4096) tags.fail();
        else tags.skip(size_t(stack) * 12);
        if (node) tags.i32();
    }
    tags.i32(); // NetIndex; Level is native-only and has no template record.
    bool terminated = false;
    for (int guard = 0; tags.ok() && guard < 65536; ++guard) {
        if (pkg.read_name(tags).none()) { terminated = tags.ok(); break; }
        const Name type = pkg.read_name(tags);
        const int32_t size = tags.i32(); tags.i32();
        if (type == names().make("StructProperty") ||
            (!format.is_me() && type == names().make("ByteProperty"))) pkg.read_name(tags);
        else if (type == names().make("BoolProperty")) format.read_bool_tag(tags);
        if (size < 0) tags.fail(); else tags.skip(size_t(size));
    }
    uint8_t owner_bytes[4];
    const size_t tail = terminated ? tags.pos() : 0;
    if (!tail || ex.serial_size < 8 || tail > size_t(ex.serial_size) - 8 ||
        !pkg.read_range(uint64_t(ex.serial_offset) + tail, owner_bytes, 4))
        throw VmError{"unreadable level actor-array owner: " + level->path()};
    Reader owner(owner_bytes, 4, format.big_endian());
    if (lk_.resolve(&pkg, owner.i32()) != level)
        throw VmError{"invalid level actor-array owner: " + level->path()};
    const size_t offset = tail + 4;
    uint8_t count_bytes[4];
    if (!offset || offset + 4 > size_t(ex.serial_size) ||
        !pkg.read_range(uint64_t(ex.serial_offset) + offset, count_bytes, 4))
        throw VmError{"unreadable cooked level actor array: " + level->path()};
    Reader count(count_bytes, 4, format.big_endian()); const int32_t n = count.i32();
    if (n < 0 || size_t(n) > (size_t(ex.serial_size) - offset - 4) / 4)
        throw VmError{"invalid cooked level actor count: " + level->path()};
    std::vector<uint8_t> bytes(size_t(n) * 4);
    if (!pkg.read_range(uint64_t(ex.serial_offset) + offset + 4, bytes.data(), bytes.size()))
        throw VmError{"unreadable cooked level actor entries: " + level->path()};
    Reader refs(bytes.data(), bytes.size(), format.big_endian());
    std::vector<Object*> result;
    result.reserve(size_t(n));
    std::vector<int32_t> ordinals;
    ordinals.reserve(size_t(n));
    for (int32_t i = 0; i < n; ++i) {
        const int32_t ref = refs.i32(); Object* a = lk_.resolve(&pkg, ref);
        if (ref && (!a || !a->is_a(actor_class_) || a->outer != level))
            throw VmError{"invalid cooked level actor reference: " + level->path() + " offset=" + std::to_string(offset) + " count=" + std::to_string(n) + " slot=" + std::to_string(i) + " ref=" + std::to_string(ref) + " object=" + (a ? a->path() : "None")};
        result.push_back(a);
        ordinals.push_back(ref);
    }
    cooked_actor_refs_.emplace(level, std::move(ordinals));
    return result;
}

bool World::lifecycle_probe(Object* a, unsigned bit) const {
    // The original base wrappers test FStateFrame::ProbeMask. Without a state
    // frame the wrappers dispatch unconditionally. The class carries its linked
    // probe mask; a script state contributes probes and its ignore mask.
    if (!a || !a->cls) return false;
    const StateFrame* sf = vm_.current_state_frame(a);
    if (!sf) return true;
    uint64_t mask = a->cls->probe_mask;
    if (sf->state && sf->state != a->cls) {
        const State* st = sf->state;
        mask = (mask | st->probe_mask) & st->ignore_mask;
    }
    mask = (mask | sf->enabled_lifecycle_probes) & ~sf->disabled_lifecycle_probes;
    return (mask & (uint64_t(1) << bit)) != 0;
}

World::~World() {
    // Take the world out of the Vm before the instance goes away: a script
    // native still running (or a later one on this Vm) must find no world
    // rather than a dead one, since Kismet natives resolve through it.
    if (vm_.world == this) vm_.world = nullptr;
    if (vm_.me_state) vm_.me_state->force_fields.clear();
    vm_.remove_unload_listener(unload_listener_);
    particle_life_.reset();
    begin_exit_step("kismet");
    kismet_.reset();
    begin_exit_step("sphinx");
    sphinx_.reset();
    // A cooked component outlives this world; its parent may be a spawned
    // component of this world. Spawned components go away with the VM.
    for (auto it = skeletal_attachments_.begin(); it != skeletal_attachments_.end();) {
        const auto current = it++;
        if (current->first->package) set_skeletal_attachment(current->first, nullptr);
    }
    // Process-wide tables keyed by this world's objects. A later world (amr_run
    // runs the scenario twice, the Linker can land at the same address) must
    // not find them. Records that name this world are dropped precisely.
    begin_exit_step("sounds and their bank");
    release_world_audio(*this);
    begin_exit_step("world tables");
    release_world_camera_presets(*this);
    actor_collision_release_world(*this);
    // The decoded-asset cache is keyed by this world's linker objects. It is
    // dropped when no other live world uses that linker.
    animtree_detach_world(*this);
    // The rest cannot tell which world an entry came from. Clear them when the
    // last world goes, after the Sphinx retire above has written its last
    // pawn flags.
    if (--g_live_worlds == 0) {
        reset_pawn_movement();
        kynapse_reset_entities();
        gfx_clear_objects();
        uninstall_level_collision();
    }
}

bool World::submit_slomo(SlomoSubmission request) {
    if (!get_object(world_info(), "GameEffectSpeedSlomoController")) return false;
    last_slomo_submission_ = request;
    ++slomo_submissions_;
    note_once("GameEffectSpeedSlomoController: submission recorded; priority arbitration is not simulated");
    return true;
}

void World::enable_particle_life(const ParticleLifeConfig& config) {
    particle_life_ = std::make_unique<ParticleLife>(*this, vm_, config);
}

bool World::call_with_object(Object* target, Name function, Object* arg, const char* label) {
    if (!target) return false;
    Function* fn = vm_.find_function(target, function);
    if (!fn) return false;
    ParmBuf parms(fn);
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) &&
            (p->pk == PropKind::Object || p->pk == PropKind::Component)) {
            std::memcpy(parms.data + p->offset, &arg, sizeof arg);
            break;
        }
    try {
        vm_.call(target, fn, parms.data);
    } catch (const VmError& e) {
        ++event_errors_[std::string(label) + ": " + e.message.substr(0, e.message.find(" in "))];
    }
    return true;
}

bool World::ticks_actor(const Object* a) const {
    if (!is_live(a)) return false;
    if (static_prop_ && bool_get(static_prop_, a->props + static_prop_->offset)) return false;
    if (!invisible_streamed_levels_.empty() && invisible_streamed_levels_.count(a->outer)) return false;
    if (tick_disabled_ && bool_get(tick_disabled_, a->props + tick_disabled_->offset)) return false;
    return true;
}

// AActor::Tick 00b56be0 and AController::Tick 00b518d5 do nothing for a pawn
// in stasis, and TdBotPawn 01232650 says so while bInitializing is set.
bool World::bot_in_setup(Object* pawn) {
    return pawn && pawn->props && stasis_prop_ && bool_get(stasis_prop_, pawn->props + stasis_prop_->offset) &&
           get_bool(pawn, "bInitializing");
}

// AActor 00b51860, asked by AActor::Tick 00b56be0 when bStasis is set. Actor.ShutDown sets it.
bool World::rests_in_stasis(Object* a) {
    if (!a || !a->props || !stasis_prop_ || !bool_get(stasis_prop_, a->props + stasis_prop_->offset)) return false;
    const auto physics = get_byte(a, "Physics");
    return (physics == 0 || physics == 5) && float(time_) - get_float(a, "LastRenderTime") > 5.f;
}

Object* World::new_subobject(Class* cls, Object* owner, Object* model, Name name) {
    if (!cls) return nullptr;
    if (name.none() && model) name = model->name;
    // The defaults of the class would not survive the values of the model.
    const bool filled = !copy_slow && model && model->cls == cls;
    Object* object = vm_.new_object(cls, owner, name, filled ? model : nullptr);
    if (model && model->props) {
        if (!filled)
            for (Property* p : cls->all_props)
                prop_copy(p, object->props + p->offset, model->props + p->offset);
        object->archetype = model;
        vm_.note_lifetime(object);
    }
    set_object(object, "Outer", owner);
    set_object(object, "Owner", owner);
    return object;
}

const World::AimPoses* World::aim_poses(const Class* cls) const {
    if (aim_copies) return nullptr;
    if (!aim_poses_known_) {
        aim_poses_known_ = true;
        auto* node = lk_.profile() == GameProfile::MirrorsEdge ? lk_.find_class("Engine.AnimNodeAimOffset") : nullptr;
        const auto* profiles = node ? node->find_prop(names().make("Profiles")) : nullptr;
        const auto* source = node ? node->find_prop(names().make("TemplateNode")) : nullptr;
        if (profiles && source && profiles->pk == PropKind::Array && source->pk == PropKind::Object)
            aim_poses_ = {node, profiles, source};
    }
    if (!aim_poses_.node) return nullptr;
    for (; cls; cls = cls->super_class())
        if (cls == aim_poses_.node) return &aim_poses_;
    return nullptr;
}

#if ME_HOST_CHECKS
namespace {
// ME_CHECK_AIM_POSES=1: no tick writes into the poses of a template that a tree reads.
struct AimPoseCheck {
    const bool on = std::getenv("ME_CHECK_AIM_POSES") != nullptr;
    struct Row { const Property* poses; std::vector<uint8_t> before; };
    std::unordered_map<Object*, Row> rows;
    uint32_t owner = 0;
    uint64_t compared = 0, written = 0, ticks = 0;
    size_t most = 0;
    void add(uint32_t world, Object* model, const Property* poses) {
        if (!on) return;
        if (owner != world) rows.clear(), owner = world;
        const auto [it, fresh] = rows.try_emplace(model);
        if (!fresh) return;
        it->second = {poses, std::vector<uint8_t>(sizeof(ScriptArray))};
        prop_copy(poses, it->second.before.data(), model->props + poses->offset);
        most = std::max(most, rows.size());
    }
    void leave(const ObjectSet& removed) {
        for (auto it = rows.begin(); it != rows.end();) {
            if (!removed.count(it->first)) { ++it; continue; }
            prop_destroy(it->second.poses, it->second.before.data());
            it = rows.erase(it);
        }
    }
    void tick(uint32_t world) {
        if (!on || owner != world) return;
        for (auto& [model, row] : rows) {
            ++compared;
            if (prop_identical_elem(row.poses, row.before.data(), model->props + row.poses->offset)) continue;
            ++written;
            std::fprintf(stderr, "ME_CHECK_AIM_POSES written: %s\n", model->path().c_str());
        }
        if (++ticks % 500 == 0) report();
    }
    ~AimPoseCheck() { if (on) report(); }
    void report() const {
        std::fprintf(stderr, "ME_CHECK_AIM_POSES templates=%llu most=%llu compared=%llu written=%llu\n",
            (unsigned long long)rows.size(), (unsigned long long)most, (unsigned long long)compared, (unsigned long long)written);
    }
} aim_pose_check;
}  // namespace
#endif

// The node whose poses a copy of `model` reads, or null when the copy needs its own. On the PC a node keeps its template
// alive. Here a level takes its objects along, so a tree that lies in one is copied whole.
Object* World::aim_source(Object* model, const AimPoses* poses) const {
    if (!poses) return nullptr;
    Object* source;
    std::memcpy(&source, model->props + poses->source->offset, sizeof source);
    if (!source) source = model;
    if (!source->package || (source->lifetime & (kMayLeave | kMayDie))) return nullptr;
#if ME_HOST_CHECKS
    aim_pose_check.add(generation_, source, poses->profiles);
#endif
    return source;
}

// A child of `model`'s tree, with the values of `model`.
Object* World::new_tree_part(Object* model, Object* owner) {
    const auto* poses = aim_poses(model->cls);
    Object* source = aim_source(model, poses);
    if (!source) return new_subobject(model->cls, owner, model);
    Object* object = vm_.new_object(model->cls, owner, model->name, model, poses->profiles);
    object->archetype = model;
    vm_.note_lifetime(object);
    set_object(object, "Outer", owner);
    set_object(object, "Owner", owner);
    store_reference(object, poses->source->offset, source);
    return object;
}

// The same for a model whose class properties are known by offset.
Object* World::new_subobject_at(Object* model, Object* owner, int32_t outer_at, int32_t owner_at) {
    const auto* poses = aim_poses(model->cls);
    Object* source = aim_source(model, poses);
    Object* object = vm_.new_object(model->cls, owner, model->name, model, source ? poses->profiles : nullptr);
    object->archetype = model;
    vm_.note_lifetime(object);
    if (source) store_reference(object, poses->source->offset, source);
    if (outer_at >= 0) store_reference(object, outer_at, owner);
    if (owner_at >= 0) store_reference(object, owner_at, owner);
    return object;
}

ObjectSet World::level_unload_candidates(ObjectSet exports) const {
    auto removed = vm_.unload_candidates(std::move(exports));
    const size_t before = removed.size();
    for (const auto& pair : spawned_controllers_)
        if (removed.count(pair.first)) removed.insert(pair.second);
    return removed.size() == before ? removed : vm_.unload_candidates(std::move(removed));
}

void World::associate_spawned_controller(Object* pawn, Object* controller) {
    spawned_controllers_[pawn] = controller;
}

float World::weapon_hit_rumble_damage(Object* pawn) const {
    const auto found = weapon_hit_rumble_damage_.find(pawn);
    return found == weapon_hit_rumble_damage_.end() ? 0.f : found->second;
}

World::MeleeActivation World::melee_activation(Object* weapon) const {
    auto it = melee_activations_.find(weapon);
    return it != melee_activations_.end() ? it->second : MeleeActivation{};
}

void World::sphinx_begin(Object* actor) {
    if (!is_live(actor)) return;
    if (!kynapse_world_class_) kynapse_world_class_ = lk_.find_class("Kynapse.KynapseWorld");
    if (!sphinx_ && kynapse_world_class_ && actor->is_a(kynapse_world_class_)) {
        sphinx_ = std::make_unique<sphinx::WorldService>(*this, actor);
        for (Object* earlier : actors_)
            if (get_bool(earlier, "bScriptInitialized")) sphinx_->begin_actor(earlier);
    }
    if (sphinx_) sphinx_->begin_actor(actor);
}

void World::pre_begin(Object* a) {
    if (!is_live(a)) return;
    // Level actors attach their components before BeginPlay; a particle
    // component with bAutoActivate starts there.
    if (particle_life_) particle_life_->begin_actor(a);
    if (host_trace) std::fprintf(stderr,"DW_NATIVE\tPre\t%s\n",a->path().c_str());
    if (lifecycle_probe(a, 55)) event(a, "PreBeginPlay");
}

void World::native_begin(Object* a) {
    if (!is_live(a)) return;
    if (host_trace) std::fprintf(stderr,"DW_NATIVE\tBegin\t%s\n",a->path().c_str());
    sphinx_begin(a);
    if (lifecycle_probe(a, 57)) event(a, "PostBeginPlay");
    if (lk_.profile() == GameProfile::MirrorsEdge && a->is_a(lk_.find_class("TdGame.TdPawn"))) me_pawn_begin(*this, a);
    if (is_live(a)) event(a, "SetInitialState");
}

void World::route_level(Object* level) {
    ArrivalZone callbacks(ArrivalPhase::BeginPlay);
    ActivationCounter timer(activation_timing ? &activation_timing->callbacks : nullptr);
    auto index = [&]() {
        for (size_t i = 0; i < level_routes_.size(); ++i)
            if (level_routes_[i].level == level) return i;
        return level_routes_.size();
    };
    const size_t route = index(); if (route == level_routes_.size()) return;
    if (host_trace) std::fprintf(stderr,"DW_ROUTE\tEnter\t%s\n",level ? level->path().c_str() : "synthetic");
    // Reacquire vectors after each callback: nested adoption/spawn can grow both.
    for (size_t i = 0; i < level_routes_[route].actors.size(); ++i) {
        Object* a = level_routes_[route].actors[i];
        if (is_live(a) && !get_bool(a, "bScriptInitialized") &&
            (!get_bool(a, "bStatic") || get_bool(a, "bRouteBeginPlayEvenIfStatic"))) pre_begin(a);
    }
    for (size_t i = 0; i < level_routes_[route].actors.size(); ++i) {
        Object* a = level_routes_[route].actors[i];
        if (!is_live(a) || get_bool(a, "bScriptInitialized")) continue;
        if (get_bool(a, "bStatic") && !get_bool(a, "bRouteBeginPlayEvenIfStatic")) {
            set_bool(a, "bScriptInitialized", true);
            if (a->is_a(lk_.find_class("Kynapse.KynapseWorld"))) sphinx_begin(a);
        } else native_begin(a);
    }
    if (sphinx_) sphinx_->activate_level(level);
    if (host_trace) std::fprintf(stderr,"DW_ROUTE\tExit\t%s\n",level ? level->path().c_str() : "synthetic");
}

void World::prepare_begin_play() {
    if (!original_begin_route || begun_play_) return;
    // Starting volumes have been read for collision, but their actors must not
    // appear in persistent-level callbacks before their own adoption/route.
    Object* persistent = world_info_ ? world_info_->outer : nullptr;
    actors_.erase(std::remove_if(actors_.begin(), actors_.end(),
        [&](Object* a) { return a && a->outer != persistent; }), actors_.end());
    actor_classes_.clear();
    actor_class_slots_.clear();
    ++actor_list_revision_;
    begun_play_ = true;
}

void World::begin_play() {
    streaming_level_start();
    if (!original_begin_route) {
        const auto list = actors_;
        for (Object* a : list) {
            if (!is_live(a)) continue;
            if (particle_life_) particle_life_->begin_actor(a);
            event(a, "PreBeginPlay");
        }
        for (Object* a : list) {
            if (!is_live(a)) continue;
            sphinx_begin(a);
            event(a, "PostBeginPlay");
            if (is_live(a)) event(a, "SetInitialState");
        }
        kismet_level_start(*this);
        begun_play_ = true;
        return;
    }
    prepare_begin_play();
    for (size_t i = 0; i < level_routes_.size(); ++i) {
        Object* level = level_routes_[i].level;
        ObjectSet known(actors_.begin(), actors_.end());
        for (Object* a : level_routes_[i].actors)
            if (is_live(a) && known.insert(a)) actors_.push_back(a);
        actor_classes_.clear();
        actor_class_slots_.clear();
        ++actor_list_revision_;
        route_level(level);
        if (kismet_) kismet_->start_level(level, true);
    }
}

size_t World::adopt_streamed_level(Object* level, const std::vector<Object*>& actors) {
    if (level) set_level_world_info(actor_class_, level, world_info_);
    const auto ordered = original_begin_route ? cooked_actors(level, actors) : actors;
    size_t route = level_routes_.size();
    for (size_t i = 0; i < level_routes_.size(); ++i)
        if (level_routes_[i].level == level) { route = i; break; }
    if (route == level_routes_.size()) level_routes_.push_back({level, {}});
    if (level_routes_[route].actors.empty()) level_routes_[route].actors.reserve(ordered.size());
    size_t added = 0;
    // The actors already here. An event below may spawn or destroy some: every
    // change of the list counts one revision, and the set is then built again.
    ObjectSet known;
    const auto index_actors = [&] {
        known.clear();
        known.reserve(actors_.size() + ordered.size());
        for (auto* a : actors_) known.insert(a);
    };
    index_actors();
    // Cooked actors come in runs of one class. Keep the actual class's field
    // (including a missing or shadowed field) only until the next callback.
    Class* type = nullptr;
    Property* info = nullptr;
    const Name breakable = names().make("GameBreakableActor");
    bool needs_bounds = false;
    uint64_t known_revision = actor_list_revision_;
    for (Object* a : ordered) {
        if (!a) { if (original_begin_route) level_routes_[route].actors.push_back(nullptr); continue; }
        if (!a->props || !a->cls) continue;
        if (type != a->cls) {
            type = a->cls;
            info = prop_of(a, "WorldInfo");
            needs_bounds = false;
            for (auto* c = type; c; c = c->super_class())
                if (c->name == breakable) { needs_bounds = true; break; }
        }
        if (info && (info->pk == PropKind::Object || info->pk == PropKind::Component)) {
            store_reference(a, info->offset, world_info_);
            stored(a, info);
        }
        if (known_revision != actor_list_revision_) {
            index_actors();
            known_revision = actor_list_revision_;
        }
        if (!known.insert(a)) continue;
        if (needs_bounds) prepare_breakable_mesh_bounds(a);
        actors_.push_back(a);
        level_routes_[route].actors.push_back(a);
        // Invalidate once per batch unless a legacy callback rebuilt the index.
        if (!actor_class_slots_.empty()) actor_class_slots_.clear();
        known_revision = ++actor_list_revision_;
        if (kismet_ && kismet_->matinee()) kismet_->matinee()->actor_listed(a, actor_list_revision_);
        if (particle_life_) particle_life_->actor_moved(a, actor_list_revision_);
        note_tick_list(a, true);
        if (vm_.me_state) vm_.me_state->character_lights.actor_listed(*this, a);
        if (lens_flares && a->is_a(lk_.find_class("Engine.LensFlareSource")))
            me_attach_flare(*this, get_object(a, "LensFlareComp"));
        note_controller(a, true);
        if (!actor_classes_.empty()) actor_classes_.clear();
        ++added;
        if (begun_play_ && !original_begin_route) {
            type = nullptr;
            ArrivalZone callbacks(ArrivalPhase::BeginPlay);
            ActivationCounter timer(activation_timing ? &activation_timing->callbacks : nullptr);
            if (particle_life_) particle_life_->begin_actor(a);
            event(a, "PreBeginPlay");
            if (!is_live(a)) continue;
            sphinx_begin(a);
            event(a, "PostBeginPlay");
            if (is_live(a)) event(a, "SetInitialState");
        }
    }
    if (added && vm_.me_state) {
        me_link_navigation(*this, level, ordered);
        vm_.me_state->runner_vision.level_added();
        vm_.me_state->scene_lamps.level_added();
    }
    if (begun_play_ && original_begin_route) route_level(level);
    return added;
}

void World::note_once(const std::string& text) {
    if (notes_.insert(text).second) vm_.log().push_back(text);
}

void World::note_native_gap(const std::string& function, const std::string& what, const std::string& seen) {
    const auto [at, added] = native_gaps_.try_emplace(function, what + ", first on " + seen);
    if (added && native_gap_sink_) native_gap_sink_("native gap: " + at->first + ": " + at->second);
}

void World::report_native_gaps(std::function<void(const std::string&)> sink) {
    native_gap_sink_ = std::move(sink);
    if (!native_gap_sink_) return;
    for (const auto& [function, what] : native_gaps_) native_gap_sink_("native gap: " + function + ": " + what);
}

Object* World::next_actor_of_class(const Class* base, size_t* next) const {
    if (!base) return *next < actors_.size() ? actors_[(*next)++] : nullptr;
    auto it = actor_class_slots_.find(base);
    if (it == actor_class_slots_.end()) {
        std::vector<size_t> slots;
        const auto& classes = actor_classes();
        for (size_t i = 0; i < actors_.size(); ++i)
            if (class_is_a(classes[i], base)) slots.push_back(i);
        it = actor_class_slots_.emplace(base, std::move(slots)).first;
    }
    const auto& slots = it->second;
    // In a sequential walk the preceding slot proves which entry is next.
    // Only a number is shared, never an iterator or an actor. A hint from
    // another class, world or thread is equally safe: check it against the
    // current list. It publishes no other data, so relaxed access suffices.
    static std::atomic<size_t> next_slot{0};
    size_t i = next_slot.load(std::memory_order_relaxed);
    if (!*next) i = 0;
    else if (!i || i > slots.size() || slots[i - 1] != *next - 1)
        i = size_t(std::lower_bound(slots.begin(), slots.end(), *next) - slots.begin());
    if (i == slots.size()) { *next = actors_.size(); return nullptr; }
    next_slot.store(i + 1, std::memory_order_relaxed);
    *next = slots[i] + 1;
    return actors_[slots[i]];
}

bool World::is_live(const Object* a) const {
    if (!a || !a->props) return false;
    return !(delete_me_ && bool_get(delete_me_, a->props + delete_me_->offset));
}

bool World::actor_render_visible(const Object* actor) const {
    return is_live(actor) && !invisible_streamed_levels_.count(actor->outer);
}

const AnimTreeRuntime* World::find_animtree_runtime(const Object* component) const {
    const auto it = animtree_runtimes_.find(const_cast<Object*>(component));
    return it == animtree_runtimes_.end() ? nullptr : it->second.get();
}

namespace {
std::string chapter_entry(World& world, Object* manager, const char* field, int index) {
    const auto* p = world.prop_of(manager, field);
    if (!p || !manager->props || p->pk != PropKind::Str || index < 0 || index >= p->array_dim) return {};
    return str_get(*reinterpret_cast<const ScriptArray*>(manager->props + p->offset + index * p->elem_size));
}
}  // namespace

bool World::load_chapter(Object* manager, uint8_t index) {
    return load_chapter(manager, chapter_entry(*this, manager, "AliceMapName", index),
                        chapter_entry(*this, manager, "AliceChapterName", index));
}

bool World::load_chapter(Object* manager, const std::string& map, const std::string& chapter) {
    if (chapter == "LoadLastCheckPoint") {
        if (checkpoint_available) ui().request_title_continue();
        return checkpoint_available;
    }
    if (map.empty() || chapter.empty()) return false;
    const auto* table = prop_of(manager, "AliceChapterName");
    if (!table || !manager->props) return false;
    for (int i = 0; i < table->array_dim && i <= 255; ++i) {
        if (chapter_entry(*this, manager, "AliceChapterName", i) != chapter) continue;
        chapter_travel_ = {map, chapter, static_cast<uint8_t>(i)};
        return true;
    }
    return false;
}

Object* World::game_engine() {
    if (!game_engine_) {
        Class* c = lk_.find_class("AliceGame.AliceGameEngine");
        if (!c) c = lk_.find_class("Engine.GameEngine");
        if (c && !c->intrinsic) game_engine_ = vm_.new_object(c, nullptr, names().make("GameEngine"));
    }
    return game_engine_;
}

Object* World::spawn(Class* cls, Object* owner, Name tag, const Vec3& loc, const Rot3& rot,
                     Object* tmpl, std::string* why, Object* instigator, Object* level, bool anywhere) {
    Object* a = make_actor(cls, owner, tag, tmpl, why, level);
    return a ? enter_actor(a, owner, loc, rot, why, instigator, anywhere) : nullptr;
}

Object* World::make_actor(Class* cls, Object* owner, Name tag, Object* tmpl, std::string* why, Object* level) {
    auto refuse = [&](const char* m) -> Object* {
        if (why) *why = m;
        return nullptr;
    };
    if (!cls || cls->kind != ObjKind::Class) return refuse("no class");
    bool is_actor = false;
    for (Class* c = cls; c; c = c->super_class()) is_actor |= c == actor_class_;
    if (!is_actor) return refuse("not an actor class");
    if (cls->class_flags & 0x00000001u) return refuse("abstract class");  // CLASS_Abstract
    Object* defaults = cls->cdo;
    if (!defaults || !defaults->props) return refuse("class has no defaults");
    if (begun_play_ && (get_bool(defaults, "bStatic") || get_bool(defaults, "bNoDelete")))
        return refuse("class is bStatic or bNoDelete");
    if (tmpl && tmpl->cls != cls) return refuse("template class does not match");

    // UWorld::SpawnActor 0x00c15794: the level of the owner, else the current
    // level. An emitter of a script level leaves with that level.
    if (!level && world_info_) level = world_info_->outer;
    if (owner && owner->outer) level = owner->outer;
    Object* a = vm_.new_object(cls, level, Name{}, copy_slow ? nullptr : tmpl);
    if (a->name.none())
        a->name = names().make(names().str(cls->name) + "_" + std::to_string(spawn_count_++));
    if (tmpl && tmpl->props) {
        if (copy_slow) struct_copy(cls, a->props, tmpl->props);
        a->archetype = tmpl;
        vm_.note_lifetime(a);
    }
    if (Class* component = lk_.find_class("Engine.ActorComponent"))
        instance_template_children(a, a->archetype, component);
    if (a->is_a(lk_.find_class("AliceGame.AliceGameProjectile"))) {
        for (const char* path : {"AliceGame.AttackActorInfo", "AliceGame.AliceGameProjectileTrace"})
            if (auto* type = lk_.find_class(path)) instance_template_children(a, a->archetype, type);
    }
    // Core.Object.Outer is a separate script property; Vm::new_object sets the
    // C++ outer used for paths only. The cooked script reads `Outer` (e.g.
    // PlayerInput.Outer.HandleWalking), so keep the two in step here.
    if (a->props) {
        if (Property* op = cls->find_prop(names().make("Outer")))
            if (op->pk == PropKind::Object) {
                store_reference(a, op->offset, a->outer);
            }
    }
    if (get_name(a, "Tag").none()) set_name(a, "Tag", tag.none() ? cls->name : tag);
    if (!tag.none()) set_name(a, "Tag", tag);
    return a;
}

void World::discard_actor(Object* a) {
    // The collection of destroyed actors takes him with his parts.
    if (is_live(a)) set_bool(a, "bDeleteMe", true);
}

Object* World::enter_actor(Object* a, Object* owner, const Vec3& loc, const Rot3& rot, std::string* why,
                           Object* instigator, bool anywhere) {
    auto refuse = [&](const char* m) -> Object* {
        if (why) *why = m;
        return nullptr;
    };
    set_float(a, "CreationTime", float(time_));
    if (instigator) set_object(a, "Instigator", instigator);
    set_object(a, "WorldInfo", world_info_);
    set_object(a, "Instigator", instigator);
    set_vec(a, "Location", loc);
    set_rot(a, "Rotation", rot);
    prepare_breakable_mesh_bounds(a);
    actors_.push_back(a);
    // A spawn appends one slot. Existing class cursors remain valid, even
    // when an event spawns a matching actor while iterating that class.
    for (auto& row : actor_class_slots_)
        if (class_is_a(a->cls, row.first)) row.second.push_back(actors_.size() - 1);
    ++actor_list_revision_;
    if (kismet_ && kismet_->matinee()) kismet_->matinee()->actor_listed(a, actor_list_revision_);
    if (particle_life_) particle_life_->actor_moved(a, actor_list_revision_);
    note_tick_list(a, true);
    if (vm_.me_state) vm_.me_state->character_lights.actor_listed(*this, a);
    if (lens_flares && a->is_a(lk_.find_class("Engine.LensFlareSource")))
        me_attach_flare(*this, get_object(a, "LensFlareComp"));
    note_controller(a, true);
    // Grow with actors_ so a burst of spawns reallocates the class list no
    // more often than the actor list it shadows.
    if (actor_classes_.capacity() < actors_.capacity()) actor_classes_.reserve(actors_.capacity());
    actor_classes_.push_back(a->cls);
    if (original_begin_route) {
        for (auto& route : level_routes_)
            if (route.level == a->outer) { route.actors.push_back(a); break; }
    }
    if (owner) {
        set_object(a, "Owner", owner);
        event(owner, "GainedChild", fill_first_object, &a);
    }
    if (owner && a->is_a(lk_.find_class("AliceGame.AliceClonePawn"))) {
        auto* source = get_object(owner, "MyAlicePawn");
        if (source && source->is_a(lk_.find_class("AliceGame.AlicePawn")))
            set_object(a, "MyAlicePawn", source);
    }
    if (begun_play_ && original_begin_route) {
        pre_begin(a);
        if (!is_live(a)) return refuse("destroyed in PreBeginPlay");
        actor_spawn_zone(*this, a);
        // PC 0x00c1596b..0x00c159c5: CheckEncroachment at the place where he already is, then DestroyActor.
        if (!anywhere && lk_.profile() == GameProfile::MirrorsEdge && actor_destination_encroached(*this, a, get_vec(a, "Location"))) {
            if (host_trace) std::fprintf(stderr, "DW_NATIVE\tRefused\t%s\t%s\n", a->path().c_str(), a->cls->path().c_str());
            destroy(a);
            return refuse("it would stand in another actor");
        }
        native_begin(a);
        if (!is_live(a)) return refuse("destroyed in BeginPlay");
    } else if (begun_play_) {
        if (particle_life_) particle_life_->begin_actor(a);
        event(a, "PreBeginPlay");
        if (!is_live(a)) return refuse("destroyed in PreBeginPlay");
        actor_spawn_zone(*this, a);
        sphinx_begin(a);
        event(a, "PostBeginPlay");
        if (!is_live(a)) return refuse("destroyed in PostBeginPlay");
        event(a, "SetInitialState");
    }
    return a;
}

void World::detach_component(Object* actor, Object* component) {
    if (!component || !component->props) return;
    Property* p = prop_of(actor, "Components");
    if (p && p->pk == PropKind::Array && actor->props) {
        auto& list = *reinterpret_cast<ScriptArray*>(actor->props + p->offset);
        auto** begin = static_cast<Object**>(list.data);
        if (list.num > 0)
            array_resize(list, int32_t(std::remove(begin, begin + list.num, component) - begin), sizeof(Object*));
    }
    set_object(component, "Owner", nullptr);
    set_bool(component, "bAttached", false);
}

World::SkeletalAttachment World::skeletal_attachment(Object* component) const {
    auto it = skeletal_attachments_.find(component);
    return it != skeletal_attachments_.end() ? it->second : SkeletalAttachment{};
}

void World::set_skeletal_attachment(Object* component, Object* parent, Name socket) {
    if (!component || !component->props) return;
    Property* p = prop_of(component, "AttachedToSkelComponent");
    if (!p || p->pk != PropKind::Component) return;
    store_reference(component, p->offset, parent);
    if (parent) skeletal_attachments_[component] = {parent, socket};
    else skeletal_attachments_.erase(component);
}

void World::detach_skeletal_attachment(Object* parent, Object* component) {
    Object* current = nullptr;
    if (Property* p = prop_of(component, "AttachedToSkelComponent"); p && component->props)
        std::memcpy(&current, component->props + p->offset, sizeof current);
    if (current == parent) set_skeletal_attachment(component, nullptr);
}

void World::detach_actor_components(Object* actor) {
    Property* p = prop_of(actor, "Components");
    if (!p || p->pk != PropKind::Array) return;
    auto& list = *reinterpret_cast<ScriptArray*>(actor->props + p->offset);
    while (list.num > 0) {
        Object* component = static_cast<Object**>(list.data)[--list.num];
        animtree_reset_component(*this, component);
        detach_component(nullptr, component);
    }
    array_free(list);
}

bool events_slow = std::getenv("ME_EVENTS_SLOW") != nullptr;
bool leave_slow = std::getenv("ME_LEAVE_SLOW") != nullptr;
bool collect_slow = std::getenv("ME_COLLECT_SLOW") != nullptr;
bool aim_copies = std::getenv("ME_AIM_COPIES") != nullptr;
bool destroy_check = std::getenv("ME_CHECK_DESTROY") != nullptr;
DestroyReads destroy_reads;

// The slot of an actor stays, empty, in the list that it joined.
void World::leave_routes(Object* a) {
    // One made by script joined at the end, once, and may have changed its
    // level since (Kismet::own_streamed_actor). It is mostly still in the
    // list of the persistent level.
    const auto made = [&](LevelRoute& route) {
        for (size_t i = route.actors.size(); i--;) {
            ++destroy_reads.slots;
            if (route.actors[i] == a) { route.actors[i] = nullptr; return true; }
        }
        return false;
    };
    const auto whole = [&](LevelRoute& route) {
        destroy_reads.slots += route.actors.size();
        bool found = false;
        for (Object*& entry : route.actors) if (entry == a) { entry = nullptr; found = true; }
        return found;
    };
    bool found = false;
    if (!leave_slow) {
        const Object* persistent = world_info_ ? world_info_->outer : nullptr;
        for (const Object* level : {a->id ? nullptr : persistent, static_cast<const Object*>(a->outer)})
            for (auto& route : level_routes_)
                if (!found && level && route.level == level) found = a->id ? whole(route) : made(route);
    }
    if (!found) for (auto& route : level_routes_) whole(route);
    if (!destroy_check) return;
    for (const auto& route : level_routes_)
        if (std::find(route.actors.begin(), route.actors.end(), a) != route.actors.end())
            throw std::logic_error("ME_CHECK_DESTROY: in the list of another level: " + a->path());
}

// Most of what is destroyed was made by script, and joined the list late.
size_t World::actor_slot(const Object* a) const {
    size_t at = actors_.size();
    if (leave_slow) at = size_t(std::find(actors_.begin(), actors_.end(), a) - actors_.begin());
    else {
        while (at && actors_[at - 1] != a) --at;
        at = at ? at - 1 : actors_.size();
    }
    destroy_reads.slots += leave_slow ? at : actors_.size() - at;
    return at;
}

bool World::destroy(Object* a) {
    if (!a || !a->props) return false;
    if (!is_live(a)) return true;
    auto flag = [&](Property* p) {
        return p && bool_get(p, a->props + p->offset);
    };
    if (flag(static_prop_) || flag(no_delete_prop_)) return false;
    ++destroy_reads.actors;
    if (sphinx_) {
        sphinx_->destroy_actor(a);
        if (!sphinx_->active()) sphinx_.reset();
    }
    if (local_player_ && local_player_->controller() == a) local_player_ = nullptr;
    event(a, "Destroyed");
    if (a->is_a(pawn_class_)) forget_pawn_movement(a);
    if (Kismet* k = kismet_.get()) {
        // APawn::Died fires SeqEvent_Death before destruction; this runtime has
        // no damage system, so a pawn destroyed while its Health is at or
        // below zero is the only death signal (noted once in Kismet).
        if (Property* hp = prop_of(a, "Health")) {
            double health = 0.0;
            const uint8_t* ha = a->props + hp->offset;
            if (hp->pk == PropKind::Float) {
                float v = 0.f;
                std::memcpy(&v, ha, 4);
                health = v;
            } else if (hp->pk == PropKind::Int) {
                int32_t v = 0;
                std::memcpy(&v, ha, 4);
                health = v;
            } else if (hp->pk == PropKind::Byte) {
                health = *ha;
            }
            if (health <= 0.0) {
                k->note("kismet-death-no-damage",
                        "Kismet: TakeDamage is not simulated; SeqEvent_Death fires from "
                        "World::destroy for a pawn destroyed while dead");
                k->notify_death(a, nullptr);
            }
        }
        // AActor::Destroyed fires the actor's SeqEvent_Destroyed events.
        k->notify_destroyed(a);
    }
    if (Object* owner = get_object(a, "Owner")) event(owner, "LostChild", fill_first_object, &a);
    detach_actor_components(a);
    melee_activations_.erase(a);
    turret_fire_states_.erase(a);
    weapon_hit_rumble_damage_.erase(a);
    for (auto it = spawned_controllers_.begin(); it != spawned_controllers_.end(); ) {
        if (it->second == a) it = spawned_controllers_.erase(it);
        else ++it;
    }
    set_bool(a, "bDeleteMe", true);
    if (!a->id) ended_.push_back(a);
    if (particle_life_) particle_life_->actor_destroyed(a);
    if (vm_.me_state) {
        vm_.me_state->rigid_bodies.remove(a);
        vm_.me_state->force_fields.remove(a);
    }
    if (vm_.linker().profile() == GameProfile::MirrorsEdge) animtree_faces(vm_.linker()).remove(a);
    leave_routes(a);
    clear_all_timers(a, nullptr);
    // actors_ never holds an object twice, so one slot leaves both lists.
    const size_t at = actor_slot(a);
    if (at < actors_.size() && actor_classes_.size() == actors_.size())
        actor_classes_.erase(actor_classes_.begin() + std::ptrdiff_t(at));
    actor_class_slots_.clear();
    ++actor_list_revision_;
    if (kismet_ && kismet_->matinee()) kismet_->matinee()->actor_unlisted(a, actor_list_revision_);
    if (particle_life_) particle_life_->actor_moved(a, actor_list_revision_);
    note_tick_list(a, false);
    note_controller(a, false);
    if (vm_.me_state) vm_.me_state->character_lights.actor_unlisted(a);
    if (leave_slow || at >= actors_.size() || actors_[at] != a)
        actors_.erase(std::remove(actors_.begin(), actors_.end(), a), actors_.end());
    else actors_.erase(actors_.begin() + std::ptrdiff_t(at));
    if (destroy_check && std::find(actors_.begin(), actors_.end(), a) != actors_.end())
        throw std::logic_error("ME_CHECK_DESTROY: still an actor: " + a->path());
    return true;
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------
void World::set_world_time(float dt) {
    time_ += dt;
    if (!world_info_) return;
    set_float(world_info_, "TimeSeconds", float(time_));
    set_float(world_info_, "RealTimeSeconds", float(time_));
    set_float(world_info_, "DeltaSeconds", dt);
    // The PC keeps the length of the frame before the time dilation here. The neck of the first
    // person camera and the view target blend move with it.
    const float dilation = get_float(world_info_, "TimeDilation");
    const float real = dilation > 0.f ? dt / dilation : dt;
    set_float(world_info_, "SavedDeltaSeconds", real);
    if (vm_.linker().profile() == GameProfile::MirrorsEdge) add_audio_time(real);
}

// It starts at zero with the world, 0x00b88618. The files keep the time of the editor, more than a million seconds for one.
void World::add_audio_time(float dt) {
    audio_time_ += dt;
    set_float(world_info_, "AudioTimeSeconds", audio_time_);
}

void World::restore_checkpoint_clock(int frame, double seconds) {
    frame_ = frame;
    time_ = seconds;
    audio_time_ = 0.f;
    if (vm_.linker().profile() == GameProfile::MirrorsEdge) animtree_faces(vm_.linker()).rest();
    tick_dirty_ = true;  // the fields came back without a report
    actor_collision_note_store();
    ++skip_zero_stores_;
    set_world_time(0.f);
    // A prop that was heard after this moment would stay silent until the clock is there again.
    size_t cursor = 0;
    const auto* props = lk_.profile() == GameProfile::MirrorsEdge ? lk_.find_class("Engine.KActor") : nullptr;
    while (auto* prop = props ? next_actor_of_class(props, &cursor) : nullptr)
        for (const char* name : {"LastImpactTime", "LastSlideTime"})
            if (get_float(prop, name) > float(time_)) set_float(prop, name, float(time_));
}

namespace {
enum TickRole : uint32_t {
    TickPawn = 1u << 0, TickKynapse = 1u << 1, TickClockBomb = 1u << 2,
    TickMelee = 1u << 3, TickNpcProjectile = 1u << 4, TickAliceProjectile = 1u << 5,
    TickPepperProjectile = 1u << 6, TickCamera = 1u << 7, TickTdAI = 1u << 8,
    TickHelicopter = 1u << 9, TickPilot = 1u << 10, TickAnchor = 1u << 11,
    TickTdAIManager = 1u << 12, TickTdHud = 1u << 13, TickHeliSniper = 1u << 14, TickTdWeapon = 1u << 15,
    TickTdVoice = 1u << 16, TickFlare = 1u << 17, TickLate = 1u << 18, TickCrowd = 1u << 19,
    TickDecals = 1u << 20,
    TickDummyPawn = 1u << 21,
};
}

uint32_t World::tick_class_roles(const Class* cls) {
    const uintptr_t key = reinterpret_cast<uintptr_t>(cls);
    auto& entry = tick_class_bindings_[((key >> 4) ^ (key >> 12)) & (tick_class_bindings_.size() - 1)];
    if (entry.cls == cls) return entry.roles;
    uint32_t roles = 0;
    for (auto* base = cls; base; base = base->super_class()) {
        if (base == pawn_class_) roles |= TickPawn;
        if (base == kynapse_pawn_class_) roles |= TickKynapse;
        if (base == clock_bomb_class_) roles |= TickClockBomb;
        if (base == melee_weapon_class_) roles |= TickMelee;
        if (base == npc_projectile_class_) roles |= TickNpcProjectile;
        if (base == alice_projectile_class_) roles |= TickAliceProjectile;
        if (base == pepper_projectile_class_) roles |= TickPepperProjectile;
        if (base == camera_class_) roles |= TickCamera;
        if (base == td_ai_controller_class_) roles |= TickTdAI;
        if (base == helicopter_class_) roles |= TickHelicopter;
        if (base == pilot_class_) roles |= TickPilot;
        if (base == heli_sniper_class_) roles |= TickHeliSniper;
        if (base == dynamic_anchor_class_) roles |= TickAnchor;
        if (base == crowd_agent_class_) roles |= TickCrowd;
        if (base == decal_manager_class_) roles |= TickDecals;
        if (base == td_ai_manager_class_) roles |= TickTdAIManager;
        if (base == td_hud_class_) roles |= TickTdHud;
        if (base == td_weapon_class_) roles |= TickTdWeapon;
        if (base == td_voice_manager_class_) roles |= TickTdVoice;
        if (base == flare_class_) roles |= TickFlare;
        if (base == dummy_pawn_class_) roles |= TickDummyPawn;
    }
    if (iterating_me_actors_ && cls->cdo && get_byte(cls->cdo, "TickGroup") == 2) roles |= TickLate;
    entry = {cls, roles};
    if (iterating_me_actors_ && gap_classes_.insert(cls).second) me_note_tick_gaps(*this, cls);
    return roles;
}

bool awake_slow = std::getenv("ME_AWAKE_SLOW") != nullptr;
#if ME_HOST_CHECKS
namespace {
// ME_CHECK_AWAKE=1: each tick tests every sleeping actor in full, at its place in the order.
struct AwakeCheck {
    const bool on = std::getenv("ME_CHECK_AWAKE") != nullptr;
    unsigned long long asleep = 0, visited = 0, wrong = 0, rebuilds = 0, moves = 0, woken = 0;
    void slots(World& world, const std::vector<Object*>& list, size_t from, size_t to);
    ~AwakeCheck() {
        if (on) std::printf("ME_CHECK_AWAKE asleep=%llu visited=%llu woken=%llu rebuilds=%llu moves=%llu wrong=%llu\n",
                            asleep, visited, woken, rebuilds, moves, wrong);
    }
} awake_check;
}
void AwakeCheck::slots(World& world, const std::vector<Object*>& list, size_t from, size_t to) {
    visited += to < list.size();
    for (; from < to; ++from) {
        auto* a = list[from];
        if (!a || !(a->lifetime & kAsleep)) continue;
        ++asleep;
        if (world.tick_idle(a)) continue;
        if (!wrong++) std::fprintf(stderr, "ME_CHECK_AWAKE sleeps but has work: %s frame %d\n", a->path().c_str(), world.frame());
    }
}
#endif

// Whether process_state has code to run or an action to poll.
static bool runs_state(const Vm& vm, const Object* a) {
    const auto* frame = vm.current_state_frame(a);
    return frame && frame->node && frame->code_offset >= 0;
}

// Whether World::tick would pass over this actor.
bool World::tick_idle(const Object* a) {
    if (!ticks_actor(a)) return true;
    if (tick_class_roles(a->cls) || runs_state(vm_, a)) return false;
    const auto target = vm_.tick_target(const_cast<Object*>(a));
    if (target.fn && !target.empty) return false;
    if (timers_prop_ && reinterpret_cast<const ScriptArray*>(a->props + timers_prop_->offset)->num) return false;
    float life = 0.f;
    if (life_span_) std::memcpy(&life, a->props + life_span_->offset, sizeof life);
    return life == 0.f;
}

void World::sleep_tick(size_t slot) {
    if (!filter_static_ || awake_slow) return;
    tick_awake_[slot / 64] &= ~(uint64_t(1) << (slot % 64));
    tick_list_[slot]->lifetime |= kAsleep;
}

void World::field_stored(Object* owner, const Property* p, bool lent) {
    if (p->poses) return note_mover_store(owner, lent);
    ++watched_stores_;
    if (p->aims) return actor_collision_note_aim(*this, owner, lent);
    if (p == static_prop_) tick_dirty_ = true;
    else if (p == life_span_ || p == tick_disabled_) wake(owner);
    else if (std::find(collision_props_.begin(), collision_props_.end(), p) != collision_props_.end()) {
        actor_collision_note_store(lent);
        note_mover_store(owner, lent);
    }
    else ++skip_zero_stores_;
}

void World::rouse(Object* actor) {
    actor->lifetime &= ~kAsleep;
    for (size_t i = tick_list_.size(); i-- > 0;)
        if (tick_list_[i] == actor) {
            tick_awake_[i / 64] |= uint64_t(1) << (i % 64);
            break;
        }
#if ME_HOST_CHECKS
    ++awake_check.woken;
#endif
}

size_t World::next_awake(size_t slot) const {
#if defined(__arm__) && defined(__clang__)
    // Clang already peels the first word on ARM. Keep its shorter last-word exit.
    for (size_t word = slot / 64; word < tick_awake_.size(); ++word) {
        const uint64_t bits = word == slot / 64 ? tick_awake_[word] & (~uint64_t(0) << (slot % 64)) : tick_awake_[word];
        if (bits) return word * 64 + size_t(__builtin_ctzll(bits));
    }
    return tick_list_.size();
#else
    // Discard the prefix once. Bit zero then denotes slot in the first
    // word, and the start of the word in all subsequent iterations.
    // Re-read the bitmap on every call, including after a callback.
    size_t word = slot / 64;
    if (word >= tick_awake_.size()) return tick_list_.size();
    const uint64_t first = tick_awake_[word] >> (slot % 64);
    if (first) return slot + size_t(__builtin_ctzll(first));
    for (++word; word < tick_awake_.size(); ++word) {
        const uint64_t bits = tick_awake_[word];
        if (bits) return word * 64 + size_t(__builtin_ctzll(bits));
    }
    return tick_list_.size();
#endif
}

// Any other change of the actor list is a gap in the revisions: the next reader
// then walks the list.
void World::note_controller(Object* actor, bool joins) {
    if (controllers_revision_ + 1 != actor_list_revision_) return;
    controllers_revision_ = actor_list_revision_;
    if (!joins) controllers_.erase(std::remove(controllers_.begin(), controllers_.end(), actor), controllers_.end());
    else if (controller_class_ && actor->is_a(controller_class_)) controllers_.push_back(actor);
}

const std::vector<Object*>& World::controllers() {
    if (unload_slow || controllers_revision_ != actor_list_revision_) {
        controller_class_ = lk_.find_class("Engine.Controller");
        controllers_.clear();
        for (Object* a : actors_) if (a && controller_class_ && a->is_a(controller_class_)) controllers_.push_back(a);
        controllers_revision_ = actor_list_revision_;
    }
    return controllers_;
}

std::vector<Object*> World::controller_list() {
    std::vector<Object*> list;
    const auto& all = controllers();
    for (size_t i = all.size(); i-- > 0;) if (is_live(all[i])) list.push_back(all[i]);
    return list;
}

std::vector<Object*> World::pawn_list() const {
    std::vector<Object*> list;
    const auto* pawns = lk_.find_class("Engine.Pawn");
    size_t next = 0;
    while (Object* a = pawns ? next_actor_of_class(pawns, &next) : nullptr) if (is_live(a)) list.push_back(a);
    std::reverse(list.begin(), list.end());
    return list;
}

// The walk of this tick keeps its snapshot. The next one starts from it.
void World::note_tick_list(Object* actor, bool joins) {
    if (awake_slow || !filter_static_ || tick_revision_ + 1 != actor_list_revision_) return;
    if (tick_moves_.size() == 512) return;  // a level arrives: read the list again
    tick_revision_ = actor_list_revision_;
    tick_moves_.emplace_back(actor, joins);
}

void World::refresh_tick_list() {
    const auto active = [&](const Object* a) {
        return a && a->props && (!static_prop_ || !bool_get(static_prop_, a->props + static_prop_->offset));
    };
    const bool whole = !filter_static_ || tick_dirty_ || tick_revision_ != actor_list_revision_ ||
                       tick_holes_ > 512 || fight_binding_revision_ != lk_.binding_revision();
    if (!whole) {
        for (const auto& [actor, joins] : tick_moves_) {
            if (joins) {
                const size_t at = tick_list_.size();
                tick_list_.push_back(actor);
                if (tick_awake_.size() * 64 <= at) tick_awake_.push_back(0);
                actor->lifetime &= ~kAsleep;
                if (active(actor)) tick_awake_[at / 64] |= uint64_t(1) << (at % 64);
                continue;
            }
            for (size_t i = tick_list_.size(); i-- > 0;)
                if (tick_list_[i] == actor) {
                    tick_list_[i] = nullptr;
                    tick_awake_[i / 64] &= ~(uint64_t(1) << (i % 64));
                    ++tick_holes_;
                    break;
                }
        }
#if ME_HOST_CHECKS
        awake_check.moves += tick_moves_.size();
#endif
        tick_moves_.clear();
        return;
    }
    tick_list_ = actors_;
    tick_revision_ = actor_list_revision_;
    tick_dirty_ = false;
    tick_moves_.clear();
    tick_holes_ = 0;
#if ME_HOST_CHECKS
    ++awake_check.rebuilds;
#endif
    if (!filter_static_) return;
    tick_awake_.assign((tick_list_.size() + 63) / 64, 0);
    for (size_t i = 0; i < tick_list_.size(); ++i) {
        if (tick_list_[i]) tick_list_[i]->lifetime &= ~kAsleep;
        if (active(tick_list_[i])) tick_awake_[i / 64] |= uint64_t(1) << (i % 64);
    }
}

bool World::tick(float dt, const std::function<bool(bool, float&)>& prepare) {
#if ME_HOST_CHECKS
    aim_pose_check.tick(generation_);
#endif
    perf::TickProbeScope tick_probe;
    perf::TickAllocScope tick_allocations;
    perf::Zone tick_zone(perf::kTick);
    ++frame_;
#if ME_HOST_CHECKS
    script_profile::Tick script_tick(frame_);
#endif
    const bool was_paused = ui_.runtime().gameplay_paused();
    ui_.tick();
    const bool paused = was_paused || ui_.runtime().gameplay_paused();
    if (prepare && !prepare(!paused, dt)) return false;
    if (paused) {
        if (local_player_) local_player_->begin_frame();
        return false;
    }
    // The root world phase starts after the frame hook, which can pace or
    // sample input on the Vita.
    perf::RootZone<perf::RootWorld> root;
    // The engine updates streaming requests before the actor ticks: a level
    // requested last frame is loaded and its actors join the world here.
    {
        perf::RootZone<perf::RootStreaming> root;
        perf::Zone z(perf::kStreaming);
#if ME_HOST_CHECKS
        script_profile::Origin profile_origin(script_profile::Phase::Streaming);
#endif
        if (!streaming_instance() || !streaming_instance()->sliced()) streaming_tick(frame_);
    }
    const MoverMarkScope mover_marks;
    set_world_time(dt);
    if (local_player_ && ui_.runtime().captures()) local_player_->begin_frame();
    // Sequence actions can spawn actors and change their physics before any
    // actor work, including frames where the Kynapse service appears or unloads.
    {
        perf::RootZone<perf::RootKismet> root;
        perf::Zone z(perf::kKismet);
#if ME_HOST_CHECKS
        script_profile::Origin profile_origin(script_profile::Phase::Kismet);
#endif
        {
            ArrivalZone kismet(ArrivalPhase::Kismet);
            kismet_tick(*this, dt);
        }
        // Keep the attached pawn, its mesh, view and the other actors on
        // the same Matinee sample. PlayerTick needs the new base rotation.
        if (vm_.me_state && vm_.me_state->matinee_cast)
            vm_.me_state->matinee_cast->update(*this);
        if (vm_.me_state) vm_.me_state->runner_vision.update(*this, dt);
    }
    bool player_dispatched = false;
    auto dispatch_player = [&] {
        player_dispatched = true;
        perf::RootZone<perf::RootPlayer> root;
        perf::Zone z(perf::kPlayer);
#if ME_HOST_CHECKS
        script_profile::Origin profile_origin(script_profile::Phase::Player);
#endif
        local_player_->tick(dt);
    };
    // Spawn and destruction invalidate the next snapshot. Never consult
    // the changing live array while dispatching the current one.
    {
    perf::ExclusiveZone iteration(perf::kActorIteration);
    struct Iteration {
        bool& active;
        ~Iteration() { active = false; }
    } iteration_scope{iterating_me_actors_};
    iterating_me_actors_ = lk_.profile() == GameProfile::MirrorsEdge;
    refresh_tick_list();
    if (fight_binding_revision_ != lk_.binding_revision()) {
        clock_bomb_class_ = lk_.find_class("AliceGame.AliceClonePawn");
        npc_projectile_class_ = lk_.find_class("AliceGame.NpcProjectile");
        alice_projectile_class_ = lk_.find_class("AliceGame.AliceProjectile");
        melee_weapon_class_ = lk_.find_class("AliceGame.AliceGameWeaponBase");
        kynapse_pawn_class_ = lk_.find_class("AliceGame.AliceGameKynapsePawn");
        pepper_projectile_class_ = lk_.find_class("AliceGame.PepperGrinderPrimaryProjectile");
        td_ai_controller_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdAIController") : nullptr;
        helicopter_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdVehicle_Helicopter") : nullptr;
        pilot_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdAI_HeliController") : nullptr;
        heli_sniper_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdAI_HeliSniper") : nullptr;
        dynamic_anchor_class_ = iterating_me_actors_ ? lk_.find_class("Engine.DynamicAnchor") : nullptr;
        crowd_agent_class_ = iterating_me_actors_ ? lk_.find_class("Engine.CrowdAgent") : nullptr;
        decal_manager_class_ = decal_marks_ ? lk_.find_class("Engine.DecalManager") : nullptr;
        td_ai_manager_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdAIManager") : nullptr;
        td_hud_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdHUD") : nullptr;
        td_weapon_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdWeapon") : nullptr;
        td_voice_manager_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdAIVoiceOverManager") : nullptr;
        flare_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdDirectionalFlareEmitter") : nullptr;
        dummy_pawn_class_ = iterating_me_actors_ ? lk_.find_class("TdGame.TdDummyPawn") : nullptr;
        fight_binding_revision_ = lk_.binding_revision();
        tick_class_bindings_.fill({});
    }
    // TG_PostAsyncWork: vehicles, grenades and rigid bodies tick after all the others. A pilot gives his orders first,
    // and the crew aims from where the aircraft was.
    tick_late_.clear();
    size_t late_next = 0;
    bool late = false;
    for (size_t i = 0;; ++i) {
        // A callback can unfreeze a later actor. On such a store resume
        // the full snapshot immediately after the last dispatched slot.
        if (!late && i < tick_list_.size() && filter_static_ && !tick_dirty_) {
            const size_t from = i;
            i = next_awake(from);
#if ME_HOST_CHECKS
            if (awake_check.on) awake_check.slots(*this, tick_list_, from, i);
#endif
        }
        late = late || i >= tick_list_.size();
        if (late) {
            if (late_next == tick_late_.size()) break;
            i = tick_late_[late_next++];
        }
        Object* a = tick_list_[i];
        if (!is_live(a)) continue;
        // UE3's tickable actor list excludes bStatic, and its level filter
        // excludes visibility-pending levels outside the association pass.
        if (static_prop_ && a->props && bool_get(static_prop_, a->props + static_prop_->offset)) continue;
        if (!invisible_streamed_levels_.empty() && invisible_streamed_levels_.count(a->outer)) continue;
        // SetTickIsDisabled removes the actor from the tickable list, so the
        // whole AActor::Tick is skipped: script Tick, pawn physics, state code,
        // timers, and LifeSpan all wait until the flag is cleared.
        if (tick_disabled_ && a->props &&
            bool_get(tick_disabled_, a->props + tick_disabled_->offset)) {
            sleep_tick(i);
            continue;
        }
        // This cache binds class roles only. Flags and liveness are still
        // checked at their original callback boundaries on the actor snapshot.
        const uint32_t roles = tick_class_roles(a->cls);
        if ((roles & TickLate) && !late) {
            tick_late_.push_back(i);
            continue;
        }
        perf::RootZone<perf::RootPawn> pawn_root(roles & (TickPawn | TickTdAI));
        const bool kynapse = roles & TickKynapse;
        if (kynapse && get_bool(a, "bPauseTick")) continue;
        if (iterating_me_actors_ && (roles & (TickPawn | TickTdAI)) &&
            bot_in_setup(roles & TickPawn ? a : get_object(a, "Pawn"))) continue;
        if ((roles & TickTdAI) && !me_bot_ticks(*this, a)) continue;
        // TdPlayerController dispatches PlayerTick during its actor tick
        // (PC 0x00b5724c). The following pawn consumes this frame's input
        // in pre-physics, including takeoff and wall transitions.
        if (!player_dispatched && vm_.me_state && local_player_ && a == local_player_->controller()) {
            dispatch_player();
            if (!is_live(a)) continue;
        }
        if (roles & TickClockBomb) {
            tick_clock_bomb(*this, a, dt);
            if (!is_live(a)) continue;
        }
        {
            if (roles & TickMelee) {
                perf::RootZone<perf::RootFight> root;
                weapon_melee_tick(*this, a, dt);
            }
            if (roles & TickTdAIManager) {
                perf::RootZone<perf::RootManager> root;
                me_tick_ai_manager(*this, a, dt);
            }
            if (roles & TickTdHud) me_settle_look(*this, a);
            perf::Zone z(perf::kActorEvents);
            const auto target = vm_.tick_target(a);
            if (target.fn && !target.empty) {
#if ME_HOST_CHECKS
                script_profile::Origin profile_origin(script_profile::Phase::Tick, this, a);
#endif
                dispatch_event(a, target.fn, "Tick", fill_first_float, &dt);
                // It has just put its gun at the marker and turned it to the target; the flash goes with it.
                if ((roles & TickDummyPawn) && is_live(a)) me_place_flash(*this, get_object(a, "Weapon"));
            } else if (!roles && (awake_slow ? !a->state : !runs_state(vm_, a)) &&
                       (!timers_prop_ || !reinterpret_cast<const ScriptArray*>(a->props + timers_prop_->offset)->num)) {
                // No callback has run since the live check. Empty events on
                // ordinary actors leave only LifeSpan to consider. Re-read
                // these fields every tick, including after earlier callbacks.
                float life = 0.f;
                if (life_span_) std::memcpy(&life, a->props + life_span_->offset, sizeof life);
                if (life == 0.f) {
                    if (!local_player_ || a != local_player_->controller()) sleep_tick(i);
                    continue;
                }
            }
        }
        if ((roles & TickNpcProjectile) && is_live(a))
            tick_npc_projectile(*this, a, dt);
        else if ((roles & (TickAliceProjectile | TickPepperProjectile)) == TickAliceProjectile && is_live(a))
            tick_alice_projectile(*this, a, dt);
        if (!is_live(a)) continue;
        if (roles & TickCamera)
            tick_camera_anims(*this, a, dt);
        // In the GOG authority tick (0x00b56360), state code, actor
        // timers and LifeSpan precede performPhysics. RMM_Accel still
        // defers movement until the animation tree extracts its delta.
        auto pawn_physics = [&](float dt) {
            if ((roles & TickPawn) && iterating_me_actors_) {
                // TickAuthoritative 00B5641E..643C skips +1E4 for None
                // and simulated proxies. TickSpecial still runs below.
                if (get_byte(a, "Physics")==0 || get_byte(a, "Role")==2) return;
                perf::RootZone<perf::RootMove> root;
                if (local_player_ && get_object(local_player_->controller(), "Pawn") == a)
                    me_tick_player_move(*this, a, dt);
                else
                    me_tick_bot_move(*this, a, dt);
                if (!is_live(a)) return;
            }
            if ((roles & TickPawn) && !animtree_drives_pawn_physics(*this, a)) {
                perf::Zone z(perf::kPawn);
#ifdef AMR_FIGHT_DIAGNOSTICS
                // The profiler runs the same pawn tick once, in this phase.
                if (!sphinx_ || !sphinx_->profile_pawn_tick(a, dt))
#endif
                    tick_pawn(*this, a, dt);
                tick_alice_special_move(*this, a, dt);
            }
        };
        if (!iterating_me_actors_) pawn_physics(dt);
        if (!is_live(a)) continue;
        try {
            perf::RootZone<perf::RootState> root(roles & (TickPawn | TickTdAI));
            perf::Zone z(perf::kState);
#if ME_HOST_CHECKS
            script_profile::Origin profile_origin(script_profile::Phase::State, this, a);
#endif
            vm_.process_state(a, dt);
        } catch (const VmError& e) {
            ++event_errors_["state code: " + e.message.substr(0, e.message.find(" in "))];
            vm_.state_of(a).code_offset = -1;
        }
        if (!is_live(a)) continue;
        {
            perf::RootZone<perf::RootState> root(roles & (TickPawn | TickTdAI));
            perf::Zone z(perf::kTimers);
            update_timers(a, dt);
        }
        if (!is_live(a)) continue;
        // AController runs sight notifications after TickAuthoritative.
        // State code and timers above see the previous sight result.
        if (roles & TickTdAI) {
            {
                perf::RootZone<perf::RootSight> root;
                me_tick_bot_sight(*this, a);
            }
            if (!is_live(a)) continue;
            perf::RootZone<perf::RootFocus> root;
            sp01::tick_bot_focus(*this, a, roles & TickHeliSniper);
        }
        if (roles & TickPilot) me_tick_pilot_sight(*this, a);
        float life = 0.f;
        if (life_span_ && a->props) std::memcpy(&life, a->props + life_span_->offset, 4);
        if (life != 0.f) {
            life -= dt;
            std::memcpy(a->props + life_span_->offset, &life, 4);
            if (life <= 0.0001f) destroy(a);
        }
        // The PC game runs at 60 Hz. At 30 Hz a falling pawn drops 50 units
        // between two ledge checks and misses grabs the PC makes, so the
        // player's fall, its move and its timers advance in 60 Hz steps.
        if (iterating_me_actors_ && (roles & TickPawn)) {
            const bool falls = me_fall_step > 0.f && is_live(a) &&
                local_player_ && get_object(local_player_->controller(), "Pawn") == a &&
                (get_byte(a, "Physics") == PHYS_Falling || get_byte(a, "MovementState") == 14);
            const int steps = falls ? std::clamp(int(std::ceil(dt / me_fall_step - .01f)), 1, 4) : 1;
            for (int step = 0; step < steps && is_live(a); ++step) {
                float left = dt / steps;
                do {
                    const float part = falls ? me_fall_part(*this, a, left) : left;
                    left = part < left - kMeShortStep ? left - part : 0.f;
                    pawn_physics(part);
                    if (is_live(a)) {
                        perf::RootZone<perf::RootSpecial> root;
                        me_tick_pawn_special(*this, a, part);
                    }
                } while (left > 0.f && is_live(a));
            }
        }
        if ((roles & TickHelicopter) && is_live(a)) me_tick_helicopter(*this, a, dt);
        if ((roles & TickAnchor) && is_live(a)) me_tick_dynamic_anchor(*this, a);
        if ((roles & TickCrowd) && is_live(a)) me_tick_crowd_agent(*this, a, dt);
        if ((roles & TickTdHud) && is_live(a)) me_tick_hud(vm_, a, dt);
        if ((roles & TickTdWeapon) && is_live(a)) me_tick_weapon(*this, a, dt);
        if ((roles & TickDecals) && is_live(a)) decal_marks_->tick(a, dt);
        if ((roles & TickFlare) && is_live(a) && local_player_) me_tick_flare(*this, a, local_player_->player_camera());
        // The PC ticks the components of an actor before the next actor: a
        // clip his controller starts later in this frame moves from the next.
        if (iterating_me_actors_ && (roles & TickPawn) && is_live(a) && animtree_ticks_with_actor(*this, a)) {
            perf::RootZone<perf::RootAnimTree> root;
            perf::Zone z(perf::kAnimTree);
            animtree_world_tick(*this, dt, a);
        }
        if ((roles & TickTdVoice) && is_live(a)) me_tick_voice(*this, a, dt, float(time_));
        if ((roles & TickPepperProjectile) && is_live(a))
            tick_pepper_projectile(*this, a, dt);
        // The Kynapse pawn's native Tick runs TickUnattachedComponent with
        // the original delta after its parent tick (physics, state code,
        // timers, LifeSpan) has returned. The falling-state latent-animation
        // scan that precedes it is not implemented.
        if (kynapse && is_live(a)) {
            perf::RootZone<perf::RootFight> root;
            npc_refresh_target_sockets(*this, a);
            npc_tick_unattached_components(*this, a, dt);
        }
    }
    }
    // Keep the viewport dispatch for other game profiles and for local
    // input drivers without a controller in this frame's actor snapshot.
    if (!player_dispatched && local_player_) dispatch_player();
    // The physics scene steps after the actors (PC 0x00ac2da0, called at 0x00b5bba6).
    if (vm_.me_state) {
        vm_.me_state->force_fields.tick(*this);
        vm_.me_state->rigid_bodies.drive(*this, vm_.me_state->force_fields.active());
        vm_.me_state->rigid_bodies.step(*this, dt);
    }
    {
        perf::RootZone<perf::RootAnimTree> root;
        perf::Zone z(perf::kAnimTree);
#if ME_HOST_CHECKS
        script_profile::Origin profile_origin(script_profile::Phase::AnimTree);
#endif
        animtree_world_tick(*this, dt);
    }
    // TdPlayerPawn queries EyeJoint and CameraJoint in UpdateCamera. Sample
    // the same completed pose the renderer will use, including a slot change
    // made by this frame's PlayerTick.
    if (local_player_ && vm_.me_state) {
        perf::RootZone<perf::RootPlayer> root;
        perf::Zone z(perf::kPlayer);
#if ME_HOST_CHECKS
        script_profile::Origin profile_origin(script_profile::Phase::Player);
#endif
        local_player_->update_camera(dt);
    }
    // The rays of the light, while the list of the movers that the queries of this tick made still holds.
    if (vm_.me_state) vm_.me_state->character_lights.tick(*this, time());
    // Emitter and pool components tick in TG_DuringAsyncWork, after the
    // pre-async actors; this runtime's Kismet update closes the frame.
    if (particle_life_) particle_life_->tick(dt);
    if (sphinx_) {
        perf::RootZone<perf::RootFight> root;
        sphinx_->tick(dt);
    }
    // Observe the request impulse in the same frame and let the next latent
    // visit see the completed transition. No sequence or actor walk is live.
    if (auto* stream = streaming_instance(); stream && stream->sliced()) {
        perf::RootZone<perf::RootStreaming> streaming_root;
        perf::Zone z(perf::kStreaming);
        stream->tick(frame_);
    }
    return true;
}

// AActor::UpdateTimers.
// SetTimer stores a name, not a UFunction. A state-local callback can
// legitimately disappear before its deadline (e.g. PlayerWalking.PlayStop
// while entering a climb). Expire it without calling into the old state.
// A name absent from the whole class hierarchy is still a script error.
static bool inactive_timer_handler(const Object* obj, Name name) {
    for (auto* c = obj->cls; c; c = c->super_class())
        for (auto* f = c->children; f; f = f->next)
            if (f->kind == ObjKind::State && static_cast<const State*>(f)->funcs.count(name_key(name)))
                return true;
    return false;
}

void World::update_timers(Object* actor, float dt) {
    Property* tp = timers_prop_;
    if (!tp || !timer_struct_ || !actor->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + tp->offset);
    const int32_t es = tp->ref ? static_cast<Property*>(tp->ref)->elem_size : 0;
    if (arr->num == 0 || es == 0) return;
    auto el = [&](int32_t i) { return static_cast<uint8_t*>(arr->data) + i * es; };
    auto getf = [](uint8_t* e, Property* p) { float v; std::memcpy(&v, e + p->offset, 4); return v; };
    auto setf = [](uint8_t* e, Property* p, float v) { std::memcpy(e + p->offset, &v, 4); };
    auto remove_at = [&](int32_t i) {
        std::memmove(el(i), el(i + 1), size_t((arr->num - i - 1) * es));
        array_resize(*arr, arr->num - 1, es);
    };
    // v536 TimerData has neither bPaused nor TimerTimeDilation. Its Count
    // advances by actor delta, without a separate per-timer multiplier.
    for (int32_t i = 0; i < arr->num; ++i) {
        if (t_paused_ && bool_get(t_paused_, el(i) + t_paused_->offset)) continue;
        const float scale = t_dilation_ ? getf(el(i), t_dilation_) : 1.f;
        setf(el(i), t_count_, getf(el(i), t_count_) + dt * scale);
    }
    for (int32_t i = 0; i < arr->num && is_live(actor); ++i) {
        Object* obj;
        std::memcpy(&obj, el(i) + t_obj_->offset, sizeof obj);
        const float rate = getf(el(i), t_rate_);
        const float count = getf(el(i), t_count_);
        if (rate == 0.f || !obj) {
            remove_at(i--);
            continue;
        }
        if (!(rate < count)) continue;
        const bool loop = bool_get(t_loop_, el(i) + t_loop_->offset);
        int32_t calls = loop ? int32_t(count / rate) : 1;
        Name func;
        std::memcpy(&func, el(i) + t_func_->offset, sizeof func);
        Function* fn = vm_.find_function(obj, func);
        bool remove = !fn || !loop;
        if (!fn && !(vm_.me_state && inactive_timer_handler(obj, func)))
            ++event_errors_["timer function not found: " + names().str(func)];
        if (!remove) setf(el(i), t_count_, count - float(calls) * rate);
        if (fn) {
            while (calls-- > 0) {
                ParmBuf parms(fn);
                try {
#if ME_HOST_CHECKS
                    script_profile::Origin profile_origin(script_profile::Phase::Timer, this, actor, rate);
#endif
                    vm_.call(obj, fn, parms.data, true);
                } catch (const VmError& e) {
                    ++event_errors_["timer " + names().str(func) + ": " +
                                    e.message.substr(0, e.message.find(" in "))];
                }
                if (!is_live(actor)) return;
                if (i >= arr->num) break;  // the callee shrank the array
                if (getf(el(i), t_rate_) == 0.f) { remove = true; break; }
                if (getf(el(i), t_count_) == 0.f) remove = false;  // re-armed by SetTimer
            }
        }
        if (remove && i < arr->num) remove_at(i--);
    }
}

// ---------------------------------------------------------------------------
// Timers API (AActor::SetTimer and friends)
// ---------------------------------------------------------------------------
void World::set_timer(Object* actor, float rate, bool loop, Name func, Object* obj) {
    Property* tp = timers_prop_;
    if (!tp || !timer_struct_ || !actor || !actor->props) return;
    if (get_bool(actor, "bStatic")) {
        ++event_errors_["SetTimer on a bStatic actor"];
        return;
    }
    if (!obj) obj = actor;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + tp->offset);
    const int32_t es = static_cast<Property*>(tp->ref)->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + i * es;
        Name n;
        Object* o;
        std::memcpy(&n, e + t_func_->offset, sizeof n);
        std::memcpy(&o, e + t_obj_->offset, sizeof o);
        if (n == func && o == obj) {
            float zero = 0.f;
            if (rate == 0.f) {
                std::memcpy(e + t_rate_->offset, &zero, 4);
            } else {
                bool_set(t_loop_, e + t_loop_->offset, loop);
                std::memcpy(e + t_rate_->offset, &rate, 4);
                std::memcpy(e + t_count_->offset, &zero, 4);
            }
            if (t_paused_) bool_set(t_paused_, e + t_paused_->offset, false);
            return;
        }
    }
    array_resize(*arr, arr->num + 1, es);
    wake(actor);
    uint8_t* e = static_cast<uint8_t*>(arr->data) + (arr->num - 1) * es;
    std::memset(e, 0, size_t(es));
    float one = 1.f;
    std::memcpy(e + t_obj_->offset, &obj, sizeof obj);
    note_reference(actor, obj);
    std::memcpy(e + t_func_->offset, &func, sizeof func);
    bool_set(t_loop_, e + t_loop_->offset, loop);
    std::memcpy(e + t_rate_->offset, &rate, 4);
    if (t_dilation_) std::memcpy(e + t_dilation_->offset, &one, 4);
}

template <class F>
static void for_matching(World& w, Property* tp, Object* actor, Name func, bool any_func, Object* obj,
                         Property* t_func, Property* t_obj, F fn) {
    if (!tp || !actor || !actor->props) return;
    if (!obj) obj = actor;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + tp->offset);
    const int32_t es = static_cast<Property*>(tp->ref)->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + i * es;
        Name n;
        Object* o;
        std::memcpy(&n, e + t_func->offset, sizeof n);
        std::memcpy(&o, e + t_obj->offset, sizeof o);
        if ((any_func || n == func) && o == obj && fn(e)) return;
    }
    (void)w;
}

void World::clear_timer(Object* actor, Name func, Object* obj) {
    float zero = 0.f;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(e + t_rate_->offset, &zero, 4);
        return false;
    });
}
void World::clear_all_timers(Object* actor, Object* obj) {
    float zero = 0.f;
    for_matching(*this, timers_prop_, actor, Name{}, true, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(e + t_rate_->offset, &zero, 4);
        return false;
    });
}
void World::pause_timer(Object* actor, bool pause, Name func, Object* obj) {
    if (!t_paused_) return;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        bool_set(t_paused_, e + t_paused_->offset, pause);
        return false;
    });
}
bool World::is_timer_active(Object* actor, Name func, Object* obj) {
    bool active = false;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        float r;
        std::memcpy(&r, e + t_rate_->offset, 4);
        active = r > 0.f;  // a cleared timer (rate 0) waits for removal
        return true;
    });
    return active;
}
float World::timer_count(Object* actor, Name func, Object* obj) {
    float c = -1.f;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(&c, e + t_count_->offset, 4);
        return true;
    });
    return c;
}
float World::timer_rate(Object* actor, Name func, Object* obj) {
    float r = 0.f;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(&r, e + t_rate_->offset, 4);
        return true;
    });
    return r;
}

// ---------------------------------------------------------------------------
// Natives
// ---------------------------------------------------------------------------
namespace {

World& W(Vm& vm, Frame& f) {
    if (!vm.world) vm.fail(&f, "engine native called without a World");
    return *vm.world;
}

// P_GET_NAME_OPTX(inTimerFunc, NAME_Timer) and P_GET_OBJECT_OPTX(inObj, NULL).
void timer_args(Vm& vm, Frame& f, Name* func, Object** obj) {
    static const Name kTimer = names().make("Timer");
    *func = vm.get_name(f);
    if (!vm.last_parm_given()) *func = kTimer;
    *obj = vm.get_object(f);
}

void n_SetTimer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float rate = vm.get_float(f);
    bool loop = vm.get_bool(f);
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    W(vm, f).set_timer(self, rate, loop, func, obj);
}
void n_ClearTimer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    W(vm, f).clear_timer(self, func, obj);
}
void n_ClearAllTimers(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* obj = vm.get_object(f);
    vm.finish(f);
    W(vm, f).clear_all_timers(self, obj);
}
void n_PauseTimer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool pause = vm.get_bool(f);
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    W(vm, f).pause_timer(self, pause, func, obj);
}
void n_IsTimerActive(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    if (r) put_bool(r, W(vm, f).is_timer_active(self, func, obj));
}
void n_GetTimerCount(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    if (r) put_float(r, W(vm, f).timer_count(self, func, obj));
}
void n_GetTimerRate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    if (r) put_float(r, W(vm, f).timer_rate(self, func, obj));
}

// Spawn(class, opt Owner, opt Tag, opt Location = self.Location,
//       opt Rotation = self.Rotation, opt ActorTemplate, opt bNoCollisionFail)
void n_Spawn(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    World& w = W(vm, f);
    Object* cls = vm.get_object(f);
    Object* owner = vm.get_object(f);
    Name tag = vm.get_name(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    if (!vm.last_parm_given()) loc = w.get_vec(self, "Location");
    Rot3 rot{};
    vm.get_struct(f, &rot, sizeof rot);
    if (!vm.last_parm_given()) rot = w.get_rot(self, "Rotation");
    Object* tmpl = vm.get_object(f);
    const bool anywhere = vm.get_bool(f);  // bNoCollisionFail
    vm.finish(f);
    std::string why;
    // UWorld::SpawnActor (PC 0x00c156a0) moves the place to free space (0x00c1574b..0x00c1578e) and gives up without it.
    bool room = true;
    if (!anywhere && cls && cls->kind == ObjKind::Class && w.linker().profile() == GameProfile::MirrorsEdge) {
        if (auto* shape = tmpl ? tmpl : static_cast<Class*>(cls)->cdo) room = actor_test_spot(w, shape, loc);
        if (!room) why = "no room";
    }
    Object* a = (room && cls && cls->kind == ObjKind::Class)
                    ? w.spawn(static_cast<Class*>(cls), owner, tag, loc, rot, tmpl, &why, w.get_object(self, "Instigator"), nullptr, anywhere)
                    : nullptr;
    if (!a) vm.log().push_back("Spawn " + (cls ? cls->path() : std::string("None")) + " failed: " + why);
    if (r) put_object(r, a);
}

void n_Destroy(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    bool ok = W(vm, f).destroy(self);
    if (r) put_bool(r, ok);
}

// Sleep(float Seconds): latent (native 256, PC 0x00ad6b40 -> 0x00eedb50,
// poll 0x00eedb70 / EPOLL_Sleep = 0x180). Done when LatentFloat drops strictly
// below 0.5 * dt.
void n_Sleep(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float seconds = vm.get_float(f);
    vm.finish(f);
    World& w = W(vm, f);
    const bool has_prop = w.prop_of(self, "LatentFloat") != nullptr;
    if (has_prop) w.set_float(self, "LatentFloat", seconds);
    float left = seconds;
    StateFrame& sf = vm.state_of(self);
    sf.latent_id = 384;  // EPOLL_Sleep (0x180)
    sf.latent = [&w, self, has_prop, left](float dt) mutable {
        if (has_prop) left = w.get_float(self, "LatentFloat");
        left -= dt;
        if (has_prop) w.set_float(self, "LatentFloat", left);
        return left < 0.5f * dt;
    };
}

// FinishAnim(AnimNodeSequence SeqNode): latent (native 261, PC 0x00ad6bb0 ->
// 0x00d02dd0, poll 0x00d02df0 / EPOLL_FinishAnim = 0x181). Unconditionally
// suspends the state frame until a subsequent poll sees LatentSeqNode == None
// or !LatentSeqNode.bPlaying, then clears LatentSeqNode and resumes.
void n_FinishAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* seq = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    const bool has_prop = w.prop_of(self, "LatentSeqNode") != nullptr;
    if (has_prop) w.set_object(self, "LatentSeqNode", seq);
    StateFrame& sf = vm.state_of(self);
    sf.latent_id = 385;  // EPOLL_FinishAnim (0x181)
    if (!has_prop) sf.latent_objects = {seq, nullptr};
    sf.latent = [&w, self, has_prop, seq](float) {
        Object* cur = has_prop ? w.get_object(self, "LatentSeqNode") : seq;
        if (cur && !(cur->flags & RF_PendingKill) && w.get_bool(cur, "bPlaying"))
            return false;
        if (has_prop) w.set_object(self, "LatentSeqNode", nullptr);
        return true;
    };
}

void n_GetWorldInfo(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, W(vm, f).world_info());
}

}  // namespace

void World::register_natives() {
    struct E { const char* path; NativeFn fn; };
    static const E table[] = {
        {"Engine.Actor.SetTimer", n_SetTimer},
        {"Engine.Actor.ClearTimer", n_ClearTimer},
        {"Engine.Actor.ClearAllTimers", n_ClearAllTimers},
        {"Engine.Actor.PauseTimer", n_PauseTimer},
        {"Engine.Actor.IsTimerActive", n_IsTimerActive},
        {"Engine.Actor.GetTimerCount", n_GetTimerCount},
        {"Engine.Actor.GetTimerRate", n_GetTimerRate},
        {"Engine.Actor.Spawn", n_Spawn},
        {"Engine.Actor.Destroy", n_Destroy},
        {"Engine.Actor.Sleep", n_Sleep},
        {"Engine.Actor.FinishAnim", n_FinishAnim},
        {"Engine.Engine.GetCurrentWorldInfo", n_GetWorldInfo},
        {"Engine.UIScene.GetWorldInfo", n_GetWorldInfo},
        {"Engine.SequenceObject.GetWorldInfo", n_GetWorldInfo},
        {"Engine.WorldInfo.GetWorldInfo", n_GetWorldInfo},
    };
    for (const E& e : table)
        if (!vm_.register_native(e.path, e.fn)) vm_.log().push_back(std::string("world native not found: ") + e.path);
}


bool World::level_associated(const Object* level) const {
    return level && !invisible_streamed_levels_.count(level) &&
           std::any_of(level_routes_.begin(), level_routes_.end(),
                       [level](const LevelRoute& route) { return route.level == level; });
}

void World::set_streamed_level_visible(Object* level, bool visible) {
    if (!level) return;
    if (visible) invisible_streamed_levels_.erase(level);
    else invisible_streamed_levels_.insert(level);
}

ObjectSet World::detach_level_objects(const ObjectSet& exports,
                                                        DepartureTimes* times) {
    if (exports.empty() || iterating_me_actors_ || !vm_.at_unload_safe_point()) return {};
    DepartureTimes unused;
    auto& spent = times ? *times : unused;
    auto removed = level_unload_candidates(exports);
    spent.lap(spent.candidates);
    release_level(removed, spent);
    // Destroyed may have added owned objects. Notify listeners while the
    // complete graph (including every property layout) is still accessible.
    ArrivalZone gc(ArrivalPhase::GC);
    removed = vm_.unload_objects(level_unload_candidates(std::move(removed)));
    props_.clear();
    for (auto& entry : prop_of_cache_) entry = {};
    vm_.invalidate_unload_caches();
    spent.lap(spent.vm);
    return removed;
}

void World::release_level(const ObjectSet& removed, DepartureTimes& times) {
    if (kismet_) kismet_->remove_level(removed);
    times.lap(times.kismet);
    actor_collision_remove(*this, removed);
    times.lap(times.collision);
    remove_level(removed);
    released_ = removed.size();
    times.lap(times.world);
}

void World::remove_level(const ObjectSet& removed) {
    ui_.remove(removed);
    clear_camera_preset_references(*this, removed);
    forget_streamed_levels(removed);
    if (particle_life_) particle_life_->remove(removed);
    if (decal_marks_) decal_marks_->remove(removed);
    if (sphinx_) {
        sphinx_->remove_level(removed);
        if (!sphinx_->active()) sphinx_.reset();
    }
    if (local_player_ && removed.count(local_player_->controller())) {
        // Detach, but keep reachable until Vm::unload_objects
        // expands the final removal set (including controller-owned subobjects like camera_).
        pending_unload_player_ = local_player_;
        local_player_ = nullptr;
    }
    // The owner can be freed/reused: a reload must validate fresh package refs.
    // forget_unloaded_objects repeats this on the final set.
    erase_keys(cooked_actor_refs_, removed);
    forget_pawn_movement(removed);
    erase_keys(volume_model_bounds_, removed);
    // The original tells no script when a level leaves. RemoveFromWorld
    // (0x00b85110) ends the physics of the actors and takes the controllers
    // off their list; Destroyed, LostChild, Detach and BaseChange are only
    // called for DestroyActor (0x00c14120) and SetBase, and neither it nor the
    // collection gets there. The Kismet event of a destroyed actor starts in
    // DestroyActor too.
    for (Object* a : actors_) {
        if (!removed.count(a)) continue;
        // Unloading is an engine lifetime operation, including bStatic/bNoDelete.
        set_bool(a, "bDeleteMe", true);
        clear_all_timers(a, nullptr);
        // Its components leave the world with it, as for a destroyed actor:
        // one can be read until the collection. One that stays is a holder,
        // below.
        const Property* p = prop_of(a, "Components");
        const Property* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
        if (!a->props || !inner || prop_element_stride(inner) != int32_t(sizeof(Object*))) continue;
        const auto& list = *reinterpret_cast<const ScriptArray*>(a->props + p->offset);
        for (int32_t i = 0; i < list.num; ++i) {
            Object* component = static_cast<Object**>(list.data)[i];
            if (component && removed.count(component)) detach_component(nullptr, component);
        }
    }
    // Every other tie among what leaves together stays, nothing reads it
    // again. A survivor with a tie to it is a holder.
    if (lk_.uses_index()) {
        std::vector<Object*> holders;
        lk_.for_each_holder([&](Object* o) { if (!removed.count(o)) holders.push_back(o); });
        for (Object* o : holders) let_go(o, removed);
    }
    if (!lk_.uses_index() || lk_.collector() == Collector::Check) {
        const auto look = [&](Object* o) {
            if (o && !removed.count(o) && let_go(o, removed) && lk_.uses_index()) lk_.report_unlisted(o, "tie");
        };
        for (Object* o : lk_.objects()) look(o);
        vm_.for_each_created([&](Object& o) { look(&o); });
    }
    prune_level_objects(removed);
}

bool World::let_go(Object* o, const ObjectSet& removed) {
    if (!o->props || !o->cls) return false;
    bool tied = false;
    if (o->is_a(lk_.find_class("Engine.ActorComponent"))) {
        Object* owner = get_object(o, "Owner");
        if (!owner || !removed.count(owner)) return false;
        Property* p = prop_of(owner, "Components");
        if (!p || p->pk != PropKind::Array || !owner->props) return false;
        const auto& list = *reinterpret_cast<const ScriptArray*>(owner->props + p->offset);
        auto** items = static_cast<Object**>(list.data);
        if (list.num <= 0 || std::find(items, items + list.num, o) == items + list.num) return false;
        animtree_reset_component(*this, o);
        detach_component(nullptr, o);
        return true;
    }
    if (!o->is_a(actor_class_)) return false;
    if (Object* base = get_object(o, "Base"); base && removed.count(base)) {
        set_object(o, "Base", nullptr);
        tied = true;
    }
    // Only the ties that the other side confirms: the collection clears the
    // slot of any other reference and leaves the length of the list.
    const auto drop = [&](const char* field, const char* back) {
        Property* p = prop_of(o, field);
        const Property* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
        if (!inner || prop_element_stride(inner) != int32_t(sizeof(Object*))) return;
        auto& list = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
        if (list.num <= 0) return;
        auto** items = static_cast<Object**>(list.data);
        auto** end = std::remove_if(items, items + list.num, [&](Object* item) {
            return item && removed.count(item) && get_object(item, back) == o;
        });
        if (end == items + list.num) return;
        array_resize(list, int32_t(end - items), sizeof(Object*));
        tied = true;
    };
    drop("Attached", "Base");
    drop("Components", "Owner");
    return tied;
}

void World::forget_streamed_levels(const ObjectSet& removed) {
    for (auto it = invisible_streamed_levels_.begin(); it != invisible_streamed_levels_.end();)
        if (removed.count(*it)) it = invisible_streamed_levels_.erase(it);
        else ++it;
}

void World::mesh_swapped(Object* actor, Object* component, Object* before, Object* now) {
    auto it = std::find_if(mesh_swaps_.begin(), mesh_swaps_.end(),
                           [&](const MeshSwap& s) { return s.component == component; });
    if (it == mesh_swaps_.end()) mesh_swaps_.push_back({actor, component, before, now});
    else it->mesh = now;
    ++mesh_swap_revision_;
}

void World::forget_unloaded_objects(const ObjectSet& removed) {
    if (vm_.me_state) {
        vm_.me_state->rigid_bodies.remove(removed);
        vm_.me_state->force_fields.clear();  // its list names actors
    }
    if (!mesh_swaps_.empty()) {
        const auto gone = std::remove_if(mesh_swaps_.begin(), mesh_swaps_.end(), [&](const MeshSwap& s) {
            return removed.count(s.actor) || removed.count(s.component) || removed.count(s.mesh);
        });
        if (gone != mesh_swaps_.end()) {
            mesh_swaps_.erase(gone, mesh_swaps_.end());
            ++mesh_swap_revision_;
        }
    }
    // The final set, while the property storage is still valid. It holds what
    // release_level had, so the same size is the same set.
    const bool released = std::exchange(released_, 0) == removed.size();
    if (sphinx_) sphinx_->forget_packages(removed);
    if (template_copies_) template_copies_->forget();
    if (!released) {
        ui_.remove(removed);
        if (particle_life_) particle_life_->remove(removed);
        if (decal_marks_) decal_marks_->remove(removed);
        if (sphinx_) {
            sphinx_->remove_level(removed);
            if (!sphinx_->active()) sphinx_.reset();
        }
        clear_camera_preset_references(*this, removed);
        if (kismet_) kismet_->remove_level(removed);
        actor_collision_forget_objects(*this, removed);
        erase_keys(cooked_actor_refs_, removed);
        erase_keys(volume_model_bounds_, removed);
        forget_streamed_levels(removed);
        prune_level_objects(removed);
    } else {
        actor_collision_leave(*this, removed);
    }
    kynapse_remove_objects(removed);
    gfx_forget_objects(removed);
    audio_remove_level(*this, removed);
#if ME_HOST_CHECKS
    aim_pose_check.leave(removed);
#endif
    animtree_remove_level(*this, removed);
    forget_movement_objects(removed);
    if (removed.count(world_info_)) world_info_ = nullptr;
    if (removed.count(game_engine_)) game_engine_ = nullptr;
    if (pending_unload_player_) {
        pending_unload_player_->forget_unloaded_objects(removed);
        pending_unload_player_ = nullptr;
    }
    if (local_player_ && local_player_->forget_unloaded_objects(removed)) local_player_ = nullptr;
}

void World::prune_level_objects(const ObjectSet& removed) {
    if (vm_.me_state) {
        me_unlink_navigation(*this, removed);
        vm_.me_state->runner_vision.remove(removed);
        vm_.me_state->character_lights.remove(removed);
        vm_.me_state->scene_lamps.remove(removed);
        vm_.me_state->material_params.remove(removed);
        if (removed.count(vm_.me_state->last_movement_trace_actor))
            vm_.me_state->last_movement_trace_actor = nullptr;
    }
    erase_keys(melee_activations_, removed);
    erase_keys(turret_fire_states_, removed);
    erase_keys(weapon_hit_rumble_damage_, removed);
    for (auto it = spawned_controllers_.begin(); it != spawned_controllers_.end(); ) {
        if (removed.count(it->first) || removed.count(it->second)) it = spawned_controllers_.erase(it);
        else ++it;
    }
    for (auto it = skeletal_attachments_.begin(); it != skeletal_attachments_.end(); ) {
        const auto current = it++;
        if (removed.count(current->first) || removed.count(current->second.parent))
            set_skeletal_attachment(current->first, nullptr);
    }
    for (auto& route : level_routes_)
        for (Object*& a : route.actors) if (removed.count(a)) a = nullptr;
    level_routes_.erase(std::remove_if(level_routes_.begin(), level_routes_.end(),
        [&](const LevelRoute& route) { return removed.count(route.level); }), level_routes_.end());
    actor_class_slots_.clear();
    ++actor_list_revision_;
    if (particle_life_) particle_life_->actor_moved(nullptr, actor_list_revision_);
    const auto leaves = [&](Object* a) { return removed.count(a) != 0; };
    actors_.erase(std::remove_if(actors_.begin(), actors_.end(), leaves), actors_.end());
    ended_.erase(std::remove_if(ended_.begin(), ended_.end(), leaves), ended_.end());
    if (controllers_revision_ + 1 == actor_list_revision_) {
        controllers_.erase(std::remove_if(controllers_.begin(), controllers_.end(), leaves), controllers_.end());
        controllers_revision_ = actor_list_revision_;
    }
    actor_classes_.clear();
    tick_class_bindings_.fill({});
    tick_list_.clear();
    tick_awake_.clear();
    tick_moves_.clear();
}

}  // namespace amr
