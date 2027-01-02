// Unit cases for the W1 enemy-reach Engine natives (enemy-natives brief):
// Pawn.IsHumanControlled/IsLocallyControlled, Actor/Pawn.GetBoundingCylinder,
// Actor.SetHardAttach, Actor.GetGravityZ/IsBasedOn/IsPlayerOwned/
// PlayerCanSeeMe, SetRelativeLocation/SetRelativeRotation, ReattachComponent,
// the Controller query/move natives, the SkeletalMeshComponent attachment
// natives, the PrimitiveComponent flag and no-body rigid-body natives, the
// MAT_* and particle parameter natives, Weapon.GetPhysicalFireStartLoc and
// the PortalTeleporter transforms.
//
// Like test_w1_natives.cpp they use the user's unpacked packages (kDataDir) for
// the *classes*; every case builds the objects it needs. Without the packages
// the cases print SKIP and pass.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;

namespace {

const char* kDataDir = amrtest::package_data_dir();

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

struct EnemyWorld {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    std::vector<std::string> levels{"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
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
        lk.link();
        instantiate_all(lk, &inst);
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

EnemyWorld& shared() {
    auto& w = amrtest::suite_fixture<EnemyWorld>();
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        w.load();
    }
    return w;
}

// --- caller bytecode (memory layout), as in test_w1_natives.cpp ------------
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
    Caller& local(Property* prop) { u8(EX_LocalVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& inst(Property* prop) { u8(EX_InstanceVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& vec(Vec3 v) { u8(EX_VectorConst).f32(v.x).f32(v.y).f32(v.z); return *this; }
    Caller& rot(Rot3 r) { u8(EX_RotationConst).i32(r.pitch).i32(r.yaw).i32(r.roll); return *this; }
    Caller& name(Name n) { u8(EX_NameConst).i32(int32_t(n.index)).i32(n.number); return *this; }
    Caller& float_const(float v) { u8(EX_FloatConst).f32(v); return *this; }
    Caller& int_const(int32_t v) { u8(EX_IntConst).i32(v); return *this; }
    Caller& byte(uint8_t v) { u8(EX_ByteConst).u8(v); return *this; }
    Caller& boolean(bool v) { u8(v ? EX_True : EX_False); return *this; }
    Caller& no_object() { u8(EX_NoObject); return *this; }
    Caller& empty() { u8(EX_EmptyParmValue); return *this; }
    Caller& end_parms() { u8(EX_EndFunctionParms); return *this; }
};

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

Object* instance(Vm& vm, Linker& lk, const char* class_path) {
    Class* c = linker_class(lk, class_path);
    if (!c || c->intrinsic) return nullptr;
    return vm.new_object(c, nullptr, names().make("EnemyTest"));
}

bool is_ref(PropKind k) {
    return k == PropKind::Object || k == PropKind::Component || k == PropKind::Class;
}
Property* prop_of(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}
bool bool_prop(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}
void set_bool_prop(Object* o, const char* name, bool v) {
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Bool && o->props) bool_set(p, o->props + p->offset, v);
}
Object* object_prop(Object* o, const char* name) {
    Object* v = nullptr;
    Property* p = prop_of(o, name);
    if (p && is_ref(p->pk) && o->props) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
void set_object_prop(Object* o, const char* name, Object* v) {
    Property* p = prop_of(o, name);
    if (p && is_ref(p->pk) && o->props) std::memcpy(o->props + p->offset, &v, sizeof v);
}
void set_float_prop(Object* o, const char* name, float v) {
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(o->props + p->offset, &v, 4);
}
float float_prop(Object* o, const char* name, float def = 0.f) {
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Float && o->props) {
        float v = def;
        std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
    return def;
}
uint8_t byte_prop(Object* o, const char* name, uint8_t def = 0) {
    Property* p = prop_of(o, name);
    return p && p->pk == PropKind::Byte && o->props ? o->props[p->offset] : def;
}
Vec3 vec_prop(Object* o, const char* name) {
    Vec3 v{};
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Struct && o->props) std::memcpy(&v, o->props + p->offset, 12);
    return v;
}
void set_vec_prop(Object* o, const char* name, const Vec3& v) {
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Struct && o->props) std::memcpy(o->props + p->offset, &v, 12);
}
Rot3 rot_prop(Object* o, const char* name) {
    Rot3 r{};
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Struct && o->props) std::memcpy(&r, o->props + p->offset, sizeof r);
    return r;
}
void set_rot_prop(Object* o, const char* name, const Rot3& r) {
    Property* p = prop_of(o, name);
    if (p && p->pk == PropKind::Struct && o->props) std::memcpy(o->props + p->offset, &r, sizeof r);
}
int32_t array_length(Object* o, const char* name) {
    Property* ap = prop_of(o, name);
    if (!ap || ap->pk != PropKind::Array || !o->props) return -1;
    return reinterpret_cast<ScriptArray*>(o->props + ap->offset)->num;
}
void push_component(Object* actor, Object* component) {
    Property* ap = prop_of(actor, "Components");
    if (!ap || ap->pk != PropKind::Array || !actor->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || inner->elem_size <= 0) return;
    array_resize(*arr, arr->num + 1, inner->elem_size);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(inner->elem_size),
                &component, sizeof component);
}

Object* spawn_actor(EnemyWorld& r, const char* class_path) {
    Class* c = linker_class(r.lk, class_path);
    if (!c || !r.world) return nullptr;
    std::string why;
    return r.world->spawn(c, nullptr, Name{}, Vec3{0, 0, 0}, Rot3{0, 0, 0}, nullptr, &why);
}

// Runtime-created objects are not in lk.objects(), so they cannot be object
// constants in the caller stream; they travel through a scratch "Base"
// property on a ctx actor (EX_InstanceVariable), as in test_w1_natives.cpp.
struct ObjParm {
    Object* ctx;
    Property* slot;
    explicit ObjParm(EnemyWorld& r) {
        ctx = spawn_actor(r, "Engine.CameraActor");
        slot = ctx ? prop_of(ctx, "Base") : nullptr;
    }
    void set(Object* o) {
        if (ctx && slot) set_object_prop(ctx, "Base", o);
    }
    Caller& put(Caller& c) const { return c.inst(slot); }
    Object* context() const { return ctx; }
};

bool result_bool(Function* fn, const uint8_t* r) {
    return fn->return_prop && bool_get(fn->return_prop, r);
}
Vec3 result_vec(const uint8_t* r) {
    Vec3 v{};
    std::memcpy(&v, r, 12);
    return v;
}
bool log_has(Vm& vm, const char* needle) {
    for (const std::string& line : vm.log())
        if (line.find(needle) != std::string::npos) return true;
    return false;
}

// The two out float parameters of GetBoundingCylinder, in declaration order.
void out_float_parms(Function* fn, Property** a, Property** b) {
    *a = *b = nullptr;
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Float) {
            if (!*a) *a = p;
            else if (!*b) *b = p;
        }
}

// The index-th struct parameter of a native (for struct params with no const
// token, passed as a pre-filled local).
Property* struct_parm(Function* fn, int index) {
    int seen = 0;
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Struct) {
            if (seen == index) return p;
            ++seen;
        }
    return nullptr;
}

// BasedPosition struct access for the SetFocalPoint/MoveToward cases.
Vec3 based_pos(Property* bp, Object* o, Object** base_out = nullptr) {
    Vec3 pos{};
    Object* base = nullptr;
    if (bp && bp->pk == PropKind::Struct && bp->ref && o->props) {
        Struct* s = static_cast<Struct*>(bp->ref);
        uint8_t* at = o->props + bp->offset;
        if (Property* b = s->find_prop(names().make("Base")))
            if (is_ref(b->pk)) std::memcpy(&base, at + b->offset, sizeof base);
        if (Property* q = s->find_prop(names().make("Position")))
            if (q->pk == PropKind::Struct) std::memcpy(&pos, at + q->offset, 12);
    }
    if (base_out) *base_out = base;
    return pos;
}

}  // namespace

// --- Pawn.IsHumanControlled / IsLocallyControlled ---------------------------
TEST(enemy_pawn_controlled_queries) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* human = linker_function(r.lk, "Engine.Pawn.IsHumanControlled");
    Function* local = linker_function(r.lk, "Engine.Pawn.IsLocallyControlled");
    CHECK(human && local);
    if (!human || !local) return;
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* pc = instance(vm, r.lk, "Engine.PlayerController");
    Object* ai = instance(vm, r.lk, "Engine.AIController");
    Object* lp = instance(vm, r.lk, "Engine.LocalPlayer");
    Object* other_player = instance(vm, r.lk, "Engine.PlayerReplicationInfo");
    CHECK(pawn && pc && ai && lp);
    if (!pawn || !pc || !ai || !lp) return;

    // No controller: both false.
    uint8_t res[8] = {0};
    Caller c0(r.lk);
    c0.empty().end_parms();
    CHECK(call_native(vm, human, pawn, c0, res));
    CHECK(!result_bool(human, res));
    Caller c0b(r.lk);
    c0b.empty().end_parms();
    CHECK(call_native(vm, local, pawn, c0b, res));
    CHECK(!result_bool(local, res));

    // PlayerController without a Player: human true, local false.
    set_object_prop(pawn, "Controller", pc);
    Caller c1(r.lk);
    c1.empty().end_parms();
    CHECK(call_native(vm, human, pawn, c1, res));
    CHECK(result_bool(human, res));
    Caller c1b(r.lk);
    c1b.empty().end_parms();
    CHECK(call_native(vm, local, pawn, c1b, res));
    CHECK(!result_bool(local, res));

    // PlayerController with the local player: both true.
    set_object_prop(pc, "Player", lp);
    Caller c2(r.lk);
    c2.empty().end_parms();
    CHECK(call_native(vm, human, pawn, c2, res));
    CHECK(result_bool(human, res));
    Caller c2b(r.lk);
    c2b.empty().end_parms();
    CHECK(call_native(vm, local, pawn, c2b, res));
    CHECK(result_bool(local, res));

    // A non-player Player (not a LocalPlayer): local false.
    if (other_player) {
        set_object_prop(pc, "Player", other_player);
        Caller c3(r.lk);
        c3.empty().end_parms();
        CHECK(call_native(vm, local, pawn, c3, res));
        CHECK(!result_bool(local, res));
    }

    // AIController: human false.
    set_object_prop(pawn, "Controller", ai);
    Caller c4(r.lk);
    c4.empty().end_parms();
    CHECK(call_native(vm, human, pawn, c4, res));
    CHECK(!result_bool(human, res));

    // The optional PawnController parameter selects the controller to test.
    set_object_prop(pawn, "Controller", ai);
    ObjParm arg(r);
    CHECK(arg.slot != nullptr);
    if (arg.slot) {
        arg.set(pc);
        Caller c5(r.lk);
        arg.put(c5).end_parms();
        CHECK(call_native(vm, human, pawn, c5, res, nullptr, arg.context()));
        CHECK(result_bool(human, res));
    }
}

// --- GetBoundingCylinder ------------------------------------------------------
TEST(enemy_get_bounding_cylinder) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Actor.GetBoundingCylinder");
    Function* pawn_fn = linker_function(r.lk, "Engine.Pawn.GetBoundingCylinder");
    CHECK(fn && pawn_fn);
    if (!fn || !pawn_fn) return;
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* cyl = instance(vm, r.lk, "Engine.CylinderComponent");
    CHECK(pawn);
    if (!pawn) return;

    // Actor-level props are the fallback.
    set_float_prop(pawn, "CollisionRadius", 34.f);
    set_float_prop(pawn, "CollisionHeight", 78.f);
    Property *ra = nullptr, *ha = nullptr;
    out_float_parms(fn, &ra, &ha);
    CHECK(ra && ha);
    if (!ra || !ha) return;
    Caller c(r.lk);
    c.local(ra).local(ha).end_parms();
    std::vector<uint8_t> locals(fn->props_size, 0);
    CHECK(call_native(vm, fn, pawn, c, nullptr, &locals));
    float radius = 0.f, height = 0.f;
    std::memcpy(&radius, locals.data() + ra->offset, 4);
    std::memcpy(&height, locals.data() + ha->offset, 4);
    CHECK(radius == 34.f);
    CHECK(height == 78.f);

    // CollisionComponent wins when set (the pawn's cylinder by default).
    if (cyl) {
        set_float_prop(cyl, "CollisionRadius", 20.f);
        set_float_prop(cyl, "CollisionHeight", 50.f);
        set_object_prop(pawn, "CollisionComponent", cyl);
        Caller c2(r.lk);
        c2.local(ra).local(ha).end_parms();
        std::vector<uint8_t> locals2(pawn_fn->props_size, 0);
        CHECK(call_native(vm, pawn_fn, pawn, c2, nullptr, &locals2));
        std::memcpy(&radius, locals2.data() + ra->offset, 4);
        std::memcpy(&height, locals2.data() + ha->offset, 4);
        CHECK(radius == 20.f);
        CHECK(height == 50.f);
    }
}

// --- Actor.SetHardAttach / GetGravityZ / IsBasedOn / IsPlayerOwned -----------
TEST(enemy_actor_query_natives) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* hard = linker_function(r.lk, "Engine.Actor.SetHardAttach");
    Function* grav = linker_function(r.lk, "Engine.Actor.GetGravityZ");
    Function* based = linker_function(r.lk, "Engine.Actor.IsBasedOn");
    Function* owned = linker_function(r.lk, "Engine.Actor.IsPlayerOwned");
    CHECK(hard && grav && based && owned);
    if (!hard || !grav || !based || !owned) return;
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* mid = spawn_actor(r, "Engine.CameraActor");
    Object* top = spawn_actor(r, "Engine.CameraActor");
    Object* stranger = spawn_actor(r, "Engine.CameraActor");
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* pc = instance(vm, r.lk, "Engine.PlayerController");
    Object* lp = instance(vm, r.lk, "Engine.LocalPlayer");
    CHECK(actor && mid && top && stranger && pawn && pc && lp);
    if (!actor || !mid || !top || !stranger || !pawn || !pc || !lp) return;
    uint8_t res[16] = {0};

    // SetHardAttach writes bHardAttach; omitted parameter keeps the value.
    CHECK(!bool_prop(actor, "bHardAttach"));
    Caller h1(r.lk);
    h1.boolean(true).end_parms();
    CHECK(call_native(vm, hard, actor, h1, res));
    CHECK(bool_prop(actor, "bHardAttach"));
    Caller h2(r.lk);
    h2.empty().end_parms();
    CHECK(call_native(vm, hard, actor, h2, res));
    CHECK(bool_prop(actor, "bHardAttach"));
    Caller h3(r.lk);
    h3.boolean(false).end_parms();
    CHECK(call_native(vm, hard, actor, h3, res));
    CHECK(!bool_prop(actor, "bHardAttach"));

    // GetGravityZ: the world info's DefaultGravityZ (-750 in the cooked data).
    Caller g1(r.lk);
    g1.end_parms();
    CHECK(call_native(vm, grav, actor, g1, res));
    float g = 0.f;
    std::memcpy(&g, res, 4);
    Object* wi = r.world->world_info();
    float expect = wi ? r.world->get_float(wi, "DefaultGravityZ") : 0.f;
    if (expect == 0.f) expect = -750.f;
    CHECK(g == expect);
    // A physics volume's GetGravityZ is the world's gravity in the engine
    // (APhysicsVolume::GetGravityZ forwards to the world); only a volume that
    // carries its own Gravity vector (the game's subclasses) overrides it.
    Object* vol = instance(vm, r.lk, "Engine.PhysicsVolume");
    if (vol) {
        set_object_prop(actor, "PhysicsVolume", vol);
        Caller g2(r.lk);
        g2.end_parms();
        CHECK(call_native(vm, grav, actor, g2, res));
        std::memcpy(&g, res, 4);
        if (prop_of(vol, "Gravity")) {
            set_vec_prop(vol, "Gravity", Vec3{0, 0, -500.f});
            Caller g3(r.lk);
            g3.end_parms();
            CHECK(call_native(vm, grav, actor, g3, res));
            std::memcpy(&g, res, 4);
            CHECK(g == -500.f);
        } else {
            CHECK(g == expect);
        }
        set_object_prop(actor, "PhysicsVolume", nullptr);
    }

    // IsBasedOn walks the Base chain.
    set_object_prop(actor, "Base", mid);
    set_object_prop(mid, "Base", top);
    ObjParm barg(r);
    CHECK(barg.slot != nullptr);
    if (barg.slot) {
        barg.set(top);
        Caller b1(r.lk);
        barg.put(b1).end_parms();
        CHECK(call_native(vm, based, actor, b1, res, nullptr, barg.context()));
        CHECK(result_bool(based, res));
        barg.set(stranger);
        Caller b2(r.lk);
        barg.put(b2).end_parms();
        CHECK(call_native(vm, based, actor, b2, res, nullptr, barg.context()));
        CHECK(!result_bool(based, res));
    }

    // IsPlayerOwned: the top owner's controller has bIsPlayer
    // (AController::IsPlayerOwner).
    Caller o1(r.lk);
    o1.end_parms();
    CHECK(call_native(vm, owned, actor, o1, res));
    CHECK(!result_bool(owned, res));
    set_object_prop(actor, "Owner", pawn);
    set_object_prop(pawn, "Controller", pc);
    set_bool_prop(pc, "bIsPlayer", true);
    Caller o2(r.lk);
    o2.end_parms();
    CHECK(call_native(vm, owned, actor, o2, res));
    CHECK(result_bool(owned, res));
    set_bool_prop(pc, "bIsPlayer", false);
    Caller o3(r.lk);
    o3.end_parms();
    CHECK(call_native(vm, owned, actor, o3, res));
    CHECK(!result_bool(owned, res));
}

// --- SetRelativeLocation / SetRelativeRotation --------------------------------
TEST(enemy_relative_transforms) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_rel_loc = linker_function(r.lk, "Engine.Actor.SetRelativeLocation");
    Function* set_rel_rot = linker_function(r.lk, "Engine.Actor.SetRelativeRotation");
    CHECK(set_rel_loc && set_rel_rot);
    if (!set_rel_loc || !set_rel_rot) return;
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* base = spawn_actor(r, "Engine.CameraActor");
    CHECK(actor && base);
    if (!actor || !base) return;
    uint8_t res[8] = {0};
    r.world->set_vec(base, "Location", Vec3{100, 0, 0});
    r.world->set_rot(base, "Rotation", Rot3{0, 16384, 0});  // yaw 90 deg

    // No base: false, nothing written.
    Caller n1(r.lk);
    n1.vec(Vec3{10, 0, 0}).end_parms();
    CHECK(call_native(vm, set_rel_loc, actor, n1, res));
    CHECK(!result_bool(set_rel_loc, res));

    // Base at (100,0,0) yaw 90: relative (10,0,0) -> world (100,10,0).
    set_object_prop(actor, "Base", base);
    set_bool_prop(actor, "bHardAttach", false);
    Caller c1(r.lk);
    c1.vec(Vec3{10, 0, 0}).end_parms();
    CHECK(call_native(vm, set_rel_loc, actor, c1, res));
    CHECK(result_bool(set_rel_loc, res));
    Vec3 loc = r.world->get_vec(actor, "Location");
    CHECK(std::fabs(loc.x - 100.f) < 0.01f && std::fabs(loc.y - 10.f) < 0.01f && std::fabs(loc.z) < 0.01f);
    Vec3 rel = vec_prop(actor, "RelativeLocation");
    CHECK(std::fabs(rel.x) < 0.01f && std::fabs(rel.y - 10.f) < 0.01f && std::fabs(rel.z) < 0.01f);

    // Rotation: relative yaw 16384 on base yaw 16384 -> world yaw 32768.
    Caller c2(r.lk);
    c2.rot(Rot3{0, 16384, 0}).end_parms();
    CHECK(call_native(vm, set_rel_rot, actor, c2, res));
    CHECK(result_bool(set_rel_rot, res));
    Rot3 rot = r.world->get_rot(actor, "Rotation");
    CHECK(rot.yaw == 32768);
    Rot3 rrel = rot_prop(actor, "RelativeRotation");
    CHECK(rrel.yaw == 16384);
}

// --- ReattachComponent --------------------------------------------------------
TEST(enemy_reattach_component) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* reattach = linker_function(r.lk, "Engine.Actor.ReattachComponent");
    CHECK(reattach != nullptr);
    if (!reattach) return;
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* component = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(actor && component);
    if (!actor || !component) return;
    const int32_t before = array_length(actor, "Components");
    CHECK(before >= 0);
    push_component(actor, component);
    set_object_prop(component, "Owner", actor);
    set_bool_prop(component, "bAttached", true);
    ObjParm arg(r);
    CHECK(arg.slot != nullptr);
    if (!arg.slot) return;
    arg.set(component);
    Caller c(r.lk);
    arg.put(c).end_parms();
    CHECK(call_native(vm, reattach, actor, c, nullptr, nullptr, arg.context()));
    CHECK_EQ(array_length(actor, "Components"), before + 1);
    CHECK(object_prop(component, "Owner") == actor);
    CHECK(bool_prop(component, "bAttached"));
}

// --- SkeletalMeshComponent.AttachComponentToSocket / DetachComponent -----------
TEST(enemy_skel_socket_attach_detach) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* attach = linker_function(r.lk, "Engine.SkeletalMeshComponent.AttachComponentToSocket");
    Function* detach = linker_function(r.lk, "Engine.SkeletalMeshComponent.DetachComponent");
    Function* socket = linker_function(r.lk, "Engine.SkeletalMeshComponent.GetSocketByName");
    Function* body = linker_function(r.lk, "Engine.SkeletalMeshComponent.FindBodyInstanceNamed");
    Function* phys = linker_function(r.lk, "Engine.SkeletalMeshComponent.SetPhysicsAsset");
    CHECK(attach && detach && socket && body && phys);
    if (!attach || !detach || !socket || !body || !phys) return;
    Object* skel = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    // The engine only sets AttachedToSkelComponent on skeletal components, so
    // the attached component here is one too.
    Object* component = instance(vm, r.lk, "Engine.SkeletalMeshComponent");
    CHECK(skel && component);
    if (!skel || !component) return;
    ObjParm arg(r);
    CHECK(arg.slot != nullptr);
    if (!arg.slot) return;

    // Without a SkeletalMesh the engine logs and attaches nothing.
    arg.set(component);
    Caller a0(r.lk);
    arg.put(a0).name(names().make("Muzzle")).end_parms();
    CHECK(call_native(vm, attach, skel, a0, nullptr, nullptr, arg.context()));
    CHECK(object_prop(component, "AttachedToSkelComponent") == nullptr);
    CHECK_EQ(array_length(skel, "Attachments"), 0);

    // With a mesh that has no such socket, the socket name is used as the bone.
    Object* mesh = instance(vm, r.lk, "Engine.SkeletalMesh");
    CHECK(mesh != nullptr);
    if (!mesh) return;
    set_object_prop(skel, "SkeletalMesh", mesh);
    Caller a(r.lk);
    arg.put(a).name(names().make("Muzzle")).end_parms();
    CHECK(call_native(vm, attach, skel, a, nullptr, nullptr, arg.context()));
    CHECK(object_prop(component, "AttachedToSkelComponent") == skel);
    CHECK_EQ(array_length(skel, "Attachments"), 1);
    set_object_prop(skel, "SkeletalMesh", nullptr);

    Caller d(r.lk);
    arg.put(d).end_parms();
    CHECK(call_native(vm, detach, skel, d, nullptr, nullptr, arg.context()));
    CHECK_EQ(array_length(skel, "Attachments"), 0);
    CHECK(object_prop(component, "AttachedToSkelComponent") == nullptr);
    CHECK(!bool_prop(component, "bAttached"));

    // GetSocketByName / FindBodyInstanceNamed return None (no mesh/physics asset).
    uint8_t res[16] = {0};
    Caller s(r.lk);
    s.name(names().make("Muzzle")).end_parms();
    CHECK(call_native(vm, socket, skel, s, res));
    CHECK(*reinterpret_cast<Object**>(res) == nullptr);
    Caller b(r.lk);
    b.name(names().make("Bip01")).end_parms();
    CHECK(call_native(vm, body, skel, b, res));
    CHECK(*reinterpret_cast<Object**>(res) == nullptr);

    // SetPhysicsAsset writes the PhysicsAsset property.
    Object* asset = spawn_actor(r, "Engine.CameraActor");
    CHECK(asset != nullptr);
    if (asset) {
        arg.set(asset);
        Caller p(r.lk);
        arg.put(p).boolean(false).end_parms();
        CHECK(call_native(vm, phys, skel, p, nullptr, nullptr, arg.context()));
        CHECK(object_prop(skel, "PhysicsAsset") == asset);
    }
}

// --- DecalComponent.ResetToDefaults ---------------------------------------------
TEST(enemy_decal_reset_to_defaults) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* reset = linker_function(r.lk, "Engine.DecalComponent.ResetToDefaults");
    CHECK(reset != nullptr);
    if (!reset) return;
    Object* decal = instance(vm, r.lk, "Engine.DecalComponent");
    Object* owner = spawn_actor(r, "Engine.CameraActor");
    CHECK(decal && owner && decal->cls->cdo);
    if (!decal || !owner || !decal->cls->cdo) return;
    const float width = float_prop(decal->cls->cdo, "Width", -1.f);
    set_float_prop(decal, "Width", width + 7.f);
    set_bool_prop(decal, "bHasBeenAttached", true);
    push_component(owner, decal);
    set_bool_prop(decal, "bAttached", true);
    set_object_prop(decal, "Owner", owner);
    const int32_t attached = array_length(owner, "Components");

    // Detached from its owner, and the template value is back.
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(vm, reset, decal, c, nullptr));
    CHECK(float_prop(decal, "Width", -1.f) == width);
    CHECK(!bool_prop(decal, "bHasBeenAttached"));
    CHECK(!bool_prop(decal, "bAttached"));
    CHECK(object_prop(decal, "Owner") == nullptr);
    CHECK_EQ(array_length(owner, "Components"), attached - 1);

    // A template is left alone.
    set_float_prop(decal->cls->cdo, "Width", width + 3.f);
    Caller t(r.lk);
    t.end_parms();
    CHECK(call_native(vm, reset, decal->cls->cdo, t, nullptr));
    CHECK(float_prop(decal->cls->cdo, "Width", -1.f) == width + 3.f);
    set_float_prop(decal->cls->cdo, "Width", width);
}

// --- PrimitiveComponent flags and no-body rigid-body natives ------------------
TEST(enemy_primitive_flag_natives) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* rb_channel = linker_function(r.lk, "Engine.PrimitiveComponent.SetRBChannel");
    Function* rb_collides = linker_function(r.lk, "Engine.PrimitiveComponent.SetRBCollidesWithChannel");
    Function* cull = linker_function(r.lk, "Engine.PrimitiveComponent.SetCullDistance");
    Function* ignore_hidden = linker_function(r.lk, "Engine.PrimitiveComponent.SetIgnoreOwnerHidden");
    Function* depth = linker_function(r.lk, "Engine.PrimitiveComponent.SetDepthPriorityGroup");
    Function* impulse = linker_function(r.lk, "Engine.PrimitiveComponent.AddImpulse");
    Function* init_rb = linker_function(r.lk, "Engine.PrimitiveComponent.InitRBPhys");
    Function* rb_vel = linker_function(r.lk, "Engine.PrimitiveComponent.SetRBLinearVelocity");
    Function* wake = linker_function(r.lk, "Engine.PrimitiveComponent.WakeRigidBody");
    CHECK(rb_channel && rb_collides && cull && ignore_hidden && depth && impulse && init_rb &&
          rb_vel && wake);
    if (!rb_channel || !rb_collides || !cull || !ignore_hidden || !depth || !impulse || !init_rb ||
        !rb_vel || !wake)
        return;
    Object* comp = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(comp != nullptr);
    if (!comp) return;

    Caller c1(r.lk);
    c1.byte(5).end_parms();
    CHECK(call_native(vm, rb_channel, comp, c1, nullptr));
    CHECK_EQ(byte_prop(comp, "RBChannel", 0), 5);

    // SetRBCollidesWithChannel(2, true) sets the third bool field (Pawn).
    Caller c2(r.lk);
    c2.byte(2).boolean(true).end_parms();
    CHECK(call_native(vm, rb_collides, comp, c2, nullptr));
    Property* rc = prop_of(comp, "RBCollideWithChannels");
    CHECK(rc && rc->pk == PropKind::Struct && rc->ref);
    if (rc && rc->pk == PropKind::Struct && rc->ref) {
        Struct* s = static_cast<Struct*>(rc->ref);
        int32_t idx = 0;
        bool seen = false;
        for (Property* q : s->all_props) {
            if (q->pk != PropKind::Bool) continue;
            if (idx == 2) {
                CHECK(bool_get(q, comp->props + rc->offset + q->offset));
                seen = true;
            }
            ++idx;
        }
        CHECK(seen);
    }

    Caller c3(r.lk);
    c3.float_const(1234.f).end_parms();
    CHECK(call_native(vm, cull, comp, c3, nullptr));
    // UPrimitiveComponent::SetCullDistance writes CachedMaxDrawDistance.
    CHECK(float_prop(comp, "CachedMaxDrawDistance", 0.f) == 1234.f);

    Caller c4(r.lk);
    c4.boolean(true).end_parms();
    CHECK(call_native(vm, ignore_hidden, comp, c4, nullptr));
    CHECK(bool_prop(comp, "bIgnoreOwnerHidden"));

    Caller c5(r.lk);
    c5.byte(2).end_parms();
    CHECK(call_native(vm, depth, comp, c5, nullptr));
    CHECK_EQ(byte_prop(comp, "DepthPriorityGroup", 0), 2);

    // The no-body rigid-body natives read their parameters and log once.
    // InitRBPhys on a component with no owner creates no body in the engine
    // either, so it has nothing to report.
    Caller c6(r.lk);
    c6.vec(Vec3{1, 2, 3}).vec(Vec3{0, 0, 0}).name(names().make("None")).boolean(false).end_parms();
    CHECK(call_native(vm, impulse, comp, c6, nullptr));
    Caller c7(r.lk);
    c7.end_parms();
    CHECK(call_native(vm, init_rb, comp, c7, nullptr));
    Caller c8(r.lk);
    c8.vec(Vec3{4, 5, 6}).boolean(true).end_parms();
    CHECK(call_native(vm, rb_vel, comp, c8, nullptr));
    Caller c9(r.lk);
    c9.name(names().make("Bip01")).end_parms();
    CHECK(call_native(vm, wake, comp, c9, nullptr));
    CHECK(log_has(vm, "Engine.PrimitiveComponent.AddImpulse"));
    CHECK(log_has(vm, "Engine.PrimitiveComponent.SetRBLinearVelocity"));
    CHECK(log_has(vm, "Engine.PrimitiveComponent.WakeRigidBody"));
}

// --- Controller natives --------------------------------------------------------
TEST(enemy_controller_natives) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* los = linker_function(r.lk, "Engine.Controller.LineOfSightTo");
    Function* move = linker_function(r.lk, "Engine.Controller.MoveToward");
    Function* reachable = linker_function(r.lk, "Engine.Controller.ActorReachable");
    Function* fog = linker_function(r.lk, "Engine.Controller.BeyondFogDistance");
    Function* path = linker_function(r.lk, "Engine.Controller.FindPathToward");
    Function* dest = linker_function(r.lk, "Engine.Controller.GetDestinationPosition");
    Function* latent = linker_function(r.lk, "Engine.Controller.InLatentExecution");
    Function* focal = linker_function(r.lk, "Engine.Controller.SetFocalPoint");
    CHECK(los && move && reachable && fog && path && dest && latent && focal);
    if (!los || !move || !reachable || !fog || !path || !dest || !latent || !focal) return;
    Object* ctrl = instance(vm, r.lk, "Engine.AIController");
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* goal = spawn_actor(r, "Engine.CameraActor");
    CHECK(ctrl && pawn && goal);
    if (!ctrl || !pawn || !goal) return;
    uint8_t res[16] = {0};
    set_object_prop(ctrl, "Pawn", pawn);
    r.world->set_vec(goal, "Location", Vec3{10, 20, 30});

    // LineOfSightTo: no collision world in the unit world, so the trace is
    // clear -> true; a null target -> false.
    ObjParm arg(r);
    CHECK(arg.slot != nullptr);
    if (!arg.slot) return;
    arg.set(goal);
    Caller l1(r.lk);
    arg.put(l1).empty().empty().end_parms();
    CHECK(call_native(vm, los, ctrl, l1, res, nullptr, arg.context()));
    CHECK(result_bool(los, res));
    Caller l2(r.lk);
    l2.no_object().empty().empty().end_parms();
    CHECK(call_native(vm, los, ctrl, l2, res));
    CHECK(!result_bool(los, res));

    // MoveToward writes MoveTarget/Focus/DestinationPosition and the pawn's
    // DesiredSpeed.
    set_float_prop(pawn, "MaxDesiredSpeed", 0.75f);
    set_bool_prop(pawn, "bIsWalking", false);
    Caller m1(r.lk);
    arg.put(m1).empty().empty().empty().boolean(true).end_parms();
    CHECK(call_native(vm, move, ctrl, m1, nullptr, nullptr, arg.context()));
    CHECK(object_prop(ctrl, "MoveTarget") == goal);
    CHECK(object_prop(ctrl, "Focus") == goal);
    CHECK(float_prop(pawn, "DesiredSpeed", 0.f) == 0.75f);
    CHECK(bool_prop(pawn, "bIsWalking"));
    Property* dp = prop_of(ctrl, "DestinationPosition");
    CHECK(dp != nullptr);
    if (dp) {
        Object* base = nullptr;
        Vec3 pos = based_pos(dp, ctrl, &base);
        CHECK(std::fabs(pos.x - 10.f) < 0.01f && std::fabs(pos.y - 20.f) < 0.01f &&
              std::fabs(pos.z - 30.f) < 0.01f);
        CHECK(base == nullptr);
    }

    // GetDestinationPosition returns the resolved vector.
    Caller d1(r.lk);
    d1.end_parms();
    CHECK(call_native(vm, dest, ctrl, d1, res));
    Vec3 dv = result_vec(res);
    CHECK(std::fabs(dv.x - 10.f) < 0.01f && std::fabs(dv.y - 20.f) < 0.01f && std::fabs(dv.z - 30.f) < 0.01f);

    // SetFocalPoint writes FocalPosition (Base null without bOffsetFromBase).
    Caller f1(r.lk);
    f1.vec(Vec3{1, 2, 3}).boolean(false).end_parms();
    CHECK(call_native(vm, focal, ctrl, f1, nullptr));
    Property* fp = prop_of(ctrl, "FocalPosition");
    CHECK(fp != nullptr);
    if (fp) {
        Object* base = nullptr;
        Vec3 pos = based_pos(fp, ctrl, &base);
        CHECK(pos.x == 1.f && pos.y == 2.f && pos.z == 3.f);
        CHECK(base == nullptr);
    }

    // ActorReachable: false without a goal, as on the PC. With one, this shared
    // native has no navigation to ask and takes a live pair as reachable, logged
    // once. Mirror's Edge registers its own (me_path.cpp).
    Caller a0(r.lk);
    a0.no_object().end_parms();
    CHECK(call_native(vm, reachable, ctrl, a0, res));
    CHECK(!result_bool(reachable, res));
    Caller a1(r.lk);
    arg.put(a1).end_parms();
    CHECK(call_native(vm, reachable, ctrl, a1, res, nullptr, arg.context()));
    CHECK(result_bool(reachable, res));
    CHECK(log_has(vm, "Engine.Controller.ActorReachable"));

    // BeyondFogDistance: false (no fog).
    Caller f2(r.lk);
    f2.vec(Vec3{0, 0, 0}).vec(Vec3{1, 1, 1}).end_parms();
    CHECK(call_native(vm, fog, ctrl, f2, res));
    CHECK(!result_bool(fog, res));

    // FindPathToward: None (no navigation graph).
    Caller p1(r.lk);
    arg.put(p1).boolean(false).int_const(0).boolean(true).end_parms();
    CHECK(call_native(vm, path, ctrl, p1, res, nullptr, arg.context()));
    CHECK(*reinterpret_cast<Object**>(res) == nullptr);
    CHECK(log_has(vm, "Engine.Controller.FindPathToward"));

    // InLatentExecution compares the number of the running latent action, zero
    // when none runs. The MoveToward above still runs: the PC numbers it 503.
    const auto in_latent = [&](int32_t action) {
        Caller c(r.lk);
        c.int_const(action).end_parms();
        CHECK(call_native(vm, latent, ctrl, c, res));
        return result_bool(latent, res);
    };
    CHECK(vm.state_of(ctrl).latent != nullptr);
    CHECK(in_latent(503));
    CHECK(!in_latent(501));
    CHECK(!in_latent(0));
    vm.state_of(ctrl).clear_latent();
    CHECK(in_latent(0));
    CHECK(!in_latent(503));
}

// --- Pawn.ReachedDestination / SetPushesRigidBodies ----------------------------
TEST(enemy_pawn_destination_natives) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* reached = linker_function(r.lk, "Engine.Pawn.ReachedDestination");
    Function* push = linker_function(r.lk, "Engine.Pawn.SetPushesRigidBodies");
    CHECK(reached && push);
    if (!reached || !push) return;
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* goal = spawn_actor(r, "Engine.CameraActor");
    CHECK(pawn && goal);
    if (!pawn || !goal) return;
    uint8_t res[8] = {0};
    set_float_prop(pawn, "CollisionRadius", 34.f);
    set_float_prop(pawn, "CollisionHeight", 78.f);
    set_float_prop(goal, "CollisionRadius", 34.f);
    set_float_prop(goal, "CollisionHeight", 78.f);
    r.world->set_vec(pawn, "Location", Vec3{0, 0, 0});

    // Goal null -> false.
    Caller n1(r.lk);
    n1.no_object().end_parms();
    CHECK(call_native(vm, reached, pawn, n1, res));
    CHECK(!result_bool(reached, res));

    // Goal at (10,0,0): inside the 34+34 threshold -> true.
    r.world->set_vec(goal, "Location", Vec3{10, 0, 0});
    ObjParm arg(r);
    CHECK(arg.slot != nullptr);
    if (!arg.slot) return;
    arg.set(goal);
    Caller c1(r.lk);
    arg.put(c1).end_parms();
    CHECK(call_native(vm, reached, pawn, c1, res, nullptr, arg.context()));
    CHECK(result_bool(reached, res));

    // Goal far away -> false.
    r.world->set_vec(goal, "Location", Vec3{1000, 0, 0});
    Caller c2(r.lk);
    arg.put(c2).end_parms();
    CHECK(call_native(vm, reached, pawn, c2, res, nullptr, arg.context()));
    CHECK(!result_bool(reached, res));

    // SetPushesRigidBodies writes the flag.
    Caller p1(r.lk);
    p1.boolean(true).end_parms();
    CHECK(call_native(vm, push, pawn, p1, nullptr));
    CHECK(bool_prop(pawn, "bPushesRigidBodies"));
}

// --- MAT natives, font, net update, debug draw, fluid --------------------------
TEST(enemy_misc_logged_natives) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* mat_begin = linker_function(r.lk, "Engine.Pawn.MAT_BeginAnimControl");
    Function* mat_finish = linker_function(r.lk, "Engine.Pawn.MAT_FinishAnimControl");
    Function* morph = linker_function(r.lk, "Engine.Pawn.MAT_SetMorphWeight");
    Function* font = linker_function(r.lk, "Engine.Engine.GetMediumFont");
    Function* net = linker_function(r.lk, "Engine.PlayerController.ForceSingleNetUpdateFor");
    Function* line = linker_function(r.lk, "Engine.Actor.DrawDebugLine");
    Function* cone = linker_function(r.lk, "Engine.Actor.DrawDebugCone");
    Function* fluid = linker_function(r.lk, "Engine.FluidSurfaceComponent.ApplyForce");
    CHECK(mat_begin && mat_finish && morph && font && net && line && cone && fluid);
    if (!mat_begin || !mat_finish || !morph || !font || !net || !line || !cone || !fluid) return;
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* group = spawn_actor(r, "Engine.CameraActor");
    Object* psc = instance(vm, r.lk, "Engine.FluidSurfaceComponent");
    CHECK(pawn && actor && group && psc);
    if (!pawn || !actor || !group || !psc) return;
    uint8_t res[16] = {0};

    // MAT_BeginAnimControl adds to InterpGroupList, MAT_FinishAnimControl removes.
    const int32_t groups_before = array_length(pawn, "InterpGroupList");
    CHECK(groups_before >= 0);
    ObjParm arg(r);
    CHECK(arg.slot != nullptr);
    if (!arg.slot) return;
    arg.set(group);
    Caller b(r.lk);
    arg.put(b).end_parms();
    CHECK(call_native(vm, mat_begin, pawn, b, nullptr, nullptr, arg.context()));
    CHECK_EQ(array_length(pawn, "InterpGroupList"), groups_before + 1);
    Caller f(r.lk);
    arg.put(f).end_parms();
    CHECK(call_native(vm, mat_finish, pawn, f, nullptr, nullptr, arg.context()));
    CHECK_EQ(array_length(pawn, "InterpGroupList"), groups_before);

    Caller mo(r.lk);
    mo.name(names().make("Brow")).float_const(0.5f).end_parms();
    CHECK(call_native(vm, morph, pawn, mo, nullptr));
    CHECK(log_has(vm, "Engine.Pawn.MAT_SetMorphWeight"));

    // GetMediumFont returns None and logs.
    Caller g(r.lk);
    g.end_parms();
    CHECK(call_native(vm, font, actor, g, res));
    CHECK(*reinterpret_cast<Object**>(res) == nullptr);
    CHECK(log_has(vm, "Engine.Engine.GetMediumFont"));

    // ForceSingleNetUpdateFor logs.
    arg.set(actor);
    Caller n(r.lk);
    arg.put(n).end_parms();
    CHECK(call_native(vm, net, actor, n, nullptr, nullptr, arg.context()));
    CHECK(log_has(vm, "Engine.PlayerController.ForceSingleNetUpdateFor"));

    // DrawDebugLine / DrawDebugCone read their parameters and log.
    Caller dl(r.lk);
    dl.vec(Vec3{0, 0, 0}).vec(Vec3{1, 1, 1}).byte(255).byte(0).byte(0).boolean(false).end_parms();
    CHECK(call_native(vm, line, actor, dl, nullptr));
    // DrawDebugCone's DrawColor is a Color struct with no const token: pass it
    // as a pre-filled local of the native's third struct parameter (Origin,
    // Direction, DrawColor).
    Property* color_prop = struct_parm(cone, 2);
    CHECK(color_prop != nullptr);
    if (color_prop) {
        Caller dc(r.lk);
        dc.vec(Vec3{0, 0, 0}).vec(Vec3{0, 0, 1}).float_const(100.f).float_const(30.f).float_const(30.f)
            .int_const(8).local(color_prop).boolean(true).end_parms();
        std::vector<uint8_t> locals(cone->props_size, 0);
        const uint8_t color[4] = {255, 0, 0, 255};
        std::memcpy(locals.data() + color_prop->offset, color, 4);
        CHECK(call_native(vm, cone, actor, dc, nullptr, &locals));
    }
    CHECK(log_has(vm, "Engine.Actor.DrawDebugLine"));
    CHECK(log_has(vm, "Engine.Actor.DrawDebugCone"));

    // FluidSurfaceComponent.ApplyForce logs.
    Caller fl(r.lk);
    fl.vec(Vec3{0, 0, 0}).float_const(10.f).float_const(50.f).boolean(false).end_parms();
    CHECK(call_native(vm, fluid, psc, fl, nullptr));
    CHECK(log_has(vm, "Engine.FluidSurfaceComponent.ApplyForce"));
}

// --- ParticleSystemComponent.SetVectorParameter / SetColorParameter ------------
TEST(enemy_particle_parameters) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_vec = linker_function(r.lk, "Engine.ParticleSystemComponent.SetVectorParameter");
    Function* set_col = linker_function(r.lk, "Engine.ParticleSystemComponent.SetColorParameter");
    CHECK(set_vec && set_col);
    if (!set_vec || !set_col) return;
    Object* psc = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(psc != nullptr);
    if (!psc) return;
    Property* ap = prop_of(psc, "InstanceParameters");
    CHECK(ap && ap->pk == PropKind::Array);
    if (!ap || ap->pk != PropKind::Array) return;
    auto* arr = reinterpret_cast<ScriptArray*>(psc->props + ap->offset);
    Property* inner = prop_inner(ap);
    CHECK(inner && inner->ref);
    if (!inner || !inner->ref) return;
    Struct* s = static_cast<Struct*>(inner->ref);
    Property* np = s->find_prop(names().make("Name"));
    Property* tp = s->find_prop(names().make("ParamType"));
    Property* vp = s->find_prop(names().make("Vector"));
    Property* cp = s->find_prop(names().make("Color"));
    CHECK(np && tp && vp && cp);
    if (!np || !tp || !vp || !cp) return;

    Caller v1(r.lk);
    v1.name(names().make("MyVec")).vec(Vec3{1, 2, 3}).end_parms();
    CHECK(call_native(vm, set_vec, psc, v1, nullptr));
    CHECK_EQ(arr->num, 1);
    {
        uint8_t* e = static_cast<uint8_t*>(arr->data);
        Name en{};
        std::memcpy(&en, e + np->offset, sizeof en);
        CHECK(names().str(en) == "MyVec");
        CHECK(e[tp->offset] == 2);
        Vec3 v{};
        std::memcpy(&v, e + vp->offset, 12);
        CHECK(v.x == 1.f && v.y == 2.f && v.z == 3.f);
    }
    // Same name+type updates in place.
    Caller v2(r.lk);
    v2.name(names().make("MyVec")).vec(Vec3{4, 5, 6}).end_parms();
    CHECK(call_native(vm, set_vec, psc, v2, nullptr));
    CHECK_EQ(arr->num, 1);
    {
        uint8_t* e = static_cast<uint8_t*>(arr->data);
        Vec3 v{};
        std::memcpy(&v, e + vp->offset, 12);
        CHECK(v.x == 4.f && v.y == 5.f && v.z == 6.f);
    }
    // A color parameter appends a second entry. The Color struct has no const
    // token, so it is passed as a pre-filled local of the native's param.
    Property* color_parm = struct_parm(set_col, 0);
    CHECK(color_parm != nullptr);
    if (color_parm) {
        const uint8_t color[4] = {10, 20, 30, 40};
        Caller c1(r.lk);
        c1.name(names().make("MyColor")).local(color_parm).end_parms();
        std::vector<uint8_t> locals(set_col->props_size, 0);
        std::memcpy(locals.data() + color_parm->offset, color, 4);
        CHECK(call_native(vm, set_col, psc, c1, nullptr, &locals));
    }
    CHECK_EQ(arr->num, 2);
    {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(inner->elem_size);
        CHECK(e[tp->offset] == 3);
        uint8_t got[4] = {0};
        std::memcpy(got, e + cp->offset, 4);
        CHECK(got[0] == 10 && got[1] == 20 && got[2] == 30 && got[3] == 40);
    }
}

// --- Weapon.GetPhysicalFireStartLoc --------------------------------------------
TEST(enemy_weapon_fire_start_loc) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* fn = linker_function(r.lk, "Engine.Weapon.GetPhysicalFireStartLoc");
    CHECK(fn != nullptr);
    if (!fn) return;
    Object* weapon = instance(vm, r.lk, "Engine.Weapon");
    Object* pawn = instance(vm, r.lk, "Engine.Pawn");
    Object* cyl = instance(vm, r.lk, "Engine.CylinderComponent");
    CHECK(weapon && pawn && cyl);
    if (!weapon || !pawn || !cyl) return;
    uint8_t res[16] = {0};
    r.world->set_vec(weapon, "Location", Vec3{100, 0, 0});

    // No instigator and no AimDir: the GetMuzzleLoc event's own result (the
    // weapon location when there is no instigator).
    Caller c1(r.lk);
    c1.empty().end_parms();
    CHECK(call_native(vm, fn, weapon, c1, res));
    Vec3 v = result_vec(res);
    CHECK(std::fabs(v.x - 100.f) < 0.01f && std::fabs(v.y) < 0.01f && std::fabs(v.z) < 0.01f);

    // Instigator with a cylinder radius 10 at the origin, aim (1,0,0): the
    // muzzle at (100,0,0) is pulled back to the cylinder surface.
    set_object_prop(weapon, "Instigator", pawn);
    set_object_prop(pawn, "CylinderComponent", cyl);
    set_object_prop(pawn, "CollisionComponent", cyl);
    set_float_prop(cyl, "CollisionRadius", 10.f);
    r.world->set_vec(pawn, "Location", Vec3{0, 0, 0});
    // With an instigator, Weapon.GetMuzzleLoc returns the pawn view location
    // (Location + BaseEyeHeight) plus FireOffset rotated by the view rotation:
    // BaseEyeHeight 0 and FireOffset (100,0,0) put the muzzle at (100,0,0).
    set_float_prop(pawn, "BaseEyeHeight", 0.f);
    set_vec_prop(weapon, "FireOffset", Vec3{100, 0, 0});
    // Without AimDir there is no pull-in: the muzzle itself.
    Caller c0(r.lk);
    c0.empty().end_parms();
    CHECK(call_native(vm, fn, weapon, c0, res));
    v = result_vec(res);
    CHECK(std::fabs(v.x - 100.f) < 0.01f && std::fabs(v.y) < 0.01f && std::fabs(v.z) < 0.01f);
    Caller c2(r.lk);
    c2.vec(Vec3{1, 0, 0}).end_parms();
    CHECK(call_native(vm, fn, weapon, c2, res));
    v = result_vec(res);
    // Pulled to muzzle - dist*aim = (0,0,0), which is inside the cylinder.
    CHECK(std::fabs(v.x) < 0.01f && std::fabs(v.y) < 0.01f && std::fabs(v.z) < 0.01f);
}

// --- PortalTeleporter transforms ------------------------------------------------
TEST(enemy_portal_transforms) {
    if (skip_if_no_data()) return;
    EnemyWorld& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* tv = linker_function(r.lk, "Engine.PortalTeleporter.TransformVectorDir");
    Function* th = linker_function(r.lk, "Engine.PortalTeleporter.TransformHitLocation");
    CHECK(tv && th);
    if (!tv || !th) return;
    Object* portal = instance(vm, r.lk, "Engine.PortalTeleporter");
    Object* sister = instance(vm, r.lk, "Engine.PortalTeleporter");
    Object* capture = instance(vm, r.lk, "Engine.SceneCapturePortalComponent");
    CHECK(portal && sister);
    if (!portal || !sister) return;
    uint8_t res[16] = {0};

    // No sister portal: the input comes back unchanged.
    Caller t1(r.lk);
    t1.vec(Vec3{1, 2, 3}).end_parms();
    CHECK(call_native(vm, tv, portal, t1, res));
    Vec3 v = result_vec(res);
    CHECK(v.x == 1.f && v.y == 2.f && v.z == 3.f);

    // Sister at (100,0,0) yaw 90 deg with a capture component: the vector is
    // rotated into the sister's frame.
    if (capture) {
        set_object_prop(portal, "SisterPortal", sister);
        set_object_prop(portal, "SceneCapture", capture);
        r.world->set_vec(sister, "Location", Vec3{100, 0, 0});
        r.world->set_rot(sister, "Rotation", Rot3{0, 16384, 0});
        r.world->set_rot(portal, "Rotation", Rot3{0, 0, 0});
        Caller t2(r.lk);
        t2.vec(Vec3{1, 0, 0}).end_parms();
        CHECK(call_native(vm, tv, portal, t2, res));
        v = result_vec(res);
        CHECK(std::fabs(v.x) < 0.01f && std::fabs(v.y - 1.f) < 0.01f && std::fabs(v.z) < 0.01f);

        // Hit location (10,0,0) with self at origin rot 0: local (-10,0,0),
        // then sister frame: (100,0,0) + (-10)*(0,1,0) = (100,-10,0).
        r.world->set_vec(portal, "Location", Vec3{0, 0, 0});
        Caller h1(r.lk);
        h1.vec(Vec3{10, 0, 0}).end_parms();
        CHECK(call_native(vm, th, portal, h1, res));
        v = result_vec(res);
        CHECK(std::fabs(v.x - 100.f) < 0.01f && std::fabs(v.y + 10.f) < 0.01f &&
              std::fabs(v.z) < 0.01f);
    }
}
