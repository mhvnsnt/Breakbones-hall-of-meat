// GFxUI native tests on the real packages: the script-facing contract of the
// Scaleform movies (start/close, ActionScriptVoid paths, Invoke methods and
// the per-movie variable store) without a Scaleform runtime or a renderer.
// Skips when the unpacked packages are absent.
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_gfx.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "test.h"
#include "suite_fixture.h"
#include "test_package_dir.h"

using namespace amr;

namespace {

const char* kDataDir = amrtest::package_data_dir();

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/GFxUI.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    amrtest::skip("%s is not present", kDataDir);
    return true;
}

struct Ui {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    Object* hud = nullptr;
    bool ok = false;

    bool load() {
        const char* packages[] = {"Core", "Engine", "GameFramework", "IpDrv",
                                  "GFxUI", "Kynapse", "AliceGame"};
        for (const char* name : packages) {
            std::string err;
            auto p = Package::load_file(std::string(kDataDir) + "/" + name + ".upk", &err);
            if (!p) return false;
            lk.add_package(std::move(p));
        }
        if (!lk.link()) return false;
        instantiate_all(lk, &inst);
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        register_gfx_natives(*vm);
        hud = lk.find("AliceGameUI.HUD.HUD_1");
        ok = hud != nullptr;
        return ok;
    }
};

Ui& shared() {
    auto& u = amrtest::suite_fixture<Ui>();
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        gfx_reset();
        u.load();
    }
    return u;
}

struct Caller {
    std::vector<uint8_t> code;
    Caller& u8(uint8_t v) { code.push_back(v); return *this; }
    Caller& i32(int32_t v) {
        uint8_t b[4];
        std::memcpy(b, &v, 4);
        code.insert(code.end(), b, b + 4);
        return *this;
    }
    Caller& str(const std::string& s) {
        u8(EX_StringConst);
        code.insert(code.end(), s.begin(), s.end());
        code.push_back(0);
        return *this;
    }
    Caller& boolean(bool v) { u8(v ? EX_True : EX_False); return *this; }
    Caller& local(const Property& prop) {
        u8(EX_LocalVariable);
        i32(int32_t(prop.id));
        for (size_t i = sizeof(uint32_t); i < Linker::kScriptPtrSize; ++i) u8(0);
        return *this;
    }
    Caller& no_object() { u8(EX_NoObject); return *this; }
    Caller& end() { u8(EX_EndFunctionParms); return *this; }
};

bool call(Vm& vm, const char* path, Object* self, const Caller& c, uint8_t* result,
          uint8_t* locals = nullptr) {
    Object* o = vm.linker().find(path);
    if (!o || o->kind != ObjKind::Function) return false;
    NativeFn nf = vm.native_of(static_cast<Function*>(o));
    if (!nf) return false;
    Frame f;
    f.node = static_cast<Function*>(o);
    f.object = self;
    f.locals = locals;
    f.code = c.code.data();
    f.code_size = int32_t(c.code.size());
    nf(vm, f, self, result);
    return true;
}

bool prop_bool(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}

}  // namespace

TEST(gfx_natives_registered) {
    if (skip_if_no_data()) return;
    Ui& u = shared();
    CHECK(u.ok);
    if (!u.ok) return;
    CHECK(u.vm->native_of(static_cast<Function*>(u.lk.find("GFxUI.GFxMovie.ActionScriptVoid"))) !=
          nullptr);
    CHECK(u.vm->native_of(static_cast<Function*>(u.lk.find("GFxUI.GFxMovie.Invoke"))) != nullptr);
    CHECK(u.vm->native_of(static_cast<Function*>(u.lk.find("GFxUI.GFxMovie.Start"))) != nullptr);
    CHECK(u.vm->native_of(static_cast<Function*>(u.lk.find("GFxUI.GFxValue.SetString"))) !=
          nullptr);
}

TEST(gfx_start_close_and_movie_name) {
    if (skip_if_no_data()) return;
    Ui& u = shared();
    if (!u.ok) return;
    CHECK(gfx_movie_name(u.hud) == "AliceGameUI.HUD.HUD");
    uint8_t result[64] = {0};
    Caller c;
    c.boolean(false).end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.Start", u.hud, c, result));
    CHECK(result[0] != 0);
    CHECK(prop_bool(u.hud, "bIsOpen"));
    CHECK(gfx_stats().starts["AliceGameUI.HUD.HUD"] == 1);
    Caller close;
    close.boolean(false).end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.Close", u.hud, close, result));
    CHECK(!prop_bool(u.hud, "bIsOpen"));
    CHECK(gfx_stats().closes["AliceGameUI.HUD.HUD"] == 1);
}

TEST(gfx_action_script_paths_are_recorded) {
    if (skip_if_no_data()) return;
    Ui& u = shared();
    if (!u.ok) return;
    gfx_reset();
    uint8_t result[64] = {0};
    Caller c;
    c.str("_root.UpdateAliceHealth").end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.ActionScriptVoid", u.hud, c, result));
    c = Caller{};
    c.str("_root.showHUD").end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.ActionScriptVoid", u.hud, c, result));
    CHECK(gfx_stats().action_script["AliceGameUI.HUD.HUD|_root.UpdateAliceHealth"] == 1);
    CHECK(gfx_stats().action_script["AliceGameUI.HUD.HUD|_root.showHUD"] == 1);
    CHECK_EQ(gfx_stats().movie_callers["AliceGameUI.HUD.HUD|GFxUI.GFxMovie.ActionScriptVoid"],
             uint64_t(2));
}

TEST(gfx_variable_store_round_trips) {
    if (skip_if_no_data()) return;
    Ui& u = shared();
    if (!u.ok) return;
    uint8_t result[64] = {0};
    Caller set;
    set.str("_root.health").str("42").end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.SetVariableString", u.hud, set, result));
    alignas(ScriptArray) uint8_t ret[64] = {0};
    Caller get;
    get.str("_root.health").end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.GetVariableString", u.hud, get, ret));
    auto* a = reinterpret_cast<ScriptArray*>(ret);
    CHECK(str_get(*a) == "42");
    array_free(*a);
    // The store is per movie: another player starts empty.
    Object* menu = u.lk.find("AliceGameUI.inGameMenu.inGameMenu_1");
    if (menu) {
        std::memset(ret, 0, sizeof ret);
        Caller get2;
        get2.str("_root.health").end();
        CHECK(call(*u.vm, "GFxUI.GFxMovie.GetVariableString", menu, get2, ret));
        auto* b = reinterpret_cast<ScriptArray*>(ret);
        CHECK(str_get(*b) == "");
        array_free(*b);
    }
}

TEST(gfx_invoke_accepts_a_populated_script_array) {
    if (skip_if_no_data()) return;
    Ui& u = shared();
    if (!u.ok) return;
    gfx_reset();
    const char* path = "GFxUI.GFxMovie.Invoke";
    auto* fn = static_cast<Function*>(u.lk.find(path));
    CHECK(fn);
    if (!fn) return;
    Property* args = nullptr;
    for (Property* p : fn->own_props) {
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Array) args = p;
    }
    CHECK(args);
    if (!args) return;
    const int stride = prop_element_stride(prop_inner(args));
    CHECK(stride > 0);
    if (stride <= 0) return;
    std::vector<uint8_t> locals(size_t(fn->props_size), 0);
    auto* values = reinterpret_cast<ScriptArray*>(locals.data() + args->offset);
    array_resize(*values, 2, stride);
    void* original = values->data;
    Caller caller;
    caller.str("_root.updateWeaponIcon").local(*args).end();
    uint8_t result[128] = {};
    CHECK(call(*u.vm, path, u.hud, caller, result, locals.data()));
    CHECK(gfx_stats().invokes.count("AliceGameUI.HUD.HUD|_root.updateWeaponIcon|2") == 1);
    CHECK_EQ(values->num, 2);
    CHECK(values->data == original);
    prop_destroy(args, locals.data() + args->offset);
}

TEST(gfx_invoke_and_stage_size) {
    if (skip_if_no_data()) return;
    Ui& u = shared();
    if (!u.ok) return;
    gfx_reset();
    uint8_t result[128] = {0};
    Caller c;
    c.str("_root.showAmmoUI").no_object().end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.Invoke", u.hud, c, result));
    for (int i = 0; i < 16; ++i) CHECK_EQ(int(result[i]), 0);
    CHECK(gfx_stats().invokes.count("AliceGameUI.HUD.HUD|_root.showAmmoUI|0") == 1);
    // The stage size comes from the GFX header (1280x720).
    Caller start;
    start.boolean(false).end();
    CHECK(call(*u.vm, "GFxUI.GFxMovie.Start", u.hud, start, result));
    auto& movies = gfx_movies();
    CHECK(movies.count("AliceGameUI.HUD.HUD") == 1);
    if (movies.count("AliceGameUI.HUD.HUD")) {
        CHECK_EQ(movies["AliceGameUI.HUD.HUD"].stage_w, 1280);
        CHECK_EQ(movies["AliceGameUI.HUD.HUD"].stage_h, 720);
    }
}
