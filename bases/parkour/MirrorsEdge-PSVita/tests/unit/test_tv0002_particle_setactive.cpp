// The 16 ParticleSystemComponent.SetActive vectors of lab test-vector
// TV-0002 (exchange/tests/TV-0002.json): the table below is transcribed from
// that file and the cases run against the engine native
// Engine.ParticleSystemComponent.SetActive (n_ParticleSetActive in
// src/core/natives_engine.cpp). The JSON is not read at test time.
//
// Each vector gives the bNowActive input plus the three state flags
// (bIsActive, bWasDeactivated, bWasCompleted) and which of
// ActivateSystem/DeactivateSystem the retail control flow calls. AMR has no
// emitter instances, so the call is observed through the flags the helpers
// write: particle_activate sets bIsActive and clears bWasDeactivated,
// bWasCompleted and bSuppressSpawning (bJustAttached only in the
// just-attached variant); particle_deactivate sets bWasDeactivated and
// bSuppressSpawning. Every case starts with bSuppressSpawning=true and
// bJustAttached=false, so an ActivateSystem call is observable and a "no
// call" case leaves every input flag untouched.
//
// Like test_w1_natives.cpp the case uses the user's unpacked packages
// (kDataDir) for the classes; without them it prints SKIP and passes.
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

// Which call the retail SetActive makes; kNone is the empty expected.calls.
enum class Call { kNone, kActivate, kDeactivate };

struct Vector {
    const char* id;
    bool bNowActive;
    bool bIsActive;
    bool bWasDeactivated;
    bool bWasCompleted;
    Call expected;
};

// The 16 TV-0002 cases whose subject is ParticleSystemComponent.SetActive.
// ActivateSystem is always ActivateSystem(false): SetActive never forwards
// bFlagAsJustAttached, so bJustAttached must stay false.
const Vector kVectors[] = {
    {"set-active-0-000", false, false, false, false, Call::kNone},
    {"set-active-0-001", false, false, false, true, Call::kNone},
    {"set-active-0-010", false, false, true, false, Call::kNone},
    {"set-active-0-011", false, false, true, true, Call::kNone},
    {"set-active-0-100", false, true, false, false, Call::kDeactivate},
    {"set-active-0-101", false, true, false, true, Call::kNone},
    {"set-active-0-110", false, true, true, false, Call::kNone},
    {"set-active-0-111", false, true, true, true, Call::kNone},
    {"set-active-1-000", true, false, false, false, Call::kActivate},
    {"set-active-1-001", true, false, false, true, Call::kActivate},
    {"set-active-1-010", true, false, true, false, Call::kActivate},
    {"set-active-1-011", true, false, true, true, Call::kActivate},
    {"set-active-1-100", true, true, false, false, Call::kNone},
    {"set-active-1-101", true, true, false, true, Call::kActivate},
    {"set-active-1-110", true, true, true, false, Call::kActivate},
    {"set-active-1-111", true, true, true, true, Call::kActivate},
};

// Enough of the engine to call the native the way an event call does. The
// packages are the class source only; no level content is needed.
struct TvWorld {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    Function* set_active = nullptr;
    bool ok = false;
    std::string error;

    bool load() {
        if (!data_available()) return false;
        const char* packages[] = {"Core",     "Engine", "GameFramework", "IpDrv",
                                  "GFxUI",    "Kynapse", "AliceGame"};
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
        Object* o = lk.find("Engine.ParticleSystemComponent.SetActive");
        if (!o || o->kind != ObjKind::Function) {
            error = "Engine.ParticleSystemComponent.SetActive is not a function";
            return false;
        }
        set_active = static_cast<Function*>(o);
        if (!(set_active->func_flags & FUNC_Native) ||
            !vm->native_of(set_active)) {
            error = "Engine.ParticleSystemComponent.SetActive is not a bound native";
            return false;
        }
        ok = true;
        return true;
    }
};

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

const char* call_name(Call c) {
    switch (c) {
        case Call::kActivate: return "ActivateSystem";
        case Call::kDeactivate: return "DeactivateSystem";
        default: return "no call";
    }
}

// Caller bytecode for the one bool parameter, as in test_w1_natives.cpp: the
// native reads bNowActive from the caller's code stream, so the engine native
// path (not the event parameter buffer) is exercised.
struct Caller {
    std::vector<uint8_t> code;
    Caller& u8(uint8_t v) { code.push_back(v); return *this; }
    Caller& boolean(bool v) { return u8(v ? EX_True : EX_False); }
    Caller& end_parms() { return u8(EX_EndFunctionParms); }
};

void call_set_active(Vm& vm, Function* fn, Object* self, bool now_active) {
    NativeFn nf = fn ? vm.native_of(fn) : nullptr;
    CHECK(nf != nullptr);
    if (!nf) return;
    Caller c;
    c.boolean(now_active).end_parms();
    Frame f;
    f.node = fn;
    f.object = self;
    f.code = c.code.data();
    f.code_size = int32_t(c.code.size());
    nf(vm, f, self, nullptr);
}

}  // namespace

TEST(tv0002_particle_set_active_table) {
    if (!data_available()) {
        amrtest::skip("%s is not present", kDataDir);
        return;
    }
    auto& r = amrtest::suite_fixture<TvWorld>();
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        r.load();
    }
    CHECK(r.ok);
    if (!r.ok) {
        if (!r.error.empty()) std::printf("    fixture: %s\n", r.error.c_str());
        return;
    }
    Vm& vm = *r.vm;

    std::vector<const char*> failed;
    for (const Vector& v : kVectors) {
        Object* psc = vm.new_object(r.lk.find_class("Engine.ParticleSystemComponent"), nullptr,
                                    names().make("TV0002PSC"));
        CHECK(psc != nullptr);
        if (!psc) continue;
        set_bool_prop(psc, "bIsActive", v.bIsActive);
        set_bool_prop(psc, "bWasDeactivated", v.bWasDeactivated);
        set_bool_prop(psc, "bWasCompleted", v.bWasCompleted);
        // Sentinels: only the activate helper clears bSuppressSpawning, and
        // only the just-attached activate variant would set bJustAttached.
        set_bool_prop(psc, "bSuppressSpawning", true);
        set_bool_prop(psc, "bJustAttached", false);

        // The engine native path: the caller's code stream carries bNowActive.
        try {
            call_set_active(vm, r.set_active, psc, v.bNowActive);
        } catch (const VmError& e) {
            std::printf("    TV-0002 vector %s: VmError: %s\n", v.id, e.message.c_str());
            failed.push_back(v.id);
            continue;
        }

        // The expected flag state after the call the vector names.
        bool exp_active, exp_deact, exp_compl, exp_suppress, exp_just;
        switch (v.expected) {
            case Call::kActivate:
                exp_active = true;
                exp_deact = false;
                exp_compl = false;
                exp_suppress = false;
                exp_just = false;
                break;
            case Call::kDeactivate:
                exp_active = v.bIsActive;   // deactivate leaves bIsActive alone
                exp_deact = true;
                exp_compl = v.bWasCompleted;
                exp_suppress = true;
                exp_just = false;
                break;
            default:  // no call: every flag keeps its input value
                exp_active = v.bIsActive;
                exp_deact = v.bWasDeactivated;
                exp_compl = v.bWasCompleted;
                exp_suppress = true;
                exp_just = false;
                break;
        }
        const bool obs_active = bool_prop(psc, "bIsActive");
        const bool obs_deact = bool_prop(psc, "bWasDeactivated");
        const bool obs_compl = bool_prop(psc, "bWasCompleted");
        const bool obs_suppress = bool_prop(psc, "bSuppressSpawning");
        const bool obs_just = bool_prop(psc, "bJustAttached");
        if (obs_active != exp_active || obs_deact != exp_deact || obs_compl != exp_compl ||
            obs_suppress != exp_suppress || obs_just != exp_just) {
            std::printf("    TV-0002 vector %s: expected %s, flags (bIsActive=%d bWasDeactivated=%d"
                        " bWasCompleted=%d bSuppressSpawning=%d bJustAttached=%d), got"
                        " (bIsActive=%d bWasDeactivated=%d bWasCompleted=%d bSuppressSpawning=%d"
                        " bJustAttached=%d)\n",
                        v.id, call_name(v.expected), int(exp_active), int(exp_deact),
                        int(exp_compl), int(exp_suppress), int(exp_just), int(obs_active),
                        int(obs_deact), int(obs_compl), int(obs_suppress), int(obs_just));
            failed.push_back(v.id);
        }
    }

    if (!failed.empty()) {
        std::printf("    TV-0002 failing SetActive vectors (%zu):", failed.size());
        for (const char* id : failed) std::printf(" %s", id);
        std::printf("\n");
        CHECK(failed.empty());
        return;
    }
    std::printf("    TV-0002: %zu/%zu SetActive vectors agree\n",
                sizeof(kVectors) / sizeof(kVectors[0]), sizeof(kVectors) / sizeof(kVectors[0]));
}
