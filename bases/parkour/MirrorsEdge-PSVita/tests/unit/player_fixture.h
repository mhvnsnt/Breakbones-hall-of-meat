// The synthetic Engine package, level and world that the player and pawn
// movement tests share. Include it from one test translation unit per binary.
#pragma once

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <unistd.h>

#include "core/instance.h"
#include "core/level_collision.h"
#include "core/linker.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "synthetic_package.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

constexpr uint64_t PARM = CPF_Parm;
constexpr uint64_t OPT = CPF_Parm | CPF_OptionalParm;
constexpr uint64_t OUT = CPF_Parm | CPF_OutParm;
constexpr uint64_t RET = CPF_Parm | CPF_OutParm | CPF_ReturnParm;

struct Synth {
    Pkg eng, level;
    int32_t vec = 0, rot = 0;
    int32_t object_cls, actor, pawn, world_info, local_player, player_input, camera, controller,
        player_controller;
    int32_t level_cls, level_pawn, level_world_info;

    Synth() {
        const int32_t core_obj = eng.imp("Core", "Class", "Object");
        vec = eng.add_struct("Vector", {eng.floatp, eng.floatp, eng.floatp});
        rot = eng.add_struct("Rotator", {eng.intp, eng.intp, eng.intp});
        object_cls = eng.add_class("TestObject", core_obj,
                                   {{"Outer", eng.objp}},
                                   {});
        actor = eng.add_class(
            "Actor", object_cls,
            {
                {"Location", eng.structp, 0, vec},
                {"Rotation", eng.structp, 0, rot},
                {"Velocity", eng.structp, 0, vec},
                {"Acceleration", eng.structp, 0, vec},
                {"RotationRate", eng.structp, 0, rot},
                {"DesiredRotation", eng.structp, 0, rot},
                {"Physics", eng.bytep},
                {"GroundSpeed", eng.floatp},
                {"AccelRate", eng.floatp},
                {"bCollideActors", eng.boolp},
                {"bCollideWorld", eng.boolp},
                {"bBlockActors", eng.boolp},
                {"bProjTarget", eng.boolp},
                {"CollisionRadius", eng.floatp},
                {"CollisionHeight", eng.floatp},
                {"Owner", eng.objp},
                {"bDeleteMe", eng.boolp},
                {"bStatic", eng.boolp},
                {"bScriptInitialized", eng.boolp},
                {"bRouteBeginPlayEvenIfStatic", eng.boolp},
                {"bNoDelete", eng.boolp},
                {"bDesiredRotationSet", eng.boolp},
                {"bLockDesiredRotation", eng.boolp},
                {"bUnlockWhenReached", eng.boolp},
                {"RemoteViewPitch", eng.bytep},
                {"SpecialMove", eng.bytep},
                {"Floor", eng.structp, 0, vec},
                {"Base", eng.objp},
                {"PhysicsVolume", eng.objp},
                {"CollisionComponent", eng.compp},
                {"MaxStepHeight", eng.floatp},
                {"WalkableFloorZ", eng.floatp},
                {"EyeHeight", eng.floatp},
                {"LifeSpan", eng.floatp},
            },
            {{"PreBeginPlay", {}}, {"PostBeginPlay", {}}, {"SetInitialState", {}},
             {"Tick", {{"DeltaTime", eng.floatp, PARM}}},
             {"GiveFloat", {{"Value", eng.floatp, OUT}}},
             {"GiveFlag", {{"Value", eng.boolp, OUT}}},
             {"Landed", {{"HitNormal", eng.structp, PARM, vec}, {"FloorActor", eng.objp, PARM}}},
             {"HitWall",
              {{"HitNormal", eng.structp, PARM, vec},
               {"Wall", eng.objp, PARM},
               {"WallComp", eng.compp, PARM}}},
             {"Bump",
              {{"Other", eng.objp, PARM},
               {"OtherComp", eng.compp, PARM},
               {"HitNormal", eng.structp, PARM, vec}}},
             {"Trace",
              {{"HitLocation", eng.structp, OUT, vec},
               {"HitNormal", eng.structp, OUT, vec},
               {"TraceEnd", eng.structp, PARM, vec},
               {"TraceStart", eng.structp, OPT, vec},
               {"bTraceActors", eng.boolp, OPT},
               {"Extent", eng.structp, OPT, vec},
               {"HitInfo", eng.structp, OPT | CPF_OutParm, vec},
               {"ExtraTraceFlags", eng.intp, OPT},
               {"ReturnValue", eng.objp, RET}}},
             {"FastTrace",
              {{"TraceEnd", eng.structp, PARM, vec},
               {"TraceStart", eng.structp, OPT, vec},
               {"BoxExtent", eng.structp, OPT, vec},
               {"bTraceBullet", eng.boolp, OPT},
               {"ReturnValue", eng.boolp, RET}}},
             {"TraceComponent",
              {{"HitLocation", eng.structp, OUT, vec},
               {"HitNormal", eng.structp, OUT, vec},
               {"InComponent", eng.compp, PARM},
               {"TraceEnd", eng.structp, PARM, vec},
               {"TraceStart", eng.structp, OPT, vec},
               {"Extent", eng.structp, OPT, vec},
               {"HitInfo", eng.structp, OPT | CPF_OutParm, vec},
               {"bComplexCollision", eng.boolp, OPT},
               {"ReturnValue", eng.boolp, RET}}}});
        pawn = eng.add_class("Pawn", actor, {},
                             {{"SetRemoteViewPitch",
                               {{"NewRemoteViewPitch", eng.intp, PARM}}},
                              {"IsDoingASpecialMove", {{"ReturnValue", eng.boolp, RET}}},
                              {"IsDoingSpecialMove",
                               {{"AMove", eng.bytep, PARM}, {"ReturnValue", eng.boolp, RET}}}});
        world_info = eng.add_class("WorldInfo", actor, {}, {});
        controller = eng.add_class("Controller", actor, {}, {});
        local_player = eng.add_class(
            "LocalPlayer", core_obj,
            {{"Actor", eng.objp}, {"CurrentNetSpeed", eng.intp},
             {"ConfiguredLanSpeed", eng.intp}, {"ControllerId", eng.intp}},
            {});
        player_input = eng.add_class(
            "PlayerInput", core_obj,
            {{"aBaseX", eng.floatp}, {"aBaseY", eng.floatp}, {"aBaseZ", eng.floatp},
             {"aForward", eng.floatp}, {"aStrafe", eng.floatp}, {"aUp", eng.floatp},
             {"aTurn", eng.floatp}, {"aLookUp", eng.floatp}, {"aMouseX", eng.floatp},
             {"aMouseY", eng.floatp}},
            {});
        {
            const int32_t pk_arr = eng.new_export(eng.arrp, player_input, "PressedKeys");
            const int32_t pk_inner = eng.add_prop(pk_arr, "PressedKeys", eng.namep);
            eng.write_prop(pk_arr, eng.arrp, 0, pk_inner);
            eng.append_field(player_input, pk_arr);
        }
        camera = eng.add_class("Camera", actor, {}, {});
        player_controller = eng.add_class(
            "PlayerController", controller,
            {{"Player", eng.objp}, {"PlayerInput", eng.objp}, {"PlayerCamera", eng.objp},
             {"InputClass", eng.classp}, {"CameraClass", eng.classp}, {"Pawn", eng.objp}},
            {{"InitInputSystem", {}},
             {"SpawnPlayerCamera", {}},
             {"StartContextAction", {}},
             {"PlayerTick", {{"DeltaTime", eng.floatp, PARM}}},
             {"IsLocalPlayerController", {{"ReturnValue", eng.boolp, RET}}}});

        // A tiny level package with the pawn and a WorldInfo actor.
        const int32_t eng_actor = level.imp("Engine", "Class", "Actor");
        const int32_t eng_pawn = level.imp("Engine", "Class", "Pawn");
        const int32_t eng_wi = level.imp("Engine", "Class", "WorldInfo");
        (void)eng_actor;
        level_cls = level.add_class("Level", level.imp("Core", "Class", "Object"), {}, {});
        level_pawn = level.add_actor_export(eng_pawn, "ThePawn");
        level_world_info = level.add_actor_export(eng_wi, "WorldInfo_0");
    }
};

std::vector<std::string> g_order;
Object* g_input = nullptr;
float g_player_dt = 0.f;
float g_axis_seen = -1.f;

void n_init_input(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    g_order.push_back("init_input");
    Class* cls = vm.linker().find_class("Engine.PlayerInput");
    Object* input = vm.new_object(cls, self, names().make("TestInput"));
    Property* p = self->cls->find_prop(names().make("PlayerInput"));
    if (p) std::memcpy(self->props + p->offset, &input, sizeof input);
    g_input = input;
}
void n_spawn_camera(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    g_order.push_back("camera");
    Class* cls = vm.linker().find_class("Engine.Camera");
    Object* cam = vm.new_object(cls, self, names().make("TestCamera"));
    Property* p = self->cls->find_prop(names().make("PlayerCamera"));
    if (p) std::memcpy(self->props + p->offset, &cam, sizeof cam);
}
void n_player_tick(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_player_dt = vm.get_float(f);
    vm.finish(f);
    g_order.push_back("player_tick");
    if (g_input) {
        Property* p = g_input->cls->find_prop(names().make("aBaseY"));
        if (p) std::memcpy(&g_axis_seen, g_input->props + p->offset, 4);
    }
}
void n_actor_tick(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_float(f);
    vm.finish(f);
    g_order.push_back("actor_tick");
}

// Movement events the collision tests observe. The parameter readers consume
// the buffer in declaration order (HitNormal then the actors), as a script call
// would read its arguments.
int g_landed = 0;
int g_hit_wall = 0;
int g_bump = 0;
Vec3 g_landed_normal{};
Vec3 g_wall_normal{};
Object* g_landed_actor = nullptr;
Object* g_wall_actor = nullptr;

void n_landed(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_struct(f, &g_landed_normal, sizeof g_landed_normal);
    g_landed_actor = vm.get_object(f);
    vm.finish(f);
    ++g_landed;
}
void n_hit_wall(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_struct(f, &g_wall_normal, sizeof g_wall_normal);
    g_wall_actor = vm.get_object(f);
    vm.get_object(f);  // WallComp
    vm.finish(f);
    ++g_hit_wall;
}
void n_bump(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);  // Other
    vm.get_object(f);  // OtherComp
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_bump;
}

struct Fixture {
    Synth s;
    Linker lk;
    Vm vm{lk};
    std::unique_ptr<World> world;
    InstanceStats inst;
    bool ok = false;

    Fixture() {
        lk.add_package(Package::load("Engine", s.eng.b.build(), nullptr));
        lk.add_package(Package::load("Chapter1_L1_P", s.level.b.build(), nullptr));
        lk.link();
        for (const std::string& e : lk.errors()) std::printf("    linker: %s\n", e.c_str());
        instantiate_all(lk, &inst);
        vm.register_core_natives();
        world = std::make_unique<World>(lk, vm);
        world->register_natives();
        register_engine_actor_natives(vm, *world);
        vm.register_native("Engine.Actor.Tick", n_actor_tick);
        vm.register_native("Engine.Actor.Landed", n_landed);
        vm.register_native("Engine.Actor.HitWall", n_hit_wall);
        vm.register_native("Engine.Actor.Bump", n_bump);
        vm.register_native("Engine.PlayerController.InitInputSystem", n_init_input);
        vm.register_native("Engine.PlayerController.SpawnPlayerCamera", n_spawn_camera);
        vm.register_native("Engine.PlayerController.PlayerTick", n_player_tick);
        std::vector<std::string> levels{"Chapter1_L1_P"};
        std::string err;
        ok = world->adopt_levels(levels, &err) && lk.find_class("Engine.Pawn") != nullptr;
        if (!ok) std::printf("    adopt: %s\n", err.c_str());
    }
    Object* make(const char* path) {
        Class* c = lk.find_class(path);
        return c ? vm.new_object(c, nullptr, names().make(std::string("Test_") + path)) : nullptr;
    }
    Object* level_pawn_obj() {
        for (Object* a : world->actors())
            if (a->cls && a->cls->path() == "Engine.Pawn") return a;
        return nullptr;
    }
};

int32_t int_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    int32_t v = -1;
    if (p) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void put_int_prop(Object* o, const char* name, int32_t v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, 4);
}
void put_byte_prop(Object* o, const char* name, uint8_t v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) o->props[p->offset] = v;
}
uint8_t byte_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    return p ? o->props[p->offset] : 0;
}
void put_float_prop(Object* o, const char* name, float v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, 4);
}
float float_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    float v = 0;
    if (p) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void put_vec_prop(Object* o, const char* name, Vec3 v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, sizeof v);
}
Vec3 vec_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    Vec3 v{};
    if (p) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

int32_t int_parm(Function* fn, const char* name) {
    Property* p = fn->find_prop(names().make(name));
    return p ? p->offset : -1;
}

void reset_pawn(Object* pawn, const Vec3& loc, uint8_t physics) {
    put_vec_prop(pawn, "Location", loc);
    put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{0.f, 0.f, 0.f});
    put_float_prop(pawn, "GroundSpeed", 585.f);
    put_float_prop(pawn, "AccelRate", 2048.f);
    put_float_prop(pawn, "MaxStepHeight", 35.f);
    put_float_prop(pawn, "WalkableFloorZ", 0.7f);
    put_byte_prop(pawn, "Physics", physics);
}

}  // namespace
