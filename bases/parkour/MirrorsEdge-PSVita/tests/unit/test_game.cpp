// Synthetic tests for the game-startup natives and the config-before-level
// order. The packages declare the same classes and parameter lists as the real
// Engine/AliceGame script, but no game data is needed: each native is called
// through Vm::call's parameter buffer, and the iterators run a real loop body.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

constexpr uint64_t PARM = CPF_Parm;
constexpr uint64_t OPT = CPF_Parm | CPF_OptionalParm;
constexpr uint64_t OUT = CPF_Parm | CPF_OutParm;
constexpr uint64_t RET = CPF_Parm | CPF_OutParm | CPF_ReturnParm;
constexpr uint64_t CDO_FLAG = 0x0000000000000200ull;

struct PropSpec {
    const char* name;
    int32_t cls;
    uint64_t flags = 0;
    int32_t ref = 0;
    int32_t dim = 1;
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
    int32_t class_cls, fn_cls, struct_cls, enum_cls;
    int32_t intp, floatp, boolp, namep, strp, objp, classp, structp, arrp, bytep, compp;

    std::map<std::string, int32_t> package_imports;
    int32_t package(const char* name) {
        auto it = package_imports.find(name);
        if (it != package_imports.end()) return it->second;
        int32_t i = b.import(name, "Package", 0, name);
        package_imports[name] = i;
        return i;
    }
    Pkg() {
        class_cls = b.import("Core", "Class", package("Core"), "Class");
        const int32_t core = package("Core");
        (void)core;
        fn_cls = b.import("Core", "Class", core, "Function");
        struct_cls = b.import("Core", "Class", core, "ScriptStruct");
        enum_cls = b.import("Core", "Class", core, "Enum");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        strp = b.import("Core", "Class", core, "StrProperty");
        objp = b.import("Core", "Class", core, "ObjectProperty");
        classp = b.import("Core", "Class", core, "ClassProperty");
        structp = b.import("Core", "Class", core, "StructProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");
        bytep = b.import("Core", "Class", core, "ByteProperty");
        compp = b.import("Core", "Class", core, "ComponentProperty");
    }
    int32_t imp(const char* pkg, const char* cls, const char* name) {
        return b.import(pkg, cls, package(pkg), name);
    }
    void field_head(Bytes& c) {
        c.i32(0);
        b.put_name(c, "None");
    }
    int ref_slots(int32_t cls) const {
        if (cls == classp) return 2;
        if (cls == objp || cls == structp || cls == arrp || cls == compp || cls == bytep) return 1;
        return 0;
    }
    int32_t new_export(int32_t cls, int32_t outer, const char* name) {
        return b.add_export(cls, 0, outer, name);
    }
    // Writes a property body; the Next pointer is patched by the owner's chain.
    int32_t write_prop(int32_t p, int32_t cls, uint64_t flags, int32_t ref = 0, int32_t dim = 1) {
        Bytes& c = b.body(p);
        field_head(c);
        c.i32(0).i32(0).i32(dim).u64(flags);
        if (ref_slots(cls) >= 1) c.i32(ref);
        if (ref_slots(cls) >= 2) c.i32(0);
        return p;
    }
    int32_t add_prop(int32_t outer, const char* name, int32_t cls, uint64_t flags = 0,
                     int32_t ref = 0, int32_t dim = 1) {
        int32_t p = new_export(cls, outer, name);
        return write_prop(p, cls, flags, ref, dim);
    }
    int32_t add_array(int32_t outer, const char* name, int32_t inner_cls, int32_t inner_ref = 0,
                      uint64_t flags = 0) {
        int32_t a = new_export(arrp, outer, name);
        int32_t inner = add_prop(a, "Inner", inner_cls, 0, inner_ref);
        return write_prop(a, arrp, flags, inner);
    }
    void patch_next(int32_t p, int32_t next) { patch_i32(b.body(p), 16, next); }
    static int32_t read_i32(const Bytes& c, size_t at) {
        return int32_t((uint32_t(c.b[at]) << 24) | (uint32_t(c.b[at + 1]) << 16) |
                       (uint32_t(c.b[at + 2]) << 8) | uint32_t(c.b[at + 3]));
    }
    // Adds a property/function to a class whose body is already written, by
    // walking the Next chain from the class's Children field.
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
            ps.push_back(add_prop(fn, s.name, s.cls, s.flags, s.ref, s.dim));
        for (size_t i = 0; i + 1 < ps.size(); ++i) patch_next(ps[i], ps[i + 1]);
        Bytes& c = b.body(fn);
        field_head(c);
        c.i32(0).i32(0);                       // SuperField, Next (class chain)
        c.i32(ps.empty() ? 0 : ps[0]);         // Children: parameters
        c.i32(0).i32(0);                       // script sizes
        c.u16(0).u8(0).u32(FUNC_Native | FUNC_Final);
        return fn;
    }
    int32_t add_struct(const char* name, const std::vector<int32_t>& field_classes) {
        int32_t s = new_export(struct_cls, 0, name);
        std::vector<int32_t> fields;
        for (size_t i = 0; i < field_classes.size(); ++i) {
            const std::string fn = "F" + std::to_string(i);
            fields.push_back(add_prop(s, fn.c_str(), field_classes[i]));
        }
        for (size_t i = 0; i + 1 < fields.size(); ++i) patch_next(fields[i], fields[i + 1]);
        Bytes& c = b.body(s);
        field_head(c);
        c.i32(0).i32(0);                       // SuperField, Next
        c.i32(fields.empty() ? 0 : fields[0]); // Children
        c.i32(0).i32(0);                       // script sizes
        c.u32(0);                              // StructFlags
        b.put_name(c, "None");                 // defaults terminator
        return s;
    }
    int32_t add_class(const char* name, int32_t super, const std::vector<PropSpec>& props,
                      const std::vector<FnSpec>& funcs, int32_t* cdo_out = nullptr) {
        int32_t cls = new_export(class_cls, 0, name);
        int32_t cdo = b.add_export(cls, 0, 0, (std::string("Default__") + name).c_str(), CDO_FLAG);
        std::vector<int32_t> fields;
        for (const PropSpec& s : props)
            fields.push_back(add_prop(cls, s.name, s.cls, s.flags, s.ref, s.dim));
        std::vector<int32_t> fns;
        for (const FnSpec& f : funcs) fns.push_back(add_fn(cls, f));
        // One Next chain: properties, then functions.
        std::vector<int32_t> chain = fields;
        chain.insert(chain.end(), fns.begin(), fns.end());
        for (size_t i = 0; i + 1 < chain.size(); ++i) patch_next(chain[i], chain[i + 1]);
        Bytes& c = b.body(cls);
        c.i32(0).i32(super).i32(0).i32(chain.empty() ? 0 : chain[0]).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);  // ProbeMask, IgnoreMask, LabelTable, StateFlags
        c.u32(0).i32(0);                             // ClassFlags, Within
        b.put_name(c, "None");                       // ConfigName
        c.i32(0).i32(0);                             // component map, interfaces
        b.put_name(c, "None");                       // DLLBindName
        c.i32(cdo);
        Bytes& d = b.body(cdo);
        d.i32(0);                                    // NetIndex
        b.put_name(d, "None");                       // empty tagged list
        if (cdo_out) *cdo_out = cdo;
        return cls;
    }
};

struct Synth {
    Pkg eng, alice, gfx;
    int32_t vec = 0, rot = 0;
    // Engine
    int32_t actor, world_info, game_info, game_engine, pawn, controller, player_controller;
    int32_t navpoint, player_start, actor_comp, prim_comp, mesh_comp, skel_comp;
    int32_t inv_manager, inventory, hud, facefx, mat_inst, ui_interaction;
    // GFxUI
    int32_t gfx_movie;
    // AliceGame
    int32_t alice_engine, alice_info, alice_pawn, alice_game_pawn, vorpal, horse, attack_info;
    int32_t alice_pc, checkpoint;

    Synth() {
        const int32_t eng_core = eng.imp("Core", "Class", "Object");
        vec = eng.add_struct("Vector", {eng.floatp, eng.floatp, eng.floatp});
        rot = eng.add_struct("Rotator", {eng.intp, eng.intp, eng.intp});
        std::vector<PropSpec> actor_props = {
            {"Location", eng.structp, 0, vec},
            {"Rotation", eng.structp, 0, rot},
            {"bDeleteMe", eng.boolp},
            {"bStatic", eng.boolp},
            {"bNoDelete", eng.boolp},
            {"bForceTranslucency", eng.boolp},
            {"ForceTranslucencyAlpha", eng.floatp},
            {"Tag", eng.namep},
            {"CreationTime", eng.floatp},
            {"LatentSeqNode", eng.objp},
            {"LatentFloat", eng.floatp},
            {"PlacedComponent", eng.compp},
        };
        actor = eng.add_class(
            "Actor", eng_core, actor_props,
            {
                {"Probe", {}},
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
                {"MakeNoise", {{"Loudness", eng.floatp, PARM}, {"NoiseType", eng.namep, OPT}}},
                {"AttachComponent", {{"NewComponent", eng.compp, PARM}}},
                {"AllOwnedComponents",
                 {{"BaseClass", eng.classp, PARM}, {"OutComponent", eng.compp, OUT}}},
                {"TouchingActors", {{"BaseClass", eng.classp, PARM},
                                    {"Actor", eng.objp, OUT}}},
                {"EnableForceTranslucency",
                 {{"bEnable", eng.boolp, PARM},
                  {"fAlpha", eng.floatp, PARM},
                  {"BlendTime", eng.floatp, PARM},
                  {"SortPriority", eng.intp, OPT},
                  {"bCameraForceTranslucency", eng.boolp, OPT}}},
                {"Sleep", {{"Seconds", eng.floatp, PARM}}},
                {"FinishAnim", {{"SeqNode", eng.objp, PARM}}},
            });
        eng.add_class("AnimNodeSequence", eng_core, {{"bPlaying", eng.boolp}}, {});
        // Components: an array of ComponentProperty.
        {
            int32_t comps = eng.new_export(eng.arrp, actor, "Components");
            int32_t inner = eng.add_prop(comps, "Inner", eng.compp);
            eng.write_prop(comps, eng.arrp, 0, inner);
            eng.append_field(actor, comps);
        }
        world_info = eng.add_class("WorldInfo", actor, {},
                                   {
                                       {"AllControllers", {{"BaseClass", eng.classp, PARM},
                                                           {"C", eng.objp, OUT}}},
                                       {"AllNavigationPoints", {{"BaseClass", eng.classp, PARM},
                                                                {"N", eng.objp, OUT}}},
                                       {"GetMapName", {{"bIncludePrefix", eng.boolp, OPT},
                                                       {"ReturnValue", eng.strp, RET}}},
                                       {"GetGameSequence", {{"ReturnValue", eng.objp, RET}}},
                                       {"IsInSeamlessTravel", {{"ReturnValue", eng.boolp, RET}}},
                                   });
        game_info = eng.add_class("GameInfo", actor, {},
                                  {
                                      {"GetNextPlayerID", {{"ReturnValue", eng.intp, RET}}},
                                      {"GetGameEngine", {{"ReturnValue", eng.objp, RET}}},
                                  });
        game_engine = eng.add_class("GameEngine", eng_core, {},
                                    {{"GetOnlineSubsystem", {{"ReturnValue", eng.objp, RET}}}});
        navpoint = eng.add_class("NavigationPoint", actor, {}, {});
        player_start = eng.add_class("PlayerStart", navpoint, {}, {});
        pawn = eng.add_class("Pawn", actor,
                             {
                                 {"Anchor", eng.objp, 0, navpoint},
                                 {"DesiredRotation", eng.structp, 0, rot},
                                 {"bDesiredRotationSet", eng.boolp},
                                 {"bLockDesiredRotation", eng.boolp},
                                 {"bUnlockWhenReached", eng.boolp},
                                 {"Inventory", eng.objp},
                                 {"InvManager", eng.objp},
                             },
                             {
                                 {"SetAnchor", {{"NewAnchor", eng.objp, PARM}}},
                                 {"ClearPathStep", {}},
                                 {"SetDesiredRotation",
                                  {{"TargetDesiredRotation", eng.structp, PARM, rot},
                                   {"InLockDesiredRotation", eng.boolp, OPT},
                                   {"InUnlockWhenReached", eng.boolp, OPT},
                                   {"InterpolationTime", eng.floatp, OPT},
                                   {"ReturnValue", eng.boolp, RET}}},
                             });
        controller = eng.add_class("Controller", actor, {}, {});
        player_controller = eng.add_class(
            "PlayerController", controller, {},
            {
                {"HasClientLoadedCurrentWorld", {{"ReturnValue", eng.boolp, RET}}},
                {"SetViewTarget", {{"NewViewTarget", eng.objp, PARM},
                                   {"TransitionParams", eng.structp, OPT, rot}}},
                {"GetPlayerNetworkAddress", {{"ReturnValue", eng.strp, RET}}},
                {"ClientUpdateLevelStreamingStatus",
                 {{"PackageName", eng.namep, PARM},
                  {"bNewShouldBeLoaded", eng.boolp, PARM},
                  {"bNewShouldBeVisible", eng.boolp, PARM},
                  {"bNewShouldBeBlockOnLoad", eng.boolp, PARM}}},
                {"ClientFlushLevelStreaming", {}},
            });
        actor_comp = eng.add_class("ActorComponent", eng_core,
                                   {
                                       {"Owner", eng.objp},
                                       {"bAttached", eng.boolp},
                                   },
                                   {});
        prim_comp = eng.add_class(
            "PrimitiveComponent", actor_comp,
            {
                {"Translation", eng.structp, 0, vec},
                {"LightEnvironment", eng.compp},
                {"PreviousLightEnvironment", eng.compp},
                {"ShadowParent", eng.compp},
                {"bHasExplicitShadowParent", eng.boolp},
                {"AttachedToSkelComponent", eng.compp},
            },
            {
                {"SetTranslation", {{"NewTranslation", eng.structp, PARM, vec}}},
                {"SetLightEnvironment", {{"NewLightEnvironment", eng.compp, PARM}}},
                {"SetShadowParent", {{"NewShadowParent", eng.compp, PARM}}},
            });
        mesh_comp = eng.add_class("MeshComponent", prim_comp, {},
                                  {
                                      {"SetMaterial",
                                       {{"ElementIndex", eng.intp, PARM},
                                        {"Material", eng.objp, PARM}}},
                                  });
        {
            // Materials on MeshComponent is an array of ObjectProperty.
            int32_t mats = eng.new_export(eng.arrp, mesh_comp, "Materials");
            int32_t inner = eng.add_prop(mats, "Inner", eng.objp);
            eng.write_prop(mats, eng.arrp, 0, inner);
            eng.append_field(mesh_comp, mats);
        }
        skel_comp = eng.add_class(
            "SkeletalMeshComponent", mesh_comp,
            {
                {"ParentAnimComponent", eng.compp},
                {"AnimTreeTemplate", eng.objp},
                {"bAnimTreeInitialised", eng.boolp},
            },
            {
                {"AttachComponent",
                 {{"Component", eng.compp, PARM},
                  {"BoneName", eng.namep, PARM},
                  {"RelativeLocation", eng.structp, OPT, vec},
                  {"RelativeRotation", eng.structp, OPT, rot},
                  {"RelativeScale", eng.structp, OPT, vec}}},
                {"SetParentAnimComponent", {{"NewParentAnimComp", eng.compp, PARM}}},
                {"SetAnimTreeTemplate", {{"NewTemplate", eng.objp, PARM}}},
                {"AllAnimNodes", {{"BaseClass", eng.classp, PARM},
                                  {"Node", eng.objp, OUT}}},
            });
        inv_manager = eng.add_class(
            "InventoryManager", actor, {{"InventoryChain", eng.objp}},
            {{"InventoryActors",
              {{"BaseClass", eng.classp, PARM}, {"Inv", eng.objp, OUT}}}});
        inventory = eng.add_class("Inventory", actor, {{"Inventory", eng.objp}}, {});
        hud = eng.add_class("HUD", actor, {}, {{"GetConfigSettings", {}}});
        facefx = eng.add_class("FaceFXAsset", eng_core, {},
                               {{"MountFaceFXAnimSet", {{"AnimSet", eng.objp, PARM}}}});
        mat_inst = eng.add_class(
            "MaterialInstanceTimeVarying", eng_core, {},
            {{"ClearRenderingThreadParameterMaps", {}}});
        ui_interaction = eng.add_class("UIInteraction", eng_core, {},
                                       {{"GetDataStoreClient", {{"ReturnValue", eng.objp, RET}}}});

        // GFxUI
        const int32_t gfx_core = gfx.imp("Core", "Class", "Object");
        gfx_movie = gfx.add_class(
            "GFxMovie", gfx_core, {},
            {
                {"Start", {{"StartPaused", gfx.boolp, OPT},
                           {"ReturnValue", gfx.boolp, RET}}},
                {"Advance", {{"Time", gfx.floatp, PARM}}},
                {"SetFocus", {{"captureInput", gfx.boolp, PARM},
                              {"Focus", gfx.boolp, OPT}}},
            });

        // AliceGame
        const int32_t alice_vec = alice.add_struct("AliceVec", {alice.floatp, alice.floatp, alice.floatp});
        const int32_t core_object = alice.imp("Core", "Class", "Object");
        const int32_t eng_actor = alice.imp("Engine", "Class", "Actor");
        const int32_t eng_pawn = alice.imp("Engine", "Class", "Pawn");
        const int32_t eng_inv = alice.imp("Engine", "Class", "Inventory");
        const int32_t eng_gameinfo = alice.imp("Engine", "Class", "GameInfo");
        const int32_t eng_pc = alice.imp("Engine", "Class", "PlayerController");
        int32_t alice_engine_cdo = 0;
        alice_engine = alice.add_class("AliceGameEngine", core_object,
                                       {{"CurrentUserID", alice.intp}}, {}, &alice_engine_cdo);
        {
            Bytes& c = alice.b.body(alice_engine_cdo);
            c.b.clear();
            c.i32(0);
            alice.b.put_name(c, "CurrentUserID");
            alice.b.put_name(c, "IntProperty");
            c.i32(4).i32(0).i32(-1);
            alice.b.put_name(c, "None");
        }
        alice_info = alice.add_class(
            "AliceGameInfo", eng_gameinfo, {},
            {{"getAliceGameEngine", {{"ReturnValue", alice.objp, RET}}}});
        alice_pawn = alice.add_class(
            "AlicePawn", eng_pawn,
            {
                {"CurWonderlandDress", alice.bytep},
                {"pHobbyHorse", alice.objp},
                {"AttackInfo", alice.objp},
            },
            {
                {"GetVorpalBlade", {{"ReturnValue", alice.objp, RET}}},
                {"GetHobbyHorse", {{"ReturnValue", alice.objp, RET}}},
                {"GetUserWonderlandDress", {{"ReturnValue", alice.bytep, RET}}},
                {"GetCurAbilityCamera", {{"ACP", alice.structp, OUT, alice_vec},
                                         {"ReturnValue", alice.boolp, RET}}},
                {"GetPreviousAbilityCamera", {{"ACP", alice.structp, OUT, alice_vec},
                                              {"ReturnValue", alice.boolp, RET}}},
                {"GetCurCameraPreset", {{"ACP", alice.structp, OUT, alice_vec},
                                        {"ReturnValue", alice.boolp, RET}}},
                {"GetActiveCameraPreset", {{"I", alice.intp, PARM},
                                           {"ACP", alice.structp, OUT, alice_vec},
                                           {"ReturnValue", alice.boolp, RET}}},
                {"GetActiveCameraPresetNum", {{"ReturnValue", alice.intp, RET}}},
                {"SetCurAbilityCamera", {{"ACP", alice.structp, OUT, alice_vec}}},
                {"SetCurAbilityCameraNull", {}},
                {"SetCurCameraPreset", {{"ACP", alice.structp, OUT, alice_vec}}},
                {"SetCurCameraPresetNull", {}},
                {"UpdateAliceDressLoading", {}},
                {"AttachToEvent", {{"DesiredClass", alice.classp, PARM}}},
            });
        alice_game_pawn = alice.add_class(
            "AliceGamePawn", alice_pawn, {},
            {
                {"AutoSetMaterialsForAllSkelComponents",
                 {{"bIgnoreUserSet", alice.boolp, OPT}}},
                {"SetMeshTranslationOffset",
                 {{"NewOffset", alice.structp, PARM, alice_vec},
                  {"bForce", alice.boolp, OPT}}},
            });
        vorpal = alice.add_class("VorpalBlade", eng_inv, {}, {});
        horse = alice.add_class("HobbyHorse", eng_inv, {}, {});
        attack_info = alice.add_class(
            "AttackActorInfo", core_object,
            {
                {"AttackActor", alice.objp},
                {"LeftTriggerCount", alice.intp},
                {"LeftRetriggerTime", alice.floatp},
                {"bShieldDamage", alice.boolp},
            },
            {{"Reset", {}}});
        {
            int32_t list = alice.new_export(alice.arrp, attack_info, "AttackActorList");
            int32_t inner = alice.add_prop(list, "Inner", alice.objp);
            alice.write_prop(list, alice.arrp, 0, inner);
            alice.append_field(attack_info, list);
        }
        alice_pc = alice.add_class(
            "AlicePlayerController", eng_pc, {},
            {{"DLCGetStatus",
              {{"Item", alice.intp, PARM}, {"ReturnValue", alice.intp, RET}}}});
        checkpoint = alice.add_class(
            "AliceCheckPointManager", eng_actor, {},
            {{"RegisterWhenPostBeginPlay", {{"RegisterActor", alice.objp, PARM}}}});
    }
};

struct Fixture {
    Synth s;
    Linker lk;
    Vm vm{lk};
    std::unique_ptr<World> world;
    InstanceStats inst;
    bool ok = false;

    Fixture() {
        lk.add_package(Package::load("Engine", s.eng.b.build(), nullptr));
        lk.add_package(Package::load("GFxUI", s.gfx.b.build(), nullptr));
        lk.add_package(Package::load("AliceGame", s.alice.b.build(), nullptr));
        lk.link();
        for (const std::string& e : lk.errors()) std::printf("    linker: %s\n", e.c_str());
        instantiate_all(lk, &inst);
        vm.register_core_natives();
        world = std::make_unique<World>(lk, vm);
        world->register_natives();
        register_engine_actor_natives(vm, *world);
        ok = lk.find_class("Engine.Actor") != nullptr;
    }
    Object* make(const char* path) {
        Class* c = lk.find_class(path);
        return c ? vm.new_object(c, nullptr, names().make("Test_" + std::string(path))) : nullptr;
    }
};

struct Call {
    Function* fn = nullptr;
    std::vector<uint8_t> buf;
};

Call make_call(Fixture& f, const char* path) {
    Call c;
    Object* o = f.lk.find(path);
    if (o && o->kind == ObjKind::Function) {
        c.fn = static_cast<Function*>(o);
        c.buf.assign(size_t(std::max(c.fn->props_size, 16)), 0);
    }
    return c;
}

uint8_t* parm(Call& c, const char* name) {
    Property* p = c.fn ? c.fn->find_prop(names().make(name)) : nullptr;
    return p ? c.buf.data() + p->offset : nullptr;
}
uint8_t* ret(Call& c) { return c.fn && c.fn->return_prop ? c.buf.data() + c.fn->return_prop->offset : nullptr; }

bool invoke(Fixture& f, Object* self, Call& c) {
    if (!c.fn) return false;
    try {
        f.vm.call(self, c.fn, c.buf.data());
        return true;
    } catch (const VmError& e) {
        std::printf("    VmError: %s\n", e.message.c_str());
        return false;
    }
}
void set_obj(uint8_t* p, Object* o) { std::memcpy(p, &o, sizeof o); }
Object* get_obj(const uint8_t* p) { Object* o = nullptr; std::memcpy(&o, p, sizeof o); return o; }
void set_int(uint8_t* p, int32_t v) { std::memcpy(p, &v, 4); }
int32_t get_int(const uint8_t* p) { int32_t v = 0; std::memcpy(&v, p, 4); return v; }
void set_float(uint8_t* p, float v) { std::memcpy(p, &v, 4); }
float get_float(const uint8_t* p) { float v = 0; std::memcpy(&v, p, 4); return v; }
void set_bool(uint8_t* p, bool v) { uint32_t u = v ? 1u : 0u; std::memcpy(p, &u, 4); }
bool get_bool(const uint8_t* p) { uint32_t v = 0; std::memcpy(&v, p, 4); return v != 0; }
void set_vec(uint8_t* p, Vec3 v) { std::memcpy(p, &v, sizeof v); }
Vec3 get_vec(const uint8_t* p) { Vec3 v{}; std::memcpy(&v, p, sizeof v); return v; }
void set_byte(uint8_t* p, uint8_t v) { *p = v; }

// --- caller stream for the iterator natives --------------------------------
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
    Caller& u16(uint16_t v) {
        uint8_t b[2];
        std::memcpy(b, &v, 2);
        code.insert(code.end(), b, b + 2);
        return *this;
    }
    Caller& i32(int32_t v) {
        uint8_t b[4];
        std::memcpy(b, &v, 4);
        code.insert(code.end(), b, b + 4);
        return *this;
    }
    Caller& obj(Object* o) { u8(EX_ObjectConst).i32(int32_t(id(o))).i32(0); return *this; }
    Caller& local(Object* p) { u8(EX_LocalVariable).i32(int32_t(id(p))).i32(0); return *this; }
    Caller& name(const char* n) {
        Name x = names().make(n);
        return u8(EX_VirtualFunction).i32(int32_t(x.index)).i32(x.number);
    }
    Caller& end_parms() { u8(EX_EndFunctionParms); return *this; }
    size_t hole() { size_t at = code.size(); code.push_back(0); code.push_back(0); return at; }
    void patch(size_t at, uint16_t v) { std::memcpy(code.data() + at, &v, 2); }
};

int probe_count = 0;
void n_probe(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
    ++probe_count;
}

int run_iterator(Fixture& f, Function* fn, Object* self, Object* base, bool has_interface) {
    if (!fn) return -1;
    Property* out_prop = nullptr;
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm)) {
            out_prop = p;
            break;
        }
    Caller c(f.lk);
    c.obj(base).local(out_prop);
    if (has_interface) c.u8(EX_NoObject);
    c.end_parms();
    const size_t hole = c.hole();
    c.name("Probe").end_parms();
    c.u8(EX_IteratorNext);
    c.patch(hole, uint16_t(c.code.size()));
    c.u8(EX_IteratorPop);
    std::vector<uint8_t> locals(size_t(std::max(fn->props_size, 64)), 0);
    probe_count = 0;
    NativeFn nf = f.vm.native_of(fn);
    if (!nf) return -1;
    Frame frame;
    frame.node = fn;
    frame.object = self;
    frame.code = c.code.data();
    frame.code_size = int32_t(c.code.size());
    frame.locals = locals.data();
    try {
        nf(f.vm, frame, self, nullptr);
    } catch (const VmError& e) {
        std::printf("    iterator VmError: %s\n", e.message.c_str());
        return -2;
    }
    return probe_count;
}

int32_t int_prop(Object* o, const char* name) {
    Property* p = o && o->props && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    int32_t v = -999;
    if (p) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void put_int_prop(Object* o, const char* name, int32_t v) {
    Property* p = o && o->props && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, 4);
}
uint8_t byte_prop(Object* o, const char* name) {
    Property* p = o && o->props && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    return p ? o->props[p->offset] : 0;
}
void put_byte_prop(Object* o, const char* name, uint8_t v) {
    Property* p = o && o->props && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) o->props[p->offset] = v;
}

}  // namespace

// --- game startup natives ---------------------------------------------------
TEST(game_natives_startup_queries) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* game = f.make("Engine.GameInfo");
    Object* pc = f.make("Engine.PlayerController");
    Object* wi = f.make("Engine.WorldInfo");

    Call next = make_call(f, "Engine.GameInfo.GetNextPlayerID");
    CHECK(next.fn != nullptr);
    if (next.fn) {
        CHECK(invoke(f, game, next));
        const int32_t first = get_int(ret(next));
        CHECK(invoke(f, game, next));
        CHECK_EQ(get_int(ret(next)), first + 1);
    }

    Call online = make_call(f, "Engine.GameEngine.GetOnlineSubsystem");
    CHECK(online.fn && invoke(f, nullptr, online));
    if (online.fn) CHECK(get_obj(ret(online)) == nullptr);

    Call engine1 = make_call(f, "Engine.GameInfo.GetGameEngine");
    Call engine2 = make_call(f, "AliceGame.AliceGameInfo.getAliceGameEngine");
    CHECK(engine1.fn && engine2.fn);
    if (engine1.fn && engine2.fn) {
        CHECK(invoke(f, game, engine1));
        CHECK(invoke(f, f.make("AliceGame.AliceGameInfo"), engine2));
        Object* a = get_obj(ret(engine1));
        Object* b = get_obj(ret(engine2));
        CHECK(a != nullptr && a == b);
        CHECK(a && a->cls && a->cls->path() == "AliceGame.AliceGameEngine");
        CHECK_EQ(int_prop(a, "CurrentUserID"), -1);
    }

    Call seamless = make_call(f, "Engine.WorldInfo.IsInSeamlessTravel");
    CHECK(seamless.fn && invoke(f, wi, seamless) && !get_bool(ret(seamless)));
    Call loaded = make_call(f, "Engine.PlayerController.HasClientLoadedCurrentWorld");
    CHECK(loaded.fn && invoke(f, pc, loaded) && get_bool(ret(loaded)));
    Call addr = make_call(f, "Engine.PlayerController.GetPlayerNetworkAddress");
    CHECK(addr.fn && invoke(f, pc, addr));
    if (addr.fn) {
        auto& value = *reinterpret_cast<ScriptArray*>(ret(addr));
        CHECK(str_get(value) == "127.0.0.1:0");
        array_free(value);
    }
    Call seq = make_call(f, "Engine.WorldInfo.GetGameSequence");
    CHECK(seq.fn && invoke(f, wi, seq) && get_obj(ret(seq)) == nullptr);
    Call ds = make_call(f, "Engine.UIInteraction.GetDataStoreClient");
    CHECK(ds.fn && invoke(f, f.make("Engine.UIInteraction"), ds) && get_obj(ret(ds)) == nullptr);
}

TEST(game_natives_transform_and_inventory) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.make("AliceGame.AlicePawn");
    Object* anchor = f.make("Engine.NavigationPoint");
    Object* blade = f.make("AliceGame.VorpalBlade");
    Object* horse = f.make("AliceGame.HobbyHorse");

    Call set_anchor = make_call(f, "Engine.Pawn.SetAnchor");
    CHECK(set_anchor.fn);
    if (set_anchor.fn) {
        set_obj(parm(set_anchor, "NewAnchor"), anchor);
        CHECK(invoke(f, pawn, set_anchor));
        CHECK(get_obj(pawn->props + pawn->cls->find_prop(names().make("Anchor"))->offset) == anchor);
    }

    Call set_desired = make_call(f, "Engine.Pawn.SetDesiredRotation");
    CHECK(set_desired.fn);
    if (set_desired.fn) {
        const Rot3 target{10, 20, 30};
        std::memcpy(parm(set_desired, "TargetDesiredRotation"), &target, sizeof target);
        set_bool(parm(set_desired, "InLockDesiredRotation"), true);
        set_bool(parm(set_desired, "InUnlockWhenReached"), true);
        set_float(parm(set_desired, "InterpolationTime"), 0.5f);
        CHECK(invoke(f, pawn, set_desired) && get_bool(ret(set_desired)));
        CHECK(invoke(f, pawn, set_desired) && !get_bool(ret(set_desired)));
        Property* dr = pawn->cls->find_prop(names().make("DesiredRotation"));
        Rot3 got{};
        std::memcpy(&got, pawn->props + dr->offset, sizeof got);
        CHECK_EQ(got.pitch, 10);
        CHECK_EQ(got.yaw, 20);
        CHECK_EQ(got.roll, 30);
    }

    // Inventory chain: Pawn.Inventory -> blade -> horse.
    Property* inv = pawn->cls->find_prop(names().make("Inventory"));
    set_obj(pawn->props + inv->offset, blade);
    Property* binv = blade->cls->find_prop(names().make("Inventory"));
    set_obj(blade->props + binv->offset, horse);

    Call get_blade = make_call(f, "AliceGame.AlicePawn.GetVorpalBlade");
    Call get_horse = make_call(f, "AliceGame.AlicePawn.GetHobbyHorse");
    CHECK(get_blade.fn && get_horse.fn);
    if (get_blade.fn && get_horse.fn) {
        CHECK(invoke(f, pawn, get_blade) && get_obj(ret(get_blade)) == blade);
        CHECK(invoke(f, pawn, get_horse) && get_obj(ret(get_horse)) == nullptr);
        Object* manager = f.make("Engine.InventoryManager");
        set_obj(manager->props + manager->cls->find_prop(names().make("InventoryChain"))->offset, blade);
        set_obj(pawn->props + pawn->cls->find_prop(names().make("InvManager"))->offset, manager);
        CHECK(invoke(f, pawn, get_horse) && get_obj(ret(get_horse)) == horse);
        set_obj(pawn->props + pawn->cls->find_prop(names().make("InvManager"))->offset, nullptr);
        CHECK(invoke(f, pawn, get_horse) && get_obj(ret(get_horse)) == horse);
    }

    put_byte_prop(pawn, "CurWonderlandDress", 7);
    Call dress = make_call(f, "AliceGame.AlicePawn.GetUserWonderlandDress");
    CHECK(dress.fn && invoke(f, pawn, dress) && *ret(dress) == 7);
}

TEST(game_natives_components_and_materials) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* actor = f.make("Engine.Actor");
    Object* comp = f.make("Engine.ActorComponent");
    Object* light1 = f.make("Engine.ActorComponent");
    Object* light2 = f.make("Engine.ActorComponent");
    Object* mesh = f.make("Engine.MeshComponent");
    Object* material = f.make("Engine.ActorComponent");
    Object* skel = f.make("Engine.SkeletalMeshComponent");

    Call attach = make_call(f, "Engine.Actor.AttachComponent");
    CHECK(attach.fn);
    if (attach.fn) {
        set_obj(parm(attach, "NewComponent"), comp);
        CHECK(invoke(f, actor, attach));
        CHECK(get_obj(comp->props + comp->cls->find_prop(names().make("Owner"))->offset) == actor);
        Property* attached = comp->cls->find_prop(names().make("bAttached"));
        CHECK(bool_get(attached, comp->props + attached->offset));
    }

    Call set_light = make_call(f, "Engine.PrimitiveComponent.SetLightEnvironment");
    Call set_shadow = make_call(f, "Engine.PrimitiveComponent.SetShadowParent");
    Call set_trans = make_call(f, "Engine.PrimitiveComponent.SetTranslation");
    CHECK(set_light.fn && set_shadow.fn && set_trans.fn);
    if (set_light.fn && set_shadow.fn && set_trans.fn) {
        set_obj(parm(set_light, "NewLightEnvironment"), light1);
        CHECK(invoke(f, mesh, set_light));
        set_obj(parm(set_light, "NewLightEnvironment"), light2);
        CHECK(invoke(f, mesh, set_light));
        Property* le = mesh->cls->find_prop(names().make("LightEnvironment"));
        Property* prev = mesh->cls->find_prop(names().make("PreviousLightEnvironment"));
        CHECK(get_obj(mesh->props + le->offset) == light2);
        CHECK(get_obj(mesh->props + prev->offset) == light1);

        set_obj(parm(set_shadow, "NewShadowParent"), light1);
        CHECK(invoke(f, mesh, set_shadow));
        Property* sp = mesh->cls->find_prop(names().make("ShadowParent"));
        CHECK(get_obj(mesh->props + sp->offset) == light1);

        const Vec3 t{1.f, 2.f, 3.f};
        set_vec(parm(set_trans, "NewTranslation"), t);
        CHECK(invoke(f, mesh, set_trans));
        Property* tr = mesh->cls->find_prop(names().make("Translation"));
        const Vec3 got = get_vec(mesh->props + tr->offset);
        CHECK_EQ(got.x, t.x);
        CHECK_EQ(got.y, t.y);
        CHECK_EQ(got.z, t.z);
    }

    Call set_mat = make_call(f, "Engine.MeshComponent.SetMaterial");
    CHECK(set_mat.fn);
    if (set_mat.fn) {
        set_int(parm(set_mat, "ElementIndex"), 1);
        set_obj(parm(set_mat, "Material"), material);
        CHECK(invoke(f, mesh, set_mat));
        Property* mats = mesh->cls->find_prop(names().make("Materials"));
        auto* arr = reinterpret_cast<ScriptArray*>(mesh->props + mats->offset);
        CHECK_EQ(arr->num, 2);
        Property* inner = prop_inner(mats);
        if (inner && arr->num >= 2)
            CHECK(get_obj(static_cast<uint8_t*>(arr->data) + inner->elem_size) == material);
    }

    Call anim_tree = make_call(f, "Engine.SkeletalMeshComponent.SetAnimTreeTemplate");
    Call parent_anim = make_call(f, "Engine.SkeletalMeshComponent.SetParentAnimComponent");
    Call attach_comp = make_call(f, "Engine.SkeletalMeshComponent.AttachComponent");
    CHECK(anim_tree.fn && parent_anim.fn && attach_comp.fn);
    if (anim_tree.fn && parent_anim.fn && attach_comp.fn) {
        set_obj(parm(anim_tree, "NewTemplate"), actor);
        CHECK(invoke(f, skel, anim_tree));
        Property* at = skel->cls->find_prop(names().make("AnimTreeTemplate"));
        CHECK(get_obj(skel->props + at->offset) == actor);
        set_obj(parm(parent_anim, "NewParentAnimComp"), skel);
        CHECK(invoke(f, skel, parent_anim));
        Property* pa = skel->cls->find_prop(names().make("ParentAnimComponent"));
        CHECK(get_obj(skel->props + pa->offset) == skel);
        set_obj(parm(attach_comp, "Component"), comp);
        Name bone = names().make("hand");
        std::memcpy(parm(attach_comp, "BoneName"), &bone, sizeof bone);
        CHECK(invoke(f, skel, attach_comp));
        Property* att = comp->cls->find_prop(names().make("AttachedToSkelComponent"));
        if (att) CHECK(get_obj(comp->props + att->offset) == skel);
    }
}

TEST(game_natives_alice_and_trace) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.make("AliceGame.AlicePawn");
    Object* attacker = f.make("AliceGame.AttackActorInfo");
    Object* material = f.make("Engine.ActorComponent");

    Call reset = make_call(f, "AliceGame.AttackActorInfo.Reset");
    CHECK(reset.fn);
    if (reset.fn) {
        put_int_prop(attacker, "LeftTriggerCount", 9);
        Property* arrp_prop = attacker->cls->find_prop(names().make("AttackActorList"));
        auto* arr = reinterpret_cast<ScriptArray*>(attacker->props + arrp_prop->offset);
        Property* inner = prop_inner(arrp_prop);
        array_resize(*arr, 2, inner->elem_size);
        CHECK(invoke(f, attacker, reset));
        CHECK_EQ(int_prop(attacker, "LeftTriggerCount"), 0);
        CHECK_EQ(arr->num, 0);
    }

    Call trace = make_call(f, "Engine.Actor.Trace");
    CHECK(trace.fn);
    if (trace.fn) {
        const Vec3 end{100.f, 200.f, 300.f};
        set_vec(parm(trace, "TraceEnd"), end);
        set_vec(parm(trace, "TraceStart"), Vec3{0, 0, 0});
        set_bool(parm(trace, "bTraceActors"), true);
        set_vec(parm(trace, "Extent"), Vec3{0, 0, 0});
        set_int(parm(trace, "ExtraTraceFlags"), 0);
        CHECK(invoke(f, pawn, trace));
        CHECK(get_obj(ret(trace)) == nullptr);
        const Vec3 hit = get_vec(parm(trace, "HitLocation"));
        CHECK_EQ(hit.x, end.x);
        CHECK_EQ(hit.y, end.y);
        CHECK_EQ(hit.z, end.z);
        const Vec3 normal = get_vec(parm(trace, "HitNormal"));
        CHECK_EQ(normal.x, 0.f);
        CHECK_EQ(normal.y, 0.f);
        CHECK_EQ(normal.z, 0.f);
    }

    Call dlc = make_call(f, "AliceGame.AlicePlayerController.DLCGetStatus");
    CHECK(dlc.fn);
    if (dlc.fn) {
        set_int(parm(dlc, "Item"), 3);
        CHECK(invoke(f, f.make("AliceGame.AlicePlayerController"), dlc));
        CHECK_EQ(get_int(ret(dlc)), 0);
    }

    Call start = make_call(f, "GFxUI.GFxMovie.Start");
    CHECK(start.fn);
    if (start.fn) {
        set_bool(parm(start, "StartPaused"), false);
        CHECK(invoke(f, f.make("GFxUI.GFxMovie"), start));
        CHECK(!get_bool(ret(start)));
    }

    Call force = make_call(f, "Engine.Actor.EnableForceTranslucency");
    CHECK(force.fn);
    if (force.fn) {
        set_bool(parm(force, "bEnable"), true);
        set_float(parm(force, "fAlpha"), 0.25f);
        set_float(parm(force, "BlendTime"), 0.1f);
        set_int(parm(force, "SortPriority"), 0);
        set_bool(parm(force, "bCameraForceTranslucency"), true);
        CHECK(invoke(f, pawn, force));
        Property* flag = pawn->cls->find_prop(names().make("bForceTranslucency"));
        Property* alpha = pawn->cls->find_prop(names().make("ForceTranslucencyAlpha"));
        CHECK(bool_get(flag, pawn->props + flag->offset));
        CHECK_NEAR(get_float(pawn->props + alpha->offset), 0.25f, 1e-6);
    }

    // Material array storage.
    Call set_mat = make_call(f, "Engine.MeshComponent.SetMaterial");
    Object* mesh = f.make("Engine.MeshComponent");
    if (set_mat.fn && mesh) {
        set_int(parm(set_mat, "ElementIndex"), 0);
        set_obj(parm(set_mat, "Material"), material);
        CHECK(invoke(f, mesh, set_mat));
        Property* mats = mesh->cls->find_prop(names().make("Materials"));
        auto* arr = reinterpret_cast<ScriptArray*>(mesh->props + mats->offset);
        CHECK_EQ(arr->num, 1);
    }
}

TEST(game_natives_iterators) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    f.vm.register_native("Engine.Actor.Probe", n_probe);

    Object* actor = f.make("Engine.Actor");
    Object* comp1 = f.make("Engine.ActorComponent");
    Object* comp2 = f.make("Engine.ActorComponent");
    Property* comps = actor->cls->find_prop(names().make("Components"));
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + comps->offset);
    Property* inner = prop_inner(comps);
    Object* foreign = f.make("Engine.ActorComponent");
    Object* template_actor = f.make("Engine.Actor");
    template_actor->flags |= RF_ClassDefaultObject;
    Object* inherited = f.make("Engine.ActorComponent");
    inherited->outer = template_actor;
    auto* owner = comp1->cls->find_prop(names().make("Owner"));
    set_obj(comp1->props + owner->offset, actor);  // runtime attachment
    set_obj(inherited->props + owner->offset, actor);  // stale inherited component
    comp2->outer = actor;
    auto* placed = actor->cls->find_prop(names().make("PlacedComponent"));
    set_obj(actor->props + placed->offset, comp2);
    const auto stride = prop_element_stride(inner);
    array_resize(*arr, 4, stride);
    set_obj(static_cast<uint8_t*>(arr->data), comp1);
    set_obj(static_cast<uint8_t*>(arr->data) + stride, comp1);  // duplicate
    set_obj(static_cast<uint8_t*>(arr->data) + 2 * stride, foreign);
    set_obj(static_cast<uint8_t*>(arr->data) + 3 * stride, inherited);

    Object* base = f.lk.find_class("Engine.ActorComponent");
    Function* all = f.lk.find("Engine.Actor.AllOwnedComponents") &&
                            f.lk.find("Engine.Actor.AllOwnedComponents")->kind == ObjKind::Function
                        ? static_cast<Function*>(f.lk.find("Engine.Actor.AllOwnedComponents"))
                        : nullptr;
    CHECK(all != nullptr);
    if (all) CHECK_EQ(run_iterator(f, all, actor, base, false), 2);

    Object* mgr = f.make("Engine.InventoryManager");
    Object* item1 = f.make("Engine.Inventory");
    Object* item2 = f.make("Engine.Inventory");
    Property* chain = mgr->cls->find_prop(names().make("InventoryChain"));
    set_obj(mgr->props + chain->offset, item1);
    Property* next = item1->cls->find_prop(names().make("Inventory"));
    set_obj(item1->props + next->offset, item2);
    Function* inv = f.lk.find("Engine.InventoryManager.InventoryActors") &&
                            f.lk.find("Engine.InventoryManager.InventoryActors")->kind == ObjKind::Function
                        ? static_cast<Function*>(f.lk.find("Engine.InventoryManager.InventoryActors"))
                        : nullptr;
    CHECK(inv != nullptr);
    if (inv) CHECK_EQ(run_iterator(f, inv, mgr, f.lk.find_class("Engine.Inventory"), false), 2);

    // A streamed package can export components whose outer names an actor
    // through an import. Recycle two slots so file order differs from id order.
    {
        Pkg parent;
        const auto root_id = parent.new_export(parent.imp("Engine", "Class", "Actor"), 0, "Owner");
        const auto local_id =
            parent.new_export(parent.imp("Engine", "Class", "ActorComponent"), root_id, "Local");
        std::vector<Object*> owners, spare, children;
        std::string error;
        CHECK(f.lk.link_package(Package::load("IteratorParent", parent.b.build(), nullptr), &owners, &error));
        Pkg recycled;
        const auto cls = recycled.imp("Engine", "Class", "Actor");
        recycled.new_export(cls, 0, "SpareA");
        recycled.new_export(cls, 0, "SpareB");
        recycled.new_export(cls, 0, "SpareC");
        CHECK(f.lk.link_package(Package::load("IteratorSpare", recycled.b.build(), nullptr), &spare, &error));
        ObjectSet removed;
        for (auto* object : f.lk.objects())
            if (object && object->package && object->package->name() == "IteratorSpare")
                removed.insert(object);
        CHECK(f.lk.unload_package("IteratorSpare", removed));

        Pkg external;
        const auto imported = external.b.import("Engine", "Actor", external.package("IteratorParent"), "Owner");
        const auto component = external.imp("Engine", "Class", "ActorComponent");
        external.new_export(component, imported, "OtherA");
        external.new_export(component, imported, "OtherB");
        external.new_export(external.imp("Engine", "Class", "Actor"), imported, "NotAComponent");
        CHECK(f.lk.link_package(Package::load("IteratorChild", external.b.build(), nullptr), &children, &error));
        CHECK_EQ(owners.size(), 2u);
        CHECK_EQ(children.size(), 3u);
        if (owners.size() == 2 && children.size() == 3) {
            Object* root = owners[root_id - 1];
            CHECK(children[0]->id > children[1]->id);
            const std::vector<Object*> expected{owners[local_id - 1], children[1], children[0]};
            CHECK(f.lk.export_children(root, f.lk.find_class("Engine.ActorComponent")) == expected);
            auto unfiltered = expected;
            unfiltered.push_back(children[2]);
            std::sort(unfiltered.begin(), unfiltered.end(), [](Object* a, Object* b) { return a->id < b->id; });
            CHECK(f.lk.export_children(root, nullptr) == unfiltered);
        }
    }

    // Empty iterators: the world has no actors and the components no tree.
    Function* controllers = static_cast<Function*>(f.lk.find("Engine.WorldInfo.AllControllers"));
    Function* nav = static_cast<Function*>(f.lk.find("Engine.WorldInfo.AllNavigationPoints"));
    Function* touch = static_cast<Function*>(f.lk.find("Engine.Actor.TouchingActors"));
    Object* wi = f.make("Engine.WorldInfo");
    if (controllers) CHECK_EQ(run_iterator(f, controllers, wi, f.lk.find_class("Engine.Controller"), false), 0);
    if (nav) CHECK_EQ(run_iterator(f, nav, wi, f.lk.find_class("Engine.NavigationPoint"), false), 0);
    if (touch) CHECK_EQ(run_iterator(f, touch, actor, f.lk.find_class("Engine.Actor"), false), 0);
    Function* nodes = static_cast<Function*>(f.lk.find("Engine.SkeletalMeshComponent.AllAnimNodes"));
    if (nodes) CHECK_EQ(run_iterator(f, nodes, f.make("Engine.SkeletalMeshComponent"),
                                    f.lk.find_class("Engine.ActorComponent"), false), 0);
}

TEST(game_actor_finish_anim_and_sleep_latent_parity) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* actor = f.make("Engine.Actor");
    Object* seq = f.make("Engine.AnimNodeSequence");
    CHECK(actor && seq);
    if (!actor || !seq) return;

    // 1. FinishAnim(seq) with bPlaying == true: PC 0x00ad6bb0 -> 0x00d02dd0
    //    writes LatentSeqNode and LatentAction = 385 (0x181); poll 0x00d02df0
    //    keeps waiting while bPlaying == true and clears LatentSeqNode once false.
    f.world->set_bool(seq, "bPlaying", true);
    Call fa = make_call(f, "Engine.Actor.FinishAnim");
    CHECK(fa.fn != nullptr);
    if (!fa.fn) return;
    set_obj(parm(fa, "SeqNode"), seq);
    CHECK(invoke(f, actor, fa));

    StateFrame& sf = f.vm.state_of(actor);
    CHECK_EQ(sf.latent_id, 385);
    CHECK(bool(sf.latent));
    CHECK(f.world->get_object(actor, "LatentSeqNode") == seq);
    CHECK(!sf.latent(1.f / 60.f));
    CHECK(f.world->get_object(actor, "LatentSeqNode") == seq);

    f.world->set_bool(seq, "bPlaying", false);
    CHECK(sf.latent(1.f / 60.f));
    CHECK(f.world->get_object(actor, "LatentSeqNode") == nullptr);
    sf.clear_latent();

    // 2. FinishAnim(None) still yields for the current frame and finishes on next poll.
    set_obj(parm(fa, "SeqNode"), nullptr);
    CHECK(invoke(f, actor, fa));
    CHECK_EQ(sf.latent_id, 385);
    CHECK(bool(sf.latent));
    CHECK(f.world->get_object(actor, "LatentSeqNode") == nullptr);
    CHECK(sf.latent(1.f / 60.f));
    sf.clear_latent();

    // 3. PendingKill on LatentSeqNode wakes up instead of deadlocking.
    f.world->set_bool(seq, "bPlaying", true);
    set_obj(parm(fa, "SeqNode"), seq);
    CHECK(invoke(f, actor, fa));
    seq->flags |= RF_PendingKill;
    CHECK(sf.latent(1.f / 60.f));
    CHECK(f.world->get_object(actor, "LatentSeqNode") == nullptr);
    seq->flags &= ~RF_PendingKill;
    sf.clear_latent();

    // 4. Sleep(seconds): PC 0x00ad6b40 -> 0x00eedb50 sets LatentAction = 384
    //    (0x180) and LatentFloat = seconds; poll 0x00eedb70 completes when
    //    LatentFloat - dt < 0.5 * dt.
    Call sl = make_call(f, "Engine.Actor.Sleep");
    CHECK(sl.fn != nullptr);
    if (!sl.fn) return;
    set_float(parm(sl, "Seconds"), 0.05f);
    CHECK(invoke(f, actor, sl));
    CHECK_EQ(sf.latent_id, 384);
    CHECK_NEAR(f.world->get_float(actor, "LatentFloat"), 0.05f, 1e-6f);
    CHECK(!sf.latent(0.02f));  // left = 0.03 >= 0.01
    CHECK_NEAR(f.world->get_float(actor, "LatentFloat"), 0.03f, 1e-6f);
    CHECK(!sf.latent(0.02f));  // left = 0.01 >= 0.01 (strict <)
    CHECK_NEAR(f.world->get_float(actor, "LatentFloat"), 0.01f, 1e-6f);
    CHECK(sf.latent(0.02f));   // left = -0.01 < 0.01
    sf.clear_latent();
}
