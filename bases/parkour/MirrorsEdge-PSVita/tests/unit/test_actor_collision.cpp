// Synthetic tests for actor-to-actor collision: the cylinder/box primitives,
// the touch pass and its Touch/UnTouch/PostTouch events, the Touching arrays,
// the volume pass (ActorEnteredVolume/ActorLeavingVolume/PhysicsVolumeChange),
// the blocking-actor sweep and the actor part of Trace/TraceActors.
// Packages are hand-built (tests/unit/pkg_builder.h); no game data is read.
#include <algorithm>
#include <random>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/particle_source.h"
#include "core/perf.h"
#include "core/props.h"
#include "core/template_copy.h"
#include "tree_text.h"
#include "core/vm.h"
#include "core/world.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

constexpr uint64_t PARM = CPF_Parm;
constexpr uint64_t OPT = CPF_Parm | CPF_OptionalParm;
constexpr uint64_t RET = CPF_Parm | CPF_OutParm | CPF_ReturnParm;
constexpr uint64_t CDO_FLAG = 0x0000000000000200ull;

struct PropSpec {
    const char* name;
    int32_t cls;
    uint64_t flags = 0;
    int32_t ref = 0;
};
struct FnSpec {
    const char* name;
    std::vector<PropSpec> params;
};

void patch_i32(Bytes& c, size_t at, int32_t v) {
    c.b[at] = uint8_t(v >> 24);
    c.b[at + 1] = uint8_t(v >> 16);
    c.b[at + 2] = uint8_t(v >> 8);
    c.b[at + 3] = uint8_t(v);
}

struct Pkg {
    PkgBuilder b;
    int32_t class_cls, fn_cls, struct_cls, intp, floatp, boolp, namep, objp, classp, structp,
        arrp, bytep, compp;
    std::map<std::string, int32_t> package_imports;

    int32_t package(const char* name) {
        auto it = package_imports.find(name);
        if (it != package_imports.end()) return it->second;
        int32_t i = b.import(name, "Package", 0, name);
        package_imports[name] = i;
        return i;
    }
    Pkg() {
        const int32_t core = package("Core");
        class_cls = b.import("Core", "Class", core, "Class");
        fn_cls = b.import("Core", "Class", core, "Function");
        struct_cls = b.import("Core", "Class", core, "ScriptStruct");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        objp = b.import("Core", "Class", core, "ObjectProperty");
        classp = b.import("Core", "Class", core, "ClassProperty");
        structp = b.import("Core", "Class", core, "StructProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");
        bytep = b.import("Core", "Class", core, "ByteProperty");
        compp = b.import("Core", "Class", core, "ComponentProperty");
    }
    int ref_slots(int32_t cls) const {
        if (cls == classp) return 2;
        if (cls == objp || cls == structp || cls == arrp || cls == compp || cls == bytep) return 1;
        return 0;
    }
    int32_t imp(const char* pkg, const char* cls, const char* name) {
        return b.import(pkg, cls, package(pkg), name);
    }
    int32_t new_export(int32_t cls, int32_t outer, const char* name, uint64_t flags = 0) {
        return b.add_export(cls, 0, outer, name, flags);
    }
    int32_t write_prop(int32_t p, int32_t cls, uint64_t flags, int32_t ref = 0) {
        Bytes& c = b.body(p);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0).i32(1).u64(flags);
        if (ref_slots(cls) >= 1) c.i32(ref);
        if (ref_slots(cls) >= 2) c.i32(0);
        return p;
    }
    int32_t add_prop(int32_t outer, const char* name, int32_t cls, uint64_t flags = 0,
                     int32_t ref = 0) {
        return write_prop(new_export(cls, outer, name), cls, flags, ref);
    }
    void patch_next(int32_t p, int32_t next) { patch_i32(b.body(p), 16, next); }
    static int32_t read_i32(const Bytes& c, size_t at) {
        return int32_t((uint32_t(c.b[at]) << 24) | (uint32_t(c.b[at + 1]) << 16) |
                       (uint32_t(c.b[at + 2]) << 8) | uint32_t(c.b[at + 3]));
    }
    void append_field(int32_t cls, int32_t field) {
        Bytes& c = b.body(cls);
        int32_t head = read_i32(c, 12);
        if (!head) {
            patch_i32(c, 12, field);
            return;
        }
        for (int guard = 0; guard < 10000; ++guard) {
            Bytes& body = b.body(head);
            int32_t next = read_i32(body, 16);
            if (!next) {
                patch_i32(body, 16, field);
                return;
            }
            head = next;
        }
    }
    int32_t add_fn(int32_t outer, const FnSpec& f) {
        int32_t fn = new_export(fn_cls, outer, f.name);
        std::vector<int32_t> ps;
        for (const PropSpec& s : f.params)
            ps.push_back(add_prop(fn, s.name, s.cls, s.flags, s.ref));
        for (size_t i = 0; i + 1 < ps.size(); ++i) patch_next(ps[i], ps[i + 1]);
        Bytes& c = b.body(fn);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        c.i32(ps.empty() ? 0 : ps[0]);
        c.i32(0).i32(0);
        c.u16(0).u8(0).u32(FUNC_Native | FUNC_Final | FUNC_Event);
        return fn;
    }
    int32_t add_struct(const char* name, const std::vector<int32_t>& field_classes) {
        int32_t s = new_export(struct_cls, 0, name);
        std::vector<int32_t> fields;
        for (size_t i = 0; i < field_classes.size(); ++i)
            fields.push_back(add_prop(s, ("F" + std::to_string(i)).c_str(), field_classes[i]));
        for (size_t i = 0; i + 1 < fields.size(); ++i) patch_next(fields[i], fields[i + 1]);
        Bytes& c = b.body(s);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        c.i32(fields.empty() ? 0 : fields[0]);
        c.i32(0).i32(0);
        c.u32(0);
        b.put_name(c, "None");
        return s;
    }
    int32_t add_actor_export(int32_t cls, const char* name) {
        int32_t o = new_export(cls, 0, name);
        Bytes& c = b.body(o);
        b.put_name(c, "None");
        return o;
    }
    int32_t add_class(const char* name, int32_t super, const std::vector<PropSpec>& props,
                      const std::vector<FnSpec>& funcs) {
        int32_t cls = new_export(class_cls, 0, name);
        int32_t cdo = new_export(cls, 0, (std::string("Default__") + name).c_str(), CDO_FLAG);
        std::vector<int32_t> chain;
        for (const PropSpec& s : props) chain.push_back(add_prop(cls, s.name, s.cls, s.flags, s.ref));
        for (const FnSpec& f : funcs) chain.push_back(add_fn(cls, f));
        for (size_t i = 0; i + 1 < chain.size(); ++i) patch_next(chain[i], chain[i + 1]);
        Bytes& c = b.body(cls);
        c.i32(0).i32(super).i32(0).i32(chain.empty() ? 0 : chain[0]).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
        c.u32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        b.put_name(c, "None");
        c.i32(cdo);
        Bytes& d = b.body(cdo);
        d.i32(0);
        b.put_name(d, "None");
        return cls;
    }
};

// Event probes: one counter per event and the last Other argument.
int g_touch = 0, g_untouch = 0, g_post_touch = 0, g_bump = 0;
int g_entered = 0, g_left = 0, g_physics_change = 0;
Object* g_last_other = nullptr;
Object* g_last_volume = nullptr;
Object* g_move_on_touch = nullptr;
// Optional event log and Touch hook for the mode comparison tests.
std::vector<std::string>* g_events = nullptr;
std::function<void(Object* self, Object* other)> g_touch_hook;

void log_event(const char* what, Object* self, Object* other) {
    if (!g_events) return;
    g_events->push_back(std::string(what) + " " + (self ? names().str(self->name) : "-") + " " +
                        (other ? names().str(other->name) : "-"));
}

void n_veto(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    g_last_other = vm.get_object(f);
    vm.finish(f);
    vm.world->set_vec(self, "Location", {123.f, 0.f, 0.f});
    if (result) put_bool(result, true);
}

void n_touch(Vm& vm, Frame& f, Object* self, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.get_object(f);
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_touch;
    log_event("touch", self, g_last_other);
    if (g_touch_hook) g_touch_hook(self, g_last_other);
    if (g_move_on_touch && self->name == names().make("Trigger_0")) {
        vm.world->set_vec(g_move_on_touch, "Location", Vec3{520.f, 0.f, 78.f});
        g_move_on_touch = nullptr;
    }
}
void n_untouch(Vm& vm, Frame& f, Object* self, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.get_object(f);
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_untouch;
    log_event("untouch", self, g_last_other);
}
void n_post_touch(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);
    vm.finish(f);
    ++g_post_touch;
}
void n_bump(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);
    vm.get_object(f);
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_bump;
}
void n_entered(Vm& vm, Frame& f, Object* self, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.finish(f);
    ++g_entered;
    log_event("entered", self, g_last_other);
    if (g_touch_hook) g_touch_hook(self, g_last_other);
}
void n_left(Vm& vm, Frame& f, Object* self, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.finish(f);
    ++g_left;
    log_event("left", self, g_last_other);
}
void n_physics_change(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_last_volume = vm.get_object(f);
    vm.finish(f);
    ++g_physics_change;
}

struct Synth {
    Pkg eng, level;
    int32_t vec = 0, rot = 0;
    int32_t actor = 0, pawn = 0, trigger = 0, volume = 0, trigger_volume = 0, physics_volume = 0,
            cylinder = 0, brush = 0, interp_actor = 0, kactor = 0, kasset = 0,
            pawns_only_trigger = 0, streaming_volume = 0;
    int32_t touch_inner = 0;
    int32_t level_pawn = 0, level_trigger = 0, level_volume = 0, level_physics = 0,
            level_blocker = 0, level_info = 0, level_brush_trigger = 0,
            level_pawns_only_trigger = 0, level_brush_stream = 0, level_interp_actor = 0,
            level_kactor = 0, level_kasset = 0;

    explicit Synth(bool bare = false, bool scaled = false) {
        const int32_t core_obj = eng.imp("Core", "Class", "Object");
        vec = eng.add_struct("Vector", {eng.floatp, eng.floatp, eng.floatp});
        rot = eng.add_struct("Rotator", {eng.intp, eng.intp, eng.intp});
        touch_inner = eng.add_prop(0, "TouchingInner", eng.objp);
        std::vector<PropSpec> fields{
                {"Location", eng.structp, 0, vec},
                {"Rotation", eng.structp, 0, rot},
                {"Velocity", eng.structp, 0, vec},
                {"Acceleration", eng.structp, 0, vec},
                {"Physics", eng.bytep},
                {"GroundSpeed", eng.floatp},
                {"AccelRate", eng.floatp},
                {"MaxStepHeight", eng.floatp},
                {"WalkableFloorZ", eng.floatp},
                {"Health", eng.floatp},
                {"LifeSpan", eng.floatp},
                {"bDeleteMe", eng.boolp},
                {"bStatic", eng.boolp},
                {"bNoDelete", eng.boolp},
                {"bCollideActors", eng.boolp},
                {"bBlockActors", eng.boolp},
                {"bProjTarget", eng.boolp},
                {"bWorldGeometry", eng.boolp},
                {"bIgnoreForAITraces", eng.boolp},
                {"bHidden", eng.boolp},
                {"Touching", eng.arrp, 0, touch_inner},
                {"CollisionComponent", eng.compp},
                {"CollisionRadius", eng.floatp},
                {"CollisionHeight", eng.floatp},
                {"PhysicsVolume", eng.objp},
                {"Brush", eng.objp},
                {"Controller", eng.objp},
                {"Player", eng.objp},
                {"Floor", eng.structp, 0, vec},
                {"Base", eng.objp},
            };
        if (scaled) {
            fields.push_back({"PrePivot", eng.structp, 0, vec});
            fields.push_back({"DrawScale", eng.floatp});
            fields.push_back({"DrawScale3D", eng.structp, 0, vec});
        }
        if (bare) fields.erase(std::remove_if(fields.begin(), fields.end(), [](const PropSpec& x) {
            std::string n = x.name; return n == "CollisionRadius" || n == "CollisionHeight" || n == "Brush"; }), fields.end());
        actor = eng.add_class("Actor", core_obj, fields,
            {
                {"EncroachingOn", {{"Other", eng.objp, PARM}, {"ReturnValue", eng.boolp, RET}}},
                {"Touch", {{"Other", eng.objp, PARM}, {"OtherComp", eng.compp, PARM},
                           {"HitLocation", eng.structp, PARM, vec}, {"HitNormal", eng.structp, PARM, vec}}},
                {"UnTouch", {{"Other", eng.objp, PARM}, {"OtherComp", eng.compp, PARM},
                             {"HitLocation", eng.structp, PARM, vec}, {"HitNormal", eng.structp, PARM, vec}}},
                {"PostTouch", {{"Other", eng.objp, PARM}}},
                {"Bump", {{"Other", eng.objp, PARM}, {"OtherComp", eng.compp, PARM},
                          {"HitNormal", eng.structp, PARM, vec}}},
                {"HitWall", {{"HitNormal", eng.structp, PARM, vec}, {"Wall", eng.objp, PARM},
                             {"WallComp", eng.compp, PARM}}},
                {"Landed", {{"HitNormal", eng.structp, PARM, vec}, {"FloorActor", eng.objp, PARM}}},
                {"PhysicsVolumeChange", {{"NewVolume", eng.objp, PARM}}},
            });
        // The Touching array's inner property is declared above.
        pawn = eng.add_class("Pawn", actor, {}, {});
        trigger = eng.add_class("Trigger", actor, {}, {});
        const int32_t td_pawn = eng.add_class("TdPawn", pawn, {{"ActorCylinderComponent", eng.compp}}, {});
        eng.add_class("TdPlayerPawn", td_pawn, {}, {});
        eng.add_class("TdBotPawn", td_pawn, {}, {});
        if (bare) {
            eng.add_class("Sized", actor, {{"CollisionRadius", eng.floatp}, {"CollisionHeight", eng.floatp}}, {});
            eng.add_class("StaticMeshComponent", core_obj, {{"StaticMesh", eng.objp}}, {});
            eng.add_class("BoxComponent", core_obj, {{"BoxExtent", eng.structp, 0, vec}}, {});
            eng.add_class("SkeletalMeshComponent", core_obj, {{"X", eng.floatp}}, {});
        }
        volume = eng.add_class("Volume", actor, bare ? std::vector<PropSpec>{{"Brush", eng.objp}} : std::vector<PropSpec>{},
                               {{"ActorEnteredVolume", {{"Other", eng.objp, PARM}}},
                                {"ActorLeavingVolume", {{"Other", eng.objp, PARM}}}});
        trigger_volume = eng.add_class("TriggerVolume", volume, {}, {});
        physics_volume = eng.add_class("PhysicsVolume", volume, {{"bPhysicsOnContact", eng.boolp}}, {});
        cylinder = eng.add_class("CylinderComponent", core_obj,
                                 {{"CollisionRadius", eng.floatp}, {"CollisionHeight", eng.floatp}},
                                 {});
        eng.add_class("FlaggedCylinder", cylinder,
                      {{"BlockZeroExtent", eng.boolp}, {"BlockNonZeroExtent", eng.boolp}}, {});
        brush = eng.add_class("BrushComponent", core_obj, {{"Brush", eng.objp}}, {});
        interp_actor = eng.add_class("InterpActor", actor, {}, {});
        kactor = eng.add_class("KActor", actor, {}, {});
        kasset = eng.add_class("KAsset", actor, {}, {});
        pawns_only_trigger = eng.add_class("Trigger_PawnsOnly", trigger, {}, {});
        streaming_volume = eng.add_class("LevelStreamingVolume", volume, {}, {});
        eng.add_class("Controller", actor, {}, {});
        eng.add_class("WorldInfo", actor, {}, {});

        const int32_t eng_actor = level.imp("Engine", "Class", "Actor");
        const int32_t eng_pawn = level.imp("Engine", "Class", "Pawn");
        const int32_t eng_trigger = level.imp("Engine", "Class", "Trigger");
        const int32_t eng_volume = level.imp("Engine", "Class", "Volume");
        const int32_t eng_tv = level.imp("Engine", "Class", "TriggerVolume");
        const int32_t eng_pv = level.imp("Engine", "Class", "PhysicsVolume");
        const int32_t eng_wi = level.imp("Engine", "Class", "WorldInfo");
        (void)eng_actor;
        (void)eng_volume;
        level.add_class("Level", level.imp("Core", "Class", "Object"), {}, {});
        level_pawn = level.add_actor_export(eng_pawn, "ThePawn");
        level_trigger = level.add_actor_export(eng_trigger, "Trigger_0");
        level_volume = level.add_actor_export(eng_tv, "TriggerVolume_0");
        level_physics = level.add_actor_export(eng_pv, "PhysicsVolume_0");
        level_blocker = level.add_actor_export(eng_pawn, "Blocker");
        level_info = level.add_actor_export(eng_wi, "WorldInfo_0");
        level_brush_trigger =
            level.add_actor_export(eng_trigger, "BrushTrigger_0");
        level_pawns_only_trigger = level.add_actor_export(
            level.imp("Engine", "Class", "Trigger_PawnsOnly"), "PawnsOnlyTrigger_0");
        level_brush_stream = level.add_actor_export(
            level.imp("Engine", "Class", "LevelStreamingVolume"), "BrushStreaming_0");
        level_interp_actor =
            level.add_actor_export(level.imp("Engine", "Class", "InterpActor"), "InterpActor_0");
        level_kactor =
            level.add_actor_export(level.imp("Engine", "Class", "KActor"), "KActor_0");
        level_kasset =
            level.add_actor_export(level.imp("Engine", "Class", "KAsset"), "KAsset_0");
        const int32_t model = level.add_class("Model", level.imp("Core", "Class", "Object"), {}, {});
        const int32_t brush = level.new_export(model, 0, "TestBrush");
        Bytes& bounds = level.b.body(brush);
        bounds.i32(0);
        level.b.put_name(bounds, "None");
        bounds.f32(128.f).f32(0.f).f32(0.f);      // center relative to the actor
        bounds.f32(160.f).f32(64.f).f32(100.f);   // box half-extents
        bounds.f32(220.f);                        // sphere radius
    }
};

void put_float(Object* o, const char* name, float v);
void put_bool(Object* o, const char* name, bool v);
void put_vec(Object* o, const char* name, const Vec3& v);

struct Fixture {
    Synth s;
    Linker lk;
    Vm vm{lk};
    std::unique_ptr<World> world;
    InstanceStats inst;
    bool ok = false;

    explicit Fixture(bool bare = false, bool scaled = false) : s(bare, scaled) {
        lk.add_package(Package::load("Engine", s.eng.b.build(), nullptr));
        lk.add_package(Package::load("Chapter1_L1_P", s.level.b.build(), nullptr));
        lk.link();
        for (const std::string& e : lk.errors()) std::printf("    linker: %s\n", e.c_str());
        instantiate_all(lk, &inst);
        vm.register_core_natives();
        world = std::make_unique<World>(lk, vm);
        world->register_natives();
        register_engine_actor_natives(vm, *world);
        vm.register_native("Engine.Actor.EncroachingOn", n_veto);
        vm.register_native("Engine.Actor.Touch", n_touch);
        vm.register_native("Engine.Actor.UnTouch", n_untouch);
        vm.register_native("Engine.Actor.PostTouch", n_post_touch);
        vm.register_native("Engine.Actor.Bump", n_bump);
        vm.register_native("Engine.Volume.ActorEnteredVolume", n_entered);
        vm.register_native("Engine.Volume.ActorLeavingVolume", n_left);
        vm.register_native("Engine.Actor.PhysicsVolumeChange", n_physics_change);
        std::vector<std::string> levels{"Chapter1_L1_P"};
        std::string err;
        ok = world->adopt_levels(levels, &err) && lk.find_class("Engine.Pawn") != nullptr;
        if (!ok) std::printf("    adopt: %s\n", err.c_str());

        actor_collision_reset();
        actor_collision_bind(lk);
    }
    Object* by_name(const char* name) {
        const Name wanted = names().make(name);
        for (Object* a : world->actors())
            if (a && a->name == wanted) return a;
        return nullptr;
    }
    Object* component(Object* owner, float radius, float height, const char* cls = "Engine.CylinderComponent") {
        Class* c = lk.find_class(cls);
        Object* comp = vm.new_object(c, owner, names().make("TestCylinder"));
        put_float(comp, "CollisionRadius", radius);
        put_float(comp, "CollisionHeight", height);
        Property* p = owner->cls->find_prop(names().make("CollisionComponent"));
        if (p) std::memcpy(owner->props + p->offset, &comp, sizeof comp);
        return comp;
    }
};

void put_float(Object* o, const char* name, float v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Float) std::memcpy(o->props + p->offset, &v, 4);
}
void put_bool(Object* o, const char* name, bool v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
void put_vec(Object* o, const char* name, const Vec3& v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Struct) std::memcpy(o->props + p->offset, &v, 12);
}
Vec3 get_vec(Object* o, const char* name) {
    Vec3 v{};
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Struct) std::memcpy(&v, o->props + p->offset, 12);
    return v;
}
int array_count(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (!p || p->pk != PropKind::Array) return -1;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset)->num;
}

void reset_counters() {
    g_touch = g_untouch = g_post_touch = g_bump = 0;
    g_entered = g_left = g_physics_change = 0;
    g_last_other = nullptr;
    g_last_volume = nullptr;
    g_move_on_touch = nullptr;
    g_events = nullptr;
    g_touch_hook = nullptr;
}

}  // namespace

TEST(actor_shape_cylinder_and_overlap) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    CHECK(pawn && trigger);
    if (!pawn || !trigger) return;
    f.component(pawn, 34.f, 78.f);
    f.component(trigger, 100.f, 40.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(trigger, "Location", Vec3{100.f, 0.f, 78.f});
    const ActorShape ps = actor_shape(*f.world, pawn);
    const ActorShape ts = actor_shape(*f.world, trigger);
    CHECK(ps.kind == ActorShape::Kind::Cylinder);
    CHECK(ts.kind == ActorShape::Kind::Cylinder);
    CHECK_NEAR(ps.half_extent.x, 34.0, 1e-3);
    CHECK_NEAR(ts.half_extent.z, 40.0, 1e-3);
    CHECK(shapes_overlap(ps, ts));
    put_vec(trigger, "Location", Vec3{200.f, 0.f, 78.f});
    CHECK(!shapes_overlap(ps, actor_shape(*f.world, trigger)));
}

TEST(actor_touch_pass_fires_touch_and_untouch) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    CHECK(pawn && trigger);
    if (!pawn || !trigger) return;
    reset_counters();
    f.component(pawn, 34.f, 78.f);
    f.component(trigger, 100.f, 40.f);
    put_bool(pawn, "bCollideActors", true);
    put_bool(trigger, "bCollideActors", true);
    put_bool(trigger, "bBlockActors", false);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(trigger, "Location", Vec3{50.f, 0.f, 78.f});
    // The Touching array needs an ObjectProperty inner; the test package has
    // none, so the pass still sends the events and the array stays empty.
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_touch, 2);  // the trigger's Touch and the pawn's
    CHECK_EQ(g_post_touch, 1);
    CHECK(g_last_other == trigger);
    CHECK_EQ(array_count(pawn, "Touching"), 1);
    CHECK_EQ(array_count(trigger, "Touching"), 1);
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_touch, 2);  // no repeat while the pair stays overlapped
    put_vec(trigger, "Location", Vec3{1000.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_untouch, 2);
    CHECK_EQ(g_touch, 2);
    CHECK_EQ(array_count(pawn, "Touching"), 0);
    CHECK_EQ(array_count(trigger, "Touching"), 0);
}

// The corner of the box around the two circles is outside both.
TEST(actor_touch_of_two_cylinders_is_round_in_mirrors_edge) {
    for (const bool edge : {false, true}) {
        Fixture f;
        CHECK(f.ok);
        if (!f.ok) return;
        Object* pawn = f.by_name("ThePawn");
        Object* trigger = f.by_name("Trigger_0");
        CHECK(pawn && trigger);
        if (!pawn || !trigger) return;
        if (edge) {
            auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
            summary.version = 536;
            summary.licensee = 43;
        }
        CHECK((f.lk.profile() == GameProfile::MirrorsEdge) == edge);
        reset_counters();
        f.component(pawn, 30.f, 78.f);
        f.component(trigger, 256.f, 40.f);
        put_bool(pawn, "bCollideActors", true);
        put_bool(trigger, "bCollideActors", true);
        put_bool(trigger, "bBlockActors", false);
        put_vec(trigger, "Location", Vec3{0.f, 0.f, 78.f});
        const auto at = [&](float x, float y, float z) {
            put_vec(pawn, "Location", Vec3{x, y, z});
            tick_actor_collision(*f.world, pawn);
            return array_count(pawn, "Touching") == 1;
        };
        CHECK(at(268.f, 180.f, 78.f) == !edge);  // 323 from the axis, 286 is a touch
        CHECK_EQ(g_touch, edge ? 0 : 2);
        CHECK(at(226.f, 162.f, 78.f));           // 278
        CHECK_EQ(g_touch, 2);
        CHECK(at(268.f, 180.f, 78.f) == !edge);  // and it ends in the round too
        CHECK_EQ(g_untouch, edge ? 2 : 0);
        CHECK(at(285.f, 0.f, 78.f));
        CHECK(!at(287.f, 0.f, 78.f));
        CHECK(at(0.f, 0.f, 195.f));
        CHECK(!at(0.f, 0.f, 197.f));
        // One move enters two triggers: the first on its way is touched first, whatever the list says.
        Object* second = f.by_name("BrushTrigger_0");
        CHECK(second);
        if (!second) return;
        f.component(second, 100.f, 40.f);
        put_bool(second, "bCollideActors", true);
        put_bool(second, "bBlockActors", false);
        for (const bool reverse : {false, true}) {
            put_vec(trigger, "Location", Vec3{reverse ? 400.f : 0.f, 0.f, 78.f});
            put_vec(second, "Location", Vec3{200.f, 0.f, 78.f});
            CHECK(!at(-600.f, 0.f, 78.f));
            const Vec3 from{-600.f, 0.f, 78.f}, step{800.f, 0.f, 0.f};
            set_pawn_use_desired_speed(pawn, false);  // creates the record of the pawn
            const_cast<PawnMovementInfo&>(pawn_movement_info(pawn)).moves = {{from, step, 1.f, 30.f, 78.f}};
            put_vec(pawn, "Location", Vec3{200.f, 0.f, 78.f});
            tick_actor_collision(*f.world, pawn);
            Property* list = pawn->cls->find_prop(names().make("Touching"));
            const auto* touching = reinterpret_cast<const ScriptArray*>(pawn->props + list->offset);
            CHECK_EQ(touching->num, 2);
            if (edge) CHECK(static_cast<Object**>(touching->data)[0] == (reverse ? second : trigger));
            clear_pawn_moves(pawn);
        }
    }
}

TEST(actor_touch_rejects_non_colliding_actor) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    CHECK(pawn && trigger);
    if (!pawn || !trigger) return;
    reset_counters();
    f.component(pawn, 34.f, 78.f);
    f.component(trigger, 100.f, 40.f);
    put_bool(pawn, "bCollideActors", true);
    put_bool(trigger, "bCollideActors", false);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(trigger, "Location", Vec3{0.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_touch, 0);
    actor_refresh_destination_touches(*f.world, pawn);
    CHECK_EQ(g_touch, 0);
    put_bool(trigger, "bCollideActors", true);
    put_bool(trigger, "bBlockActors", false);
    actor_refresh_destination_touches(*f.world, pawn);
    CHECK_EQ(g_touch, 2);
    put_bool(trigger, "bCollideActors", false);
    actor_refresh_destination_touches(*f.world, pawn);
    CHECK_EQ(g_untouch, 2);
}

TEST(actor_contacts_snapshot_and_departure_follow_object_order) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    auto* a = f.by_name("Trigger_0");
    auto* b = f.by_name("BrushTrigger_0");
    auto* va = f.by_name("TriggerVolume_0");
    auto* vb = f.by_name("PhysicsVolume_0");
    if (!pawn || !a || !b || !va || !vb) throw std::runtime_error("missing contact fixture");
    if (b->id < a->id) std::swap(a, b);
    if (vb->id < va->id) std::swap(va, vb);
    auto* first = w.spawn(a->cls, nullptr, {}, {9000, 0, 78}, {}, nullptr, nullptr);
    auto* second = w.spawn(a->cls, nullptr, {}, {9200, 0, 78}, {}, nullptr, nullptr);
    if (!first || !second) throw std::runtime_error("missing dynamic contact");
    CHECK(f.vm.object_order(b) < f.vm.object_order(first));
    CHECK(f.vm.object_order(first) < f.vm.object_order(second));
    const std::vector<Object*> touches{a, b, first, second}, volumes{va, vb};
    restore_actor_contacts(w, pawn, {{second, first, b, a}, {vb, va}, nullptr});
    const auto saved = actor_contacts(w, pawn);
    CHECK(saved.touching == touches);
    CHECK(saved.volumes == volumes);
    std::vector<std::string> log, expected;
    for (auto* object : touches) {
        expected.push_back("untouch " + names().str(object->name) + " ThePawn");
        expected.push_back("untouch ThePawn " + names().str(object->name));
    }
    for (auto* vol : volumes) expected.push_back("left " + names().str(vol->name) + " ThePawn");
    g_events = &log;
    actor_collision_remove(w, {pawn});
    g_events = nullptr;
    CHECK(log == expected);
    CHECK(actor_contacts(w, pawn).touching.empty());
    CHECK(actor_contacts(w, pawn).volumes.empty());
}

TEST(actor_volume_enter_leave_and_physics_volume) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* tv = f.by_name("TriggerVolume_0");
    Object* pv = f.by_name("PhysicsVolume_0");
    CHECK(pawn && tv && pv);
    if (!pawn || !tv || !pv) return;
    reset_counters();
    f.component(pawn, 34.f, 78.f);
    f.component(tv, 200.f, 200.f);
    f.component(pv, 200.f, 200.f);
    put_bool(pawn, "bCollideActors", true);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(tv, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(pv, "Location", Vec3{0.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_entered, 2);  // the trigger volume and the physics volume
    CHECK_EQ(g_physics_change, 1);
    CHECK(g_last_volume == pv);
    Property* pp = pawn->cls->find_prop(names().make("PhysicsVolume"));
    Object* current = nullptr;
    if (pp) std::memcpy(&current, pawn->props + pp->offset, sizeof current);
    CHECK(current == pv);
    put_vec(pawn, "Location", Vec3{2000.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_left, 2);
    CHECK_EQ(g_physics_change, 2);
    current = nullptr;
    if (pp) std::memcpy(&current, pawn->props + pp->offset, sizeof current);
    CHECK(current == nullptr);
}

TEST(actor_collision_destination_callbacks_keep_snapshot_order) {
    for (bool full : {false, true}) {
        teleport_full = full;
        Fixture f;
        CHECK(f.ok);
        auto& w = *f.world;
        w.configure_touch_broadphase(TouchBroadphaseMode::Check);
        reset_counters();
        auto* pawn = f.by_name("ThePawn");
        auto spawn = [&] {
            auto* a = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {}, {}, {}, nullptr, nullptr);
            f.component(a, 20.f, 20.f);
            put_bool(a, "bCollideActors", true);
            return a;
        };
        f.component(pawn, 20.f, 20.f);
        put_bool(pawn, "bCollideActors", true);
        auto* first = spawn();
        auto* removed = spawn();
        auto* later = spawn();
        put_vec(later, "Location", {500.f, 0.f, 0.f});
        put_bool(later, "bCollideActors", false);
        std::vector<Object*> seen;
        Object* added = nullptr;
        g_touch_hook = [&](Object* self, Object* other) {
            if (self != pawn) return;
            seen.push_back(other);
            if (other != first) return;
            put_vec(later, "Location", {});
            put_bool(later, "bCollideActors", true);
            w.destroy(removed);
            added = spawn();
        };
        actor_refresh_destination_touches(w, pawn);
        g_touch_hook = nullptr;
        CHECK(added && seen == std::vector<Object*>({first, later}));
        put_vec(later, "Location", {500.f, 0.f, 0.f});
        actor_refresh_destination_touches(w, pawn);
        CHECK_EQ(array_count(later, "Touching"), 0);
        CHECK_EQ(array_count(added, "Touching"), 1);
        put_bool(pawn, "bBlockActors", true);
        put_bool(first, "bBlockActors", true);
        CHECK(actor_destination_encroached(w, pawn, {}));
        CHECK(g_last_other == first);
        CHECK_EQ(get_vec(pawn, "Location").x, 0.f);
    }
    teleport_full = false;
}

TEST(actor_collision_destination_uses_captured_brush_only_for_point_probes) {
    Fixture f(false, true);
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    auto* volume = f.by_name("PhysicsVolume_0");
    auto* pawn = f.by_name("ThePawn");
    f.component(pawn, 34.f, 78.f);
    put_bool(volume, "bCollideActors", true);
    w.set_object(volume, "Brush", f.lk.find("Chapter1_L1_P.TestBrush"));
    w.set_float(volume, "DrawScale", 1.f);
    w.set_vec(volume, "DrawScale3D", {1,1,1});
    w.capture_volume_model_bounds({volume});
    auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
    const auto saved = summary;
    summary.version = 536;
    summary.licensee = 43;
    put_vec(pawn, "Location", {128,0,0});
    actor_refresh_destination_zone(w, pawn);
    CHECK(w.get_object(pawn, "PhysicsVolume") == volume);
    auto& count = perf::rows[perf::kActorShape].calls;
    const auto before = count;
    const bool profiling = perf::on;
    perf::on = true;
    actor_refresh_destination_zone(w, pawn);
    perf::on = profiling;
    CHECK_EQ(count, before);
    count = before;

    // A raw move leaves the point cache alone. Contact needs the new box.
    put_vec(volume, "Location", {500,0,0});
    put_vec(pawn, "Location", {800,0,0});
    actor_refresh_destination_zone(w, pawn);
    CHECK(w.get_object(pawn, "PhysicsVolume") != volume);
    put_bool(volume, "bPhysicsOnContact", true);
    actor_refresh_destination_zone(w, pawn);
    CHECK(w.get_object(pawn, "PhysicsVolume") == volume);
    put_vec(volume, "Location", {900,0,0});
    actor_refresh_destination_zone(w, pawn);
    CHECK(w.get_object(pawn, "PhysicsVolume") != volume);
    w.set_object(volume, "Brush", nullptr);
    put_vec(pawn, "Location", {128,0,0});
    actor_refresh_destination_zone(w, pawn);
    CHECK(w.get_object(pawn, "PhysicsVolume") != volume);
    summary = saved;
}

TEST(actor_collision_destination_brush_reads_live_pose_and_both_links) {
    Fixture f(false, true);
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    Object* volume = f.by_name("TriggerVolume_0");
    Object* model = f.lk.find("Chapter1_L1_P.TestBrush");
    auto* component = f.vm.new_object(f.lk.find_class("Engine.BrushComponent"), volume, names().make("Gate"));
    f.component(pawn, 20.f, 20.f);
    put_bool(pawn, "bCollideActors", true);
    put_bool(volume, "bCollideActors", true);
    put_vec(pawn, "Location", {0.f, 150.f, 0.f});
    put_float(volume, "DrawScale", 1.f);
    put_vec(volume, "DrawScale3D", {1.f, 1.f, 1.f});
    w.set_object(component, "Brush", model);
    const auto* primary = volume->cls->find_prop(names().make("CollisionComponent"));
    std::memcpy(volume->props + primary->offset, &component, sizeof component);
    w.capture_volume_model_bounds(f.lk.objects());
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    auto check = [&](int expected) {
        actor_refresh_destination_touches(w, pawn);
        CHECK_EQ(array_count(volume, "Touching"), expected);
    };
    // The box extends to y=64. Each change alone must bring it to the
    // pawn, even after the initial disjoint query and within the same tick.
    check(0);
    put_vec(volume, "Location", {0.f, 150.f, 0.f});
    check(1);
    put_vec(volume, "Location", {});
    check(0);
    put_vec(volume, "PrePivot", {0.f, -150.f, 0.f});
    check(1);
    put_vec(volume, "PrePivot", {});
    check(0);
    w.set_rot(volume, "Rotation", {0, 16384, 0});
    check(1);
    w.set_rot(volume, "Rotation", {});
    check(0);
    put_float(volume, "DrawScale", 3.f);
    check(1);
    put_float(volume, "DrawScale", 1.f);
    check(0);
    put_vec(volume, "DrawScale3D", {1.f, 3.f, 1.f});
    check(1);
    put_vec(volume, "DrawScale3D", {1.f, 1.f, 1.f});
    check(0);
    put_float(volume, "CollisionRadius", 200.f);
    put_float(volume, "CollisionHeight", 100.f);
    w.set_object(component, "Brush", nullptr);
    check(1);
    w.set_object(component, "Brush", model);
    check(0);
    f.component(volume, 200.f, 100.f);
    check(1);
}

// Mirror's Edge reads the gates again only after a counted store.
TEST(actor_collision_destination_hears_the_stores_into_its_gates) {
    for (const bool slow : {true, false}) {
        destinations_slow = slow;
        Fixture f(false, true);
        CHECK(f.ok);
        if (!f.ok) break;
        auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
        summary.version = 536;
        summary.licensee = 43;
        auto& w = *f.world;
        w.configure_touch_broadphase(TouchBroadphaseMode::Check);
        Object *pawn = f.by_name("ThePawn"), *trigger = f.by_name("Trigger_0");
        Object *brush = f.by_name("TriggerVolume_0");
        auto* shell = f.vm.new_object(f.lk.find_class("Engine.BrushComponent"), brush, names().make("Gate"));
        auto* cylinder = f.component(brush, 30.f, 30.f);
        w.set_object(shell, "Brush", f.lk.find("Chapter1_L1_P.TestBrush"));
        w.set_float(brush, "DrawScale", 1.f);
        w.set_vec(brush, "DrawScale3D", {1.f, 1.f, 1.f});
        w.set_object(brush, "CollisionComponent", shell);
        for (Object* actor : {pawn, brush}) {
            w.set_bool(actor, "bCollideActors", true);
            w.set_bool(actor, "bBlockActors", true);
        }
        w.set_bool(brush, "bWorldGeometry", false);
        f.component(pawn, 20.f, 20.f);
        f.component(trigger, 20.f, 20.f);
        w.set_bool(trigger, "bBlockActors", false);
        w.set_bool(trigger, "bCollideActors", false);
        w.capture_volume_model_bounds(f.lk.objects());
        const auto touches = [&] {
            put_vec(trigger, "Location", get_vec(pawn, "Location"));
            actor_refresh_destination_touches(w, pawn);
            return array_count(trigger, "Touching");
        };
        CHECK_EQ(touches(), 0);
        w.set_bool(trigger, "bCollideActors", true);
        CHECK_EQ(touches(), 1);
        w.set_bool(trigger, "bCollideActors", false);
        CHECK_EQ(touches(), 0);
        // A brush never stops a teleport. The same volume with a cylinder can.
        const Vec3 at = get_vec(brush, "Location");
        reset_counters();
        actor_destination_encroached(w, pawn, at);
        CHECK(g_last_other != brush);
        w.set_object(brush, "CollisionComponent", cylinder);
        actor_destination_encroached(w, pawn, at);
        CHECK(g_last_other == brush);
        w.set_object(brush, "CollisionComponent", shell);
        reset_counters();
        actor_destination_encroached(w, pawn, at);
        CHECK(g_last_other != brush);
    }
    destinations_slow = false;
}

// The short list of projectile targets follows the flags, the coming and the leaving of the actors.
TEST(actor_collision_particles_find_the_targets_of_now) {
    std::vector<int> seen[2];
    for (const bool slow : {true, false}) {
        particle_scan_slow = slow;
        Fixture f;
        CHECK(f.ok);
        if (!f.ok) break;
        auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
        summary.version = 536;
        summary.licensee = 43;
        auto& w = *f.world;
        w.configure_touch_broadphase(TouchBroadphaseMode::Check);
        std::vector<Object*> actors{f.by_name("Trigger_0"), f.by_name("PhysicsVolume_0"), f.by_name("Blocker")};
        for (Object* actor : actors) {
            CHECK(actor);
            if (!actor) return;
            f.component(actor, 20.f, 20.f);
            for (const char* flag : {"bBlockActors", "bProjTarget"}) w.set_bool(actor, flag, false);
            w.set_bool(actor, "bCollideActors", true);
            w.set_vec(actor, "Location", {100.f, 0.f, 0.f});
        }
        const ActorLineTrace policy{nullptr, ActorTraceTargets::Projectile};
        const auto look = [&] {
            const auto found = actor_trace_candidates(w, nullptr, false, policy, {100.f, 0.f, 0.f}, {30.f, 30.f, 30.f});
            unsigned bits = 0;
            int last = -1;
            for (Object* actor : found) {
                const auto it = std::find(actors.begin(), actors.end(), actor);
                if (it == actors.end()) continue;
                const int i = int(it - actors.begin());
                bits = bits * 31 + unsigned(i) + 1;
                last = i;
            }
            CollisionHit hit;
            const bool struck = actor_trace(w, nullptr, {0.f, 0.f, 0.f}, {200.f, 0.f, 0.f}, {}, false, &hit, &policy);
            seen[slow].push_back(int(bits & 0x7fffffff));
            seen[slow].push_back(struck ? int(std::find(actors.begin(), actors.end(), hit.actor) - actors.begin()) : -1);
            return last;
        };
        look();
        uint32_t random = 7;
        for (int step = 0; step < 300; ++step) {
            random = random * 1664525u + 1013904223u;
            Object* actor = actors[(random >> 8) % actors.size()];
            static const char* const flags[] = {"bBlockActors", "bProjTarget", "bWorldGeometry", "bCollideActors"};
            w.set_bool(actor, flags[(random >> 16) % 4], random >> 24 & 1);
            if ((random >> 20) % 16 == 0)
                if (Object* more = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {}, {100.f, 0.f, 0.f}, {}, nullptr, nullptr)) {
                    f.component(more, 10.f, 10.f);
                    actors.push_back(more);
                }
            if (step % 3) look();
        }
        CHECK(actors.size() > 5);
    }
    particle_scan_slow = false;
    CHECK(seen[0] == seen[1]);
    CHECK(std::count_if(seen[0].begin(), seen[0].end(), [](int n) { return n > 0; }) > 50);
}

TEST(actor_collision_destination_contact_resamples_live_cylinder) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* pawn = f.by_name("ThePawn");
    auto* volume = f.by_name("PhysicsVolume_0");
    CHECK(pawn && volume);
    if (!pawn || !volume) return;
    f.component(pawn, 34.f, 78.f);
    f.component(volume, 100.f, 100.f);
    put_bool(volume, "bPhysicsOnContact", true);
    put_vec(pawn, "Location", {120.f, 0.f, 0.f});
    actor_refresh_destination_zone(*f.world, pawn);
    CHECK(f.world->get_object(pawn, "PhysicsVolume") == volume);
    auto* cylinder = f.world->get_object(pawn, "CollisionComponent");
    CHECK(cylinder);
    if (!cylinder) return;
    put_float(cylinder, "CollisionRadius", 10.f);
    actor_refresh_destination_zone(*f.world, pawn);
    CHECK(f.world->get_object(pawn, "PhysicsVolume") != volume);
}

TEST(actor_trace_hits_nearest_first) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    f.component(pawn, 34.f, 78.f);
    f.component(blocker, 34.f, 78.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", true);
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    CollisionHit h;
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{0.f, 0.f, 0.f}, false, &h));
    CHECK(h.actor == blocker);
    CHECK_NEAR(h.time, (200.0 - 34.0) / 400.0, 1e-3);
    // A second, farther actor comes second in the full hit list.
    put_vec(blocker, "Location", Vec3{100.f, 0.f, 78.f});
    const std::vector<CollisionHit> hits =
        actor_trace_hits(*f.world, pawn, start, end, Vec3{0.f, 0.f, 0.f}, false);
    CHECK(hits.size() >= 1);
    if (!hits.empty()) CHECK(hits.front().actor == blocker);
}

TEST(actor_projectile_trace_skips_a_passed_through_trigger) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* pawn = f.by_name("ThePawn");
    auto* trigger = f.by_name("Trigger_0");
    auto* target = f.by_name("blocker");
    CHECK(pawn && trigger && target);
    if (!pawn || !trigger || !target) return;
    f.component(trigger, 40.f, 40.f);
    f.component(target, 40.f, 40.f);
    put_vec(trigger, "Location", {0.f, 0.f, 200.f});
    put_vec(target, "Location", {200.f, 0.f, 200.f});
    put_bool(trigger, "bCollideActors", true);
    put_bool(trigger, "bBlockActors", false);
    put_bool(trigger, "bProjTarget", true);
    put_bool(target, "bCollideActors", true);
    put_bool(target, "bBlockActors", false);
    put_bool(target, "bProjTarget", true);
    const Vec3 start{0.f, 0.f, 200.f};
    const Vec3 end{400.f, 0.f, 200.f};
    CollisionHit hit;
    const ActorLineTrace query{pawn, ActorTraceTargets::Projectile};
    CHECK(actor_trace(*f.world, pawn, start, end, {}, false, &hit, &query));
    CHECK(hit.actor == trigger);
    CHECK_EQ(hit.time, 0.f);

    // CalcWeaponFire clears this bit before recursing from the impact.
    put_bool(trigger, "bProjTarget", false);
    CHECK(actor_trace(*f.world, pawn, start, end, {}, false, &hit, &query));
    CHECK(hit.actor == target);
    CHECK(hit.time > 0.f);
}

TEST(actor_projectile_trace_checks_live_flags_and_target_exceptions) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* source = f.by_name("ThePawn");
    Object* volume = f.by_name("PhysicsVolume_0");
    Object* pawn = f.by_name("Blocker");
    CHECK(source && volume && pawn);
    if (!source || !volume || !pawn) return;
    for (Object* target : {volume, pawn}) {
        f.component(target, 20.f, 20.f);
        put_bool(target, "bCollideActors", true);
        put_bool(target, "bBlockActors", false);
        put_bool(target, "bProjTarget", false);
    }
    put_vec(volume, "Location", {100.f, 0.f, 0.f});
    put_vec(pawn, "Location", {300.f, 0.f, 0.f});
    const Vec3 end{400.f, 0.f, 0.f};
    ActorLineTrace query{source, ActorTraceTargets::Projectile};
    const auto check = [&](bool include_volume) {
        CollisionHit hit;
        CHECK(actor_trace(*f.world, source, {}, end, {}, false, &hit, &query));
        CHECK(hit.actor == (include_volume ? volume : pawn));
        const auto hits = actor_trace_hits(*f.world, source, {}, end, {}, false, &query);
        CHECK_EQ(hits.size(), include_volume ? 2u : 1u);
        if (!hits.empty()) {
            CHECK(hits.front().actor == hit.actor);
            CHECK(hits.back().actor == pawn);
        }
    };
    check(false);  // Pawns are targets even without either flag.
    query.physics_volumes = true;
    check(true);
    query.physics_volumes = false;
    put_bool(volume, "bWorldGeometry", true);
    check(true);
    put_bool(volume, "bWorldGeometry", false);
    put_bool(volume, "bBlockActors", true);
    check(true);
    put_bool(volume, "bBlockActors", false);
    check(false);
}

TEST(actor_extent_trace_can_leave_a_trigger_cylinder_upward) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* source = f.by_name("blocker");
    auto* trigger = f.by_name("Trigger_0");
    auto* pawn = f.by_name("ThePawn");
    CHECK(source && trigger && pawn);
    if (!source || !trigger || !pawn) return;
    f.component(trigger, 40.f, 40.f);
    f.component(pawn, 34.f, 78.f);
    put_vec(trigger, "Location", {10.f, 0.f, 0.f});
    put_vec(pawn, "Location", {0.f, 0.f, 140.f});
    put_bool(trigger, "bCollideActors", true);
    put_bool(trigger, "bProjTarget", true);
    put_bool(pawn, "bCollideActors", true);
    const ActorLineTrace query{source, ActorTraceTargets::Projectile};
    const Vec3 extent{0.f, 0.f, 1.f};
    CollisionHit hit;
    CHECK(actor_trace(*f.world, source, {}, {0.f, 0.f, 200.f}, extent, false, &hit, &query));
    CHECK(hit.actor == pawn);
    CHECK(hit.normal.z < 0.f);
    const auto hits = actor_trace_hits(*f.world, source, {}, {0.f, 0.f, 200.f}, extent, false, &query);
    CHECK_EQ(hits.size(), 1u);
    CHECK(actor_trace(*f.world, source, {}, {10.f, 0.f, 0.f}, extent, false, &hit, &query));
    CHECK(hit.actor == trigger);
    CHECK_EQ(hit.time, 0.f);
}

TEST(actor_blocking_sweep_checks_pawn_flags_only_on_contact) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* pawn = f.by_name("ThePawn");
    auto* blocker = f.by_name("Blocker");
    for (auto* p : {pawn, blocker}) {
        f.component(p, 34.f, 78.f);
        put_bool(p, "bCollideActors", true);
        put_bool(p, "bBlockActors", true);
    }
    CollisionHit hit;
    const auto sweep = [&] {
        return actor_blocking_sweep(*f.world, pawn, {0,0,78}, {400,0,78}, 34, 78, &hit);
    };
    auto& count = perf::rows[perf::kTraceCandidate].calls;
    const bool saved = perf::on;
    const auto before = count;
    perf::on = true;
    put_vec(blocker, "Location", {200,100,78});
    CHECK(!sweep());
    CHECK_EQ(count, before);
    put_vec(blocker, "Location", {200,0,78});
    CHECK(sweep());
    CHECK(hit.actor == blocker);
    CHECK_EQ(count, before + 1);
    put_bool(pawn, "bBlockActors", false);
    CHECK(!sweep());
    CHECK_EQ(count, before + 2);
    perf::on = saved;
    count = before;
}

// ATdPawn::ShouldTrace (PC 0x012c3800) and ATdBotPawn's (0x012c3e00): the second, wider cylinder
// of a pawn stops the sweep of another pawn, and that of a policeman only the player.
TEST(actor_sweep_meets_the_second_cylinder_of_a_pawn) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
    summary.version = 536;
    summary.licensee = 43;
    std::string why;
    const auto pawn = [&](const char* cls, const char* name, Vec3 at) {
        auto* p = f.world->spawn(f.lk.find_class(std::string("Engine.") + cls), nullptr, names().make(name), at, {}, nullptr, &why);
        CHECK(p != nullptr);
        if (!p) return p;
        put_vec(p, "Location", at);
        put_bool(p, "bCollideActors", true);
        put_bool(p, "bBlockActors", true);
        auto* wide = f.component(p, 45.f, 90.f, "Engine.FlaggedCylinder");
        auto* body = f.component(p, 30.f, 90.f, "Engine.FlaggedCylinder");
        const auto* slot = p->cls->find_prop(names().make("ActorCylinderComponent"));
        std::memcpy(p->props + slot->offset, &wide, sizeof wide);
        put_bool(body, "BlockZeroExtent", true);
        put_bool(body, "BlockNonZeroExtent", true);
        put_bool(wide, "BlockNonZeroExtent", true);
        return p;
    };
    auto* faith = pawn("TdPlayerPawn", "Faith", {0, 0, 500});
    auto* guard = pawn("TdBotPawn", "Guard", {300, 0, 500});
    auto* other = pawn("TdBotPawn", "OtherGuard", {0, 2000, 500});
    if (!faith || !guard || !other) return;
    f.world->configure_touch_broadphase(TouchBroadphaseMode::On);
    // The distance between the two middles when the sweep stops, or -1 past the end.
    const auto stop = [&](Object* mover, Object* target, float side) {
        const Vec3 to = get_vec(target, "Location");
        const Vec3 start{to.x - 300, to.y + side, to.z}, end{to.x + 300, to.y + side, to.z};
        CollisionHit hit;
        if (!actor_blocking_sweep(*f.world, mover, start, end, 30, 90, &hit, true) || hit.actor != target) return -1.f;
        const auto* second = f.world->get_object(target, "ActorCylinderComponent");
        CHECK_EQ(hit.component == second, side != 0 || hit.location.x < to.x - 61);
        return to.x - hit.location.x;
    };
    // A sweep of 600 stops 0.001 of its length early.
    CHECK_NEAR(stop(faith, guard, 0), 75.6f, 0.01f);
    CHECK_NEAR(stop(other, faith, 0), 75.6f, 0.01f);
    CHECK_NEAR(stop(other, guard, 0), 60.6f, 0.01f);
    // Past the first cylinder and into the second one.
    CHECK(stop(faith, guard, 70) > 0);
    CHECK_EQ(stop(other, guard, 70), -1.f);
    CHECK_EQ(stop(faith, guard, 76), -1.f);

    // Recorded on the PC (reports/needs-copy/pc-free-list.md, 24 Dec 13:50, needs commit 225f78b): she stops at 75.02 from
    // one who stands still, and at 74.99 to 75.00 in 40 ticks of pushing one who stands 12 lower.
    const auto push = [&](float drop, int ticks) {
        const Vec3 to = get_vec(guard, "Location");
        Vec3 at{to.x - 90, to.y, to.z + drop};
        for (int tick = 0; tick < ticks; ++tick) {
            const float left = to.x - at.x;
            const Vec3 end{at.x + 10, at.y, at.z};
            CollisionHit hit;
            if (actor_blocking_sweep(*f.world, faith, at, end, 30, 90, &hit, true)) {
                CHECK(hit.actor == guard);
                at.x += 10 * hit.time;
            } else at = end;
            if (left < 76) CHECK_NEAR(to.x - at.x, 75.f, .02f);
        }
        return to.x - at.x;
    };
    CHECK_NEAR(push(0, 3), 75.02f, .02f);
    CHECK_NEAR(push(12, 40), 75.f, .01f);

    // The same through the trace that the walk and the scripts ask for.
    const auto trace = [&](Object* source, Vec3 extent) {
        CollisionHit hit;
        const ActorLineTrace policy{source, ActorTraceTargets::Blocking};
        if (!actor_trace(*f.world, source, {0, 0, 500}, {600, 0, 500}, extent, true, &hit, &policy)) return -1.f;
        const auto all = actor_trace_hits(*f.world, source, {0, 0, 500}, {600, 0, 500}, extent, true, &policy);
        CHECK(!all.empty() && all.front().time == hit.time);
        return 300 - hit.location.x;
    };
    CHECK_NEAR(trace(faith, {30, 30, 90}), 75.6f, 0.01f);
    put_vec(faith, "Location", {0, 3000, 500});
    CHECK_NEAR(trace(other, {30, 30, 90}), 60.6f, 0.01f);
    // A ray has no use for the second cylinder, its BlockZeroExtent is off.
    CHECK_NEAR(trace(faith, {}), 30.6f, 0.01f);
    // Any other actor sweeps past it as well.
    auto* mover = f.by_name("Blocker");
    put_bool(mover, "bBlockActors", true);
    CHECK_NEAR(trace(mover, {30, 30, 90}), 60.6f, 0.01f);
    // Compare the live broad phase to the full pawn scan, including a
    // taller secondary cylinder and axes that cannot give an ordered miss.
    auto* wide = f.world->get_object(guard, "ActorCylinderComponent");
    put_float(wide, "CollisionHeight", 140.f);
    const auto compare = [&](const Vec3& a, const Vec3& b) {
        CollisionHit expected, actual;
        f.world->configure_touch_broadphase(TouchBroadphaseMode::Off);
        const bool ref = actor_blocking_sweep(*f.world, faith, a, b, 30, 90, &expected, true);
        f.world->configure_touch_broadphase(TouchBroadphaseMode::On);
        CHECK_EQ(actor_blocking_sweep(*f.world, faith, a, b, 30, 90, &actual, true), ref);
        CHECK(actual.actor == expected.actor && actual.component == expected.component);
        CHECK(!std::memcmp(&actual.time, &expected.time, sizeof(float)));
        CHECK(!std::memcmp(&actual.normal, &expected.normal, sizeof(Vec3)));
        CHECK(!std::memcmp(&actual.location, &expected.location, sizeof(Vec3)));
    };
    for (float side : {0.f, -0.f, 70.f, 75.f, std::nextafter(75.f, 0.f), std::nextafter(75.f, 76.f),
                       std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::infinity(),
                       -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        const Vec3 a{0, side, 700}, b{600, side, 700};
        compare(a, b);
        compare(b, a);
        compare(b, b);
    }
    put_float(wide, "CollisionHeight", 90.f);
    // FullBodyRagdoll takes the flag away.
    put_bool(f.world->get_object(guard, "ActorCylinderComponent"), "BlockNonZeroExtent", false);
    CHECK_NEAR(stop(faith, guard, 0), 60.6f, 0.01f);
    CHECK_NEAR(trace(faith, {30, 30, 90}), 60.6f, 0.01f);
}

TEST(actor_blocking_sweep_stops_the_pawn_move) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    f.component(pawn, 34.f, 78.f);
    f.component(blocker, 34.f, 78.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(pawn, "bCollideActors", true);
    put_bool(pawn, "bBlockActors", true);
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", true);
    CollisionHit hit;
    CHECK(actor_blocking_sweep(*f.world, pawn, Vec3{0.f, 0.f, 78.f}, Vec3{400.f, 0.f, 78.f}, 34.f,
                               78.f, &hit));
    CHECK(hit.actor == blocker);
    CHECK(hit.time > 0.f && hit.time < 0.5f);
    CHECK_NEAR(hit.normal.x, -1.f, 1e-3);
    // A platform carrying the pawn must not block that displacement.
    // The pawn's own sweep still collides with the same platform.
    const auto sweep = [&](bool ignore_bases) {
        return actor_blocking_sweep(*f.world, pawn, {0, 0, 78}, {400, 0, 78},
                                    34, 78, &hit, true, ignore_bases);
    };
    f.world->set_object(pawn, "Base", blocker);
    CHECK(!sweep(true));
    CHECK(sweep(false));
    f.world->set_object(pawn, "Base", nullptr);
    CHECK(sweep(true));
    // An overlap can move outward, but deeper movement stops immediately.
    const Vec3 overlapping{150.f, 0.f, 78.f};
    CHECK(!actor_blocking_sweep(*f.world, pawn, overlapping, {0.f, 0.f, 78.f}, 34.f, 78.f, &hit));
    CHECK(actor_blocking_sweep(*f.world, pawn, overlapping, {400.f, 0.f, 78.f}, 34.f, 78.f, &hit));
    CHECK_EQ(hit.time, 0.f);
    // Either pawn can opt out of blocking.
    put_bool(pawn, "bBlockActors", false);
    CHECK(!actor_blocking_sweep(*f.world, pawn, overlapping, {400.f, 0.f, 78.f}, 34.f, 78.f, &hit));
    put_bool(pawn, "bBlockActors", true);
    put_bool(blocker, "bBlockActors", false);
    CHECK(!actor_blocking_sweep(*f.world, pawn, Vec3{0.f, 0.f, 78.f}, Vec3{400.f, 0.f, 78.f},
                                34.f, 78.f, &hit));
}

TEST(actor_collision_sweep_reads_live_block_bit_and_rebinds_after_removal) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* pawn = f.by_name("ThePawn");
    auto* blocker = f.by_name("Blocker");
    f.component(pawn, 34.f, 78.f);
    auto* comp = f.component(blocker, 34.f, 78.f);
    for (auto* a : {pawn, blocker}) {
        put_bool(a, "bCollideActors", true);
        put_bool(a, "bBlockActors", true);
    }
    put_vec(blocker, "Location", {200.f, 0.f, 78.f});
    // The test builder emits console packages. Select the ME motion list
    // only after decoding the fixture, for the in-memory queries below.
    auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
    const auto saved = summary;
    summary.version = 536;
    summary.licensee = 43;
    f.world->configure_touch_broadphase(TouchBroadphaseMode::On);
    CollisionHit hit;
    const auto sweep = [&] {
        return actor_blocking_sweep(*f.world, pawn, {0,0,78}, {400,0,78}, 34, 78, &hit);
    };
    CHECK(sweep());
    CHECK(hit.actor == blocker);
    put_bool(blocker, "bBlockActors", false);
    CHECK(!sweep());
    put_bool(blocker, "bBlockActors", true);
    CHECK(sweep());
    put_float(comp, "CollisionHeight", 1.f);
    put_vec(blocker, "Location", {200,0,170});
    CHECK(!sweep());
    put_float(comp, "CollisionHeight", 78.f);
    CHECK(sweep());
    actor_collision_remove(*f.world, {blocker, comp});
    f.world->destroy(blocker);
    CHECK(!sweep());
    summary = saved;
}

TEST(actor_collision_bound_fields_observe_live_mutations) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    Object* cylinder = f.component(blocker, 34.f, 78.f);
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", true);
    CollisionHit h;
    auto trace = [&](bool blocking) {
        return actor_trace(*f.world, pawn, Vec3{0.f, 0.f, 78.f},
                           Vec3{400.f, 0.f, 78.f}, Vec3{}, blocking, &h);
    };
    CHECK(trace(true)); // Warm class/field bindings before any mutation.
    put_bool(blocker, "bCollideActors", false);
    CHECK(!trace(false));
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", false);
    CHECK(!trace(true));
    CHECK(trace(false));
    put_float(cylinder, "CollisionRadius", 60.f);
    CHECK(trace(false));
    CHECK_NEAR(h.time, 140. / 400., 1e-5);
    put_vec(blocker, "Location", Vec3{300.f, 0.f, 78.f});
    CHECK(trace(false));
    CHECK_NEAR(h.time, 240. / 400., 1e-5);
    f.component(blocker, 10.f, 78.f); // Replace the component after binding.
    CHECK(trace(false));
    CHECK_NEAR(h.time, 290. / 400., 1e-5);
    actor_collision_reset();
    actor_collision_bind(f.lk);
    CHECK(trace(false));
    CHECK_NEAR(h.time, 290. / 400., 1e-5);
}

// The zero-entry early out must not change the answer: the single-hit trace
// keeps agreeing with the full hit list after the start point moves inside the
// actor, where the loop stops after the first actor it enters.
TEST(actor_trace_zero_entry_matches_the_full_scan) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    f.component(pawn, 34.f, 78.f);
    f.component(blocker, 34.f, 78.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(blocker, "bCollideActors", true);
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    CollisionHit h;
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{}, false, &h));
    CHECK(h.actor == blocker);
    CHECK_NEAR(h.time, 166. / 400., 1e-5);
    CHECK(!actor_trace_hits(*f.world, pawn, start, end, Vec3{}, false).empty());
    // The start is inside the blocker now: entry fraction 0.
    put_vec(blocker, "Location", Vec3{0.f, 0.f, 78.f});
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{}, false, &h));
    CHECK(h.actor == blocker);
    CHECK(h.time == 0.f);
    const std::vector<CollisionHit> hits =
        actor_trace_hits(*f.world, pawn, start, end, Vec3{}, false);
    CHECK(!hits.empty());
    if (!hits.empty()) {
        CHECK(hits.front().actor == h.actor);
        CHECK(hits.front().time == h.time);
        CHECK(hits.front().component == h.component);
    }
}

// UE3 gates AInterpActor, AKActor and AKAsset on TRACE_Movers (UnActor.cpp:3774,
// UnPhysActor.cpp:1165, UnPhysAsset.cpp:2852), and SkipMovers clears only that
// bit (UnScript.cpp:827). The mover test covers all three classes, in the actor
// leg and in a cooked geometry group.
TEST(actor_trace_mover_gate_covers_kactors_and_kassets) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* kactor = f.by_name("KActor_0");
    Object* kasset = f.by_name("KAsset_0");
    Object* interp = f.by_name("InterpActor_0");
    CHECK(pawn && kactor && kasset && interp);
    if (!pawn || !kactor || !kasset || !interp) return;
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    for (Object* mover : {kactor, kasset, interp}) {
        f.component(mover, 20.f, 20.f);
        put_bool(mover, "bCollideActors", true);
    }
    put_vec(kactor, "Location", Vec3{100.f, 0.f, 78.f});
    put_vec(kasset, "Location", Vec3{200.f, 0.f, 78.f});
    put_vec(interp, "Location", Vec3{300.f, 0.f, 78.f});
    CollisionHit hit;
    // The world channel keeps movers: the nearest rigid-body actor is the hit.
    const ActorLineTrace world{pawn, ActorTraceTargets::World, false, false, false};
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{}, false, &hit, &world));
    CHECK(hit.actor == kactor);
    CHECK(world.accepts(kactor, nullptr, CollisionSource::Brush));
    CHECK(world.accepts(kasset, nullptr, CollisionSource::Brush));
    CHECK(world.accepts(interp, nullptr, CollisionSource::Brush));
    // SkipMovers drops all three, in both paths.
    const ActorLineTrace skip{pawn, ActorTraceTargets::World, false, true, false};
    CHECK(!actor_trace(*f.world, pawn, start, end, Vec3{}, false, &hit, &skip));
    CHECK(!skip.accepts(kactor, nullptr, CollisionSource::Brush));
    CHECK(!skip.accepts(kasset, nullptr, CollisionSource::Brush));
    CHECK(!skip.accepts(interp, nullptr, CollisionSource::Brush));
}

// AActor::ShouldTrace (PC 0x00b92180) and AInterpActor's (0x00b92200) with the flags of
// a policeman's eyes, 0xa2286: the glass of the Office is marked bIgnoreForAITraces.
TEST(actor_trace_ai_sight_goes_through_marked_actors) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* pane = f.by_name("InterpActor_0");
    Object* wall = f.by_name("Trigger_0");
    CHECK(pawn && pane && wall);
    if (!pawn || !pane || !wall) return;
    put_bool(wall, "bWorldGeometry", true);
    ActorLineTrace sight{pawn, ActorTraceTargets::World}, bullet = sight;
    sight.flags = 0xa2286;
    bullet.flags = 0x2286;
    for (Object* actor : {pane, wall}) {
        CHECK(sight.accepts(actor, nullptr, CollisionSource::Brush));
        put_bool(actor, "bIgnoreForAITraces", true);
        CHECK(!sight.accepts(actor, nullptr, CollisionSource::Brush));
        CHECK(bullet.accepts(actor, nullptr, CollisionSource::Brush));
    }
}

// AActor::execVisibleCollidingActors (PC 0x00ef0c50): a door or a wall between the place and the middle of an actor
// hides it. The door does not hide itself, and another pawn hides nobody.
TEST(visible_colliding_actors_stand_behind_nothing) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* self = f.by_name("ThePawn");
    Object* seen = f.by_name("Trigger_0");
    Object* door = f.by_name("InterpActor_0");
    CHECK(self && seen && door);
    if (!self || !seen || !door) return;
    for (Object* actor : {seen, door}) {
        f.component(actor, 20.f, 20.f);
        put_bool(actor, "bCollideActors", true);
    }
    const Vec3 from{0.f, 0.f, 500.f};
    put_vec(self, "Location", from);
    put_vec(seen, "Location", {400.f, 0.f, 500.f});
    put_vec(door, "Location", {200.f, 0.f, 500.f});
    const auto visible = [&](Object* actor) {
        return colliding_actor_in_sight(*f.world, self, actor, nullptr, from, false);
    };
    struct Restore {
        CollisionWorld* saved = collision_world();
        ~Restore() { set_collision_world(saved); }
    } restore;
    set_collision_world(nullptr);
    CHECK(!visible(seen));
    CHECK(visible(door));
    CHECK(!visible(self));
    put_vec(door, "Location", {200.f, 300.f, 500.f});
    CHECK(visible(seen));
    GeometryCollisionWorld wall;
    wall.geometry.add_box({200.f, 0.f, 500.f}, {5.f, 100.f, 100.f});
    wall.geometry.finalize();
    set_collision_world(&wall);
    CHECK(!visible(seen));
    put_vec(door, "Location", {300.f, 0.f, 500.f});
    CHECK(!visible(door));
    put_vec(door, "Location", {100.f, 0.f, 500.f});
    CHECK(visible(door));
}

// UE3's octree skips a primitive whose owner is null before ShouldTrace runs
// (UnOctree.cpp:944, :1337, :1554). BSP and terrain are outside it and the
// synthetic bucket is AMR's own test geometry, so both stay traceable.
TEST(actor_trace_skips_geometry_without_an_owning_actor) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* owner = f.by_name("InterpActor_0");
    CHECK(pawn && owner);
    if (!pawn || !owner) return;
    put_bool(owner, "bCollideActors", true);
    const ActorLineTrace script{pawn, ActorTraceTargets::World, false, false, false};
    CHECK(script.accepts(nullptr, nullptr, CollisionSource::Bsp));
    CHECK(script.accepts(nullptr, nullptr, CollisionSource::Terrain));
    CHECK(script.accepts(nullptr, nullptr, CollisionSource::Synthetic));
    CHECK(!script.accepts(nullptr, nullptr, CollisionSource::Brush));
    CHECK(!script.accepts(nullptr, nullptr, CollisionSource::StaticMesh));
    // The ownerless brush is nearer but invisible; the owned one is the hit.
    GeometryCollisionWorld cw;
    cw.geometry.add_box({100.f, 0.f, 78.f}, {20.f, 20.f, 20.f}, nullptr, nullptr,
                        CollisionSource::Brush);
    cw.geometry.add_box({300.f, 0.f, 78.f}, {20.f, 20.f, 20.f}, owner, nullptr,
                        CollisionSource::Brush);
    cw.geometry.finalize();
    LineTraceQuery query = script.geometry_query();
    CollisionHit hit;
    CHECK(cw.line_trace(Vec3{0.f, 0.f, 78.f}, Vec3{400.f, 0.f, 78.f}, Vec3{}, &hit, nullptr,
                        -2.f, false, SweepContact::Any, &query));
    CHECK(hit.actor == owner);
}

// UE3's octree holds every brush primitive, whatever its actor class: a Trigger
// that is not a Volume is traced like any other colliding actor, while a
// LevelStreamingVolume brush still is not collision (collision.cpp:2081).
TEST(actor_trace_reaches_brush_triggers_that_are_not_volumes) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("BrushTrigger_0");
    Object* pawns_only = f.by_name("PawnsOnlyTrigger_0");
    Object* streaming = f.by_name("BrushStreaming_0");
    CHECK(pawn && trigger && pawns_only && streaming);
    if (!pawn || !trigger || !pawns_only || !streaming) return;
    auto attach_brush = [&](Object* owner) {
        Class* cls = f.lk.find_class("Engine.BrushComponent");
        CHECK(cls != nullptr);
        if (!cls) return;
        Object* comp = f.vm.new_object(cls, owner, names().make("TestBrush"));
        Property* p = owner->cls->find_prop(names().make("CollisionComponent"));
        if (p) std::memcpy(owner->props + p->offset, &comp, sizeof comp);
        // The synthetic package carries no brush model, so the shape comes from
        // the actor's own collision radius and height.
        put_float(owner, "CollisionRadius", 20.f);
        put_float(owner, "CollisionHeight", 20.f);
        put_bool(owner, "bCollideActors", true);
    };
    attach_brush(trigger);
    attach_brush(pawns_only);
    attach_brush(streaming);
    put_vec(trigger, "Location", Vec3{100.f, 0.f, 78.f});
    put_vec(pawns_only, "Location", Vec3{200.f, 0.f, 78.f});
    put_vec(streaming, "Location", Vec3{50.f, 0.f, 78.f});
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    const ActorLineTrace all{pawn, ActorTraceTargets::All, false, false, false};
    const std::vector<CollisionHit> hits =
        actor_trace_hits(*f.world, pawn, start, end, Vec3{}, false, &all);
    bool saw_trigger = false, saw_pawns_only = false, saw_streaming = false;
    for (const CollisionHit& h : hits) {
        saw_trigger = saw_trigger || h.actor == trigger;
        saw_pawns_only = saw_pawns_only || h.actor == pawns_only;
        saw_streaming = saw_streaming || h.actor == streaming;
    }
    CHECK(saw_trigger);
    CHECK(saw_pawns_only);
    CHECK(!saw_streaming);
    // The Trigger_PawnsOnly rule now applies on the actor leg, not only to
    // cooked groups: a non-pawn source is refused, the pawn is not.
    CHECK(all.accepts(pawns_only, nullptr, CollisionSource::None));
    Object* spectator = f.by_name("WorldInfo_0");
    const ActorLineTrace from_info{spectator, ActorTraceTargets::All, false, false, false};
    CHECK(!from_info.accepts(pawns_only, nullptr, CollisionSource::None));
}

TEST(actor_collision_template_remaps_shared_components_and_self_references) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    auto* model = f.by_name("ThePawn");
    auto* child = f.component(model, 12.f, 24.f);
    auto* touching = w.prop_of(model, "Touching");
    auto& items = *reinterpret_cast<ScriptArray*>(model->props + touching->offset);
    array_resize(items, 3, sizeof(Object*));
    Object* refs[] = {child, model, nullptr};
    std::memcpy(items.data, refs, sizeof refs);
    auto* instance = w.new_subobject(model->cls, nullptr, model);
    w.instance_template_children(instance, model);
    auto* copy = w.get_object(instance, "CollisionComponent");
    CHECK(copy && copy != child && copy->outer == instance);
    const auto& cloned = *reinterpret_cast<ScriptArray*>(instance->props + touching->offset);
    CHECK_EQ(cloned.num, 3);
    CHECK(cloned.data != items.data);
    if (cloned.num != 3) return;
    std::memcpy(refs, cloned.data, sizeof refs);
    CHECK(refs[0] == copy && refs[1] == instance && !refs[2]);
    CHECK(w.get_object(model, "CollisionComponent") == child);

    // The second instance has another length and a child reachable only
    // through the array. Preserve both the alias and the original template.
    auto* sibling = f.component(model, 7.f, 14.f);
    array_resize(items, 2, sizeof(Object*));
    Object* pair[] = {child, sibling};
    std::memcpy(items.data, pair, sizeof pair);
    auto* next = w.new_subobject(model->cls, nullptr, model);
    w.instance_template_children(next, model);
    const auto& changed = *reinterpret_cast<ScriptArray*>(next->props + touching->offset);
    CHECK_EQ(changed.num, 2);
    if (changed.num != 2) return;
    std::memcpy(pair, changed.data, sizeof pair);
    CHECK(pair[0] && pair[1]);
    if (!pair[0] || !pair[1]) return;
    CHECK(pair[0] != copy && pair[0] != child && pair[0]->outer == next);
    CHECK(pair[1] != sibling && pair[1] == w.get_object(next, "CollisionComponent"));
    CHECK(pair[0] != pair[1] && pair[0]->name == child->name && pair[1]->name == sibling->name);
}

// A list of the steps of a template must give the objects that the walk gives,
// also after a write to the template that the list does not know.
TEST(me_spawn_template_survives_an_unrelated_arrival) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok || template_list_slow || copy_slow) return;
    auto& w = *f.world;
    auto* model = f.by_name("ThePawn");
    f.component(model, 12.f, 24.f)->id = model->id;
    const auto copy = [&] {
        auto* pawn = w.new_subobject(model->cls, nullptr, model);
        w.instance_template_children(pawn, model);
        return test_support::tree_text(pawn);
    };
    const auto first = copy();
    CHECK(copy() == first);
    CHECK_EQ(w.template_copies()->used(), 1u);
    std::string why;
    std::vector<Object*> exports;
    CHECK(f.lk.link_package(Package::load("Arrival", f.s.level.b.build(), &why), &exports, &why));
    CHECK(copy() == first);
    CHECK_EQ(w.template_copies()->used(), 2u);
}

TEST(template_list_copies_as_the_walk_and_sees_each_change) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    auto* model = f.by_name("ThePawn");
    auto* child = f.component(model, 12.f, 24.f);
    auto* later = f.component(model, 7.f, 14.f);
    // A list is only for objects of a package.
    child->id = later->id = model->id;
    auto* outside = f.by_name("WorldInfo_0");
    CHECK(model->id && outside && outside->id);
    auto& items = *reinterpret_cast<ScriptArray*>(model->props + w.prop_of(model, "Touching")->offset);
    const auto hold = [&](std::vector<Object*> refs) {
        array_resize(items, int(refs.size()), sizeof(Object*));
        if (!refs.empty()) std::memcpy(items.data, refs.data(), refs.size() * sizeof(Object*));
    };
    struct Restore {
        bool before = template_list_slow;
        ~Restore() { template_list_slow = before; }
    } restore;
    const auto copy = [&](bool slow, Object* first = nullptr) {
        template_list_slow = slow;
        auto* made = w.new_subobject(model->cls, nullptr, model);
        if (first) w.set_object(made, "Base", first);
        w.instance_template_children(made, model);
        return test_support::tree_text(made);
    };
    const auto used = [&] { return w.template_copies()->used(); };
    const auto refused = [&] { return w.template_copies()->refused(); };

    hold({child, model, nullptr, outside});
    const auto plain = copy(true);
    CHECK(plain.find("CylinderComponent") != std::string::npos);
    CHECK(copy(false) == plain);  // the first copy walks
    CHECK_EQ(used(), 0);
    CHECK(copy(false) == plain && copy(false) == plain);
    CHECK_EQ(used(), 2);
    CHECK_EQ(w.template_copies()->lists(), 1);

    // A plain value needs no new list, and arrives.
    put_float(child, "CollisionRadius", 99.f);
    CHECK(copy(false) == copy(true));
    CHECK(copy(false) != plain);
    CHECK_EQ(used(), 4);
    CHECK_EQ(refused(), 0);

    // Null, another object, a longer and a shorter array: the copy walks.
    const std::vector<std::vector<Object*>> writes{{child, model, later, outside}, {child, model, nullptr, later},
                                                   {child, model, nullptr, outside, nullptr}, {child, model}, {}};
    size_t walks = 0;
    for (const auto& refs : writes) {
        hold(refs);
        CHECK(copy(false) == copy(true));
        CHECK_EQ(refused(), ++walks);
    }
    hold({child, model, nullptr, outside});
    CHECK(copy(false) == copy(true));
    CHECK_EQ(used(), 5);

    // The caller may set the root first. An object of the template is a change.
    CHECK(copy(false, outside) == copy(true, outside));
    CHECK_EQ(used(), 6);
    CHECK(copy(false, later) == copy(true, later));
    CHECK_EQ(refused(), ++walks);

    // An object made at run time can go, and its address with it: no list.
    w.template_copies()->forget();
    later->id = 0;
    hold({child, later});
    CHECK(copy(false) == copy(true));
    CHECK(copy(false) == copy(true));
    CHECK_EQ(w.template_copies()->lists(), 0);
    CHECK_EQ(used(), 6);

    // The tree of the gunner has a root without a class.
    Object bare, instance;
    bare.id = model->id;
    template_list_slow = false;
    for (int i = 0; i < 3; ++i) w.instance_template_children(&instance, &bare);
    CHECK_EQ(used(), 6);
}

TEST(actor_collision_append_preserves_class_cursor_and_idle_lifespan) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    auto* cls = f.lk.find_class("Engine.Trigger");
    size_t cursor = 0;
    while (w.next_actor_of_class(cls, &cursor)) {}
    auto* actor = w.spawn(cls, nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(actor && w.next_actor_of_class(cls, &cursor) == actor);
    if (!actor) return;
    CHECK(!w.next_actor_of_class(cls, &cursor));
    char field[16] = "Health";
    w.set_float(actor, field, 31.f);
    std::strcpy(field, "LifeSpan");
    w.set_float(actor, field, .25f);
    CHECK(w.tick(.125f));
    CHECK_EQ(w.get_float(actor, "Health"), 31.f);
    CHECK_EQ(w.get_float(actor, field), .125f);
    CHECK(w.tick(.125f));
    CHECK(!w.is_live(actor));
}

TEST(touch_broadphase_tracks_spawn_move_collision_and_destroy) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    World& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    f.component(pawn, 34.f, 78.f);
    w.set_vec(pawn, "Location", Vec3{510.f, 0.f, 78.f});
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    reset_counters();
    tick_actor_collision(w, pawn);

    Object* spawned = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {},
                              Vec3{2048.f, 0.f, 78.f}, {}, nullptr, nullptr);
    CHECK(spawned != nullptr);
    if (!spawned) return;
    w.set_bool(spawned, "bCollideActors", true);
    Object* cylinder = f.component(spawned, 25.f, 25.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 0);

    // UnrealScript writes Location directly through EX_Let.
    Property* location = spawned->cls->find_prop(names().make("Location"));
    uint32_t id = 0;
    for (; id < f.lk.objects().size() && f.lk.object(id) != location; ++id) {}
    uint8_t move[2 + Linker::kScriptPtrSize + 1 + 12] = {EX_Let, EX_InstanceVariable};
    std::memcpy(move + 2, &id, sizeof id);
    move[2 + Linker::kScriptPtrSize] = EX_VectorConst;
    const Vec3 nearby{520.f, 0.f, 78.f};
    std::memcpy(move + 3 + Linker::kScriptPtrSize, &nearby, sizeof nearby);
    Frame frame;
    frame.object = spawned;
    frame.code = move;
    frame.code_size = sizeof move;
    f.vm.step(frame, spawned, nullptr);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 2);
    CHECK_EQ(g_post_touch, 1);

    w.set_bool(spawned, "bCollideActors", false);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 2);
    w.set_float(cylinder, "CollisionRadius", 0.f);
    w.set_bool(spawned, "bCollideActors", true);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 2);  // zero radius and no fallback shape
    w.set_float(cylinder, "CollisionRadius", 25.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 4);

    w.set_vec(spawned, "Location", Vec3{2048.f, 0.f, 78.f});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 4);
    w.set_vec(spawned, "Location", nearby);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 6);

    f.component(spawned, 0.f, 0.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 6);
    f.component(spawned, 25.f, 25.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 8);
    CHECK(w.destroy(spawned));
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 8);
    CHECK_EQ(array_count(pawn, "Touching"), 0);
    CHECK(w.touch_broadphase_checks() >= 16);
}

TEST(touch_broadphase_refreshes_later_actors_after_touch_callback) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    World& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    Object* first = f.by_name("Trigger_0");
    Object* later = f.by_name("Blocker");
    CHECK(pawn && first && later);
    if (!pawn || !first || !later) return;
    f.component(pawn, 34.f, 78.f);
    f.component(first, 22.f, 25.f);
    f.component(later, 22.f, 25.f);
    w.set_bool(first, "bCollideActors", true);
    w.set_bool(later, "bCollideActors", true);
    w.set_vec(pawn, "Location", Vec3{510.f, 0.f, 78.f});
    w.set_vec(first, "Location", Vec3{520.f, 0.f, 78.f});
    w.set_vec(later, "Location", Vec3{2048.f, 0.f, 78.f});
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    reset_counters();
    g_move_on_touch = later;
    tick_actor_collision(w, pawn);

    CHECK_EQ(g_post_touch, 2);
    Property* touching = pawn->cls->find_prop(names().make("Touching"));
    const auto& pairs = *reinterpret_cast<ScriptArray*>(pawn->props + touching->offset);
    CHECK_EQ(pairs.num, 2);
    if (pairs.num == 2) {
        const auto* actors = static_cast<Object* const*>(pairs.data);
        CHECK(actors[0] == first);
        CHECK(actors[1] == later);
    }
    reset_counters();
}

TEST(actor_brush_bounds_survive_package_release_and_follow_live_transform) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    World& w = *f.world;
    Object* actor = f.by_name("BrushTrigger_0");
    CHECK(actor);
    if (!actor) return;

    Pkg room;
    const auto model = room.new_export(room.imp("Chapter1_L1_P", "Class", "Model"), 0, "Brush");
    auto& body = room.b.body(model);
    body.i32(0);
    room.b.put_name(body, "None");
    body.f32(32.f).f32(8.f).f32(4.f);
    body.f32(64.f).f32(16.f).f32(8.f).f32(80.f);
    for (bool capture : {true, false}) {
        std::vector<Object*> exports;
        std::string error;
        CHECK(f.lk.link_package(Package::load("Room", room.b.build(), &error), &exports, &error));
        if (exports.size() != 1) return;
        auto* brush = exports.front();
        w.set_object(actor, "Brush", brush);
        w.set_vec(actor, "Location", {100.f, 0.f, 0.f});
        CHECK(actor_shape(w, actor).kind == ActorShape::Kind::Bounds);
        if (capture) capture_actor_brush_bounds(actor);
        brush->package->release_bytes();
        w.set_vec(actor, "Location", {200.f, 0.f, 0.f});
        const auto shape = actor_shape(w, actor);
        CHECK(shape.kind == (capture ? ActorShape::Kind::Bounds : ActorShape::Kind::None));
        if (capture) {
            CHECK_EQ(shape.location.x, 232.f);
            CHECK_EQ(shape.location.y, 8.f);
            CHECK_EQ(shape.half_extent.x, 64.f);
            CHECK_EQ(shape.half_extent.y, 16.f);
            CHECK_EQ(shape.half_extent.z, 8.f);
        }
        w.set_object(actor, "Brush", nullptr);
        CHECK(f.lk.unload_package("Room", {brush}));
        CHECK(!f.lk.find("Room.Brush"));
    }
}

TEST(actor_brush_prepivot_rotates_scales_and_refreshes_cached_cells) {
    Fixture f(false, true);
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    auto* volume = f.by_name("PhysicsVolume_0");
    auto* pawn = f.by_name("ThePawn");
    f.component(pawn, 34.f, 78.f);
    w.set_object(volume, "Brush", f.lk.find("Chapter1_L1_P.TestBrush"));
    w.set_vec(volume, "Location", {100, 200, 300});
    w.set_rot(volume, "Rotation", {0, 16384, 0});
    w.set_float(volume, "DrawScale", 2);
    w.set_vec(volume, "DrawScale3D", {1, 1.5f, 2});
    w.set_vec(volume, "PrePivot", {128, 20, 10});
    // TestBrush has local centre (128,0,0). After subtracting the pivot
    // and scaling, yaw 90 takes (0,-60,-40) to (60,0,-40).
    const auto shape = actor_shape(w, volume);
    CHECK_NEAR(shape.location.x, 160.f, .01f);
    CHECK_NEAR(shape.location.y, 200.f, .01f);
    CHECK_NEAR(shape.location.z, 260.f, .01f);
    CHECK_NEAR(shape.half_extent.x, 192.f, .01f);
    CHECK_NEAR(shape.half_extent.y, 320.f, .01f);
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    reset_counters();
    put_vec(pawn, "Location", {160, 200, 260});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_entered, 1);
    put_vec(pawn, "Location", {160, -1848, 260});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_left, 1);
    // Model a raw script store after the tick's poll. The individual
    // bounds are current, but the new cell is first visited next tick.
    put_vec(volume, "PrePivot", {1152, 20, 10});
    CHECK_NEAR(actor_shape(w, volume).location.y, -1848.f, .01f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_entered, 1);
    CHECK(w.tick(1.f / 30.f));
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_entered, 2);
}

TEST(touch_broadphase_uses_transformed_brush_volume_bounds) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    World& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    Object* volume = f.by_name("PhysicsVolume_0");
    Object* brush = f.lk.find("Chapter1_L1_P.TestBrush");
    CHECK(pawn && volume && brush);
    if (!pawn || !volume || !brush) return;

    f.component(pawn, 34.f, 78.f);
    w.set_object(volume, "Brush", brush);
    w.set_vec(volume, "Location", Vec3{440.f, 0.f, 78.f});
    CHECK(actor_shape(w, volume).kind == ActorShape::Kind::Bounds);
    w.set_vec(pawn, "Location", Vec3{2048.f, 0.f, 78.f});
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    reset_counters();
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_entered, 0);
    w.set_vec(pawn, "Location", Vec3{728.f, 0.f, 78.f});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_entered, 1);
    CHECK(w.get_object(pawn, "PhysicsVolume") == volume);
    w.set_vec(pawn, "Location", Vec3{2048.f, 0.f, 78.f});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_left, 1);
    CHECK(w.get_object(pawn, "PhysicsVolume") == nullptr);
}

TEST(trigger_volume_touches_after_its_model_package_is_released) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    World& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    Object* volume = f.by_name("TriggerVolume_0");
    Object* brush = f.lk.find("Chapter1_L1_P.TestBrush");
    Class* component_class = f.lk.find_class("Engine.BrushComponent");
    CHECK(pawn && volume && brush && component_class);
    if (!pawn || !volume || !brush || !component_class) return;
    Object* component = f.vm.new_object(component_class, volume, names().make("TriggerBrush"));
    CHECK(component);
    if (!component) return;
    f.component(pawn, 34.f, 78.f);
    w.set_object(component, "Brush", brush);
    auto* collision = volume->cls->find_prop(names().make("CollisionComponent"));
    CHECK(collision && collision->pk == PropKind::Component);
    if (!collision || collision->pk != PropKind::Component) return;
    std::memcpy(volume->props + collision->offset, &component, sizeof component);
    put_bool(pawn, "bCollideActors", true);
    put_bool(volume, "bCollideActors", true);

    const size_t names_before_capture = names().size();
    w.capture_volume_model_bounds(f.lk.objects());
    CHECK_EQ(names().size(), names_before_capture);
    CHECK(actor_shape(w, volume).kind == ActorShape::Kind::Bounds);
    brush->package->release_bytes();
    put_vec(volume, "Location", Vec3{440.f, 0.f, 78.f});
    const auto shape = actor_shape(w, volume);
    CHECK(shape.kind == ActorShape::Kind::Bounds);
    CHECK(shape.component == component);
    CHECK_EQ(shape.location.x, 568.f);
    CHECK_EQ(shape.half_extent.x, 160.f);

    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    reset_counters();
    put_vec(pawn, "Location", Vec3{2048.f, 0.f, 78.f});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_entered, 0);
    put_vec(pawn, "Location", Vec3{728.f, 0.f, 78.f});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_entered, 1);
    CHECK_EQ(g_touch, 1);
    CHECK_EQ(array_count(volume, "Touching"), 1);
    put_vec(pawn, "Location", Vec3{2048.f, 0.f, 78.f});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_left, 1);
    CHECK_EQ(g_untouch, 1);
}

namespace {

uint8_t* field_address(Object* o, const char* name) {
    Property* p = o->cls->find_prop(names().make(name));
    return p ? o->props + p->offset : nullptr;
}

std::vector<std::string> touching_names(Object* o) {
    std::vector<std::string> out;
    Property* p = o->cls->find_prop(names().make("Touching"));
    const auto& pairs = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    for (int32_t i = 0; i < pairs.num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(pairs.data) + size_t(i) * sizeof v, sizeof v);
        out.push_back(v ? names().str(v->name) : "-");
    }
    return out;
}

// Runs one scenario on a fresh world with the full scan and with the checked
// index, and returns both event logs (the Touching array of the pawn is
// appended after each tick).
template<class Scenario>
void compare_modes(Scenario scenario,
                   TouchBroadphaseMode indexed = TouchBroadphaseMode::Check) {
    std::vector<std::string> logs[2];
    for (int mode = 0; mode < 2; ++mode) {
        Fixture f;
        CHECK(f.ok);
        if (!f.ok) return;
        reset_counters();
        actor_collision_reset();
        actor_collision_bind(f.lk);
        f.world->configure_touch_broadphase(mode ? indexed : TouchBroadphaseMode::Off);
        g_events = &logs[mode];
        scenario(f, logs[mode]);
        if (mode && indexed == TouchBroadphaseMode::Check)
            CHECK(f.world->touch_broadphase_checks() > 0);
        reset_counters();
        actor_collision_reset();
    }
    CHECK(!logs[0].empty());
    CHECK_EQ(logs[0].size(), logs[1].size());
    for (size_t i = 0; i < logs[0].size() && i < logs[1].size(); ++i) {
        if (logs[0][i] != logs[1][i])
            std::printf("    event %zu: full scan '%s', index '%s'\n", i, logs[0][i].c_str(),
                        logs[1][i].c_str());
        CHECK(logs[0][i] == logs[1][i]);
    }
}

void tick_and_log(Fixture& f, Object* pawn, std::vector<std::string>& log) {
    tick_actor_collision(*f.world, pawn);
    std::string row = "pawn touching";
    for (const std::string& n : touching_names(pawn)) row += " " + n;
    log.push_back(row);
}

}  // namespace

TEST(actor_collision_watch_keeps_packed_gates_and_shape_changes_in_sync) {
    compare_modes([](Fixture& f, std::vector<std::string>& log) {
        auto* pawn = f.by_name("ThePawn");
        auto* trigger = f.by_name("Trigger_0");
        f.component(pawn, 34.f, 78.f);
        auto* component = f.component(trigger, 22.f, 25.f);
        put_vec(pawn, "Location", {0.f, 0.f, 78.f});
        put_vec(trigger, "Location", {80.f, 0.f, 78.f});
        for (int i = 0; i < 32; ++i) {
            // Exercise every mask combination, including an unrelated bit
            // and changes to bounds while the actor is ineligible.
            put_bool(trigger, "bCollideActors", (i & 1) != 0);
            put_bool(trigger, "bWorldGeometry", (i & 2) != 0);
            put_bool(trigger, "bHidden", (i & 4) != 0);
            put_float(component, "CollisionRadius", (i & 8) ? 60.f : 22.f);
            tick_and_log(f, pawn, log);
        }
    });

    // Both exclusion bits change before the same poll. Removing the
    // first gate must not skip the actor swapped into its slot.
    compare_modes([](Fixture& f, std::vector<std::string>& log) {
        auto* pawn = f.by_name("ThePawn");
        auto* a = f.by_name("Trigger_0");
        auto* b = f.by_name("Blocker");
        for (auto* actor : {pawn, a, b}) {
            f.component(actor, 30.f, 50.f);
            put_vec(actor, "Location", {10, 0, 50});
        }
        put_bool(a, "bCollideActors", false);
        put_bool(b, "bCollideActors", true);
        put_bool(b, "bWorldGeometry", true);
        tick_and_log(f, pawn, log);
        CHECK_EQ(g_touch, 0);
        put_bool(a, "bWorldGeometry", false);
        put_bool(a, "bCollideActors", true);
        put_bool(b, "bWorldGeometry", false);
        tick_and_log(f, pawn, log);
        CHECK_EQ(g_touch, 4);
        put_vec(a, "Location", {2048, 0, 50});
        put_bool(b, "bCollideActors", false);
        tick_and_log(f, pawn, log);
        CHECK_EQ(g_untouch, 4);
    });
}

// Natives and C++ code move actors and change collision through raw memory,
// including through an address kept across spawn and destroy. The index sees
// every change at the next query without any write notification.
TEST(touch_broadphase_sees_raw_writes_without_notification) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    World& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    Object* blocker = f.by_name("Blocker");
    CHECK(pawn && trigger && blocker);
    if (!pawn || !trigger || !blocker) return;
    f.component(pawn, 34.f, 78.f);
    Object* comp = f.component(trigger, 22.f, 25.f);
    put_vec(pawn, "Location", Vec3{510.f, 0.f, 78.f});
    put_vec(trigger, "Location", Vec3{4096.f, 0.f, 78.f});
    put_bool(trigger, "bCollideActors", true);
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    reset_counters();
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 0);

    // A native keeps the out address of Location while the list changes.
    uint8_t* location = field_address(trigger, "Location");
    Object* spawned = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {},
                              Vec3{9000.f, 0.f, 78.f}, {}, nullptr, nullptr);
    CHECK(spawned != nullptr);
    CHECK(w.destroy(blocker));
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 0);
    const Vec3 near{520.f, 0.f, 78.f};
    std::memcpy(location, &near, sizeof near);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 2);

    // Collision toggles written as raw bits.
    put_bool(trigger, "bCollideActors", false);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 2);
    put_bool(trigger, "bCollideActors", true);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 4);
    put_bool(trigger, "bWorldGeometry", true);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 4);
    put_bool(trigger, "bWorldGeometry", false);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 6);

    // Size and component changes.
    put_float(comp, "CollisionHeight", 0.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 6);
    put_float(comp, "CollisionHeight", 25.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 8);
    put_vec(trigger, "Location", Vec3{1500.f, 0.f, 78.f});
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 8);
    Object* wide = f.component(trigger, 1000.f, 25.f);  // raw pointer swap
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 10);
    put_float(wide, "CollisionRadius", 100.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_untouch, 10);
    // Without a component the actor's own cylinder applies.
    Object* none = nullptr;
    std::memcpy(field_address(trigger, "CollisionComponent"), &none, sizeof none);
    put_float(trigger, "CollisionRadius", 1200.f);
    put_float(trigger, "CollisionHeight", 25.f);
    tick_actor_collision(w, pawn);
    CHECK_EQ(g_touch, 12);
    CHECK(w.touch_broadphase_checks() >= 14);
}

// Touch callbacks that spawn and destroy actors, and move an existing pair
// apart, give the same events and order with and without the index.
TEST(touch_broadphase_matches_full_scan_when_callbacks_spawn_and_destroy) {
    compare_modes([](Fixture& f, std::vector<std::string>& log) {
        World& w = *f.world;
        Object* pawn = f.by_name("ThePawn");
        Object* trigger = f.by_name("Trigger_0");
        Object* blocker = f.by_name("Blocker");
        f.component(pawn, 34.f, 78.f);
        f.component(trigger, 22.f, 25.f);
        f.component(blocker, 22.f, 25.f);
        put_bool(trigger, "bCollideActors", true);
        put_bool(blocker, "bCollideActors", true);
        put_vec(pawn, "Location", Vec3{510.f, 0.f, 78.f});
        put_vec(trigger, "Location", Vec3{520.f, 0.f, 78.f});
        put_vec(blocker, "Location", Vec3{530.f, 0.f, 78.f});
        // A later actor that a callback moves onto the pawn in the same pass.
        Object* mover = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {},
                                Vec3{7000.f, 0.f, 78.f}, {}, nullptr, nullptr);
        if (!mover) return;
        mover->name = names().make("Mover");
        f.component(mover, 22.f, 25.f);
        put_bool(mover, "bCollideActors", true);
        Object* spawned = nullptr;
        int touches = 0;
        g_touch_hook = [&](Object* self, Object*) {
            ++touches;
            if (self == trigger && !spawned) {
                // Destroy a later overlapping actor, move another one in and
                // spawn a new one on top of the pawn, past the end of this
                // pass.
                w.destroy(blocker);
                put_vec(mover, "Location", Vec3{500.f, 0.f, 78.f});
                spawned = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr,
                                  names().make("Spawned"), Vec3{505.f, 0.f, 78.f}, {}, nullptr,
                                  nullptr);
                if (spawned) {
                    spawned->name = names().make("Spawned");
                    f.component(spawned, 22.f, 25.f);
                    put_bool(spawned, "bCollideActors", true);
                }
            } else if (self == spawned && touches < 12) {
                // Push the first pair apart from inside the pass.
                put_vec(trigger, "Location", Vec3{6000.f, 0.f, 78.f});
            }
        };
        tick_and_log(f, pawn, log);
        tick_and_log(f, pawn, log);
        put_vec(trigger, "Location", Vec3{520.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        if (spawned) w.destroy(spawned);
        tick_and_log(f, pawn, log);
        put_vec(pawn, "Location", Vec3{-3000.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        g_touch_hook = nullptr;
    });
}

TEST(touch_broadphase_volume_rebinds_after_same_cell_height_change_and_unload) {
    compare_modes([](Fixture& f, std::vector<std::string>& log) {
        auto* pawn = f.by_name("ThePawn");
        auto* volume = f.by_name("TriggerVolume_0");
        f.component(pawn, 30.f, 50.f);
        put_vec(pawn, "Location", {100,100,0});
        put_vec(volume, "Location", {100,100,200});
        put_float(volume, "CollisionRadius", 100.f);
        put_float(volume, "CollisionHeight", 149.f);
        tick_and_log(f, pawn, log);
        tick_and_log(f, pawn, log);
        CHECK_EQ(g_entered, 0);
        put_float(volume, "CollisionHeight", 150.f);
        actor_refresh_collision_components(volume);
        tick_and_log(f, pawn, log);
        CHECK_EQ(g_entered, 1);
        put_vec(volume, "Location", {100,100,201});
        actor_refresh_collision_components(volume);
        tick_and_log(f, pawn, log);
        CHECK_EQ(g_left, 1);
        actor_collision_remove(*f.world, {volume});
        f.world->destroy(volume);
        tick_and_log(f, pawn, log);
    });
}

// Volume entry and exit, a volume destroyed while the pawn is inside, and a
// volume moved after its shape was cached (the cache keeps the first shape in
// both modes).
TEST(touch_broadphase_matches_full_scan_for_volumes) {
    // ActorEnteredVolume can move the pawn before the next volume test.
    compare_modes([](Fixture& f, std::vector<std::string>& log) {
        auto* pawn = f.by_name("ThePawn");
        auto* first = f.by_name("TriggerVolume_0");
        auto* second = f.by_name("PhysicsVolume_0");
        f.component(pawn, 30.f, 50.f);
        for (auto* v : {first, second}) {
            put_float(v, "CollisionRadius", 100.f);
            put_float(v, "CollisionHeight", 100.f);
        }
        put_vec(first, "Location", {});
        put_vec(second, "Location", {1500, 0, 0});
        put_vec(pawn, "Location", {});
        g_touch_hook = [&](Object* self, Object*) {
            if (self == first) put_vec(pawn, "Location", {1500, 0, 0});
        };
        tick_and_log(f, pawn, log);
        g_touch_hook = nullptr;
        CHECK_EQ(g_entered, 2);
    });
    compare_modes([](Fixture& f, std::vector<std::string>& log) {
        World& w = *f.world;
        Object* pawn = f.by_name("ThePawn");
        Object* trigger_volume = f.by_name("TriggerVolume_0");
        Object* physics = f.by_name("PhysicsVolume_0");
        f.component(pawn, 34.f, 78.f);
        for (Object* v : {trigger_volume, physics}) {
            put_float(v, "CollisionRadius", 300.f);
            put_float(v, "CollisionHeight", 200.f);
        }
        put_vec(trigger_volume, "Location", Vec3{0.f, 0.f, 0.f});
        put_vec(physics, "Location", Vec3{900.f, 0.f, 0.f});
        int entered = 0;
        g_touch_hook = [&](Object* self, Object*) {
            // The first volume entry moves the physics volume onto the pawn
            // before its shape has been cached.
            if (self == trigger_volume && ++entered == 1)
                put_vec(physics, "Location", Vec3{100.f, 0.f, 0.f});
        };
        put_vec(pawn, "Location", Vec3{5000.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        put_vec(pawn, "Location", Vec3{50.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        put_vec(physics, "Location", Vec3{4000.f, 0.f, 0.f});  // cached: no effect
        tick_and_log(f, pawn, log);
        put_vec(pawn, "Location", Vec3{850.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        put_vec(pawn, "Location", Vec3{50.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        ObjectSet removed{trigger_volume};
        actor_collision_remove(w, removed);
        w.destroy(trigger_volume);
        tick_and_log(f, pawn, log);
        put_vec(pawn, "Location", Vec3{-5000.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        g_touch_hook = nullptr;
    });
}

// Bounds the grid cannot hold (over 64 cells, non-finite) stay candidates on
// every query, zero sizes never touch, and a huge pawn scans the whole list.
TEST(touch_broadphase_matches_full_scan_for_huge_and_zero_bounds) {
    compare_modes([](Fixture& f, std::vector<std::string>& log) {
        Object* pawn = f.by_name("ThePawn");
        Object* trigger = f.by_name("Trigger_0");
        Object* blocker = f.by_name("Blocker");
        f.component(pawn, 34.f, 78.f);
        Object* huge = f.component(trigger, 1.0e6f, 25.f);
        Object* zero = f.component(blocker, 0.f, 25.f);
        put_bool(trigger, "bCollideActors", true);
        put_bool(blocker, "bCollideActors", true);
        put_vec(pawn, "Location", Vec3{510.f, 0.f, 78.f});
        put_vec(trigger, "Location", Vec3{900000.f, 0.f, 78.f});
        put_vec(blocker, "Location", Vec3{510.f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        put_vec(trigger, "Location", Vec3{2.0e6f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        put_float(huge, "CollisionRadius", 3.0e6f);
        tick_and_log(f, pawn, log);
        const float nan = std::numeric_limits<float>::quiet_NaN();
        put_vec(trigger, "Location", Vec3{nan, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        put_vec(trigger, "Location", Vec3{3.0e8f, 0.f, 78.f});
        tick_and_log(f, pawn, log);
        put_float(huge, "CollisionRadius", std::numeric_limits<float>::infinity());
        tick_and_log(f, pawn, log);
        put_float(zero, "CollisionRadius", 22.f);
        tick_and_log(f, pawn, log);
        put_float(zero, "CollisionRadius", 0.f);
        tick_and_log(f, pawn, log);
        // A pawn too large for the grid is a full scan.
        put_float(huge, "CollisionRadius", 22.f);
        put_vec(trigger, "Location", Vec3{-60000.f, 0.f, 78.f});
        Object* pawn_comp = f.component(pawn, 70000.f, 78.f);
        tick_and_log(f, pawn, log);
        put_float(pawn_comp, "CollisionRadius", 34.f);
        tick_and_log(f, pawn, log);
    });
}

namespace {

// Emulates the allocator handing a freed object's address to a new object:
// `reused` takes over the class, properties and name of `fresh`, which keeps
// the old ones so the test never touches freed memory.
void reuse_address(Object* reused, Object* fresh) {
    std::swap(reused->cls, fresh->cls);
    std::swap(reused->props, fresh->props);
    std::swap(reused->name, fresh->name);
    std::swap(reused->archetype, fresh->archetype);
    std::swap(reused->state, fresh->state);
}

// A streaming unload frees a level's actors and components. A later load or
// spawn can get the same addresses before the pawn queries again.
//   Actor reuse: the next query comes after the new actor took the address
//   of the removed one at the same list position (needs the epoch bump in
//   actor_collision_remove).
//   Component reuse: a query runs between the unload notifications and the
//   free, then a new component takes the freed address (needs the linker
//   generation check).
//   The component of an actor that stays leaves with the level. His watch
//   reads the size inside the freed block, and his pointer looks the same
//   once the next component has the address. In the last case a query runs
//   between the notifications and the last word before the free.
enum class Reuse { Actor, Component, Listed, ListedAfterQuery };
void unload_and_reuse(Fixture& f, std::vector<std::string>& log, Reuse reuse) {
    const bool listed = reuse == Reuse::Listed || reuse == Reuse::ListedAfterQuery;
    World& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    f.component(pawn, 34.f, 78.f);
    put_vec(pawn, "Location", Vec3{510.f, 0.f, 78.f});

    // The last actor of the list is a volume of a streamed level, and a far
    // trigger uses a component from that level.
    Object* volume = w.spawn(f.lk.find_class("Engine.PhysicsVolume"), nullptr, {},
                             Vec3{5000.f, 0.f, 0.f}, {}, nullptr, nullptr);
    if (!volume) return;
    put_float(volume, "CollisionRadius", 100.f);
    put_float(volume, "CollisionHeight", 100.f);
    Object* comp = f.component(trigger, 22.f, 25.f);
    put_bool(trigger, "bCollideActors", true);
    put_vec(trigger, "Location", Vec3{1500.f, 0.f, 78.f});
    tick_and_log(f, pawn, log);

    // The notifications of Streaming::unload_level.
    ObjectSet removed{volume};
    if (listed) removed.insert(comp);
    actor_collision_remove(w, removed);
    w.remove_level(removed);

    if (reuse != Reuse::Actor) {
        if (reuse != Reuse::Listed) tick_and_log(f, pawn, log);
        if (listed) actor_collision_leave(w, removed);
        // The package unload frees the component and ends the linker
        // generation; the next level's component, four times wider, gets
        // the same address.
        Object* wide = f.vm.new_object(f.lk.find_class("Engine.CylinderComponent"), nullptr,
                                       names().make("WideCylinder"));
        put_float(wide, "CollisionRadius", 1200.f);
        put_float(wide, "CollisionHeight", 25.f);
        reuse_address(comp, wide);
        Linker ended;
        if (!listed) {
            ended.add_package(Package::load("Ended", f.s.level.b.build(), nullptr));
            ended.link();
        }
    } else {
        // A trigger of the next level gets the volume's address and the same
        // list position, on top of the pawn.
        Object* fresh = f.vm.new_object(f.lk.find_class("Engine.Trigger"), nullptr,
                                        names().make("Reloaded"));
        reuse_address(volume, fresh);
        w.adopt_streamed_level(nullptr, {volume});
        f.component(volume, 22.f, 25.f);
        put_bool(volume, "bCollideActors", true);
        put_vec(volume, "Location", Vec3{520.f, 0.f, 78.f});
    }
    tick_and_log(f, pawn, log);
    tick_and_log(f, pawn, log);
}

}  // namespace

TEST(touch_broadphase_drops_entries_when_unloaded_addresses_are_reused) {
    for (const auto reuse : {Reuse::Actor, Reuse::Component, Reuse::Listed, Reuse::ListedAfterQuery}) {
        const auto scenario = [reuse](Fixture& f, std::vector<std::string>& log) {
            unload_and_reuse(f, log, reuse);
        };
        compare_modes(scenario, TouchBroadphaseMode::On);
        compare_modes(scenario);
    }
}

// Actors of a level leave from the middle of the list. The others keep their
// entries, and the kept index answers like a new one.
TEST(touch_broadphase_keeps_the_actors_that_stay) {
    const auto scenario = [](Fixture& f, std::vector<std::string>& log) {
        check_level_index = true;
        World& w = *f.world;
        Object* pawn = f.by_name("ThePawn");
        f.component(pawn, 34.f, 78.f);
        std::vector<Object*> triggers;
        const auto spawn = [&](float x) {
            Object* trigger = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {}, Vec3{x, 0.f, 78.f}, {}, nullptr, nullptr);
            CHECK(trigger != nullptr);
            if (!trigger) return;
            f.component(trigger, 22.f, 25.f);
            put_bool(trigger, "bCollideActors", triggers.size() % 3 != 2);
            triggers.push_back(trigger);
        };
        for (int i = 0; i < 9; ++i) spawn(500.f + 40.f * float(i));
        const auto walk = [&] {
            for (float x : {0.f, 520.f, 600.f, 700.f, 800.f}) {
                put_vec(pawn, "Location", Vec3{x, 0.f, 78.f});
                tick_and_log(f, pawn, log);
            }
        };
        walk();
        const auto before = touch_index_builds;
        ObjectSet removed;
        for (int i : {1, 2, 5}) removed.insert(triggers[size_t(i)]);
        actor_collision_remove(w, removed);
        w.remove_level(removed);
        spawn(660.f);
        walk();
        actor_collision_leave(w, removed);
        spawn(700.f);
        walk();
        // One level leaves and another one arrives with no query between them,
        // then the actors of the first come back at the same addresses.
        removed = {};
        for (int i : {3, 6, 7}) removed.insert(triggers[size_t(i)]);
        actor_collision_remove(w, removed);
        w.remove_level(removed);
        actor_collision_leave(w, removed);
        spawn(620.f);
        spawn(640.f);
        walk();
        // A level that leaves marks its actors as deleted. Another load has them without the mark.
        const auto come_back = [&](const std::vector<Object*>& actors) {
            for (Object* a : actors) put_bool(a, "bDeleteMe", false);
            w.adopt_streamed_level(nullptr, actors);
        };
        come_back({triggers[3], triggers[6], triggers[7]});
        const auto rows = std::ptrdiff_t(log.size());
        walk();
        CHECK(std::any_of(log.begin() + rows, log.end(), [&](const std::string& row) {
            return row.find(names().str(triggers[3]->name)) != std::string::npos; }));
        actor_collision_remove(w, removed);
        w.remove_level(removed);
        actor_collision_leave(w, removed);
        come_back({triggers[7], triggers[3], triggers[6]});
        walk();
        // The last actor of the list goes and comes back while a level leaves, with
        // no query between them. A new actor is then in front of one that stays.
        removed = {triggers[0]};
        const auto last = std::find(triggers.begin(), triggers.end(), w.actors().back());
        CHECK(last != triggers.end());
        if (last == triggers.end()) return;
        Object* back = *last;
        put_vec(back, "Location", Vec3{900.f, 0.f, 78.f});
        put_bool(back, "bCollideActors", true);
        put_bool(back, "bBlockActors", true);
        walk();
        actor_collision_remove(w, removed);
        w.remove_level(removed);
        actor_collision_leave(w, removed);
        w.remove_level({back});
        spawn(860.f);
        Object* fresh = triggers.back();
        put_bool(fresh, "bCollideActors", true);
        put_bool(fresh, "bBlockActors", true);
        come_back({back});
        CHECK(w.actors().back() == back && w.actors()[w.actors().size() - 2] == fresh);
        for (float x : {860.f, 900.f, 880.f, 0.f}) {
            put_vec(pawn, "Location", Vec3{x, 0.f, 78.f});
            actor_refresh_destination_touches(w, pawn);
            tick_and_log(f, pawn, log);
            std::string row = "hits";
            for (const auto& hit : actor_trace_hits(w, pawn, {820.f, 0.f, 78.f}, {1000.f, 0.f, 78.f}, {}, false))
                row += hit.actor == fresh ? " new" : hit.actor == back ? " back" : " other";
            log.push_back(row);
        }
        CHECK(log.back().find("new") != std::string::npos && log.back().find("back") != std::string::npos);
        CHECK_EQ(touch_index_builds, before);
        check_level_index = false;
    };
    compare_modes(scenario, TouchBroadphaseMode::On);
    compare_modes(scenario);
}

// Destroyed actors are freed without a new object_generation(), and a new actor
// can get the address of one. The lists of the traces ask again after the notice.
TEST(trace_lists_do_not_know_an_address_after_its_object_has_gone) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
    summary.version = 536;
    summary.licensee = 43;
    World& w = *f.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    Object* trigger = f.by_name("Trigger_0");
    f.component(trigger, 22.f, 25.f);
    put_bool(trigger, "bCollideActors", true);
    const auto listed = [&] {
        const auto& list = w.motion_candidates(false);
        return std::find(list.begin(), list.end(), trigger) != list.end();
    };
    CHECK(listed());
    const auto generation = object_generation();
    w.remove_level({trigger});
    actor_collision_leave(w, {trigger});
    put_bool(trigger, "bCollideActors", false);  // what comes next at this address, with no store reported
    w.adopt_streamed_level(nullptr, {trigger});
    CHECK(!listed());
    actor_collision_leave(w, {trigger});  // and with the list of actors as it is
    put_bool(trigger, "bCollideActors", true);
    CHECK(listed());
    CHECK_EQ(object_generation(), generation);
}

// A spawn or a destroy moves actors in the lists of the traces. Those that stay
// keep their records, and the kept lists are the ones that a new walk makes.
TEST(trace_lists_keep_the_actors_that_stay) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto& summary = const_cast<PackageSummary&>(f.lk.packages().front()->summary());
    summary.version = 536;
    summary.licensee = 43;
    World& w = *f.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    std::vector<Object*> triggers;
    // One in each four is in no list, one only in the list of the traces.
    const auto spawn = [&] {
        Object* t = w.spawn(f.lk.find_class("Engine.Trigger"), nullptr, {}, Vec3{40.f * float(triggers.size()), 0.f, 78.f}, {}, nullptr, nullptr);
        CHECK(t != nullptr);
        if (!t) return;
        f.component(t, 22.f, 25.f + float(triggers.size()));
        put_bool(t, "bCollideActors", triggers.size() % 4 != 1);
        put_bool(t, "bWorldGeometry", triggers.size() % 4 == 2);
        triggers.push_back(t);
    };
    // Actors looked at for the lists of now, which have to be right.
    const auto looked_at = [&] {
        const auto before = trace_list_visits;
        const auto motion = w.motion_candidates(false), sweep = w.motion_candidates(true);
        const auto visits = trace_list_visits - before;
        actor_collision_note_store();  // the next query walks over all of them
        CHECK(motion == w.motion_candidates(false));
        CHECK(sweep == w.motion_candidates(true));
        CHECK(sweep.size() < motion.size() && motion.size() < w.actors().size());
        CHECK_EQ(trace_list_visits - before - visits, w.actors().size());
        return visits;
    };
    for (int i = 0; i < 12; ++i) spawn();
    CHECK_EQ(looked_at(), w.actors().size());
    check_level_index = true;  // compares the records of the lists too, and looks at every actor once more
    const auto changed = [&] { return looked_at() - w.actors().size(); };
    spawn();
    CHECK_EQ(changed(), 1u);
    spawn();
    spawn();
    CHECK_EQ(changed(), 2u);
    CHECK(w.destroy(triggers[4]));  // from the middle
    CHECK_EQ(changed(), 0u);
    CHECK(w.destroy(triggers[1]));  // was in no list
    CHECK(w.destroy(triggers[2]));
    CHECK(w.destroy(triggers.back()));
    CHECK_EQ(changed(), 0u);
    CHECK(w.destroy(triggers[7]));
    spawn();
    CHECK_EQ(changed(), 1u);
    // The order of the list changes: these come back behind the others.
    const ObjectSet moved{triggers[3], triggers[8], triggers[9]};
    w.remove_level(moved);
    w.adopt_streamed_level(nullptr, {triggers[9], triggers[3], triggers[8]});
    CHECK(changed() <= 3);
    // A store and a spawn: the kept answers are old.
    w.set_bool(triggers[10], "bCollideActors", false);
    spawn();
    CHECK_EQ(looked_at(), w.actors().size());
    // The former way, and back to this one.
    trace_lists_slow = true;
    spawn();
    CHECK_EQ(looked_at(), w.actors().size());
    trace_lists_slow = false;
    spawn();
    CHECK_EQ(looked_at(), w.actors().size());
    spawn();
    CHECK_EQ(changed(), 1u);
    // One change after the other, with no full walk between them.
    check_level_index = false;
    const auto visits = trace_list_visits;
    for (int i = 0; i < 4; ++i) {
        spawn();
        w.motion_candidates(false);
    }
    CHECK(w.destroy(triggers[triggers.size() - 3]));
    w.motion_candidates(true);
    spawn();
    CHECK_EQ(trace_list_visits - visits, 4u);
    CHECK_EQ(looked_at(), 1u);
    // Objects that were freed without a word to this index: another actor can be
    // at an address in the lists. Then a spawn must not keep a single answer.
    const auto listed = [&](Object* actor) {
        const auto& list = w.motion_candidates(false);
        return std::find(list.begin(), list.end(), actor) != list.end();
    };
    CHECK(listed(triggers[0]));
    put_bool(triggers[0], "bCollideActors", false);  // no store reported
    actor_collision_forget_objects({triggers[0]});
    spawn();
    CHECK(!listed(triggers[0]));
    put_bool(triggers[0], "bCollideActors", true);
    ++g_object_generation;
    spawn();
    CHECK(listed(triggers[0]));
}

// The box of a model that has gone says nothing about the next model there.
TEST(touch_broadphase_forgets_the_box_of_a_model_that_leaves) {
    Fixture f(false, true);
    CHECK(f.ok);
    if (!f.ok) return;
    auto& w = *f.world;
    Object* pawn = f.by_name("ThePawn");
    Object* volume = f.by_name("TriggerVolume_0");
    Object* model = f.lk.find("Chapter1_L1_P.TestBrush");
    auto* component = f.vm.new_object(f.lk.find_class("Engine.BrushComponent"), volume, names().make("Gate"));
    f.component(pawn, 20.f, 20.f);
    put_bool(pawn, "bCollideActors", true);
    put_bool(volume, "bCollideActors", true);
    put_vec(pawn, "Location", {0.f, 150.f, 0.f});
    put_float(volume, "DrawScale", 1.f);
    put_vec(volume, "DrawScale3D", {1.f, 1.f, 1.f});
    w.set_object(component, "Brush", model);
    const auto* primary = volume->cls->find_prop(names().make("CollisionComponent"));
    std::memcpy(volume->props + primary->offset, &component, sizeof component);
    w.capture_volume_model_bounds(f.lk.objects());
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
    check_level_index = true;
    actor_refresh_destination_touches(w, pawn);
    // The whole announcement of a departure. A model of a package stays in memory here.
    f.vm.free_objects({model});
    bool same = true;
    try {
        actor_refresh_destination_touches(w, pawn);
    } catch (const std::logic_error& e) {
        std::printf("    %s\n", e.what());
        same = false;
    }
    CHECK(same);
    check_level_index = false;
}

// The bindings of the classes last until a class leaves.
TEST(collision_classes_stay_until_a_class_leaves) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    for (const bool owns : {false, true}) {
        Pkg room;
        if (owns) room.add_class("RoomTrigger", room.imp("Core", "Class", "Object"), {}, {});
        else room.add_actor_export(room.imp("Engine", "Class", "Trigger"), "RoomTrigger_0");
        std::vector<Object*> exports;
        std::string error;
        CHECK(f.lk.link_package(Package::load("Room", room.b.build(), nullptr), &exports, &error));
        ObjectSet removed;
        for (Object* o : exports) if (o) removed.insert(o);
        CHECK(!removed.empty());
        const auto objects = object_generation(), classes = class_generation();
        f.lk.clear_departed({"Room"}, removed);
        CHECK_EQ(object_generation(), objects + 1);
        CHECK_EQ(class_generation(), classes + owns);
    }
}

// The private linker of an arriving level has given its objects to the live one
// when it goes. No address of the live world has gone with it.
TEST(touch_broadphase_stays_when_an_empty_linker_goes) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    f.world->configure_touch_broadphase(TouchBroadphaseMode::On);
    auto* pawn = f.by_name("ThePawn");
    f.component(pawn, 34.f, 78.f);
    std::vector<std::string> log;
    const auto built_after = [&](bool owner, bool slow) {
        tick_and_log(f, pawn, log);
        const auto before = touch_index_builds;
        {
            arrival_index_slow = slow;
            Linker gone;
            if (owner) {
                gone.add_package(Package::load("Gone", f.s.level.b.build(), nullptr));
                gone.link();
            }
        }
        arrival_index_slow = false;
        tick_and_log(f, pawn, log);
        return touch_index_builds - before;
    };
    CHECK_EQ(built_after(false, false), 0u);
    CHECK_EQ(built_after(true, false), 1u);  // a cancelled arrival still owns its objects
    CHECK_EQ(built_after(false, true), 1u);  // the former way
}

TEST(actor_collision_physics_asset_zero_extent) {
    // Retail aggregate controls. Box dimensions are full lengths, sphyl
    // length is the distance between the two sphere centers.
    for (auto kind : {PhysicsElement::Box, PhysicsElement::Sphere, PhysicsElement::Sphyl}) {
        const Vec3 size = kind == PhysicsElement::Box ? Vec3{2, 2, 2} : Vec3{1, 2, 0};
        CollisionHit h;
        CHECK(!physics_element_line_check({}, kind, size, {-5,0,0}, {-1,0,0}, h));
        CHECK(physics_element_line_check({}, kind, size, {-5,0,0}, {5,0,0}, h));
        CHECK_NEAR(h.time, .4f, 1.e-6f);
        CHECK_NEAR(h.location.x, -1.f, 1.e-6f);
        CHECK_NEAR(h.normal.x, -1.f, 1.e-6f);
        CHECK(!physics_element_line_check({}, kind, size, {-5,0,0}, {5,0,0}, h));
        CHECK(physics_element_line_check({}, kind, size, {}, {5,0,0}, h));
        CHECK_EQ(h.time, 0.f);
        CHECK_EQ(h.normal.x, kind == PhysicsElement::Sphyl ? -1.f : 0.f);
        CHECK_EQ(h.normal.z, kind == PhysicsElement::Box ? 1.f : 0.f);
    }
    const auto capsule = PhysicsElement::Sphyl;
    const Vec3 size{1, 2, 0};
    CollisionHit shaft, cap, tangent, rotated;
    CHECK(physics_element_line_check({}, capsule, size, {.3f,0,.7f}, {3.3f,4,.7f}, shaft));
    CHECK_EQ(shaft.time, 0.f);
    CHECK_NEAR(shaft.normal.x, -.6f, 1.e-6f);
    CHECK_NEAR(shaft.normal.y, -.8f, 1.e-6f);
    CHECK(physics_element_line_check({}, capsule, size, {.3f,0,1.4f}, {3,0,2}, cap));
    CHECK_EQ(cap.time, 0.f);
    CHECK_NEAR(cap.normal.x, .6f, 1.e-6f);
    CHECK_NEAR(cap.normal.z, .8f, 1.e-6f);
    CHECK(physics_element_line_check({}, capsule, size, {-5,1,0}, {5,1,0}, tangent));
    CHECK_EQ(tangent.time, .5f);
    CHECK_EQ(tangent.normal.y, 1.f);
    // At the cap planes PC considers the upper cap first, while the
    // lower plane still belongs to the shaft for a horizontal ray.
    CollisionHit upper, lower, stationary;
    CHECK(physics_element_line_check({}, capsule, size, {.2f,0,1}, {2,0,1}, upper));
    CHECK_NEAR(upper.normal.x, 1.f, 1.e-6f);
    CHECK(physics_element_line_check({}, capsule, size, {.2f,0,-1}, {2,0,-1}, lower));
    CHECK_NEAR(lower.normal.x, -1.f, 1.e-6f);
    CHECK(physics_element_line_check({}, capsule, size, {}, {}, stationary));
    CHECK_EQ(stationary.time, 0.f);
    CHECK_EQ(stationary.normal.x, 0.f);
    Mat4 frame;
    frame.m[0] = frame.m[10] = 0;
    frame.m[2] = -1;
    frame.m[8] = 1;
    frame.m[12] = 10;
    CHECK(physics_element_line_check(frame, capsule, size, {5,0,0}, {15,0,0}, rotated));
    CHECK_NEAR(rotated.location.x, 8.f, 1.e-6f);
    CHECK_NEAR(rotated.normal.x, -1.f, 1.e-6f);
}

TEST(actor_collision_rotated_initial_normals) {
    // A +90 degree rotation around Y maps local Z to world X.
    Mat4 frame;
    frame.m[0] = frame.m[10] = 0;
    frame.m[2] = -1;
    frame.m[8] = 1;
    for (float z : {0.f, 1.f}) {
        CollisionHit box;
        CHECK(physics_element_line_check(frame, PhysicsElement::Box, {2,2,2}, {0,0,z}, {0,0,4}, box));
        CHECK_EQ(box.time, 0.f);
        CHECK_EQ(box.normal.x, 1.f);
        CHECK_EQ(box.normal.y, 0.f);
        CHECK_EQ(box.normal.z, 0.f);
    }
    CollisionHit shaft;
    CHECK(physics_element_line_check(frame, PhysicsElement::Sphyl, {1,2,0}, {}, {3,0,4}, shaft));
    CHECK_EQ(shaft.time, 0.f);
    CHECK_NEAR(shaft.normal.x, .8f, 1.e-6f);
    CHECK_EQ(shaft.normal.y, 0.f);
    CHECK_NEAR(shaft.normal.z, -.6f, 1.e-6f);
}

TEST(actor_collision_sphyl_limit_tie) {
    const Vec3 start{1,0,-2}, end{1,0,2};
    Mat4 box;
    box.m[14] = 2;
    CollisionHit best;
    CHECK(physics_element_line_check(box, PhysicsElement::Box, {2,2,2}, start, end, best));
    CHECK_EQ(best.time, .75f);
    // Retail accepts the upper cap tangent first. Its tie with the box
    // must not reopen the lower cap at t=.25 or replace the box normal.
    CHECK(!physics_element_line_check({}, PhysicsElement::Sphyl, {1,2,0}, start, end, best));
    CHECK_EQ(best.time, .75f);
    CHECK_EQ(best.location.z, 1.f);
    CHECK_EQ(best.normal.z, -1.f);
}

TEST(actor_collision_convex_line_check) {
    // Reflected Plane stores W before XYZ. Hull spans [-2,0] x [-1,1] x [-1,1].
    float faces[][4] = {{0,1,0,0}, {2,-1,0,0}, {1,0,1,0},
                        {1,0,-1,0}, {1,0,0,1}, {1,0,0,-1}};
    Property plane{}, array{};
    plane.kind = ObjKind::Property;
    plane.pk = PropKind::Struct;
    plane.elem_size = sizeof faces[0];
    array.pk = PropKind::Array;
    array.elem_size = sizeof(ScriptArray);
    array.ref = &plane;
    ScriptArray data{faces, 6, 6};
    apt::Value planes{&array, reinterpret_cast<const uint8_t*>(&data)};

    CollisionHit entry, inside, stationary, parallel, face;
    CHECK(physics_convex_line_check({}, 1, planes, {1,0,0}, {-1,0,0}, entry));
    CHECK_EQ(entry.time, .5f);
    CHECK_EQ(entry.normal.x, 1.f);
    CHECK(physics_convex_line_check({}, 1, planes, {}, {-1,1,0}, face));
    CHECK_EQ(face.time, 0.f);
    CHECK_EQ(face.normal.x, 1.f);
    CHECK(physics_convex_line_check({}, 1, planes, {-1,0,0}, {2,4,0}, inside));
    CHECK_EQ(inside.time, 0.f);
    CHECK_NEAR(inside.normal.x, -.6f, 1.e-6f);
    CHECK_NEAR(inside.normal.y, -.8f, 1.e-6f);
    CHECK(physics_convex_line_check({}, 1, planes, {-1,0,0}, {-1,0,0}, stationary));
    CHECK_EQ(stationary.normal.z, 1.f);
    CHECK(!physics_convex_line_check({}, 1, planes, {4.e-9f,0,0}, {-4.e-9f,0,0}, parallel));
}

TEST(actor_collision_parent_pose_remap) {
    std::vector<BoneXform> pose(2);
    pose[1].pos = {2, 0, 0};
    int32_t indices[] = {1, -1, 3};
    ScriptArray map{};
    map.data = indices;
    map.num = 3;
    AnimTreeRuntime::BoneMatrices matrices;
    matrices.pose = &pose;
    matrices.remap = &map;
    matrices.local_to_world.m[12] = 4;
    Mat4 result;
    CHECK(matrices.get(0, result));
    CHECK_EQ(result.m[12], 6.f);
    CHECK(!matrices.get(-1, result));
    CHECK(!matrices.get(1, result));
    CHECK(!matrices.get(2, result));
    CHECK(!matrices.get(3, result));
}

namespace {
std::function<bool(Object*, Object*)> g_encroach_hook;
void n_encroach_hook(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    auto* o = vm.get_object(f);
    vm.finish(f);
    const bool v = g_encroach_hook && g_encroach_hook(self, o);
    if (result) amr::put_bool(result, v);
}
} // namespace
TEST(actor_collision_destination_randomized_callbacks) {
    size_t total = 0, vetoes = 0;
    for (int bare = 0; bare < 2; ++bare)
        for (uint32_t seed = 1; seed <= 400; ++seed) {
            std::vector<std::string> logs[2];
            for (int full = 0; full < 2; ++full) {
                teleport_full = full;
                Fixture f(bare);
                CHECK(f.ok);
                f.world->configure_touch_broadphase(TouchBroadphaseMode::Check);
                f.vm.register_native("Engine.Actor.EncroachingOn", n_encroach_hook);
                auto& w = *f.world;
                reset_counters();
                auto& log = logs[full];
                std::mt19937 rng(seed);
                auto pick = [&](int n) { return int(rng() % uint32_t(n)); };
                std::map<Object*, int> id;
                auto put_obj = [&](Object* o, const char* n, Object* v) { w.set_object(o, n, v); };
                auto* model = f.lk.find("Chapter1_L1_P.TestBrush");
                auto comp = [&](Object* a) {
                    static const char* kinds[] = {"Engine.CylinderComponent", "Engine.StaticMeshComponent",
                                                  "Engine.BoxComponent", "Engine.SkeletalMeshComponent",
                                                  "Engine.BrushComponent"};
                    int k = pick(6);
                    Class* c = k < 5 ? f.lk.find_class(kinds[k]) : nullptr;
                    Object* o = c ? f.vm.new_object(c, a, Name{}) : nullptr;
                    if (o) {
                        put_float(o, "CollisionRadius", pick(5) ? 20.f + pick(30) : 0.f);
                        put_float(o, "CollisionHeight", 20.f + pick(30));
                        put_vec(o, "BoxExtent", {20.f + pick(30), 20.f, pick(6) ? 30.f : 0.f});
                        if (pick(4)) put_obj(o, "Brush", model);
                    }
                    put_obj(a, "CollisionComponent", o);
                };
                auto mutate = [&](Object* a) {
                    put_vec(a, "Location", {float(pick(200) - 100), float(pick(200) - 100), float(pick(60))});
                    put_bool(a, "bCollideActors", pick(5) != 0);
                    put_bool(a, "bBlockActors", pick(2) != 0);
                    put_bool(a, "bWorldGeometry", pick(8) == 0);
                    put_float(a, "CollisionRadius", pick(3) ? 0.f : 25.f);
                    put_float(a, "CollisionHeight", pick(3) ? 0.f : 25.f);
                    if (pick(3) == 0) put_obj(a, "Brush", pick(2) ? model : nullptr);
                };
                static const char* types[] = {"Engine.Trigger",
                                              "Engine.Pawn",
                                              "Engine.TriggerVolume",
                                              "Engine.PhysicsVolume",
                                              "Engine.InterpActor",
                                              "Engine.KActor",
                                              "Engine.LevelStreamingVolume",
                                              "Engine.Sized",
                                              "Engine.Trigger_PawnsOnly"};
                auto spawn = [&] {
                    Class* c = f.lk.find_class(types[pick(9)]);
                    if (!c) c = f.lk.find_class("Engine.Trigger");
                    auto* a = w.spawn(c, nullptr, {}, {}, {}, nullptr, nullptr);
                    if (!a) return a;
                    id[a] = int(id.size());
                    comp(a);
                    mutate(a);
                    return a;
                };
                for (auto* a : w.actors())
                    if (a) {
                        id[a] = int(id.size());
                        if (pick(2)) {
                            comp(a);
                            mutate(a);
                        }
                    }
                auto* pawn = f.by_name("ThePawn");
                f.component(pawn, 34.f, 40.f);
                put_bool(pawn, "bCollideActors", true);
                for (int i = 0; i < 25; ++i)
                    spawn();
                int budget = 40;
                auto disturb = [&](const char* what, Object* self, Object* other) {
                    log.push_back(std::string(what) + " " + std::to_string(id[self]) + " " +
                                  std::to_string(id[other]));
                    if (budget-- <= 0) return;
                    for (int n = pick(4); n-- > 0;) {
                        const auto list = w.actors();
                        auto* a = list[size_t(pick(int(list.size())))];
                        if (!a || !w.is_live(a)) continue;
                        switch (pick(7)) {
                        case 0:
                            spawn();
                            break;
                        case 1:
                            if (a != pawn) w.destroy(a);
                            break;
                        case 2:
                            comp(a);
                            break;
                        case 3:
                            put_bool(a, "bCollideActors", pick(2));
                            break;
                        case 4:
                            if (a != pawn) put_obj(a, "Base", pick(2) ? pawn : nullptr);
                            break;
                        default:
                            mutate(a);
                            break;
                        }
                    }
                };
                g_touch_hook = [&](Object* s, Object* o) { disturb("t", s, o); };
                g_encroach_hook = [&](Object* s, Object* o) {
                    disturb("e", s, o);
                    bool v = pick(5) == 0;
                    vetoes += v;
                    return v;
                };
                for (int step = 0; step < 6; ++step) {
                    if (!w.is_live(pawn)) break;
                    Vec3 to{float(pick(120) - 60), float(pick(120) - 60), float(pick(40))};
                    put_bool(pawn, "bBlockActors", pick(3) != 0);
                    const bool stop = actor_destination_encroached(w, pawn, to);
                    log.push_back("r" + std::to_string(stop));
                    if (pick(4) == 0) f.component(pawn, 34.f, pick(3) ? 40.f : 0.f);
                    if (!stop) put_vec(pawn, "Location", to);
                    actor_refresh_destination_touches(w, pawn);
                    std::string touching = "T";
                    for (auto* a : w.actors())
                        if (a) touching += " " + std::to_string(array_count(a, "Touching"));
                    log.push_back(touching + " u" + std::to_string(g_untouch) + " n" +
                                  std::to_string(g_entered) + " l" + std::to_string(g_left));
                }
                log.push_back("rng " + std::to_string(rng()));
                g_touch_hook = nullptr;
                g_encroach_hook = nullptr;
                total += log.size();
            }
            if (logs[0] != logs[1]) {
                std::printf("    seed %u bare %d differs\n", seed, bare);
            }
            CHECK(logs[0] == logs[1]);
        }
    teleport_full = false;
    CHECK(vetoes > 0);
    std::printf("    log lines %zu vetoes %zu\n", total, vetoes);
}
