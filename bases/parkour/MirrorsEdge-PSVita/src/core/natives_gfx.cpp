// GFxUI natives: see natives_gfx.h. This is the script-side contract, not a
// renderer: a movie player keeps its variables, open state and call log, and
// the AS2 entry points the UnrealScript side names are recorded so a native
// widget runtime can implement them one by one.
#include "natives_gfx.h"
#include "audio_runtime.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "linker.h"
#include "props.h"
#include "vm.h"
#include "world.h"
#include "kismet.h"
#include "player.h"

namespace amr {
namespace {

GfxStats g_stats;
std::map<std::string, GfxMovieState> g_movies;
std::map<std::string, std::string> g_value_strings;  // "self.path|member"

Property* prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

Object* get_object_prop(Object* o, const char* name) {
    Property* p = prop(o, name);
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

void set_bool_prop(Object* o, const char* name, bool v) {
    Property* p = prop(o, name);
    if (p && p->pk == PropKind::Bool && o->props) bool_set(p, o->props + p->offset, v);
}

size_t ret_size(Frame& f) {
    if (!f.node) return 0;
    auto* fn = static_cast<Function*>(f.node);
    return fn->return_prop ? size_t(fn->return_prop->elem_size) : 0;
}

// Reads a struct parameter without knowing its type size, capped at 256 B.
void read_struct(Vm& vm, Frame& f, uint8_t* temp) {
    Property* p = nullptr;
    vm.get_ref(f, temp, &p);
    if (p && p->elem_size > 256) vm.fail(&f, "GFx struct parameter larger than 256 B");
}

// Consumes every parameter in declaration order. Used by the methods whose
// values this runtime does not keep: the script contract is the call, not the
// rendering state.
void consume_params(Vm& vm, Frame& f) {
    auto* fn = static_cast<Function*>(f.node);
    uint8_t temp[256];
    for (Property* p : fn->own_props) {
        if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
        if (p->pk == PropKind::Struct || p->pk == PropKind::Array || p->pk == PropKind::Delegate ||
            p->pk == PropKind::Interface || p->pk == PropKind::Map) {
            vm.get_ref(f, temp, nullptr);
        } else {
            vm.get_ref(f, temp, nullptr);
        }
    }
    vm.finish(f);
}

void fill_default_return(Frame& f, uint8_t* r) {
    if (!r || !f.node) return;
    auto* fn = static_cast<Function*>(f.node);
    Property* ret = fn->return_prop;
    if (!ret) return;
    switch (ret->pk) {
        case PropKind::Bool: put_bool(r, false); break;
        case PropKind::Byte: put_byte(r, 0); break;
        case PropKind::Int: put_int(r, 0); break;
        case PropKind::Float: put_float(r, 0.f); break;
        case PropKind::Name: put_name(r, Name{}); break;
        case PropKind::Str: put_str(r, ""); break;
        case PropKind::Object:
        case PropKind::Class:
        case PropKind::Component: put_object(r, nullptr); break;
        default: {
            size_t n = size_t(ret->elem_size);
            std::memset(r, 0, n > 256 ? 256 : n);
            break;
        }
    }
}

std::string movie_of(Object* self) {
    if (!self) return "(none)";
    if (Object* mi = get_object_prop(self, "MovieInfo")) return mi->path();
    return self->path();
}

GfxMovieState& state_of(Object* self) {
    const std::string name = movie_of(self);
    GfxMovieState& s = g_movies[name];
    if (s.movie.empty()) s.movie = name;
    if (!self) return s;
    if (Object* mi = get_object_prop(self, "MovieInfo")) {
        Property* p = prop(mi, "RawData");
        if (p && p->pk == PropKind::Array && mi->props) {
            auto* a = reinterpret_cast<ScriptArray*>(mi->props + p->offset);
            if (a && a->data && a->num > 16) {
                const uint8_t* d = static_cast<const uint8_t*>(a->data);
                if ((std::memcmp(d, "GFX", 3) == 0 || std::memcmp(d, "FWS", 3) == 0) &&
                    d[8] != 0) {
                    uint32_t bits = d[8] >> 3;
                    if (bits > 0 && bits <= 24) {
                        size_t bitp = 8 * 8 + 5;
                        auto b = [&](int off) {
                            int32_t v = 0;
                            for (int i = 0; i < int(bits); ++i) {
                                size_t bp = bitp + size_t(off + i);
                                if (bp / 8 >= size_t(a->num)) return v;
                                v = (v << 1) | ((d[bp / 8] >> (7 - (bp % 8))) & 1);
                            }
                            return v;
                        };
                        int32_t x0 = b(0), x1 = b(int(bits)), y0 = b(int(bits) * 2),
                                y1 = b(int(bits) * 3);
                        if (x1 > x0 && y1 > y0) {
                            s.stage_w = (x1 - x0) / 20;
                            s.stage_h = (y1 - y0) / 20;
                        }
                    }
                }
            }
        }
    }
    return s;
}

// The VM hands a native the caller's frame, so `f.node` names the UnrealScript
// function that made the call. That is what the inventory wants: which script
// function drives which movie. The native entry point itself is counted by the
// handlers that know their own name.
void count_caller(Frame& f, Object* self) {
    std::string caller = f.node ? f.node->path() : "?";
    std::string movie = movie_of(self);
    g_stats.total_native_calls++;
    g_stats.callers[caller]++;
    g_stats.movie_callers[movie + "|" + caller]++;
}

void count_native(const char* name) { g_stats.native_calls[name]++; }

// --- GFxMovie --------------------------------------------------------------

void n_Start(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool paused = vm.get_bool(f);
    if (!f.parm_buffer && !vm.last_parm_given()) paused = false;
    vm.finish(f);
    GfxMovieState& s = state_of(self);
    if (vm.world) vm.world->ui().open(self, paused);
    s.open = true;
    s.paused = paused;
    set_bool_prop(self, "bIsOpen", true);
    g_stats.starts[s.movie]++;
    count_native("Start");
    count_caller(f, self);
    if (r) put_bool(r, true);
}

void n_Close(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool unload = vm.get_bool(f);
    if (!f.parm_buffer && !vm.last_parm_given()) unload = false;
    vm.finish(f);
    GfxMovieState& s = state_of(self);
    if (vm.world) vm.world->ui().close(self);
    s.open = false;
    set_bool_prop(self, "bIsOpen", false);
    g_stats.closes[s.movie]++;
    count_native("Close");
    count_caller(f, self);
    (void)unload;
    (void)r;
    if (vm.world) vm.world->event(self, "OnClose");
}

void n_GetGameViewportClient(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    count_caller(f, self);
    if (r) put_object(r, nullptr);
}

void n_SetViewport(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t x = vm.get_int(f), y = vm.get_int(f), w = vm.get_int(f), h = vm.get_int(f);
    vm.finish(f);
    GfxMovieState& s = state_of(self);
    s.viewport_x = x;
    s.viewport_y = y;
    if (w > 0) s.viewport_w = w;
    if (h > 0) s.viewport_h = h;
    count_caller(f, self);
    (void)r;
}

void n_SetByte(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.get_byte(f);
    vm.finish(f);
    count_caller(f, self);
    (void)r;
}

void n_NoParms(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    count_caller(f, self);
    (void)r;
}

void n_GetVisibleFrameRect(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    GfxMovieState& s = state_of(self);
    uint8_t t[64];
    Property* p = nullptr;
    float* x0 = reinterpret_cast<float*>(vm.get_ref(f, t, &p));
    float* y0 = reinterpret_cast<float*>(vm.get_ref(f, t + 16, &p));
    float* x1 = reinterpret_cast<float*>(vm.get_ref(f, t + 32, &p));
    float* y1 = reinterpret_cast<float*>(vm.get_ref(f, t + 48, &p));
    vm.finish(f);
    if (x0) *x0 = 0.f;
    if (y0) *y0 = 0.f;
    if (x1) *x1 = float(s.stage_w);
    if (y1) *y1 = float(s.stage_h);
    count_caller(f, self);
    (void)r;
}

void n_SetMatrix(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t temp[256];
    read_struct(vm, f, temp);
    vm.finish(f);
    count_caller(f, self);
    (void)r;
}

void n_SetFocus(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool capture = vm.get_bool(f);
    bool focus = vm.get_bool(f);
    if (!f.parm_buffer && !vm.last_parm_given()) focus = true;
    vm.finish(f);
    GfxMovieState& s = state_of(self);
    s.capture_input = capture;
    s.focused = focus;
    if (vm.world) vm.world->ui().focus(self, focus, capture);
    count_native("SetFocus");
    count_caller(f, self);
    (void)r;
}

void n_AddKey(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.get_name(f);
    vm.finish(f);
    count_caller(f, self);
    (void)r;
}

void n_FlushPlayerInput(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.get_bool(f);
    vm.finish(f);
    count_caller(f, self);
    (void)r;
}

void n_SetExternalTexture(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.get_str(f);
    vm.get_object(f);
    vm.finish(f);
    count_caller(f, self);
    if (r) put_bool(r, true);
}

void n_Advance(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float t = vm.get_float(f);
    vm.finish(f);
    GfxMovieState& s = state_of(self);
    s.clock += t;
    count_native("Advance");
    count_caller(f, self);
    (void)r;
}

void n_Pause(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool pause = vm.get_bool(f);
    if (!f.parm_buffer && !vm.last_parm_given()) pause = true;
    vm.finish(f);
    state_of(self).paused = pause;
    if (vm.world) vm.world->ui().pause(self, pause);
    count_caller(f, self);
    (void)r;
}

// ActionScriptVoid passes its UnrealScript caller's typed parameter list
// implicitly. A direct native call has no such caller arguments.
UiValue script_arg(const Frame& f, unsigned index) {
    if (!f.node || f.node->kind != ObjKind::Function || !f.locals || f.parm_buffer) return {};
    for (Property* p : static_cast<Function*>(f.node)->own_props) {
        if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
        if (index--) continue;
        const uint8_t* data = f.locals + p->offset;
        if (p->pk == PropKind::Bool) return bool_get(p, data);
        if (p->pk == PropKind::Int) { int32_t n; std::memcpy(&n, data, sizeof n); return n; }
        if (p->pk == PropKind::Float) { float n; std::memcpy(&n, data, sizeof n); return n; }
        if (p->pk == PropKind::Str) return str_get(*reinterpret_cast<const ScriptArray*>(data));
        return {};
    }
    return {};
}

void n_ActionScriptVoid(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    const std::string movie = movie_of(self);
    g_stats.action_script[movie + "|" + path]++;
    if (vm.world) {
        UiValue arg, second;
        if (path == "_root.UpdateAliceHealth" || path == "_root.UpdateTeeth" ||
            path == "_root.changeWeapon" || path == "_root.ChangeAliceEnvironment" ||
            path == "_root.Hide" || path == "_root.HysteriaInto" ||
            path == "_root.CancelHysteriaCount" || path == "_root.showBlockPuzzleLeftStep") {
            arg = script_arg(f, 0);
            second = script_arg(f, 1);
        }
        vm.world->ui().invoke(self, path, arg, second);
    }
    count_native("ActionScriptVoid");
    count_caller(f, self);
    (void)r;
}

void n_ActionScriptFloat(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    count_caller(f, self);
    (void)path;
    if (r) put_float(r, 0.f);
}

void n_ActionScriptInt(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    count_caller(f, self);
    (void)path;
    if (r) put_int(r, 0);
}

void n_ActionScriptString(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    count_caller(f, self);
    (void)path;
    if (r) put_str(r, "");
}

void n_ActionScriptObject(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    count_caller(f, self);
    (void)path;
    if (r) put_object(r, nullptr);
}

void n_ActionScriptSetFunction(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.get_object(f);
    std::string member = vm.get_str(f);
    vm.finish(f);
    count_caller(f, self);
    (void)member;
    (void)r;
}

void n_Invoke(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string method = vm.get_str(f);
    ScriptArray temporary{};
    Property* p = nullptr;
    uint8_t* args = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temporary), &p);
    int count = 0;
    if (p && p->pk == PropKind::Array && args) {
        count = reinterpret_cast<ScriptArray*>(args)->num;
        // get_ref may evaluate an array expression into the scratch value
        // even when it returns the original variable's address.
        prop_destroy(p, reinterpret_cast<uint8_t*>(&temporary));
    }
    vm.finish(f);
    const std::string movie = movie_of(self);
    g_stats.invokes[movie + "|" + method + "|" + std::to_string(count)]++;
    if (vm.world) vm.world->ui().invoke(self, method, ui_argument(p, args));
    count_native("Invoke");
    count_caller(f, self);
    size_t n = ret_size(f);
    if (r && n) std::memset(r, 0, n > 128 ? 128 : n);
}

void n_SetVariableString(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    std::string value = vm.get_str(f);
    vm.finish(f);
    state_of(self).strings[path] = value;
    count_caller(f, self);
    (void)r;
}

void n_SetVariableNumber(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    float value = vm.get_float(f);
    vm.finish(f);
    state_of(self).numbers[path] = value;
    count_caller(f, self);
    (void)r;
}

void n_SetVariableBool(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    bool value = vm.get_bool(f);
    vm.finish(f);
    state_of(self).bools[path] = value;
    count_caller(f, self);
    (void)r;
}

void n_SetVariableObject(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    Object* value = vm.get_object(f);
    vm.finish(f);
    state_of(self).objects[path] = value;
    count_caller(f, self);
    (void)r;
}

void n_SetVariable(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    uint8_t temp[256];
    read_struct(vm, f, temp);
    vm.finish(f);
    state_of(self).strings[path] = "struct";
    count_caller(f, self);
    (void)r;
}

void n_GetVariableString(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    auto& s = state_of(self);
    auto it = s.strings.find(path);
    if (r) put_str(r, it == s.strings.end() ? "" : it->second);
    count_caller(f, self);
}

void n_GetVariableNumber(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    auto& s = state_of(self);
    auto it = s.numbers.find(path);
    if (r) put_float(r, it == s.numbers.end() ? 0.f : it->second);
    count_caller(f, self);
}

void n_GetVariableBool(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    auto& s = state_of(self);
    auto it = s.bools.find(path);
    if (r) put_bool(r, it != s.bools.end() && it->second);
    count_caller(f, self);
}

void n_GetVariableObject(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.get_object(f);
    vm.finish(f);
    auto& s = state_of(self);
    auto it = s.objects.find(path);
    if (r) put_object(r, it == s.objects.end() ? nullptr : it->second);
    count_caller(f, self);
}

void n_GetVariable(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    size_t n = ret_size(f);
    if (r && n) std::memset(r, 0, n > 128 ? 128 : n);
    count_caller(f, self);
    (void)path;
}

void n_SetVariableArray(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    int32_t index = vm.get_int(f);
    uint8_t tmp[64];
    vm.get_ref(f, tmp, nullptr);
    vm.finish(f);
    state_of(self).strings[path + "[" + std::to_string(index) + "]"] = "array";
    count_caller(f, self);
    if (r) put_bool(r, true);
}

void n_GetVariableArray(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string path = vm.get_str(f);
    int32_t index = vm.get_int(f);
    uint8_t tmp[64];
    vm.get_ref(f, tmp, nullptr);
    vm.finish(f);
    count_caller(f, self);
    (void)path;
    (void)index;
    if (r) put_bool(r, false);
}

void n_CreateObject(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.get_str(f);
    vm.get_object(f);
    vm.finish(f);
    count_caller(f, self);
    if (r) put_object(r, nullptr);
}

void n_CreateArray(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    count_caller(f, self);
    if (r) put_object(r, nullptr);
}

// Generic: consume every parameter and return the type's zero value. Used by
// the GFxValue display/element methods and the data-store bindings whose
// values no consumer reads in this build.
void n_Generic(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    consume_params(vm, f);
    fill_default_return(f, r);
    count_caller(f, self);
}

void n_ValueSetString(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string member = vm.get_str(f);
    std::string value = vm.get_str(f);
    vm.finish(f);
    if (self) g_value_strings[self->path() + "|" + member] = value;
    count_caller(f, self);
    (void)r;
}

void n_ValueGetString(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string member = vm.get_str(f);
    vm.finish(f);
    std::string v;
    if (self) {
        auto it = g_value_strings.find(self->path() + "|" + member);
        if (it != g_value_strings.end()) v = it->second;
    }
    if (r) put_str(r, v);
    count_caller(f, self);
}

// --- GFxInteraction / data store / FSCommand -------------------------------

void n_GetFocusMovie(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    count_caller(f, self);
    if (r) put_object(r, vm.world ? vm.world->ui().focused() : nullptr);
}

void n_FSCommand(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* movie = vm.get_object(f);
    std::string cmd = vm.get_str(f);
    std::string arg = vm.get_str(f);
    vm.finish(f);
    g_stats.fscommands[cmd + "|" + arg]++;
    count_caller(f, self);
    bool alice = self && self->cls && self->cls->path() == "AliceGame.AliceGFxFSCmdHandler";
    const bool handled = alice || (vm.world && vm.world->kismet() &&
                                  vm.world->kismet()->ui_command(movie, cmd, arg));
    if (r) put_bool(r, handled);
}

void n_PS3UseCircleToAccept(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

void n_GetCalloutPlatform(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_int(r, 2);
}

void n_PlayMenuSound(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* cue = vm.get_object(f);
    vm.finish(f);
    if (!cue || !vm.world) return;
    LocalPlayer* player = vm.world->local_player();
    if (!player) return;
    Object* controller = player->controller();
    auto* alice = vm.world->linker().find_class("AliceGame.AlicePlayerController");
    if (!controller || !class_is_a(controller->cls, alice)) return;
    if (auto* audio = audio_instance()) audio->play_ui_sound(cue);
}

struct Entry {
    const char* path;
    NativeFn fn;
};

}  // namespace

std::string gfx_movie_name(Object* movie_object) { return movie_of(movie_object); }

GfxStats& gfx_stats() { return g_stats; }
std::map<std::string, GfxMovieState>& gfx_movies() { return g_movies; }

void gfx_forget_objects(const ObjectSet& removed) {
    for (auto& movie : g_movies)
        for (auto& entry : movie.second.objects)
            if (removed.count(entry.second)) entry.second = nullptr;
}

void gfx_clear_objects() {
    for (auto& movie : g_movies) movie.second.objects.clear();
}

void gfx_reset() {
    g_stats = GfxStats{};
    g_movies.clear();
    g_value_strings.clear();
}

static int g_registered = 0;

int gfx_registered_count() { return g_registered; }

int register_gfx_natives(Vm& vm) {
    static const Entry entries[] = {
        // GFxMovie
        {"GFxUI.GFxMovie.Start", n_Start},
        {"GFxUI.GFxMovie.Close", n_Close},
        {"GFxUI.GFxMovie.GetGameViewportClient", n_GetGameViewportClient},
        {"GFxUI.GFxMovie.SetViewport", n_SetViewport},
        {"GFxUI.GFxMovie.SetViewScaleMode", n_SetByte},
        {"GFxUI.GFxMovie.SetAlignment", n_SetByte},
        {"GFxUI.GFxMovie.GetVisibleFrameRect", n_GetVisibleFrameRect},
        {"GFxUI.GFxMovie.SetView3D", n_SetMatrix},
        {"GFxUI.GFxMovie.SetPerspective3D", n_SetMatrix},
        {"GFxUI.GFxMovie.SetSceneDPG", n_SetByte},
        {"GFxUI.GFxMovie.SetFocus", n_SetFocus},
        {"GFxUI.GFxMovie.AddCaptureKey", n_AddKey},
        {"GFxUI.GFxMovie.ClearCaptureKeys", n_NoParms},
        {"GFxUI.GFxMovie.AddFocusIgnoreKey", n_AddKey},
        {"GFxUI.GFxMovie.ClearFocusIgnoreKeys", n_NoParms},
        {"GFxUI.GFxMovie.FlushPlayerInput", n_FlushPlayerInput},
        {"GFxUI.GFxMovie.SetExternalTexture", n_SetExternalTexture},
        {"GFxUI.GFxMovie.Advance", n_Advance},
        {"GFxUI.GFxMovie.Pause", n_Pause},
        {"GFxUI.GFxMovie.SetTimingMode", n_SetByte},
        {"GFxUI.GFxMovie.Invoke", n_Invoke},
        {"GFxUI.GFxMovie.RefreshDataStoreBindings", n_NoParms},
        {"GFxUI.GFxMovie.PublishDataStoreValues", n_NoParms},
        {"GFxUI.GFxMovie.GetVariable", n_GetVariable},
        {"GFxUI.GFxMovie.GetVariableBool", n_GetVariableBool},
        {"GFxUI.GFxMovie.GetVariableNumber", n_GetVariableNumber},
        {"GFxUI.GFxMovie.GetVariableString", n_GetVariableString},
        {"GFxUI.GFxMovie.SetVariable", n_SetVariable},
        {"GFxUI.GFxMovie.SetVariableBool", n_SetVariableBool},
        {"GFxUI.GFxMovie.SetVariableNumber", n_SetVariableNumber},
        {"GFxUI.GFxMovie.SetVariableString", n_SetVariableString},
        {"GFxUI.GFxMovie.GetVariableArray", n_GetVariableArray},
        {"GFxUI.GFxMovie.GetVariableIntArray", n_GetVariableArray},
        {"GFxUI.GFxMovie.GetVariableFloatArray", n_GetVariableArray},
        {"GFxUI.GFxMovie.GetVariableStringArray", n_GetVariableArray},
        {"GFxUI.GFxMovie.SetVariableArray", n_SetVariableArray},
        {"GFxUI.GFxMovie.SetVariableIntArray", n_SetVariableArray},
        {"GFxUI.GFxMovie.SetVariableFloatArray", n_SetVariableArray},
        {"GFxUI.GFxMovie.SetVariableStringArray", n_SetVariableArray},
        {"GFxUI.GFxMovie.CreateObject", n_CreateObject},
        {"GFxUI.GFxMovie.CreateArray", n_CreateArray},
        {"GFxUI.GFxMovie.GetVariableObject", n_GetVariableObject},
        {"GFxUI.GFxMovie.SetVariableObject", n_SetVariableObject},
        {"GFxUI.GFxMovie.ActionScriptVoid", n_ActionScriptVoid},
        {"GFxUI.GFxMovie.ActionScriptInt", n_ActionScriptInt},
        {"GFxUI.GFxMovie.ActionScriptFloat", n_ActionScriptFloat},
        {"GFxUI.GFxMovie.ActionScriptObject", n_ActionScriptObject},
        {"GFxUI.GFxMovie.ActionScriptSetFunction", n_ActionScriptSetFunction},
        {"GFxUI.GFxMovie.ActionScriptString", n_ActionScriptString},
        // GFxValue: values that the movie script exchanges are kept only where
        // a caller reads them back (strings); the rest consume their arguments.
        {"GFxUI.GFxValue.Invoke", n_Invoke},
        {"GFxUI.GFxValue.Get", n_Generic},
        {"GFxUI.GFxValue.GetObject", n_Generic},
        {"GFxUI.GFxValue.GetBool", n_Generic},
        {"GFxUI.GFxValue.GetNumber", n_Generic},
        {"GFxUI.GFxValue.GetString", n_ValueGetString},
        {"GFxUI.GFxValue.Set", n_Generic},
        {"GFxUI.GFxValue.SetObject", n_Generic},
        {"GFxUI.GFxValue.SetFunction", n_Generic},
        {"GFxUI.GFxValue.SetBool", n_Generic},
        {"GFxUI.GFxValue.SetNumber", n_Generic},
        {"GFxUI.GFxValue.SetString", n_ValueSetString},
        {"GFxUI.GFxValue.GetDisplayInfo", n_Generic},
        {"GFxUI.GFxValue.GetDisplayMatrix", n_Generic},
        {"GFxUI.GFxValue.GetColorTransform", n_Generic},
        {"GFxUI.GFxValue.GetPosition", n_Generic},
        {"GFxUI.GFxValue.SetDisplayInfo", n_Generic},
        {"GFxUI.GFxValue.SetDisplayMatrix", n_Generic},
        {"GFxUI.GFxValue.SetDisplayMatrix3D", n_Generic},
        {"GFxUI.GFxValue.SetVisible", n_Generic},
        {"GFxUI.GFxValue.SetPosition", n_Generic},
        {"GFxUI.GFxValue.SetColorTransform", n_Generic},
        {"GFxUI.GFxValue.GotoAndPlay", n_Generic},
        {"GFxUI.GFxValue.GotoAndPlayI", n_Generic},
        {"GFxUI.GFxValue.GotoAndStop", n_Generic},
        {"GFxUI.GFxValue.GotoAndStopI", n_Generic},
        {"GFxUI.GFxValue.CreateEmptyMovieClip", n_Generic},
        {"GFxUI.GFxValue.AttachMovie", n_Generic},
        {"GFxUI.GFxValue.GetText", n_Generic},
        {"GFxUI.GFxValue.SetText", n_Generic},
        {"GFxUI.GFxValue.GetElement", n_Generic},
        {"GFxUI.GFxValue.GetElementObject", n_Generic},
        {"GFxUI.GFxValue.GetElementBool", n_Generic},
        {"GFxUI.GFxValue.GetElementNumber", n_Generic},
        {"GFxUI.GFxValue.GetElementString", n_Generic},
        {"GFxUI.GFxValue.GetElementDisplayInfo", n_Generic},
        {"GFxUI.GFxValue.GetElementDisplayMatrix", n_Generic},
        {"GFxUI.GFxValue.SetElement", n_Generic},
        {"GFxUI.GFxValue.SetElementObject", n_Generic},
        {"GFxUI.GFxValue.SetElementBool", n_Generic},
        {"GFxUI.GFxValue.SetElementNumber", n_Generic},
        {"GFxUI.GFxValue.SetElementString", n_Generic},
        {"GFxUI.GFxValue.SetElementDisplayInfo", n_Generic},
        {"GFxUI.GFxValue.SetElementDisplayMatrix", n_Generic},
        {"GFxUI.GFxValue.SetElementVisible", n_Generic},
        {"GFxUI.GFxValue.SetElementPosition", n_Generic},
        {"GFxUI.GFxValue.SetElementColorTransform", n_Generic},
        {"GFxUI.GFxValue.GetElementMember", n_Generic},
        {"GFxUI.GFxValue.GetElementMemberObject", n_Generic},
        {"GFxUI.GFxValue.GetElementMemberBool", n_Generic},
        {"GFxUI.GFxValue.GetElementMemberNumber", n_Generic},
        {"GFxUI.GFxValue.GetElementMemberString", n_Generic},
        {"GFxUI.GFxValue.SetElementMember", n_Generic},
        {"GFxUI.GFxValue.SetElementMemberObject", n_Generic},
        {"GFxUI.GFxValue.SetElementMemberBool", n_Generic},
        {"GFxUI.GFxValue.SetElementMemberNumber", n_Generic},
        {"GFxUI.GFxValue.SetElementMemberString", n_Generic},
        {"GFxUI.GFxValue.ActionScriptVoid", n_ActionScriptVoid},
        {"GFxUI.GFxValue.ActionScriptInt", n_ActionScriptInt},
        {"GFxUI.GFxValue.ActionScriptFloat", n_ActionScriptFloat},
        {"GFxUI.GFxValue.ActionScriptString", n_ActionScriptString},
        {"GFxUI.GFxValue.ActionScriptObject", n_ActionScriptObject},
        {"GFxUI.GFxValue.ActionScriptArray", n_Generic},
        {"GFxUI.GFxValue.ActionScriptSetFunction", n_ActionScriptSetFunction},
        {"GFxUI.GFxValue.ActionScriptSetFunctionOn", n_Generic},
        // GFxInteraction
        {"GFxUI.GFxInteraction.GetFocusMovie", n_GetFocusMovie},
        {"GFxUI.GFxInteraction.SetFocusMovie", n_Generic},
        {"GFxUI.GFxInteraction.NotifyGameSessionEnded", n_NoParms},
        // Data store
        {"GFxUI.GFxDataStoreSubscriber.GetBoundDataStores", n_Generic},
        {"GFxUI.GFxDataStoreSubscriber.GetDataStoreBinding", n_Generic},
        {"GFxUI.GFxDataStoreSubscriber.SetDataStoreBinding", n_Generic},
        {"GFxUI.GFxDataStoreSubscriber.RefreshSubscriberValue", n_Generic},
        {"GFxUI.GFxDataStoreSubscriber.NotifyDataStoreValueUpdated", n_Generic},
        {"GFxUI.GFxDataStoreSubscriber.SaveSubscriberValue", n_Generic},
        {"GFxUI.GFxDataStoreSubscriber.ClearBoundDataStores", n_Generic},
        {"GFxUI.GFxDataStoreSubscriber.PublishValues", n_NoParms},
        // FSCommand
        {"GFxUI.GFxFSCmdHandler_Kismet.FSCommand", n_FSCommand},
        {"AliceGame.AliceGFxFSCmdHandler.FSCommand", n_FSCommand},
        {"AliceGame.AlicePlayerController.PS3UseCircleToAccept", n_PS3UseCircleToAccept},
        {"AliceGame.AlicePlayerController.GetCalloutPlatform", n_GetCalloutPlatform},
        {"AliceGame.AliceGFxMovieGameMenu.PlayMenuSound", n_PlayMenuSound},
    };
    int n = 0;
    for (const Entry& e : entries)
        if (vm.register_native(e.path, e.fn)) ++n;
    g_registered = n;
    return n;
}

}  // namespace amr
