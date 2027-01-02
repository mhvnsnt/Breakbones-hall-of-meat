// Unit cases for the natives Chapter1_W1 needed: the actor Attached list and
// BasedActors, component detach, the primitive collision notify flag, the
// particle activation/set-template state, the material instance parent and
// parameter natives, dynamic decals, the camera Project native and the morph
// actor's material duplication.
//
// Like test_world_data.cpp they use the user's unpacked packages (kDataDir) for
// the *classes*; every case builds the objects it needs (spawned actors,
// components instantiated from their class defaults) instead of relying on a
// level's content. Without the packages the cases print SKIP and pass.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/audio_runtime.h"
#include "core/checkpoint_runtime.h"
#include "core/detmath.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/ue_math.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;

namespace {

const char* kDataDir = amrtest::package_data_dir();

// A directory holding the unpacked Chapter1_W1_* packages (the VoT terrain
// cases read one); null when none is present, and those cases SKIP.
const char* w1_package_dir(const char* package) {
    const char* const candidates[] = {
        std::getenv("AMR_W1_FIGHT_PACKAGES"),
        std::getenv("AMR_PACKAGE_DIR"),
        "/Users/anezium/vita-j0/madness-spike/amr-data/cz-proof-20261115T220800/packages",
        "/Users/anezium/vita-j0/madness-spike/amr-data/terrain-20261130T222129Z/fight-pack/packages",
    };
    for (const char* d : candidates) {
        if (!d || !*d) continue;
        std::FILE* f = std::fopen((std::string(d) + "/" + package + ".upk").c_str(), "rb");
        if (f) {
            std::fclose(f);
            return d;
        }
    }
    return nullptr;
}

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/Engine.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    amrtest::skip("%s is not present", kDataDir);
    return true;
}

struct W1World {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    std::vector<std::string> levels{"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    Object* vot_terrain = nullptr;
    Object* rotated_terrain = nullptr;
    bool ok = false;
    std::string error;

    bool load() {
        if (!data_available()) return false;
        const char* packages[] = {"Core",     "Engine", "GameFramework", "IpDrv", "GFxUI",
                                  "Kynapse",  "AliceGame", "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
        for (const char* name : packages) {
            auto p = Package::load_file(std::string(kDataDir) + "/" + name + ".upk", &error);
            if (!p) return false;
            lk.add_package(std::move(p));
        }
        for (const char* level : {"Chapter1_W1_VoT_05", "Chapter1_W1_VoT_03"}) {
            if (const char* w1 = w1_package_dir(level)) {
                auto p = Package::load_file(std::string(w1) + "/" + level + ".upk", &error);
                if (p) lk.add_package(std::move(p));
            }
        }
        lk.link();
        instantiate_all(lk, &inst);
        for (Object* o : lk.objects()) {
            if (!o || o->kind != ObjKind::Object || !o->cls || !o->props ||
                o->export_index < 0 || !o->package || o->cls->path() != "Engine.Terrain" ||
                names().str(o->name) != "Terrain_0") continue;
            if (o->package->name() == "Chapter1_W1_VoT_05") vot_terrain = o;
            if (o->package->name() == "Chapter1_W1_VoT_03") rotated_terrain = o;
        }
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        world = std::make_unique<World>(lk, *vm);
        world->register_natives();
        register_engine_actor_natives(*vm, *world);
        if (!world->adopt_levels(levels, &error)) return false;
        ok = true;
        return true;
    }
};

W1World& shared() {
    auto& w = amrtest::suite_fixture<W1World>();
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        w.load();
    }
    return w;
}

// --- caller bytecode (memory layout), as in test_world_data.cpp -------------
struct Caller {
    Linker& lk;
    std::vector<uint8_t> code;
    explicit Caller(Linker& l) : lk(l) {}

    uint32_t id(Object* o) const {
        const std::vector<Object*>& all = lk.objects();
        for (size_t i = 1; i < all.size(); ++i)
            if (all[i] == o) return uint32_t(i);
        return 0;
    }
    Caller& u8(uint8_t v) { code.push_back(v); return *this; }
    Caller& u16(uint16_t v) { uint8_t b[2]; std::memcpy(b, &v, 2); code.insert(code.end(), b, b + 2); return *this; }
    Caller& i32(int32_t v) { uint8_t b[4]; std::memcpy(b, &v, 4); code.insert(code.end(), b, b + 4); return *this; }
    Caller& f32(float v) { uint8_t b[4]; std::memcpy(b, &v, 4); code.insert(code.end(), b, b + 4); return *this; }
    Caller& obj(Object* o) { u8(EX_ObjectConst).i32(int32_t(id(o))).i32(0); return *this; }
    Caller& local(Object* prop) { u8(EX_LocalVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& inst(Property* prop) { u8(EX_InstanceVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& function(Object* fn) { u8(EX_FinalFunction).i32(int32_t(id(fn))).i32(0); return *this; }
    Caller& vec(Vec3 v) { u8(EX_VectorConst).f32(v.x).f32(v.y).f32(v.z); return *this; }
    Caller& name(Name n) { u8(EX_NameConst).i32(int32_t(n.index)).i32(n.number); return *this; }
    Caller& float_const(float v) { u8(EX_FloatConst).f32(v); return *this; }
    Caller& int_const(int32_t v) { u8(EX_IntConst).i32(v); return *this; }
    Caller& byte_const(uint8_t v) { u8(EX_ByteConst).u8(v); return *this; }
    Caller& string_const(const std::string& s) {
        u8(EX_StringConst);
        code.insert(code.end(), s.begin(), s.end());
        code.push_back(0);
        return *this;
    }
    Caller& boolean(bool v) { u8(v ? EX_True : EX_False); return *this; }
    Caller& no_object() { u8(EX_NoObject); return *this; }
    Caller& end_parms() { u8(EX_EndFunctionParms); return *this; }
    Caller& int_one() { u8(EX_IntOne); return *this; }
    Caller& let() { u8(EX_Let); return *this; }
    size_t hole() { size_t at = code.size(); code.push_back(0); code.push_back(0); return at; }
    void patch(size_t at, uint16_t v) { std::memcpy(code.data() + at, &v, 2); }
};

// `ctx` is the object the argument expressions are evaluated on (the script's
// caller); it defaults to `self`. Runtime-created objects are only reachable
// through a property expression, never through an object constant.
bool call_native(Vm& vm, Function* fn, Object* self, const Caller& c, uint8_t* result,
                 std::vector<uint8_t>* locals = nullptr, Object* ctx = nullptr) {
    NativeFn nf = fn ? vm.native_of(fn) : nullptr;
    if (!nf) return false;
    Frame f;
    f.node = fn;
    f.object = ctx ? ctx : self;
    f.code = c.code.data();
    f.code_size = int32_t(c.code.size());
    f.locals = locals ? locals->data() : nullptr;
    nf(vm, f, self, result);
    return true;
}

Function* linker_function(Linker& lk, const char* path) {
    Object* o = lk.find(path);
    return o && o->kind == ObjKind::Function ? static_cast<Function*>(o) : nullptr;
}

Class* linker_class(Linker& lk, const char* path) { return lk.find_class(path); }

// A fresh object of a class, from its class defaults (Vm owns it).
Object* instance(Vm& vm, Linker& lk, const char* class_path) {
    Class* c = linker_class(lk, class_path);
    if (!c || c->intrinsic) return nullptr;  // native-only placeholder classes
    return vm.new_object(c, nullptr, names().make("W1Test"));
}

bool bool_prop(Object* o, const char* name) {
    if (!o || !o->cls || !o->props) return false;
    Property* p = o->cls->find_prop(names().make(name));
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}
void set_bool_prop(Object* o, const char* name, bool v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
bool is_ref(PropKind k) {
    return k == PropKind::Object || k == PropKind::Component || k == PropKind::Class;
}
Object* object_prop(Object* o, const char* name) {
    Object* v = nullptr;
    if (!o || !o->cls || !o->props) return nullptr;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && is_ref(p->pk)) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
void set_object_prop(Object* o, const char* name, Object* v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && is_ref(p->pk)) std::memcpy(o->props + p->offset, &v, sizeof v);
}
Property* prop_of(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

void set_float_prop(Object* o, const char* name, float v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Float) std::memcpy(o->props + p->offset, &v, 4);
}

// Appends a component to an actor's Components array (test setup for the
// state the level cook produces).
void push_component(Object* actor, Object* component, const char* field = "Components") {
    Property* ap = prop_of(actor, field);
    if (!ap || ap->pk != PropKind::Array || !actor->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || inner->elem_size <= 0) return;
    array_resize(*arr, arr->num + 1, inner->elem_size);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(inner->elem_size),
                &component, sizeof component);
}

int32_t array_length(Object* o, const char* name) {
    Property* ap = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !o->props) return -1;
    return reinterpret_cast<ScriptArray*>(o->props + ap->offset)->num;
}

Object* array_element(Object* o, const char* name, int32_t index) {
    Property* ap = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !o->props) return nullptr;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || inner->elem_size < int32_t(sizeof(Object*)) || index < 0 || index >= arr->num)
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(inner->elem_size),
                sizeof v);
    return v;
}

// Appends a SkeletalMeshComponentAttachment (Component field) to a mesh's
// Attachments array, as USkeletalMeshComponent::AttachComponent does.
void push_attachment(Object* skel, Object* component) {
    Property* ap = skel && skel->cls ? skel->cls->find_prop(names().make("Attachments")) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !skel->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(skel->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || inner->pk != PropKind::Struct || !inner->ref || inner->elem_size <= 0) return;
    Property* cp = static_cast<Struct*>(inner->ref)->find_prop(names().make("Component"));
    if (!cp) return;
    array_resize(*arr, arr->num + 1, inner->elem_size);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(inner->elem_size) +
                    size_t(cp->offset),
                &component, sizeof component);
}

void set_byte_prop(Object* o, const char* name, uint8_t v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Byte) o->props[p->offset] = v;
}
uint8_t byte_prop(Object* o, const char* name) {
    if (!o || !o->cls || !o->props) return 0;
    Property* p = o->cls->find_prop(names().make(name));
    return p && p->pk == PropKind::Byte ? o->props[p->offset] : 0;
}
void set_vec_prop(Object* o, const char* name, const Vec3& v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct) std::memcpy(o->props + p->offset, &v, sizeof v);
}
Vec3 vec_prop(Object* o, const char* name) {
    Vec3 v{0, 0, 0};
    if (!o || !o->cls || !o->props) return v;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
float float_prop(Object* o, const char* name) {
    float v = 0.f;
    if (!o || !o->cls || !o->props) return v;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Float) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

// The Target field of a TViewTarget struct property (camera ViewTarget).
Object* struct_target(Object* o, const char* name) {
    if (!o || !o->cls || !o->props) return nullptr;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Struct || !p->ref) return nullptr;
    Property* t = static_cast<Struct*>(p->ref)->find_prop(names().make("Target"));
    if (!t) return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset + t->offset, sizeof v);
    return v;
}
void set_struct_target(Object* o, const char* name, Object* v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Struct || !p->ref) return;
    Property* t = static_cast<Struct*>(p->ref)->find_prop(names().make("Target"));
    if (!t) return;
    std::memcpy(o->props + p->offset + t->offset, &v, sizeof v);
}

// First out parameter (not the return value) of a function.
Property* out_parm(Function* fn, int index = 0) {
    int seen = 0;
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm)) {
            if (seen++ == index) return p;
        }
    return nullptr;
}

// CameraCache.POV for the Project case.
uint8_t* pov_base(Object* camera) {
    if (!camera || !camera->cls || !camera->props) return nullptr;
    Property* cc = camera->cls->find_prop(names().make("CameraCache"));
    if (!cc || cc->pk != PropKind::Struct || !cc->ref) return nullptr;
    Struct* cache = static_cast<Struct*>(cc->ref);
    Property* povp = cache->find_prop(names().make("POV"));
    if (!povp || povp->pk != PropKind::Struct || !povp->ref) return nullptr;
    return camera->props + cc->offset + povp->offset;
}

uint8_t* pov_field(Object* camera, const char* field) {
    uint8_t* base = pov_base(camera);
    if (!base) return nullptr;
    Property* cc = camera->cls->find_prop(names().make("CameraCache"));
    Struct* cache = static_cast<Struct*>(cc->ref);
    Property* povp = cache->find_prop(names().make("POV"));
    Struct* pov = static_cast<Struct*>(povp->ref);
    Property* p = pov->find_prop(names().make(field));
    return p ? base + p->offset : nullptr;
}

Object* spawn_actor(W1World& r, const char* class_path) {
    Class* c = linker_class(r.lk, class_path);
    if (!c || !r.world) return nullptr;
    std::string why;
    return r.world->spawn(c, nullptr, Name{}, Vec3{0, 0, 0}, Rot3{0, 0, 0}, nullptr, &why);
}

// A stand-in object for an object parameter or property: the asset classes
// (ParticleSystem, Material, StaticMesh) are native-only placeholders in this
// runtime, so an actor object carries the pointer and the property write is
// what the case checks.
Object* payload(W1World& r) { return spawn_actor(r, "Engine.CameraActor"); }

// Counts a BasedActors iteration and keeps the last actor it yielded.
struct IterResult {
    int32_t count = 0;
    Object* last = nullptr;
};

IterResult run_based_actors(W1World& r, Object* self, Class* base) {
    IterResult out;
    Function* iter = linker_function(r.lk, "Engine.Actor.BasedActors");
    Function* add = linker_function(r.lk, "Core.Object.Add_IntInt");
    if (!iter || !add) return out;
    Property* counter = nullptr;
    for (Property* p : add->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Int) { counter = p; break; }
    Property* out_prop = nullptr;
    for (Property* p : iter->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm)) { out_prop = p; break; }
    if (!counter || !out_prop) return out;

    Caller c(r.lk);
    c.obj(base).local(out_prop).end_parms();
    const size_t hole = c.hole();
    c.let().local(counter).function(add).local(counter).int_one().end_parms();
    c.u8(EX_IteratorNext);
    c.patch(hole, uint16_t(c.code.size()));
    c.u8(EX_IteratorPop);

    std::vector<uint8_t> locals(64, 0);
    if (!call_native(*r.vm, iter, self, c, nullptr, &locals)) return out;
    std::memcpy(&out.count, locals.data() + counter->offset, 4);
    std::memcpy(&out.last, locals.data() + out_prop->offset, sizeof out.last);
    return out;
}

}  // namespace

// --- Actor.BasedActors ------------------------------------------------------
TEST(w1_based_actors_walks_the_attached_list) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_base = linker_function(r.lk, "Engine.Actor.SetBase");
    Class* actor = linker_class(r.lk, "Engine.Actor");
    Class* unrelated = linker_class(r.lk, "Engine.Volume");
    CHECK(set_base != nullptr && actor != nullptr);
    if (!set_base || !actor) return;

    Object* parent = spawn_actor(r, "Engine.CameraActor");
    Object* child = spawn_actor(r, "Engine.AmbientSound");
    Object* stranger = spawn_actor(r, "Engine.CameraActor");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(parent && child && stranger && ctx);
    if (!parent || !child || !stranger || !ctx) return;
    Property* base_slot = prop_of(ctx, "Base");
    CHECK(base_slot != nullptr);
    if (!base_slot) return;

    // The engine fills the base's Attached list in SetBase.
    set_object_prop(ctx, "Base", parent);
    Caller sb(r.lk);
    sb.inst(base_slot).vec(Vec3{0, 0, 0}).no_object().name(names().make("None")).end_parms();
    CHECK(call_native(vm, set_base, child, sb, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(parent, "Attached"), 1);
    CHECK(object_prop(child, "Base") == parent);

    IterResult all = run_based_actors(r, parent, actor);
    CHECK_EQ(all.count, 1);
    CHECK(all.last == child);

    // A BaseClass filter that the attached actor is not an instance of.
    if (unrelated) {
        IterResult filtered = run_based_actors(r, parent, unrelated);
        CHECK_EQ(filtered.count, 0);
        CHECK(filtered.last == nullptr);
    }

    // A second SetBase moves the actor to the new base's list.
    set_object_prop(ctx, "Base", stranger);
    Caller sb2(r.lk);
    sb2.inst(base_slot).vec(Vec3{0, 0, 0}).no_object().name(names().make("None")).end_parms();
    CHECK(call_native(vm, set_base, child, sb2, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(parent, "Attached"), 0);
    CHECK_EQ(array_length(stranger, "Attached"), 1);
    CHECK_EQ(run_based_actors(r, parent, actor).count, 0);
    CHECK_EQ(run_based_actors(r, stranger, actor).count, 1);
}

// --- Actor.DetachComponent --------------------------------------------------
TEST(w1_detach_component_removes_and_detaches) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* detach = linker_function(r.lk, "Engine.Actor.DetachComponent");
    CHECK(detach != nullptr);
    if (!detach) return;

    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    Object* component = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(actor && ctx && component);
    if (!actor || !ctx || !component) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", component);
    const int32_t components_before = array_length(actor, "Components");
    CHECK(components_before >= 0);
    push_component(actor, component);
    set_object_prop(component, "Owner", actor);
    set_bool_prop(component, "bAttached", true);
    CHECK_EQ(array_length(actor, "Components"), components_before + 1);

    Caller c(r.lk);
    c.inst(slot).end_parms();
    CHECK(call_native(vm, detach, actor, c, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(actor, "Components"), components_before);
    CHECK(object_prop(component, "Owner") == nullptr);
    CHECK(!bool_prop(component, "bAttached"));

    // A component that is not in the list is still detached from its owner.
    Object* other = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(other != nullptr);
    if (!other) return;
    set_object_prop(other, "Owner", actor);
    set_object_prop(ctx, "Base", other);
    Caller c2(r.lk);
    c2.inst(slot).end_parms();
    CHECK(call_native(vm, detach, actor, c2, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(actor, "Components"), components_before);
}

// --- Engine.PrimitiveComponent.SetNotifyRigidBodyCollision ------------------
TEST(w1_set_notify_rigid_body_collision_writes_the_flag) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* notify = linker_function(r.lk, "Engine.PrimitiveComponent.SetNotifyRigidBodyCollision");
    CHECK(notify != nullptr);
    if (!notify) return;
    Object* component = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(component != nullptr);
    if (!component) return;
    CHECK(!bool_prop(component, "bNotifyRigidBodyCollision"));
    Caller on(r.lk);
    on.boolean(true).end_parms();
    CHECK(call_native(vm, notify, component, on, nullptr));
    CHECK(bool_prop(component, "bNotifyRigidBodyCollision"));
    Caller off(r.lk);
    off.boolean(false).end_parms();
    CHECK(call_native(vm, notify, component, off, nullptr));
    CHECK(!bool_prop(component, "bNotifyRigidBodyCollision"));
}

// --- particle activation ----------------------------------------------------
TEST(w1_particle_activate_and_set_active_flags) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* activate = linker_function(r.lk, "Engine.ParticleSystemComponent.ActivateSystem");
    Function* set_active = linker_function(r.lk, "Engine.ParticleSystemComponent.SetActive");
    Function* deactivate = linker_function(r.lk, "Engine.ParticleSystemComponent.DeactivateSystem");
    Function* kill_particles = linker_function(r.lk, "Engine.ParticleSystemComponent.KillParticlesForced");
    CHECK(activate && set_active && deactivate && kill_particles);
    if (!activate || !set_active || !deactivate || !kill_particles) return;
    Object* psc = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(psc != nullptr);
    if (!psc) return;

    // ActivateSystem(bFlagAsJustAttached=true) writes the activation flags.
    set_bool_prop(psc, "bIsActive", false);
    set_bool_prop(psc, "bJustAttached", false);
    set_bool_prop(psc, "bSuppressSpawning", true);
    Caller a(r.lk);
    a.boolean(true).end_parms();
    CHECK(call_native(vm, activate, psc, a, nullptr));
    CHECK(bool_prop(psc, "bIsActive"));
    CHECK(bool_prop(psc, "bJustAttached"));
    CHECK(!bool_prop(psc, "bSuppressSpawning"));
    CHECK(!bool_prop(psc, "bWasDeactivated"));

    // SetActive(false) deactivates only an active system.
    Caller off(r.lk);
    off.boolean(false).end_parms();
    CHECK(call_native(vm, set_active, psc, off, nullptr));
    CHECK(bool_prop(psc, "bSuppressSpawning"));
    CHECK(bool_prop(psc, "bWasDeactivated"));
    CHECK(bool_prop(psc, "bIsActive"));

    // SetActive(true) re-activates it and clears the deactivated flag.
    Caller on(r.lk);
    on.boolean(true).end_parms();
    CHECK(call_native(vm, set_active, psc, on, nullptr));
    CHECK(bool_prop(psc, "bIsActive"));
    CHECK(!bool_prop(psc, "bWasDeactivated"));
    CHECK(!bool_prop(psc, "bSuppressSpawning"));

    Caller kill(r.lk);
    kill.end_parms();
    CHECK(call_native(vm, kill_particles, psc, kill, nullptr));
    CHECK(bool_prop(psc, "bIsActive"));
    CHECK(!bool_prop(psc, "bWasDeactivated"));
    CHECK(!bool_prop(psc, "bSuppressSpawning"));

    // DeactivateSystem writes the same two flags.
    Caller d(r.lk);
    d.end_parms();
    CHECK(call_native(vm, deactivate, psc, d, nullptr));
    CHECK(bool_prop(psc, "bSuppressSpawning"));
    CHECK(bool_prop(psc, "bWasDeactivated"));
}

// TV-0002 kill-sparse and kill-empty: the walk visits non-null slots in
// ascending order with argument 0. The native leaves the activation flags.
TEST(w1_particle_kill_forced_walks_emitter_instance_slots) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Object* psc = instance(*r.vm, r.lk, "Engine.ParticleSystemComponent");
    Property* slots_prop = prop_of(psc, "EmitterInstances");
    CHECK(psc && slots_prop && slots_prop->pk == PropKind::Array);
    if (!psc || !slots_prop || slots_prop->pk != PropKind::Array) return;
    auto& slots = *reinterpret_cast<ScriptArray*>(psc->props + slots_prop->offset);
    struct Visit { int32_t slot; uint32_t instance; int32_t argument; };
    std::vector<Visit> visits;
    auto record = [&](int32_t slot, uint32_t instance, int32_t argument) {
        visits.push_back({slot, instance, argument});
    };

    for_each_emitter_instance_slot(psc, record);
    CHECK(visits.empty());

    const uint32_t sparse[] = {0x1111u, 0u, 0x3333u};
    array_resize(slots, 3, sizeof(uint32_t));
    std::memcpy(slots.data, sparse, sizeof sparse);
    for_each_emitter_instance_slot(psc, record);
    CHECK_EQ(visits.size(), size_t(2));
    if (visits.size() == 2) {
        CHECK_EQ(visits[0].slot, 0);
        CHECK_EQ(visits[0].instance, 0x1111u);
        CHECK_EQ(visits[0].argument, 0);
        CHECK_EQ(visits[1].slot, 2);
        CHECK_EQ(visits[1].instance, 0x3333u);
        CHECK_EQ(visits[1].argument, 0);
    }
    array_resize(slots, 0, sizeof(uint32_t));
}

TEST(w1_pawn_view_location_uses_base_eye_height) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* get_view = linker_function(r.lk, "Engine.Pawn.GetPawnViewLocation");
    Object* pawn = instance(vm, r.lk, "AliceGame.AlicePawn");
    CHECK(get_view && pawn);
    if (!get_view || !pawn) return;
    set_vec_prop(pawn, "Location", {21.f, -5.f, 60.f});
    r.world->set_float(pawn, "BaseEyeHeight", 39.f);
    r.world->set_float(pawn, "EyeHeight", 55.f);
    Caller caller(r.lk);
    caller.end_parms();
    Vec3 result{};
    CHECK(call_native(vm, get_view, pawn, caller, reinterpret_cast<uint8_t*>(&result)));
    CHECK_EQ(result.x, 21.f);
    CHECK_EQ(result.y, -5.f);
    CHECK_EQ(result.z, 99.f);
}

TEST(w1_pawn_view_rotation_prefers_the_controller) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* get_view = linker_function(r.lk, "Engine.Pawn.GetViewRotation");
    Object* pawn = instance(vm, r.lk, "AliceGame.AlicePawn");
    Object* controller = instance(vm, r.lk, "Engine.AIController");
    CHECK(get_view && pawn && controller);
    if (!get_view || !pawn || !controller) return;
    r.world->set_rot(pawn, "Rotation", {10, 20, 30});
    r.world->set_rot(controller, "Rotation", {-4, 16384, 7});
    r.world->set_byte(pawn, "Role", 3);  // ROLE_Authority

    auto view = [&] {
        Caller caller(r.lk);
        caller.end_parms();
        Rot3 result{};
        CHECK(call_native(vm, get_view, pawn, caller, reinterpret_cast<uint8_t*>(&result)));
        return result;
    };
    r.world->set_object(pawn, "Controller", controller);
    Rot3 with_controller = view();
    CHECK_EQ(with_controller.pitch, -4);
    CHECK_EQ(with_controller.yaw, 16384);
    CHECK_EQ(with_controller.roll, 7);
    r.world->set_object(pawn, "Controller", nullptr);
    Rot3 own = view();
    CHECK_EQ(own.pitch, 10);
    CHECK_EQ(own.yaw, 20);
    CHECK_EQ(own.roll, 30);
}

// Actor.Move (native 266): the mover call with the whole delta; the host has
// no sweep, so a live actor moves and the call succeeds.
TEST(w1_actor_move_applies_the_delta) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* move = linker_function(r.lk, "Engine.Actor.Move");
    Object* actor = r.world->spawn(r.lk.find_class("Engine.Emitter"), nullptr, {}, {10.f, 20.f, 30.f}, {},
                                   nullptr, nullptr);
    CHECK(move && actor);
    if (!move || !actor) return;
    Caller caller(r.lk);
    caller.vec({1.5f, -2.f, 4.f}).end_parms();
    uint32_t result = 0;
    CHECK(call_native(vm, move, actor, caller, reinterpret_cast<uint8_t*>(&result)));
    CHECK(result != 0);
    const Vec3 loc = r.world->get_vec(actor, "Location");
    CHECK_EQ(loc.x, 11.5f);
    CHECK_EQ(loc.y, 18.f);
    CHECK_EQ(loc.z, 34.f);
    r.world->destroy(actor);
}

// --- Emitter.SetTemplate and ParticleSystemComponent.SetTemplate ------------
TEST(w1_emitter_set_template_forwards_to_the_component) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* emitter_set = linker_function(r.lk, "Engine.Emitter.SetTemplate");
    Function* component_set = linker_function(r.lk, "Engine.ParticleSystemComponent.SetTemplate");
    CHECK(emitter_set && component_set);
    if (!emitter_set || !component_set) return;
    Object* emitter = spawn_actor(r, "Engine.Emitter");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    Object* psc = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    Object* effect = payload(r);
    CHECK(emitter && ctx && psc && effect);
    if (!emitter || !ctx || !psc || !effect) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", effect);
    set_object_prop(emitter, "ParticleSystemComponent", psc);
    set_object_prop(psc, "Template", nullptr);
    set_bool_prop(psc, "bAutoActivate", false);
    set_bool_prop(psc, "bWasCompleted", true);

    Caller c(r.lk);
    c.inst(slot).boolean(true).end_parms();
    CHECK(call_native(vm, emitter_set, emitter, c, nullptr, nullptr, ctx));
    CHECK(object_prop(psc, "Template") == effect);
    CHECK(!bool_prop(psc, "bWasCompleted"));
    CHECK(bool_prop(emitter, "bDestroyOnSystemFinish"));

    // The component entry point takes only the template.
    Caller c2(r.lk);
    c2.no_object().end_parms();
    CHECK(call_native(vm, component_set, psc, c2, nullptr));
    CHECK(object_prop(psc, "Template") == nullptr);
}

// --- material instance parents ---------------------------------------------
TEST(w1_material_set_parent_writes_the_parent) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    struct Pair {
        const char* function;
        const char* class_path;
    } cases[] = {
        {"Engine.MaterialInstanceConstant.SetParent", "Engine.MaterialInstanceConstant"},
        {"Engine.MaterialInstanceTimeVarying.SetParent", "Engine.MaterialInstanceTimeVarying"},
        {"Engine.MaterialInstance.SetParent", "Engine.MaterialInstance"},
    };
    Object* parent = payload(r);
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(parent && ctx);
    if (!parent || !ctx) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", parent);
    int registered = 0;
    for (const Pair& p : cases) {
        Function* fn = linker_function(r.lk, p.function);
        Object* self = instance(vm, r.lk, p.class_path);
        if (!fn || !self) continue;
        ++registered;
        set_object_prop(self, "Parent", nullptr);
        Caller c(r.lk);
        c.inst(slot).end_parms();
        CHECK(call_native(vm, fn, self, c, nullptr, nullptr, ctx));
        CHECK(object_prop(self, "Parent") == parent);
    }
    CHECK_EQ(registered, 3);
}

// --- material parameters ----------------------------------------------------
TEST(w1_material_parameter_natives_consume_and_miss) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_scalar =
        linker_function(r.lk, "Engine.MaterialInstanceConstant.SetScalarParameterValue");
    Function* get_scalar = linker_function(r.lk, "Engine.MaterialInterface.GetScalarParameterValue");
    Function* get_texture =
        linker_function(r.lk, "Engine.MaterialInterface.GetTextureParameterValue");
    CHECK(set_scalar && get_scalar && get_texture);
    if (!set_scalar || !get_scalar || !get_texture) return;
    Object* mic = instance(vm, r.lk, "Engine.MaterialInstanceConstant");
    CHECK(mic != nullptr);
    if (!mic) return;

    Caller s(r.lk);
    s.name(names().make("FadeOutAlpha")).float_const(0.25f).end_parms();
    CHECK(call_native(vm, set_scalar, mic, s, nullptr));

    // A material has no parameter set: the lookup reports false and leaves a
    // zero out value.
    Property* out_prop = nullptr;
    for (Property* p : get_scalar->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm)) { out_prop = p; break; }
    CHECK(out_prop != nullptr);
    if (!out_prop) return;
    float value = 42.f;
    std::vector<uint8_t> locals(64, 0);
    std::memcpy(locals.data() + out_prop->offset, &value, 4);
    uint8_t result[8] = {0};
    Caller g(r.lk);
    g.name(names().make("FadeOutTiling")).local(out_prop).end_parms();
    CHECK(call_native(vm, get_scalar, mic, g, result, &locals));
    CHECK(!bool_get(get_scalar->return_prop, result));
    float got = 1.f;
    std::memcpy(&got, locals.data() + out_prop->offset, 4);
    CHECK_NEAR(got, 42.0, 1e-6);
}

// --- Engine.DecalManager.AreDynamicDecalsEnabled ----------------------------
TEST(w1_dynamic_decals_report_enabled) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.DecalManager.AreDynamicDecalsEnabled");
    CHECK(fn != nullptr);
    if (!fn) return;
    CHECK(fn->func_flags & FUNC_Static);
    uint8_t result[8] = {0};
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(*r.vm, fn, nullptr, c, result));
    CHECK(bool_get(fn->return_prop, result));
}

// --- AliceGame.AlicePlayerCamera.Project ------------------------------------
TEST(w1_camera_project_uses_the_pov_and_screen_extent) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* project = linker_function(r.lk, "AliceGame.AlicePlayerCamera.Project");
    CHECK(project != nullptr);
    if (!project) return;
    Object* camera = instance(vm, r.lk, "AliceGame.AlicePlayerCamera");
    CHECK(camera != nullptr);
    if (!camera) return;
    uint8_t* location = pov_field(camera, "Location");
    uint8_t* rotation = pov_field(camera, "Rotation");
    uint8_t* fov = pov_field(camera, "FOV");
    CHECK(location && rotation && fov);
    if (!location || !rotation || !fov) return;
    Vec3 origin{0, 0, 0};
    Rot3 none{0, 0, 0};
    float fov90 = 90.f;
    std::memcpy(location, &origin, sizeof origin);
    std::memcpy(rotation, &none, sizeof none);
    std::memcpy(fov, &fov90, 4);
    set_float_prop(camera, "ClipX", 960.f);
    set_float_prop(camera, "ClipY", 544.f);

    auto project_point = [&](Vec3 p, float out[4]) {
        std::memset(out, 0, 4 * sizeof(float));
        Caller c(r.lk);
        c.vec(p).end_parms();
        uint8_t result[16] = {0};
        if (call_native(vm, project, camera, c, result)) std::memcpy(out, result, 16);
    };

    // Straight ahead: the screen centre, 100 units in front.
    float centre[4];
    project_point(Vec3{100, 0, 0}, centre);
    CHECK_NEAR(centre[0], 0.0, 1e-3);
    CHECK_NEAR(centre[1], 0.0, 1e-3);
    CHECK_NEAR(centre[3], 100.0, 1e-3);  // w is the view-space distance
    CHECK(centre[2] > 0.f && centre[2] < 1.f);

    // 45 degrees to the right at 90 horizontal FOV: the right screen edge.
    float right[4];
    project_point(Vec3{100, 100, 0}, right);
    CHECK_NEAR(right[0], 480.0, 1e-2);
    CHECK_NEAR(right[1], 0.0, 1e-3);
    // Above the centre line.
    float up[4];
    project_point(Vec3{100, 0, 100}, up);
    CHECK_NEAR(up[0], 0.0, 1e-3);
    CHECK_NEAR(up[1], 480.0, 1e-2);  // 45 degrees reaches the edge on both axes
    // Behind the camera: w turns negative.
    float behind[4];
    project_point(Vec3{-100, 0, 0}, behind);
    CHECK(behind[3] < 0.f);

    // A camera that was never told its viewport size takes the runtime's
    // 960x544 surface, and the script's own ClipX/ClipY thresholds agree.
    set_float_prop(camera, "ClipX", 0.f);
    set_float_prop(camera, "ClipY", 0.f);
    float resized[4];
    project_point(Vec3{100, 100, 0}, resized);
    CHECK_NEAR(resized[0], 480.0, 1e-2);
    Property* clipx = camera->cls->find_prop(names().make("ClipX"));
    Property* clipy = camera->cls->find_prop(names().make("ClipY"));
    CHECK(clipx && clipy);
    if (clipx && clipy) {
        float sx = 0, sy = 0;
        std::memcpy(&sx, camera->props + clipx->offset, 4);
        std::memcpy(&sy, camera->props + clipy->offset, 4);
        CHECK_NEAR(sx, 960.0, 1e-6);
        CHECK_NEAR(sy, 544.0, 1e-6);
    }
}

// --- AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial ---------------
TEST(w1_init_duplicated_material_is_idempotent) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* init =
        linker_function(r.lk, "AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial");
    CHECK(init != nullptr);
    if (!init) return;
    Object* actor = instance(vm, r.lk, "AliceGame.MorphSkeletalMeshActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    set_bool_prop(actor, "bMorphing", false);
    for (int i = 0; i < 3; ++i) {
        Caller c(r.lk);
        c.end_parms();
        CHECK(call_native(vm, init, actor, c, nullptr));
        CHECK(bool_prop(actor, "bMorphing"));
    }
}

// --- the follow-on engine natives the same W1 startup reaches --------------
TEST(w1_mesh_material_and_static_mesh_natives) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* get = linker_function(r.lk, "Engine.MeshComponent.GetMaterial");
    Function* set_mesh = linker_function(r.lk, "Engine.StaticMeshComponent.SetStaticMesh");
    CHECK(get && set_mesh);
    if (!get || !set_mesh) return;
    Object* component = instance(vm, r.lk, "Engine.StaticMeshComponent");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(component && ctx);
    if (!component || !ctx) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;

    // No Materials entry: GetMaterial returns None for any index.
    uint8_t result[16] = {0};
    Caller g(r.lk);
    g.int_const(0).end_parms();
    CHECK(call_native(vm, get, component, g, result));
    CHECK(*reinterpret_cast<Object**>(result) == nullptr);

    Object* mesh = payload(r);
    CHECK(mesh != nullptr);
    if (!mesh) return;
    set_object_prop(ctx, "Base", mesh);
    Caller s(r.lk);
    s.inst(slot).boolean(false).end_parms();
    uint8_t changed[8] = {0};
    CHECK(call_native(vm, set_mesh, component, s, changed, nullptr, ctx));
    CHECK(bool_get(set_mesh->return_prop, changed));
    CHECK(object_prop(component, "StaticMesh") == mesh);

    // Re-setting the same mesh without bForce is a no-op.
    Caller s2(r.lk);
    s2.inst(slot).boolean(false).end_parms();
    uint8_t again[8] = {0};
    CHECK(call_native(vm, set_mesh, component, s2, again, nullptr, ctx));
    CHECK(!bool_get(set_mesh->return_prop, again));
}

TEST(w1_decal_material_and_kactor_phys_material) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_material = linker_function(r.lk, "Engine.DecalComponent.SetDecalMaterial");
    Function* phys = linker_function(r.lk, "Engine.KActor.GetKActorPhysMaterial");
    CHECK(set_material && phys);
    if (!set_material || !phys) return;
    Object* decal = instance(vm, r.lk, "Engine.DecalComponent");
    Object* material = payload(r);
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(decal && material && ctx);
    if (!decal || !material || !ctx) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", material);
    set_object_prop(decal, "DecalMaterial", nullptr);
    Caller c(r.lk);
    c.inst(slot).end_parms();
    CHECK(call_native(vm, set_material, decal, c, nullptr, nullptr, ctx));
    CHECK(object_prop(decal, "DecalMaterial") == material);

    Object* kactor = spawn_actor(r, "Engine.KActor");
    if (!kactor) return;
    uint8_t result[16] = {0};
    Caller p(r.lk);
    p.end_parms();
    CHECK(call_native(vm, phys, kactor, p, result));
    CHECK(*reinterpret_cast<Object**>(result) == nullptr);
}

// --- combat-path Engine natives (w1 closure batch) --------------------------
// One case per native. The packages supply the classes and the native
// signatures; each case builds the state it checks.

// Engine.Actor.AutonomousPhysics: acceleration rounding and the rigid-body
// early-out.
TEST(w1_autonomous_physics_rounds_acceleration) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Actor.AutonomousPhysics");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    set_byte_prop(actor, "Physics", 1);  // PHYS_Walking
    set_byte_prop(actor, "Role", 3);     // ROLE_Authority
    set_vec_prop(actor, "Acceleration", Vec3{1.234f, -2.678f, 0.05f});
    Caller c(r.lk);
    c.float_const(0.016f).end_parms();
    CHECK(call_native(vm, fn, actor, c, nullptr));
    Vec3 acc = vec_prop(actor, "Acceleration");
    CHECK_NEAR(acc.x, 1.2, 1e-6);
    CHECK_NEAR(acc.y, -2.6, 1e-6);
    CHECK_NEAR(acc.z, 0.0, 1e-6);

    // PHYS_RigidBody with ROLE_Authority returns before the rounding.
    set_byte_prop(actor, "Physics", 10);
    set_vec_prop(actor, "Acceleration", Vec3{1.234f, 0.f, 0.f});
    Caller c2(r.lk);
    c2.float_const(0.016f).end_parms();
    CHECK(call_native(vm, fn, actor, c2, nullptr));
    CHECK_NEAR(vec_prop(actor, "Acceleration").x, 1.234, 1e-6);
}

TEST(w1_primitive_set_actor_collision_writes_all_flags) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    register_checkpoint_natives(vm);
    auto* fn = linker_function(r.lk, "Engine.PrimitiveComponent.SetActorCollision");
    auto* component = instance(vm, r.lk, "Engine.StaticMeshComponent");
    CHECK(fn && component);
    if (!fn || !component) return;

    Caller enabled(r.lk);
    enabled.boolean(true).boolean(false).boolean(true).end_parms();
    CHECK(call_native(vm, fn, component, enabled, nullptr));
    CHECK(bool_prop(component, "CollideActors"));
    CHECK(!bool_prop(component, "BlockActors"));
    CHECK(bool_prop(component, "AlwaysCheckCollision"));

    Caller omitted(r.lk);
    omitted.boolean(false).boolean(true).u8(EX_EmptyParmValue).end_parms();
    CHECK(call_native(vm, fn, component, omitted, nullptr));
    CHECK(!bool_prop(component, "CollideActors"));
    CHECK(bool_prop(component, "BlockActors"));
    CHECK(!bool_prop(component, "AlwaysCheckCollision"));
}

// Engine.Actor.ComponentList: iterator over the Components array.
TEST(w1_component_list_iterates_matching_components) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* iter = linker_function(r.lk, "Engine.Actor.ComponentList");
    Function* add = linker_function(r.lk, "Core.Object.Add_IntInt");
    CHECK(iter && add);
    if (!iter || !add) return;
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* psc = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    Object* decal = instance(vm, r.lk, "Engine.DecalComponent");
    Class* psc_cls = linker_class(r.lk, "Engine.ParticleSystemComponent");
    CHECK(actor && psc && decal && psc_cls);
    if (!actor || !psc || !decal || !psc_cls) return;
    push_component(actor, psc);
    push_component(actor, decal);
    Property* counter = nullptr;
    for (Property* p : add->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Int) { counter = p; break; }
    Property* out_prop = out_parm(iter);
    CHECK(counter && out_prop);
    if (!counter || !out_prop) return;

    Caller c(r.lk);
    c.obj(psc_cls).local(out_prop).end_parms();
    const size_t hole = c.hole();
    c.let().local(counter).function(add).local(counter).int_one().end_parms();
    c.u8(EX_IteratorNext);
    c.patch(hole, uint16_t(c.code.size()));
    c.u8(EX_IteratorPop);
    std::vector<uint8_t> locals(64, 0);
    CHECK(call_native(vm, iter, actor, c, nullptr, &locals));
    int32_t count = 0;
    std::memcpy(&count, locals.data() + counter->offset, 4);
    CHECK_EQ(count, 1);
    Object* last = nullptr;
    std::memcpy(&last, locals.data() + out_prop->offset, sizeof last);
    CHECK(last == psc);

    // BaseClass ActorComponent matches both components.
    Class* comp_cls = linker_class(r.lk, "Engine.ActorComponent");
    CHECK(comp_cls != nullptr);
    if (!comp_cls) return;
    Caller c2(r.lk);
    c2.obj(comp_cls).local(out_prop).end_parms();
    const size_t hole2 = c2.hole();
    c2.let().local(counter).function(add).local(counter).int_one().end_parms();
    c2.u8(EX_IteratorNext);
    c2.patch(hole2, uint16_t(c2.code.size()));
    c2.u8(EX_IteratorPop);
    std::vector<uint8_t> locals2(64, 0);
    CHECK(call_native(vm, iter, actor, c2, nullptr, &locals2));
    std::memcpy(&count, locals2.data() + counter->offset, 4);
    CHECK_EQ(count, 2);
}

// Engine.Actor.DrawDebugBox: consumes its parameters; nothing is drawn.
TEST(w1_draw_debug_box_draws_nothing) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.Actor.DrawDebugBox");
    CHECK(fn != nullptr);
    if (!fn) return;
    Caller c(r.lk);
    c.vec(Vec3{1, 2, 3}).vec(Vec3{4, 5, 6}).byte_const(255).byte_const(0).byte_const(0).boolean(false)
        .end_parms();
    CHECK(call_native(*r.vm, fn, nullptr, c, nullptr));
}

// Engine.Actor.DrawDebugCone.
TEST(w1_draw_debug_cone_draws_nothing) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.Actor.DrawDebugCone");
    CHECK(fn != nullptr);
    if (!fn) return;
    // The DrawColor parameter is a 4-byte Color struct; pass it as a local of
    // the function's own param property.
    Property* color_prop = nullptr;
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Struct && p->size() == 4) {
            color_prop = p;
            break;
        }
    CHECK(color_prop != nullptr);
    if (!color_prop) return;
    uint8_t color[4] = {1, 2, 3, 4};
    std::vector<uint8_t> locals(size_t(color_prop->offset) + 8, 0);
    std::memcpy(locals.data() + color_prop->offset, color, 4);
    Caller c(r.lk);
    c.vec(Vec3{0, 0, 0}).vec(Vec3{1, 0, 0}).float_const(100.f).float_const(30.f).float_const(30.f)
        .int_const(8).local(color_prop).boolean(false).end_parms();
    CHECK(call_native(*r.vm, fn, nullptr, c, nullptr, &locals));
}

// Engine.Actor.DrawDebugCylinder.
TEST(w1_draw_debug_cylinder_draws_nothing) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.Actor.DrawDebugCylinder");
    CHECK(fn != nullptr);
    if (!fn) return;
    Caller c(r.lk);
    c.vec(Vec3{0, 0, 0}).vec(Vec3{0, 0, 10}).float_const(5.f).int_const(8).byte_const(255)
        .byte_const(255).byte_const(0).boolean(true).end_parms();
    CHECK(call_native(*r.vm, fn, nullptr, c, nullptr));
}

// Engine.Actor.DrawDebugLine.
TEST(w1_draw_debug_line_draws_nothing) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.Actor.DrawDebugLine");
    CHECK(fn != nullptr);
    if (!fn) return;
    Caller c(r.lk);
    c.vec(Vec3{0, 0, 0}).vec(Vec3{1, 1, 1}).byte_const(0).byte_const(255).byte_const(0).end_parms();
    CHECK(call_native(*r.vm, fn, nullptr, c, nullptr));
}

// Engine.Actor.IsPlayerOwned: owner chain to a controller's bIsPlayer.
TEST(w1_is_player_owned_walks_the_owner_chain) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Actor.IsPlayerOwned");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* weapon = spawn_actor(r, "Engine.CameraActor");
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* controller = instance(vm, r.lk, "Engine.PlayerController");
    CHECK(weapon && pawn && controller);
    if (!weapon || !pawn || !controller) return;
    set_object_prop(weapon, "Owner", pawn);
    set_object_prop(pawn, "Controller", controller);
    set_bool_prop(controller, "bIsPlayer", true);
    uint8_t result[8] = {0};
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(vm, fn, weapon, c, result));
    CHECK(bool_get(fn->return_prop, result));
    set_bool_prop(controller, "bIsPlayer", false);
    uint8_t result2[8] = {0};
    Caller c2(r.lk);
    c2.end_parms();
    CHECK(call_native(vm, fn, weapon, c2, result2));
    CHECK(!bool_get(fn->return_prop, result2));
}

// Engine.Actor.SetNetUpdateTime writes NetUpdateTime.
TEST(w1_set_net_update_time_writes_the_property) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Actor.SetNetUpdateTime");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    Caller c(r.lk);
    c.float_const(12.5f).end_parms();
    CHECK(call_native(vm, fn, actor, c, nullptr));
    CHECK_NEAR(r.world->get_float(actor, "NetUpdateTime"), 12.5, 1e-6);
}

// Engine.ActorComponent.DetachFromAny: also detaches a component that was
// attached through SkeletalMeshComponent.AttachComponent (which leaves
// bAttached false and only sets AttachedToSkelComponent).
TEST(w1_detach_from_any_detaches_from_owner_and_skel) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.ActorComponent.DetachFromAny");
    Function* attach = linker_function(r.lk, "Engine.SkeletalMeshComponent.AttachComponent");
    Function* actor_attach = linker_function(r.lk, "Engine.Actor.AttachComponent");
    CHECK(fn && attach && actor_attach);
    if (!fn || !attach || !actor_attach) return;
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    // The attached component is itself a skeletal mesh (Weapon.Mesh on the
    // combat path): AttachedToSkelComponent is declared on SkeletalMeshComponent.
    Object* component = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    Object* skel = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(actor && component && skel && ctx);
    if (!actor || !component || !skel || !ctx) return;
    set_object_prop(skel, "Owner", ctx);
    const int32_t before = array_length(actor, "Components");
    push_component(actor, component);
    set_object_prop(component, "Owner", actor);
    // Attach through the real native: bAttached stays false.
    Property* carrier = prop_of(ctx, "Base");
    CHECK(carrier != nullptr);
    if (!carrier) return;
    set_object_prop(ctx, "Base", component);
    Caller ac(r.lk);
    ac.inst(carrier).name(names().make("Bone")).vec(Vec3{0, 0, 0}).vec(Vec3{0, 0, 0})
        .vec(Vec3{1, 1, 1}).end_parms();
    CHECK(call_native(vm, attach, skel, ac, nullptr, nullptr, ctx));
    CHECK(object_prop(component, "AttachedToSkelComponent") == skel);
    CHECK(!bool_prop(component, "bAttached"));
    CHECK_EQ(array_length(skel, "Attachments"), 1);

    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(vm, fn, component, c, nullptr));
    CHECK_EQ(array_length(actor, "Components"), before + 1);
    CHECK(object_prop(component, "Owner") == actor);
    CHECK(!bool_prop(component, "bAttached"));
    CHECK(object_prop(component, "AttachedToSkelComponent") == nullptr);
    CHECK_EQ(array_length(skel, "Attachments"), 0);

    // An owner and a Components entry alone do not make a scene attachment.
    CHECK(call_native(vm, fn, component, c, nullptr));
    CHECK_EQ(array_length(actor, "Components"), before + 1);
    CHECK(object_prop(component, "Owner") == actor);

    // The actor native marks a direct attachment and preserves one entry.
    Caller aa(r.lk);
    aa.inst(carrier).end_parms();
    CHECK(call_native(vm, actor_attach, actor, aa, nullptr, nullptr, ctx));
    CHECK(bool_prop(component, "bAttached"));
    CHECK(call_native(vm, fn, component, c, nullptr));
    CHECK_EQ(array_length(actor, "Components"), before);
    CHECK(object_prop(component, "Owner") == nullptr);
    CHECK(!bool_prop(component, "bAttached"));

    // Non-skeletal children have no parent pointer. Walk from the owner's
    // AllComponents through nested skeletal attachments to find the entry.
    Object* child = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    Object* nested = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    CHECK(child && nested);
    if (!child || !nested) return;
    CHECK(prop_of(child, "AttachedToSkelComponent") == nullptr);
    set_object_prop(nested, "Owner", ctx);
    push_component(ctx, skel, "AllComponents");
    push_component(ctx, child, "AllComponents");
    const int32_t owner_components = array_length(ctx, "Components");
    const int32_t all_components = array_length(ctx, "AllComponents");
    CHECK(all_components >= 2);
    push_attachment(skel, nested);
    push_attachment(nested, child);
    set_object_prop(child, "Owner", ctx);
    set_bool_prop(child, "bAttached", true);
    CHECK(call_native(vm, fn, child, c, nullptr));
    CHECK_EQ(array_length(skel, "Attachments"), 1);
    CHECK_EQ(array_length(nested, "Attachments"), 0);
    CHECK_EQ(array_length(ctx, "Components"), owner_components);
    CHECK_EQ(array_length(ctx, "AllComponents"), all_components - 1);
    CHECK(!bool_prop(child, "bAttached"));
    CHECK(object_prop(child, "Owner") == nullptr);

    // Without an owner, only bAttached is cleared.
    Object* orphan = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    CHECK(orphan != nullptr);
    if (!orphan) return;
    set_bool_prop(orphan, "bAttached", true);
    Caller c2(r.lk);
    c2.end_parms();
    CHECK(call_native(vm, fn, orphan, c2, nullptr));
    CHECK(!bool_prop(orphan, "bAttached"));
}

// Engine.Camera.PlayCameraAnim returns a CameraAnimInst, kept in the camera's
// ActiveAnims, with the play parameters; bSingleInstance Updates the live
// instance, and the RNG is drawn only when bRandomStartTime is set.
TEST(w1_play_camera_anim_returns_instance_with_parameters) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Camera.PlayCameraAnim");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* camera = instance(vm, r.lk, "Engine.Camera");
    Object* anim = instance(vm, r.lk, "Engine.CameraAnim");
    Object* group = payload(r);
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(camera && anim && group && ctx);
    if (!camera || !anim || !group || !ctx) return;
    set_object_prop(anim, "CameraInterpGroup", group);
    set_float_prop(anim, "AnimLength", 4.f);
    // Runtime-created objects reach the call through a property expression.
    Property* carrier = prop_of(ctx, "Base");
    CHECK(carrier != nullptr);
    if (!carrier) return;
    // bRandomStartTime false: the global RNG must not advance.
    core_natives_seed(123);
    const uint32_t draw_a = core_natives_random_draw();
    set_object_prop(ctx, "Base", anim);
    Caller c(r.lk);
    c.inst(carrier).boolean(true).float_const(2.f).float_const(0.5f).float_const(0.1f)
        .float_const(0.2f).boolean(true).boolean(false).float_const(3.f).boolean(false).end_parms();
    uint8_t result[16] = {0};
    core_natives_seed(123);
    CHECK(call_native(vm, fn, camera, c, result, nullptr, ctx));
    CHECK(core_natives_random_draw() == draw_a);
    Object* inst = *reinterpret_cast<Object**>(result);
    CHECK(inst != nullptr);
    if (!inst) return;
    CHECK(inst->cls->path() == "Engine.CameraAnimInst");
    CHECK(inst->outer == camera);
    CHECK_EQ(array_length(camera, "ActiveAnims"), 1);
    CHECK(array_element(camera, "ActiveAnims", 0) == inst);
    CHECK(object_prop(inst, "CamAnim") == anim);
    CHECK(bool_prop(inst, "bGamePlayCamera"));
    CHECK_NEAR(float_prop(inst, "PlayRate"), 2.f, 1e-6);
    CHECK_NEAR(float_prop(inst, "BasePlayScale"), 0.5, 1e-6);
    CHECK_NEAR(float_prop(inst, "BlendInTime"), 0.1, 1e-6);
    CHECK_NEAR(float_prop(inst, "BlendOutTime"), 0.2, 1e-6);
    CHECK(bool_prop(inst, "bLooping"));
    CHECK(bool_prop(inst, "bBlendingIn"));
    CHECK(!bool_prop(inst, "bBlendingOut"));
    CHECK(!bool_prop(inst, "bFinished"));
    CHECK_NEAR(float_prop(inst, "CurTime"), 0.0, 1e-6);
    CHECK_NEAR(float_prop(inst, "RemainingTime"), 2.8, 1e-5);

    // bSingleInstance reuses the live instance and Updates it (no new entry in
    // ActiveAnims, CurTime/bLooping preserved, parameters overwritten).
    set_object_prop(ctx, "Base", anim);
    set_float_prop(inst, "CurTime", 0.75f);
    set_bool_prop(inst, "bBlendingOut", true);
    set_float_prop(inst, "BlendOutTime", 0.f);
    Caller c2(r.lk);
    c2.inst(carrier).boolean(false).float_const(5.f).float_const(1.f).float_const(0.25f).float_const(0.f)
        .boolean(false).boolean(false).float_const(0.f).boolean(true).end_parms();
    uint8_t result2[16] = {0};
    CHECK(call_native(vm, fn, camera, c2, result2, nullptr, ctx));
    CHECK(*reinterpret_cast<Object**>(result2) == inst);
    CHECK_EQ(array_length(camera, "ActiveAnims"), 1);
    CHECK_NEAR(float_prop(inst, "PlayRate"), 5.f, 1e-6);
    CHECK_NEAR(float_prop(inst, "CurTime"), 0.75, 1e-6);
    CHECK(!bool_prop(inst, "bBlendingOut"));
    CHECK(std::isfinite(float_prop(inst, "CurBlendInTime")));
    CHECK_NEAR(float_prop(inst, "CurBlendInTime"), 0.25, 1e-6);
    CHECK(bool_prop(inst, "bLooping"));
    CHECK_NEAR(float_prop(inst, "RemainingTime"), 0.0, 1e-6);

    // bRandomStartTime true draws once: CurTime is that draw times AnimLength.
    set_object_prop(ctx, "Base", anim);
    Caller c3(r.lk);
    c3.inst(carrier).boolean(false).float_const(1.f).float_const(1.f).float_const(0.f).float_const(0.f)
        .boolean(false).boolean(true).float_const(0.f).boolean(false).end_parms();
    uint8_t result3[16] = {0};
    core_natives_seed(77);
    const uint32_t first_draw = core_natives_random_draw();  // what the native will draw
    core_natives_seed(77);
    CHECK(call_native(vm, fn, camera, c3, result3, nullptr, ctx));
    CHECK(core_natives_random_draw() != first_draw);  // exactly one draw happened
    Object* inst2 = *reinterpret_cast<Object**>(result3);
    CHECK(inst2 != nullptr && inst2 != inst);
    if (inst2) {
        CHECK_EQ(array_length(camera, "ActiveAnims"), 2);
        CHECK_NEAR(float_prop(inst2, "CurTime"), float(first_draw >> 8) / 16777216.f * 4.f, 1e-6);
    }
}

// Engine.Camera.StopCameraAnim drives the instance's stop flags.
TEST(w1_stop_camera_anim_sets_stop_flags) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* play = linker_function(r.lk, "Engine.Camera.PlayCameraAnim");
    Function* stop = linker_function(r.lk, "Engine.Camera.StopCameraAnim");
    CHECK(play && stop);
    if (!play || !stop) return;
    Object* camera = instance(vm, r.lk, "Engine.Camera");
    Object* anim = instance(vm, r.lk, "Engine.CameraAnim");
    Object* group = payload(r);
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(camera && anim && group && ctx);
    if (!camera || !anim || !group || !ctx) return;
    set_object_prop(anim, "CameraInterpGroup", group);
    Property* carrier = prop_of(ctx, "Base");
    CHECK(carrier != nullptr);
    if (!carrier) return;
    set_object_prop(ctx, "Base", anim);
    Caller pc(r.lk);
    pc.inst(carrier).boolean(false).float_const(1.f).float_const(1.f).float_const(0.f).float_const(0.5f)
        .boolean(false).boolean(false).float_const(0.f).boolean(false).end_parms();
    uint8_t result[16] = {0};
    CHECK(call_native(vm, play, camera, pc, result, nullptr, ctx));
    Object* inst = *reinterpret_cast<Object**>(result);
    CHECK(inst != nullptr);
    if (!inst) return;
    // Blend-out path: bBlendingOut starts, CurBlendOutTime resets.
    set_object_prop(ctx, "Base", inst);
    Caller sc(r.lk);
    sc.inst(carrier).boolean(false).end_parms();
    CHECK(call_native(vm, stop, camera, sc, nullptr, nullptr, ctx));
    CHECK(bool_prop(inst, "bBlendingOut"));
    CHECK_NEAR(float_prop(inst, "CurBlendOutTime"), 0.0, 1e-6);
    CHECK(!bool_prop(inst, "bFinished"));
    // Immediate path: bFinished.
    Caller sc2(r.lk);
    sc2.inst(carrier).boolean(true).end_parms();
    CHECK(call_native(vm, stop, camera, sc2, nullptr, nullptr, ctx));
    CHECK(bool_prop(inst, "bFinished"));
    CHECK_EQ(array_length(camera, "ActiveAnims"), 0);
    CHECK_EQ(array_length(camera, "FreeAnims"), 1);
}

TEST(w1_camera_anim_recycles_the_bounded_pool) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* play = linker_function(r.lk, "Engine.Camera.PlayCameraAnim");
    Function* stop = linker_function(r.lk, "Engine.Camera.StopCameraAnim");
    Object* camera = instance(vm, r.lk, "Engine.Camera");
    Object* anim = instance(vm, r.lk, "Engine.CameraAnim");
    Object* ctx = payload(r);
    Property* carrier = prop_of(ctx, "Base");
    Class* inst_class = linker_class(r.lk, "Engine.CameraAnimInst");
    CHECK(play && stop && camera && anim && carrier && inst_class);
    if (!play || !stop || !camera || !anim || !carrier || !inst_class) return;
    Object* pooled = vm.new_object(inst_class, camera, {});
    push_component(camera, pooled, "FreeAnims");
    set_object_prop(anim, "CameraInterpGroup", ctx);
    set_float_prop(anim, "AnimLength", 1.f);

    Caller play_call(r.lk);
    play_call.inst(carrier).boolean(false).float_const(1.f).float_const(1.f)
        .float_const(0.f).float_const(0.5f).boolean(false).boolean(false)
        .float_const(0.f).boolean(false).end_parms();
    Caller stop_now(r.lk);
    stop_now.inst(carrier).boolean(true).end_parms();
    Caller stop_blend(r.lk);
    stop_blend.inst(carrier).boolean(false).end_parms();
    auto play_once = [&] {
        set_object_prop(ctx, "Base", anim);
        Object* inst = nullptr;
        CHECK(call_native(vm, play, camera, play_call, reinterpret_cast<uint8_t*>(&inst), nullptr, ctx));
        return inst;
    };

    for (int i = 0; i < 64; ++i) {
        Object* inst = play_once();
        CHECK(inst == pooled);
        CHECK_EQ(array_length(camera, "ActiveAnims"), 1);
        CHECK_EQ(array_length(camera, "FreeAnims"), 0);
        set_object_prop(ctx, "Base", inst);
        if (i % 3 == 0) {
            CHECK(call_native(vm, stop, camera, stop_now, nullptr, nullptr, ctx));
        } else if (i % 3 == 1) {
            CHECK(call_native(vm, stop, camera, stop_blend, nullptr, nullptr, ctx));
            tick_camera_anims(*r.world, camera, 0.5f);
        } else {
            tick_camera_anims(*r.world, camera, 1.25f);
        }
        CHECK_EQ(array_length(camera, "ActiveAnims"), 0);
        CHECK_EQ(array_length(camera, "FreeAnims"), 1);
        CHECK(array_element(camera, "FreeAnims", 0) == pooled);
    }

    for (int i = 0; i < 8; ++i) CHECK(play_once() != nullptr);
    CHECK(play_once() == nullptr);
    CHECK_EQ(array_length(camera, "ActiveAnims"), 8);
    tick_camera_anims(*r.world, camera, 1.25f);
    CHECK_EQ(array_length(camera, "ActiveAnims"), 0);
    CHECK_EQ(array_length(camera, "FreeAnims"), 8);
}

// Engine.ClothComponent.DeleteSimulator: no cloth simulator exists.
TEST(w1_cloth_delete_simulator_is_a_noop) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.ClothComponent.DeleteSimulator");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* cloth = instance(*r.vm, r.lk, "Engine.ClothComponent");
    CHECK(cloth != nullptr);
    if (!cloth) return;
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(*r.vm, fn, cloth, c, nullptr));
}

// Engine.EmitterCameraLensEffectBase.UpdateLocation moves/rotates the effect.
TEST(w1_lens_update_location_from_camera_pov) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.EmitterCameraLensEffectBase.UpdateLocation");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* lens = instance(vm, r.lk, "Engine.EmitterCameraLensEffectBase");
    CHECK(lens != nullptr);
    if (!lens) return;
    set_float_prop(lens, "DistFromCamera", 90.f);
    set_float_prop(lens, "BaseFOV", 80.f);
    Property* cam_loc = out_parm(fn, 0);
    Property* cam_rot = out_parm(fn, 1);
    CHECK(cam_loc && cam_rot);
    if (!cam_loc || !cam_rot) return;
    std::vector<uint8_t> locals(size_t(std::max(cam_loc->offset, cam_rot->offset)) + 32, 0);
    Vec3 cl{100.f, 200.f, 300.f};
    Rot3 cr{0, 0, 0};
    std::memcpy(locals.data() + cam_loc->offset, &cl, sizeof cl);
    std::memcpy(locals.data() + cam_rot->offset, &cr, sizeof cr);
    Caller c(r.lk);
    c.local(cam_loc).local(cam_rot).float_const(80.f).end_parms();
    CHECK(call_native(vm, fn, lens, c, nullptr, &locals));
    // FOV equal to BaseFOV: dist stays 90 along the camera X axis (1,0,0).
    Vec3 loc = r.world->get_vec(lens, "Location");
    CHECK_NEAR(loc.x, 190.0, 1e-3);
    CHECK_NEAR(loc.y, 200.0, 1e-3);
    CHECK_NEAR(loc.z, 300.0, 1e-3);
    // Flipped X/Y axes: the rotation is a 180-degree yaw.
    Rot3 rot = r.world->get_rot(lens, "Rotation");
    CHECK_EQ(rot.pitch, 0);
    CHECK_EQ(rot.yaw, 32768);
    CHECK_EQ(rot.roll, 0);

    // A narrower CamFOV scales the distance by tan(BaseFOV/2)/tan(CamFOV/2).
    std::memcpy(locals.data() + cam_rot->offset, &cr, sizeof cr);
    Caller c2(r.lk);
    c2.local(cam_loc).local(cam_rot).float_const(40.f).end_parms();
    CHECK(call_native(vm, fn, lens, c2, nullptr, &locals));
    const float kPi = 3.14159265358979323846f;
    const float want_dist = 90.f * detmath::tan(80.f * 0.5f * kPi / 180.f) /
                            detmath::tan(40.f * 0.5f * kPi / 180.f);
    loc = r.world->get_vec(lens, "Location");
    CHECK_NEAR(loc.x, 100.0 + want_dist, 1e-2);
    CHECK_NEAR(loc.y, 200.0, 1e-3);
    CHECK_NEAR(loc.z, 300.0, 1e-3);

    // A pitched/yawed camera: Location follows the camera X axis, and the
    // written rotation's X/Y axes are the flipped ones.
    Rot3 cr2{0, 16384, 0};  // 90-degree yaw
    std::memcpy(locals.data() + cam_loc->offset, &cl, sizeof cl);
    std::memcpy(locals.data() + cam_rot->offset, &cr2, sizeof cr2);
    Caller c3(r.lk);
    c3.local(cam_loc).local(cam_rot).float_const(80.f).end_parms();
    CHECK(call_native(vm, fn, lens, c3, nullptr, &locals));
    float ax[3], ay[3], az[3];
    rot_axes(0, 16384, 0, ax, ay, az);
    loc = r.world->get_vec(lens, "Location");
    CHECK_NEAR(loc.x, 100.0 + ax[0] * 90.f, 1e-2);
    CHECK_NEAR(loc.y, 200.0 + ax[1] * 90.f, 1e-2);
    CHECK_NEAR(loc.z, 300.0 + ax[2] * 90.f, 1e-2);
    rot = r.world->get_rot(lens, "Rotation");
    float rx[3], ry[3], rz[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, rx, ry, rz);
    CHECK_NEAR(rx[0], -ax[0], 1e-3);
    CHECK_NEAR(rx[1], -ax[1], 1e-3);
    CHECK_NEAR(rx[2], -ax[2], 1e-3);
    CHECK_NEAR(ry[0], -ay[0], 1e-3);
    CHECK_NEAR(ry[1], -ay[1], 1e-3);
    CHECK_NEAR(ry[2], -ay[2], 1e-3);
    (void)rz;
}

// Engine.Engine.IsEditor returns false in the game.
TEST(w1_is_editor_returns_false) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.Engine.IsEditor");
    CHECK(fn != nullptr);
    if (!fn) return;
    uint8_t result[8] = {0};
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(*r.vm, fn, nullptr, c, result));
    CHECK(!bool_get(fn->return_prop, result));
}

// Engine.Pawn.IsPlayerPawn: Controller->bIsPlayer.
TEST(w1_is_player_pawn_checks_the_controller) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Pawn.IsPlayerPawn");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* controller = instance(vm, r.lk, "Engine.PlayerController");
    CHECK(pawn && controller);
    if (!pawn || !controller) return;
    set_object_prop(pawn, "Controller", controller);
    set_bool_prop(controller, "bIsPlayer", true);
    uint8_t result[8] = {0};
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(vm, fn, pawn, c, result));
    CHECK(bool_get(fn->return_prop, result));
    set_bool_prop(controller, "bIsPlayer", false);
    uint8_t result2[8] = {0};
    Caller c2(r.lk);
    c2.end_parms();
    CHECK(call_native(vm, fn, pawn, c2, result2));
    CHECK(!bool_get(fn->return_prop, result2));
    set_object_prop(pawn, "Controller", nullptr);
    uint8_t result3[8] = {0};
    Caller c3(r.lk);
    c3.end_parms();
    CHECK(call_native(vm, fn, pawn, c3, result3));
    CHECK(!bool_get(fn->return_prop, result3));
}

// Engine.Pawn.SetRootMotionInterpCurrentTime writes the sample time.
TEST(w1_set_root_motion_interp_current_time_writes_property) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Pawn.SetRootMotionInterpCurrentTime");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    CHECK(pawn != nullptr);
    if (!pawn) return;
    Caller c(r.lk);
    c.float_const(1.5f).float_const(0.016f).boolean(false).end_parms();
    CHECK(call_native(vm, fn, pawn, c, nullptr));
    CHECK_NEAR(r.world->get_float(pawn, "RootMotionInterpCurrentTime"), 1.5, 1e-6);
}

// Engine.PhysicsAssetInstance.GetTotalMassBelowBone: no bodies, sum 0.
TEST(w1_get_total_mass_below_bone_returns_zero) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PhysicsAssetInstance.GetTotalMassBelowBone");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pai = instance(vm, r.lk, "Engine.PhysicsAssetInstance");
    Object* asset = payload(r);
    Object* mesh = payload(r);
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(pai && asset && mesh && ctx);
    if (!pai || !asset || !mesh || !ctx) return;
    Property* carrier = prop_of(ctx, "Base");
    Property* carrier2 = prop_of(ctx, "Owner");
    CHECK(carrier && carrier2);
    if (!carrier || !carrier2) return;
    set_object_prop(ctx, "Base", asset);
    set_object_prop(ctx, "Owner", mesh);
    Caller c(r.lk);
    c.name(names().make("spine")).inst(carrier).inst(carrier2).end_parms();
    uint8_t result[8] = {0};
    CHECK(call_native(vm, fn, pai, c, result, nullptr, ctx));
    float mass = 1.f;
    std::memcpy(&mass, result, 4);
    CHECK_NEAR(mass, 0.0, 1e-6);
}

// Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveParams: no motors.
TEST(w1_set_all_motors_angular_drive_params_is_a_noop) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveParams");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pai = instance(vm, r.lk, "Engine.PhysicsAssetInstance");
    Object* skel = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(pai && skel && ctx);
    if (!pai || !skel || !ctx) return;
    Property* carrier = prop_of(ctx, "Base");
    CHECK(carrier != nullptr);
    if (!carrier) return;
    set_object_prop(ctx, "Base", skel);
    Caller c(r.lk);
    c.float_const(1.f).float_const(2.f).float_const(3.f).inst(carrier).boolean(false).end_parms();
    CHECK(call_native(vm, fn, pai, c, nullptr, nullptr, ctx));
}

// Engine.PhysicsAssetInstance.SetAllMotorsAngularPositionDrive.
TEST(w1_set_all_motors_angular_position_drive_is_a_noop) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PhysicsAssetInstance.SetAllMotorsAngularPositionDrive");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pai = instance(vm, r.lk, "Engine.PhysicsAssetInstance");
    Object* skel = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(pai && skel && ctx);
    if (!pai || !skel || !ctx) return;
    Property* carrier = prop_of(ctx, "Base");
    CHECK(carrier != nullptr);
    if (!carrier) return;
    set_object_prop(ctx, "Base", skel);
    Caller c(r.lk);
    c.boolean(true).boolean(false).inst(carrier).boolean(false).end_parms();
    CHECK(call_native(vm, fn, pai, c, nullptr, nullptr, ctx));
}

// Engine.PhysicsAssetInstance.SetNamedBodiesFixed.
TEST(w1_set_named_bodies_fixed_is_a_noop) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PhysicsAssetInstance.SetNamedBodiesFixed");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pai = instance(vm, r.lk, "Engine.PhysicsAssetInstance");
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* skel = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    CHECK(pai && actor && skel);
    if (!pai || !actor || !skel) return;
    Property* components_prop = prop_of(actor, "Components");
    Property* carrier = prop_of(actor, "Owner");
    CHECK(components_prop != nullptr && carrier != nullptr);
    if (!components_prop || !carrier) return;
    set_object_prop(actor, "Owner", skel);
    std::vector<uint8_t> locals(size_t(std::max(components_prop->offset, carrier->offset)) + 16, 0);
    Caller c(r.lk);
    c.boolean(true).local(components_prop).inst(carrier).boolean(false).boolean(false).end_parms();
    CHECK(call_native(vm, fn, pai, c, nullptr, &locals, actor));
}

// Engine.PhysicsAssetInstance.SetNamedRBBoneSprings.
TEST(w1_set_named_rb_bone_springs_is_a_noop) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PhysicsAssetInstance.SetNamedRBBoneSprings");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pai = instance(vm, r.lk, "Engine.PhysicsAssetInstance");
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* skel = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    CHECK(pai && actor && skel);
    if (!pai || !actor || !skel) return;
    Property* components_prop = prop_of(actor, "Components");
    Property* carrier = prop_of(actor, "Owner");
    CHECK(components_prop != nullptr && carrier != nullptr);
    if (!components_prop || !carrier) return;
    set_object_prop(actor, "Owner", skel);
    std::vector<uint8_t> locals(size_t(std::max(components_prop->offset, carrier->offset)) + 16, 0);
    Caller c(r.lk);
    c.boolean(true).local(components_prop).float_const(10.f).float_const(20.f).inst(carrier).end_parms();
    CHECK(call_native(vm, fn, pai, c, nullptr, &locals, actor));
}

// Engine.PlayerController.GetViewTarget.
TEST(w1_get_view_target_resolves_camera_and_pawn_fallback) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PlayerController.GetViewTarget");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* pc = instance(vm, r.lk, "Engine.PlayerController");
    Object* camera = instance(vm, r.lk, "Engine.Camera");
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* other = spawn_actor(r, "Engine.CameraActor");
    CHECK(pc && camera && pawn && other);
    if (!pc || !camera || !pawn || !other) return;
    uint8_t result[16] = {0};
    // No camera, valid ViewTarget: returned as is.
    set_object_prop(pc, "ViewTarget", other);
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(vm, fn, pc, c, result));
    CHECK(*reinterpret_cast<Object**>(result) == other);
    // No camera, no ViewTarget: the pawn becomes the target and is stored.
    set_object_prop(pc, "ViewTarget", nullptr);
    set_object_prop(pc, "Pawn", pawn);
    uint8_t result2[16] = {0};
    Caller c2(r.lk);
    c2.end_parms();
    CHECK(call_native(vm, fn, pc, c2, result2));
    CHECK(*reinterpret_cast<Object**>(result2) == pawn);
    CHECK(object_prop(pc, "ViewTarget") == pawn);
    // Camera branch: the camera's view target wins and syncs the controller.
    set_object_prop(pc, "PlayerCamera", camera);
    set_struct_target(camera, "ViewTarget", other);
    uint8_t result3[16] = {0};
    Caller c3(r.lk);
    c3.end_parms();
    CHECK(call_native(vm, fn, pc, c3, result3));
    CHECK(*reinterpret_cast<Object**>(result3) == other);
    CHECK(object_prop(pc, "ViewTarget") == other);
}

// Engine.PrimitiveComponent.AddImpulse: no rigid body.
TEST(w1_add_impulse_is_dropped) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PrimitiveComponent.AddImpulse");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* comp = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(comp != nullptr);
    if (!comp) return;
    Caller c(r.lk);
    c.vec(Vec3{1, 0, 0}).vec(Vec3{0, 0, 0}).name(names().make("None")).boolean(false).end_parms();
    CHECK(call_native(vm, fn, comp, c, nullptr));
}

// Engine.PrimitiveComponent.SetCullDistance writes CachedMaxDrawDistance.
TEST(w1_set_cull_distance_writes_cached_max_draw) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PrimitiveComponent.SetCullDistance");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* comp = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(comp != nullptr);
    if (!comp) return;
    Caller c(r.lk);
    c.float_const(500.f).end_parms();
    CHECK(call_native(vm, fn, comp, c, nullptr));
    CHECK_NEAR(float_prop(comp, "CachedMaxDrawDistance"), 500.0, 1e-6);
}

// Engine.PrimitiveComponent.SetRBChannel writes the RBChannel byte.
TEST(w1_set_rb_channel_writes_the_byte) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PrimitiveComponent.SetRBChannel");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* comp = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(comp != nullptr);
    if (!comp) return;
    Caller c(r.lk);
    c.byte_const(5).end_parms();
    CHECK(call_native(vm, fn, comp, c, nullptr));
    CHECK_EQ(byte_prop(comp, "RBChannel"), 5);
}

// Engine.PrimitiveComponent.SetRBCollidesWithChannel sets one container bit.
TEST(w1_set_rb_collides_with_channel_sets_the_bit) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PrimitiveComponent.SetRBCollidesWithChannel");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* comp = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(comp != nullptr);
    if (!comp) return;
    Property* p = prop_of(comp, "RBCollideWithChannels");
    CHECK(p && p->ref);
    if (!p || !p->ref) return;
    Struct* s = static_cast<Struct*>(p->ref);
    CHECK(s->all_props.size() > 2);
    Property* pawn_bit = s->all_props[2];  // RBCC_Pawn
    CHECK(pawn_bit && pawn_bit->pk == PropKind::Bool);
    if (!pawn_bit || pawn_bit->pk != PropKind::Bool) return;
    Caller c(r.lk);
    c.byte_const(2).boolean(true).end_parms();
    CHECK(call_native(vm, fn, comp, c, nullptr));
    CHECK(bool_get(pawn_bit, comp->props + p->offset + pawn_bit->offset));
    Caller c2(r.lk);
    c2.byte_const(2).boolean(false).end_parms();
    CHECK(call_native(vm, fn, comp, c2, nullptr));
    CHECK(!bool_get(pawn_bit, comp->props + p->offset + pawn_bit->offset));
}

// Engine.PrimitiveComponent.WakeRigidBody: no rigid body.
TEST(w1_wake_rigid_body_is_dropped) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.PrimitiveComponent.WakeRigidBody");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* comp = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(comp != nullptr);
    if (!comp) return;
    Caller c(r.lk);
    c.name(names().make("arm")).end_parms();
    CHECK(call_native(vm, fn, comp, c, nullptr));
}

// Engine.RB_BodyInstance.EnableBoneSpring writes the spring flags.
TEST(w1_enable_bone_spring_writes_flags) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.RB_BodyInstance.EnableBoneSpring");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* body = instance(vm, r.lk, "Engine.RB_BodyInstance");
    CHECK(body != nullptr);
    if (!body) return;
    Property* matrix_out = out_parm(fn);
    CHECK(matrix_out != nullptr);
    if (!matrix_out) return;
    std::vector<uint8_t> locals(size_t(matrix_out->offset) + 64, 0);
    Caller c(r.lk);
    c.boolean(true).boolean(false).local(matrix_out).end_parms();
    CHECK(call_native(vm, fn, body, c, nullptr, &locals));
    CHECK(bool_prop(body, "bEnableBoneSpringLinear"));
    CHECK(!bool_prop(body, "bEnableBoneSpringAngular"));
}

// Engine.SkeletalMeshComponent.FindBodyInstanceNamed returns None (no bodies).
TEST(w1_find_body_instance_named_returns_none) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.SkeletalMeshComponent.FindBodyInstanceNamed");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* skel = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    CHECK(skel != nullptr);
    if (!skel) return;
    Caller c(r.lk);
    c.name(names().make("spine")).end_parms();
    uint8_t result[16] = {0};
    CHECK(call_native(vm, fn, skel, c, result));
    CHECK(*reinterpret_cast<Object**>(result) == nullptr);
}

// Engine.UILabel.SetValue stores the text in the data-store binding.
TEST(w1_ui_label_set_value_stores_markup) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.UILabel.SetValue");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* label = instance(vm, r.lk, "Engine.UILabel");
    CHECK(label != nullptr);
    if (!label) return;
    Property* p = prop_of(label, "DataSource");
    CHECK(p && p->ref);
    if (!p || !p->ref) return;
    Property* m = static_cast<Struct*>(p->ref)->find_prop(names().make("MarkupString"));
    CHECK(m && m->pk == PropKind::Str);
    if (!m || m->pk != PropKind::Str) return;
    Caller c(r.lk);
    c.string_const("Hello").end_parms();
    CHECK(call_native(vm, fn, label, c, nullptr));
    std::string got = str_get(*reinterpret_cast<ScriptArray*>(label->props + p->offset + m->offset));
    CHECK(got == "Hello");
}

// Engine.Terrain.GetLayerAlpha samples the cooked VoT terrain's alpha maps:
// Chapter1_W1_VoT_05 Terrain_0 (37x33 vertices, DrawScale 1, DrawScale3D 256,
// 3 layers with AlphaMapIndex 0/1/2) has alpha map 1 = 87 at vertex (5,7) and
// 190 at vertex (10,3), map 0/2 zero there.
TEST(w1_get_layer_alpha_samples_the_cooked_vot_terrain) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    if (!r.vot_terrain) {
        amrtest::skip("no Chapter1_W1_VoT_05 package in the W1 package dirs");
        return;
    }
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Terrain.GetLayerAlpha");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* terrain = r.vot_terrain;
    Property* out_prop = out_parm(fn);
    CHECK(out_prop && out_prop->pk == PropKind::Array);
    if (!out_prop || out_prop->pk != PropKind::Array) return;
    const Vec3 tloc = vec_prop(terrain, "Location");
    const float ds = float_prop(terrain, "DrawScale");
    const Vec3 ds3 = vec_prop(terrain, "DrawScale3D");
    CHECK_NEAR(ds, 1.0, 1e-6);
    CHECK_NEAR(ds3.x, 256.0, 1e-3);
    // Vertex (5,7): world Loc = Location + (5*256, 7*256, 0) in X/Y.
    const Vec3 loc57{tloc.x + 5 * 256.f, tloc.y + 7 * 256.f, tloc.z};
    std::vector<uint8_t> locals(size_t(out_prop->offset) + 32, 0);
    Caller c(r.lk);
    c.vec(loc57).local(out_prop).end_parms();
    CHECK(call_native(vm, fn, terrain, c, nullptr, &locals));
    auto* arr = reinterpret_cast<ScriptArray*>(locals.data() + out_prop->offset);
    CHECK_EQ(arr->num, 3);
    if (arr->num == 3 && arr->data) {
        float v[3] = {1.f, 1.f, 1.f};
        for (int32_t i = 0; i < 3; ++i)
            std::memcpy(&v[i], static_cast<uint8_t*>(arr->data) + size_t(i) * 4, 4);
        CHECK_NEAR(v[0], 0.0, 1e-6);
        CHECK_NEAR(v[1], 87.0 / 255.0, 1e-6);
        CHECK_NEAR(v[2], 0.0, 1e-6);
    }
    // Vertex (10,3): alpha map 1 is 190 there.
    const Vec3 loc103{tloc.x + 10 * 256.f, tloc.y + 3 * 256.f, tloc.z};
    std::vector<uint8_t> locals2(size_t(out_prop->offset) + 32, 0);
    Caller c2(r.lk);
    c2.vec(loc103).local(out_prop).end_parms();
    CHECK(call_native(vm, fn, terrain, c2, nullptr, &locals2));
    auto* arr2 = reinterpret_cast<ScriptArray*>(locals2.data() + out_prop->offset);
    CHECK_EQ(arr2->num, 3);
    if (arr2->num == 3 && arr2->data) {
        float v = 1.f;
        std::memcpy(&v, static_cast<uint8_t*>(arr2->data) + 4, 4);
        CHECK_NEAR(v, 190.0 / 255.0, 1e-6);
    }
    array_free(*arr);
    array_free(*arr2);
}

TEST(w1_get_layer_alpha_rounds_in_rotated_cooked_terrain_space) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Object* terrain = r.rotated_terrain;
    if (!terrain) {
        amrtest::skip("no Chapter1_W1_VoT_03 package in the W1 package dirs");
        return;
    }
    Function* fn = linker_function(r.lk, "Engine.Terrain.GetLayerAlpha");
    CHECK(fn != nullptr);
    if (!fn) return;
    Property* out = out_parm(fn);
    CHECK(out && out->pk == PropKind::Array);
    if (!out || out->pk != PropKind::Array) return;

    const Vec3 origin = vec_prop(terrain, "Location");
    const Rot3 rot = r.world->get_rot(terrain, "Rotation");
    CHECK_EQ(rot.yaw, 16384);
    CHECK_NEAR(float_prop(terrain, "DrawScale"), 1.0, 1e-6);
    CHECK_NEAR(vec_prop(terrain, "DrawScale3D").x, 256.0, 1e-6);

    // Decoded VoT_03 Terrain_0 (13 x 17): layer 1 uses map 0. At (8,2),
    // byte 34 is 81, while the truncated vertex (7,1) has byte 0.
    // The 90 degree yaw maps local +X to world +Y and local +Y to world -X.
    const Vec3 loc{origin.x - 1.75f * 256.f, origin.y + 7.75f * 256.f, origin.z};
    Caller c(r.lk);
    c.vec(loc).local(out).end_parms();
    std::vector<uint8_t> locals(size_t(out->offset) + sizeof(ScriptArray), 0);
    auto* alphas = reinterpret_cast<ScriptArray*>(locals.data() + out->offset);
    CHECK(call_native(*r.vm, fn, terrain, c, nullptr, &locals));
    CHECK_EQ(alphas->num, 2);
    if (alphas->num == 2) {
        const auto* values = static_cast<const float*>(alphas->data);
        CHECK_NEAR(values[0], 0.0, 1e-6);
        CHECK_NEAR(values[1], 81.0 / 255.0, 1e-6);
    }

    // A collapsed transform uses vertex zero. The first map byte is zero.
    const float scale = float_prop(terrain, "DrawScale");
    set_float_prop(terrain, "DrawScale", 0.f);
    CHECK(call_native(*r.vm, fn, terrain, c, nullptr, &locals));
    set_float_prop(terrain, "DrawScale", scale);
    CHECK_EQ(alphas->num, 2);
    if (alphas->num == 2)
        CHECK_NEAR(static_cast<const float*>(alphas->data)[1], 0.0, 1e-6);
    array_free(*alphas);
}

// Engine.Terrain.GetLayerAlpha on a terrain without a cooked alpha-map tail
// (a runtime-spawned one): every layer reports 0, as ATerrain::Alpha returns
// when the layer has no alpha map.
TEST(w1_get_layer_alpha_without_cooked_tail_fills_zeros) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Terrain.GetLayerAlpha");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* terrain = instance(vm, r.lk, "Engine.Terrain");
    CHECK(terrain != nullptr);
    if (!terrain) return;
    Property* ap = prop_of(terrain, "Layers");
    CHECK(ap && ap->pk == PropKind::Array);
    if (!ap || ap->pk != PropKind::Array) return;
    Property* inner = prop_inner(ap);
    CHECK(inner && inner->elem_size > 0);
    if (!inner || inner->elem_size <= 0) return;
    array_resize(*reinterpret_cast<ScriptArray*>(terrain->props + ap->offset), 2, inner->elem_size);
    Property* out_prop = out_parm(fn);
    CHECK(out_prop && out_prop->pk == PropKind::Array);
    if (!out_prop || out_prop->pk != PropKind::Array) return;
    std::vector<uint8_t> locals(size_t(out_prop->offset) + 32, 0);
    Caller c(r.lk);
    c.vec(Vec3{1, 2, 3}).local(out_prop).end_parms();
    CHECK(call_native(vm, fn, terrain, c, nullptr, &locals));
    auto* arr = reinterpret_cast<ScriptArray*>(locals.data() + out_prop->offset);
    CHECK_EQ(arr->num, 2);
    if (arr->num == 2 && arr->data) {
        for (int32_t i = 0; i < arr->num; ++i) {
            float v = 1.f;
            std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * 4, 4);
            CHECK_NEAR(v, 0.0, 1e-6);
        }
    }
    array_free(*arr);
}

// Engine.Engine.GetAudioDevice: None while no audio runtime exists (UE3
// returns NULL), then one device object created on first use and reused —
// never the class default object, never one per call.
TEST(w1_get_audio_device_none_then_singleton_with_runtime) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.Engine.GetAudioDevice");
    CHECK(fn != nullptr);
    if (!fn) return;
    Caller c(r.lk);
    c.end_parms();
    auto device = [&](Vm& vm) {
        Object* result = nullptr;
        CHECK(call_native(vm, fn, nullptr, c, reinterpret_cast<uint8_t*>(&result)));
        return result;
    };
    AudioRuntime* original = audio_instance();
    CHECK(device(*r.vm) == nullptr);
    CHECK(original == nullptr);
    if (original) return;
    {
        Vm vm(r.lk);
        vm.register_core_natives();
        World world(r.lk, vm);
        register_engine_actor_natives(vm, world);
        register_audio_runtime(vm, world);
        CHECK(audio_instance(vm) != nullptr);
        Object* dev = device(vm);
        CHECK(dev != nullptr);
        if (dev) {
            CHECK(dev->cls->path() == "Engine.AudioDevice");
            CHECK(!(dev->flags & RF_ClassDefaultObject));
            CHECK(device(vm) == dev);
        }
        CHECK(device(*r.vm) == nullptr);
    }
    CHECK(audio_instance() == original);
    CHECK(device(*r.vm) == nullptr);
}
