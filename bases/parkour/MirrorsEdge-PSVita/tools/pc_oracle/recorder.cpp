// Per-tick recorder for the real MirrorsEdge.exe. All samples are taken on
// the game thread, at the return of UTdGameEngine::Tick. See README.md.
#define NOMINMAX
#include "../../src/automation/report.h"
#include <fstream>
#include <memory>
#include "engine.h"
#include <psapi.h>
#include <cfloat>
#include <cstdarg>
#include <iterator>
#include <map>
#include <share.h>
#include <vector>

namespace oracle {
FILE* g_log;
void logf(const char* fmt, ...) {
    if (!g_log) return;
    va_list a; va_start(a, fmt);
    vfprintf(g_log, fmt, a);
    va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
}

namespace {
std::string g_shot_dir;
int32_t g_look = INT32_MIN;
struct Step { std::string op, label; float v[12]{}; int n = 0; };
std::vector<Step> g_tape;
size_t g_step;
int g_in_step;
FILE* g_trace;
std::unique_ptr<route::Player> pilot;
route::Pad controls;
std::unique_ptr<route::Report> report;
FILE* route_table;

Obj *g_pc, *g_pawn, *g_input;
int g_failed_places;
Vec g_anchor{};
float g_axis[2]{};       // forward, strafe written into PlayerInput
float g_turn;            // raw aTurn of a drive step
int32_t g_turn_from;
bool g_override, g_pad;  // axis source: field write or emulated pad
int32_t g_yaw;
bool g_hold_yaw;
int g_held;              // buttons down, bit per kButtons entry

struct Offsets {
    int loc, vel, acc, rot, desired, physics, state, floor, base, ground, controller, pawn, input;
    int base_y, strafe, turn, look, mouse_x, mouse_y, ignore_move, view, old_state, up;
    int evade, enter_fall, timers, relative, health;
} o;

struct TickNotes {
    float physics_dt; int perform, walk, fall, step; Vec before, after;
    float seen_y, seen_x; int player_ticks; float player_dt;
    float step_dz;
    std::string events;
} n;
uint32_t g_frame;

using TickFn = void(__thiscall*)(void*, float);
using PhysFn = void(__thiscall*)(Obj*, float);
using WalkFn = void(__thiscall*)(Obj*, float, int);
using StepFn = int(__thiscall*)(Obj*, const Vec*, const Vec*, const Vec*, void*);
using EventFn = void(__thiscall*)(Obj*, Obj*, void*, void*);
TickFn real_tick; PhysFn real_phys; WalkFn real_walk, real_fall; StepFn real_step; EventFn real_event, real_pawn_event;

void note_event(const std::string& name) {
    for (const char* noise : {"Tick", "pc.PlayerTick", "AddCameraDeltaAnimations", "pc.AddCameraDeltaAnimations", "GetPlayerViewPoint", "pc.GetPlayerViewPoint", "pc.GetFOVAngle", "pc.PreRender", "pc.ClientHearSound", "PlayFootStepSound"})
        if (name == noise) return;
    if (!n.events.empty()) n.events += '+';
    n.events += name;
}
void __fastcall on_pawn_event(Obj* self, void*, Obj* fn, void* parms, void* result) {
    if (self == g_pawn) note_event(g_ref.name_of(fn));
    real_pawn_event(self, fn, parms, result);
}

void __fastcall on_phys(Obj* self, void*, float dt) {
    if (self == g_pawn) { ++n.perform; n.physics_dt = dt; n.before = at<Vec>(self, o.loc); }
    real_phys(self, dt);
    if (self == g_pawn) n.after = at<Vec>(self, o.loc);
}
void __fastcall on_walk(Obj* self, void*, float dt, int it) { if (self == g_pawn) ++n.walk; real_walk(self, dt, it); }
void __fastcall on_fall(Obj* self, void*, float dt, int it) { if (self == g_pawn) ++n.fall; real_fall(self, dt, it); }
int __fastcall on_step(Obj* self, void*, const Vec* a, const Vec* b, const Vec* c, void* hit) {
    const float z = at<Vec>(self, o.loc).z;
    const int r = real_step(self, a, b, c, hit);
    if (self == g_pawn) { ++n.step; n.step_dz += at<Vec>(self, o.loc).z - z; }
    return r;
}
// APlayerController::Tick has already sampled the devices into PlayerInput
// when it sends PlayerTick; script consumes the axes inside that event.
void __fastcall on_event(Obj* self, void*, Obj* fn, void* parms, void* result) {
    if (self == g_pc) note_event("pc." + g_ref.name_of(fn));
    if (self == g_pc && g_input && g_ref.name_of(fn) == "PlayerTick") {
        ++n.player_ticks;
        n.player_dt = *static_cast<float*>(parms);
        if (g_override) {
            at<float>(g_input, o.base_y) = g_pad ? at<float>(g_input, o.base_y) : g_axis[0];
            at<float>(g_input, o.strafe) = g_pad ? at<float>(g_input, o.strafe) : g_axis[1];
            if (g_turn != 0) at<float>(g_input, o.turn) = g_turn;
            for (int f : {g_turn != 0 ? -1 : o.turn, o.look, o.mouse_x, o.mouse_y}) if (f >= 0) at<float>(g_input, f) = 0;
            // The jump binding drives aUp while its key is held.
            if (!g_held) at<float>(g_input, o.up) = 0;
        }
        n.seen_y = at<float>(g_input, o.base_y);
        n.seen_x = at<float>(g_input, o.strafe);
    }
    real_event(self, fn, parms, result);
}
template<class F> void hook(Obj* object, int slot, F* real, void* mine) {
    auto* table = *reinterpret_cast<uint32_t**>(object);
    if (table[slot] == uint32_t(mine)) return;
    *real = reinterpret_cast<F>(table[slot]);
    poke(uint32_t(table + slot), mine);
}

DWORD WINAPI pad_state(DWORD user, void* out) {
    struct State { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
    static uint32_t polls[2];  // idle, in a pad segment
    if (!user && ++polls[g_pad] == 1) logf("pad first polled (pad segment %d) frame %u, idle polls %u", g_pad, uint32_t(g_frame), polls[0]);
    if (user || !g_pad) return ERROR_DEVICE_NOT_CONNECTED;
    auto* s = static_cast<State*>(out);
    *s = {};
    s->packet = g_frame;
    if (pilot) {
        s->lx = SHORT((controls.lx-128)*256);
        s->ly = SHORT((128-controls.ly)*256);
        s->rx = SHORT((controls.rx-128)*256);
        s->ry = SHORT((128-controls.ry)*256);
        if (controls.key == route::Key::Jump) s->buttons = 0x0100;
        if (controls.key == route::Key::Slide) s->lt = 255;
        if (controls.key == route::Key::Use) s->buttons = 0x1000;
        if (controls.key == route::Key::Attack) s->rt = 255;
        if (controls.key == route::Key::Skip) s->buttons = 0x0020;  // BACK
        if (controls.key == route::Key::Weapon) s->buttons = 0x8000;  // Y
        if (controls.key == route::Key::Turn) s->buttons = 0x0200;  // RB
        return ERROR_SUCCESS;
    }
    s->ly = SHORT(g_axis[0] * 32767);
    s->lx = SHORT(g_axis[1] * 32767);
    return ERROR_SUCCESS;
}
DWORD WINAPI pad_rumble(DWORD, void*) { return ERROR_DEVICE_NOT_CONNECTED; }

bool find_player() {
    const auto& all = objects();
    for (int i = 0; i < all.num; ++i) {
        auto* c = reinterpret_cast<Obj*>(all.data[i]);
        if (!c) continue;
        const std::string cls = g_ref.name_of(at<Obj*>(c, g_ref.cls));
        if (cls.rfind("Td", 0) || cls.find("PlayerController") == std::string::npos) continue;
        if (g_ref.name_of(c).rfind("Default__", 0) == 0 || !g_ref.is_a(c, "PlayerController")) continue;
        const int pawn = g_ref.prop(c, "Pawn"), input = g_ref.prop(c, "PlayerInput");
        if (pawn < 0 || input < 0 || !at<Obj*>(c, pawn) || !at<Obj*>(c, input)) continue;
        g_pc = c; g_pawn = at<Obj*>(c, pawn); g_input = at<Obj*>(c, input);
        auto need = [&](Obj* object, const char* name) {
            const int v = g_ref.prop(object, name);
            if (v < 0) logf("property %s missing on %s", name, g_ref.path_of(object).c_str());
            return v;
        };
        o.pawn = pawn; o.input = input;
        o.loc = need(g_pawn, "Location"); o.vel = need(g_pawn, "Velocity"); o.acc = need(g_pawn, "Acceleration");
        o.rot = need(g_pawn, "Rotation"); o.desired = need(g_pawn, "DesiredRotation");
        o.physics = need(g_pawn, "Physics"); o.state = need(g_pawn, "MovementState"); o.floor = need(g_pawn, "Floor");
        o.base = need(g_pawn, "Base"); o.ground = need(g_pawn, "GroundSpeed"); o.old_state = need(g_pawn, "OldMovementState");
        o.ignore_move = need(g_pc, "bIgnoreMoveInput");
        o.base_y = need(g_input, "aBaseY"); o.strafe = need(g_input, "aStrafe"); o.turn = need(g_input, "aTurn");
        o.look = need(g_input, "aLookUp"); o.mouse_x = need(g_input, "aMouseX"); o.mouse_y = need(g_input, "aMouseY"); o.up = need(g_input, "aUp");
        o.view = need(g_pc, "Rotation");
        o.evade = need(g_pawn, "EvadeTimer"); o.enter_fall = need(g_pawn, "EnterFallingHeight");
        o.timers = need(g_pawn, "Timers"); o.relative = need(g_pawn, "RelativeLocation"); o.health = need(g_pawn, "Health");
        const int cyl = g_ref.prop(g_pawn, "CylinderComponent");
        if (Obj* cc = cyl >= 0 ? at<Obj*>(g_pawn, cyl) : nullptr)
            logf("cylinder height %.9g radius %.9g", at<float>(cc, g_ref.prop(cc, "CollisionHeight")), at<float>(cc, g_ref.prop(cc, "CollisionRadius")));
        logf("player %s pawn %s (%s) input %s", g_ref.path_of(g_pc).c_str(), g_ref.path_of(g_pawn).c_str(),
             g_ref.name_of(at<Obj*>(g_pawn, g_ref.cls)).c_str(), g_ref.name_of(at<Obj*>(g_input, g_ref.cls)).c_str());
        if (o.loc < 0 || o.state < 0 || o.base_y < 0 || o.view < 0) return false;
        hook(g_pc, kProcessEvent, &real_event, on_event);
        hook(g_pawn, kProcessEvent, &real_pawn_event, on_pawn_event);
        hook(g_pawn, kPerformPhysics, &real_phys, on_phys);
        hook(g_pawn, kPhysWalking, &real_walk, on_walk);
        hook(g_pawn, kPhysFalling, &real_fall, on_fall);
        hook(g_pawn, kStepUp, &real_step, on_step);
        return true;
    }
    return false;
}

// The harness writes these fields directly too. The cylinder does not turn,
// so no collision data depends on the yaw.
void face(int32_t yaw) {
    const Rot r{0, yaw, 0};
    at<Rot>(g_pawn, o.rot) = r;
    at<Rot>(g_pawn, o.desired) = r;
    at<Rot>(g_pc, o.view) = r;
}
// AActor::SetLocation(FVector), the native behind script SetLocation
// (execSetLocation at 0x00ad6e70 calls it). It moves the collision
// component and tests encroachment, unlike a write to Location.
using SetLocationFn = int(__thiscall*)(Obj*, Vec);
const auto set_location = reinterpret_cast<SetLocationFn>(0x00eedbf0);
void place(Vec v) {
    const int ok = set_location(g_pawn, v);
    at<Vec>(g_pawn, o.vel) = {};
    at<Vec>(g_pawn, o.acc) = {};
    const Vec got = at<Vec>(g_pawn, o.loc);
    logf("place (%.9g %.9g %.9g) ok %d got (%.9g %.9g %.9g)", v.x, v.y, v.z, ok, got.x, got.y, got.z);
    if (!ok) ++g_failed_places;
}

// UWorld::FarMoveActor without the encroachment test: the exact pose, even
// inside a floor. Like every teleport it clears Base and resets Floor.
bool far_move(Obj* actor, Vec v) {
    return reinterpret_cast<int(__thiscall*)(uint32_t, Obj*, const Vec*, int, int, int)>(kFarMoveActor)(
        *reinterpret_cast<uint32_t*>(kWorld), actor, &v, 0, 1, 0) != 0;
}
void put(Vec v, bool raw) {
    if (raw) at<Vec>(g_pawn, o.loc) = v;  // Base and Floor stay as they were
    else if (!far_move(g_pawn, v)) ++g_failed_places;
    at<Vec>(g_pawn, o.vel) = {};
    at<Vec>(g_pawn, o.acc) = {};
    const Vec got = at<Vec>(g_pawn, o.loc);
    logf("%s (%.9g %.9g %.9g) got (%.9g %.9g %.9g)", raw ? "raw" : "put", v.x, v.y, v.z, got.x, got.y, got.z);
}
// Moves one of the level's own box-shaped blocking volumes. bStatic and
// bMovable are only changed for the duration of the move.
void move_box(const Step& s) {
    Obj* a = g_ref.actor(s.label);
    if (!a) { logf("no actor %s", s.label.c_str()); ++g_failed_places; return; }
    const uint32_t f0 = at<uint32_t>(a, 0x3c), f1 = at<uint32_t>(a, 0x40);
    at<uint32_t>(a, 0x3c) &= ~8u;
    at<uint32_t>(a, 0x40) |= 0x100000;
    const bool ok = far_move(a, {s.v[0], s.v[1], s.v[2]});
    at<uint32_t>(a, 0x3c) = (at<uint32_t>(a, 0x3c) & ~8u) | (f0 & 8);
    at<uint32_t>(a, 0x40) = (at<uint32_t>(a, 0x40) & ~0x100000u) | (f1 & 0x100000);
    const int comp = g_ref.prop(a, "CollisionComponent"), bounds = comp < 0 ? -1 : g_ref.prop(at<Obj*>(a, comp), "Bounds");
    if (!ok || bounds < 0) { logf("box %s not moved", s.label.c_str()); ++g_failed_places; return; }
    const Vec c = at<Vec>(at<Obj*>(a, comp), bounds), e = at<Vec>(at<Obj*>(a, comp), bounds + 12);
    logf("box %s now (%.7g %.7g %.7g)-(%.7g %.7g %.7g) flags %08x %08x", s.label.c_str(), c.x - e.x, c.y - e.y, c.z - e.z,
         c.x + e.x, c.y + e.y, c.z + e.z, at<uint32_t>(a, 0x3c), at<uint32_t>(a, 0x40));
    const float now[6]{c.x - e.x, c.y - e.y, c.z - e.z, c.x + e.x, c.y + e.y, c.z + e.z};
    if (s.n >= 9) for (int i = 0; i < 6; ++i) if (fabsf(now[i] - s.v[3 + i]) > .01f) {
        logf("box %s is not where the tape says", s.label.c_str()); ++g_failed_places; break;
    }
}
bool pawn_flag(const char* name, int set = -1) {
    uint32_t bit = 0;
    const int at_offset = g_ref.prop(g_pawn, name, &bit);
    if (at_offset < 0 || !bit) return false;
    auto& word = at<uint32_t>(g_pawn, at_offset);
    if (set >= 0) word = set ? word | bit : word & ~bit;
    return (word & bit) != 0;
}
// Rate and count of the pawn's SlideOffLedge timer, or zeros.
std::pair<float, float> slide_timer() {
    struct Timer { uint32_t loop; Name fn; float rate, count; Obj* object; };
    const auto& all = at<TArrayRaw>(g_pawn, o.timers);
    for (int i = 0; i < all.num; ++i) {
        const auto& t = reinterpret_cast<const Timer*>(all.data)[i];
        if (g_ref.text(t.fn) == "SlideOffLedge") return {t.rate, t.count};
    }
    return {};
}

// Sends a key event to the live PlayerInput, as the viewport does for a pad
// button. The game's own bindings turn it into Jump, Crouch or LookBehind.
constexpr struct { const char *name, *key; } kButtons[] = {
    {"jump", "XboxTypeS_LeftShoulder"}, {"crouch", "XboxTypeS_LeftTrigger"}, {"turn", "XboxTypeS_RightShoulder"},
    {"use", "XboxTypeS_A"}};
bool send_button(const std::string& button, bool down) {
    using InputKeyFn = int(__thiscall*)(Obj*, int, Name, int, float, int);
    const auto* table = *reinterpret_cast<uint32_t**>(g_input);
    if (table[kInputKey] != kPlayerInputKey) return logf("unexpected InputKey %08x", table[kInputKey]), false;
    for (int i = 0; i < int(sizeof kButtons / sizeof *kButtons); ++i) {
        if (button != kButtons[i].name) continue;
        const Name key = g_ref.find_name(kButtons[i].key);
        if (key.index < 0) return logf("no key name %s", kButtons[i].key), false;
        const int used = reinterpret_cast<InputKeyFn>(kPlayerInputKey)(g_input, 0, key, down ? 0 : 1, down ? 1.f : 0.f, 1);
        g_held = down ? g_held | 1 << i : g_held & ~(1 << i);
        logf("%s %s frame %u handled %d", down ? "press" : "release", kButtons[i].key, g_frame, used);
        return used != 0;
    }
    return logf("unknown button %s", button.c_str()), false;
}

// Sends a script function without parameters to the pawn, for example Suicide.
bool call_script(const char* name) {
    Obj* f = g_ref.function(g_pawn, name);
    if (!f) return logf("no function %s", name), false;
    uint8_t parms[256]{};
    logf("call %s frame %u", name, g_frame);
    (*reinterpret_cast<EventFn**>(g_pawn))[kProcessEvent](g_pawn, f, parms, nullptr);
    return true;
}

// Logs what changes in the packages whose name starts with `g_watch`: the
// trigger count of every Kismet event, movers, level objects, and bots of the
// whole world. Keyed by path, so a level that is loaded again is compared
// with its earlier self.
std::string g_watch;
bool g_follow;  // keep recording with the pawn of a respawn
void watch() {
    enum Kind { Other, Event, Mover, Bot, Level };
    static std::map<Obj*, Kind> kinds;
    static std::map<std::string, int> counts;
    static std::map<std::string, Vec> movers;
    static std::map<std::string, Obj*> levels, bots;
    std::map<std::string, Obj*> now_bots, now_levels;
    const auto& all = objects();
    for (int i = 0; i < all.num; ++i) {
        auto* x = reinterpret_cast<Obj*>(all.data[i]);
        if (!x) continue;
        Obj* cls = at<Obj*>(x, g_ref.cls);
        auto it = kinds.find(cls);
        if (it == kinds.end())
            it = kinds.emplace(cls, g_ref.is_a(x, "SequenceEvent") ? Event : g_ref.is_a(x, "InterpActor") ? Mover :
                                    g_ref.is_a(x, "TdBotPawn") ? Bot : g_ref.is_a(x, "Level") ? Level : Other).first;
        if (it->second == Other) continue;
        const std::string path = g_ref.path_of(x);
        if (path.find("Default__") != std::string::npos || path.find("TheWorld") == std::string::npos) continue;
        if (it->second == Bot) { now_bots[path] = x; continue; }
        if (path.compare(0, g_watch.size(), g_watch)) continue;
        if (it->second == Level) now_levels[path] = x;
        else if (it->second == Event) {
            static const int count = g_ref.prop(x, "TriggerCount");
            auto [c, added] = counts.emplace(path, 0);
            if (at<int>(x, count) != c->second)
                logf("W %u %s TriggerCount %d -> %d", g_frame, path.c_str(), c->second, at<int>(x, count));
            c->second = at<int>(x, count);
        } else {
            const Vec v = at<Vec>(x, o.loc);
            auto [m, added] = movers.emplace(path, v);
            if (added || fabsf(v.x - m->second.x) + fabsf(v.y - m->second.y) + fabsf(v.z - m->second.z) > 20)
                logf("W %u %s at %.1f %.1f %.1f", g_frame, path.c_str(), v.x, v.y, v.z), m->second = v;
        }
    }
    for (const auto& [path, x] : now_levels)
        if (levels[path] != x) logf("W %u level %s is object %p", g_frame, path.c_str(), x);
    for (const auto& [path, x] : levels) if (!now_levels.count(path)) logf("W %u level %s left", g_frame, path.c_str());
    for (const auto& [path, x] : now_bots) if (!bots.count(path)) {
        const Vec v = at<Vec>(x, o.loc);
        logf("W %u bot %s at %.1f %.1f %.1f", g_frame, path.c_str(), v.x, v.y, v.z);
    }
    for (const auto& [path, x] : bots) if (!now_bots.count(path)) logf("W %u bot %s left", g_frame, path.c_str());
    levels.swap(now_levels);
    bots.swap(now_bots);
}

// Field of view of the frame that was just simulated, or -1.
float camera_fov() {
    const int camera = g_ref.prop(g_pc, "PlayerCamera");
    Obj* view = camera < 0 ? nullptr : at<Obj*>(g_pc, camera);
    const int cache = view ? g_ref.prop(view, "CameraCache") : -1;
    return cache < 0 ? -1.f : at<float>(view, cache + 28);
}

void sample(const Step& s, int index, float engine_dt) {
    const auto& l = at<Vec>(g_pawn, o.loc); const auto& v = at<Vec>(g_pawn, o.vel);
    const auto& a = at<Vec>(g_pawn, o.acc); const auto& f = at<Vec>(g_pawn, o.floor);
    const auto& r = at<Rot>(g_pawn, o.rot); const auto& cr = at<Rot>(g_pc, o.view);
    const auto& rel = at<Vec>(g_pawn, o.relative); const auto slide = slide_timer();
    fprintf(g_trace, "%s,%d,%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%d,%d,%d,%d,%d,%.9g,%.9g,%.9g,%s,%.9g,%.9g,%.9g,%d,%d,%d,%d,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,"
            "%s,%d,%d,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%d,%.9g\n",
            s.label.c_str(), index, g_frame, engine_dt, l.x, l.y, l.z, v.x, v.y, v.z, a.x, a.y, a.z, r.pitch, r.yaw, r.roll, cr.yaw,
            at<uint8_t>(g_pawn, o.physics), at<uint8_t>(g_pawn, o.state), f.x, f.y, f.z, g_ref.path_of(at<Obj*>(g_pawn, o.base)).c_str(),
            n.seen_y, n.seen_x, at<float>(g_pawn, o.ground), n.perform, n.walk, n.fall, n.step, n.step_dz, n.physics_dt,
            n.before.x, n.before.y, n.before.z, n.after.y, n.after.z, n.events.c_str(), pawn_flag("bJustTeleported"), pawn_flag("bForceFloorCheck"),
            at<float>(g_pawn, o.evade), at<float>(g_pawn, o.enter_fall), slide.first, slide.second, rel.x, rel.y, rel.z, at<int32_t>(g_pawn, o.health), cr.pitch, camera_fov());
}

void status(const char* why) {
    const auto& l = at<Vec>(g_pawn, o.loc); const auto& v = at<Vec>(g_pawn, o.vel);
    unsigned cw = _controlfp(0, 0);
    logf("%s frame %u loc (%.9g %.9g %.9g) vel (%.6g %.6g %.6g) phys %d move %d ignore %d yaw %d pdt %.9g fpu %08x", why, g_frame, l.x, l.y, l.z,
         v.x, v.y, v.z, at<uint8_t>(g_pawn, o.physics), at<uint8_t>(g_pawn, o.state), at<uint8_t>(g_pc, o.ignore_move),
         at<Rot>(g_pawn, o.rot).yaw, n.physics_dt, cw);
}
// The view of the frame that was just simulated: PlayerCamera.CameraCache is a time stamp, then
// the location, the rotation and the field of view.
void log_camera(const Step& s) {
    const int camera = g_ref.prop(g_pc, "PlayerCamera");
    Obj* view = camera < 0 ? nullptr : at<Obj*>(g_pc, camera);
    const int cache = view ? g_ref.prop(view, "CameraCache") : -1;
    if (cache < 0) return;
    const auto& p = at<Vec>(view, cache + 4); const auto& r = at<Rot>(view, cache + 16); const auto& l = at<Vec>(g_pawn, o.loc);
    logf("camera %s %d frame %u at (%.6g %.6g %.6g) from pawn (%.6g %.6g %.6g) rot %d %d %d fov %.6g move %d", s.label.c_str(),
         g_in_step, g_frame, p.x, p.y, p.z, p.x - l.x, p.y - l.y, p.z - l.z, r.pitch, r.yaw, r.roll,
         at<float>(view, cache + 28), at<uint8_t>(g_pawn, o.state));
}
[[noreturn]] void finish(int code) {
    logf("done code %d", code);
    if (g_trace) fclose(g_trace);
    if (route_table) fclose(route_table);
    fflush(g_log);
    TerminateProcess(GetCurrentProcess(), code);
    for (;;) Sleep(1000);
}

// Called before the engine tick: acts on the pose, then lets the tick run.
float g_step_seconds = 1.f / 30;

void before_tick() {
    while (g_step < g_tape.size()) {
        const Step& s = g_tape[g_step];
        if (s.op == "place") {              // place x y z yaw_units
            face(int32_t(s.v[3]));
            place({s.v[0], s.v[1], s.v[2]});
        } else if (s.op == "anchor") {      // remember where the pawn rests
            g_anchor = at<Vec>(g_pawn, o.loc);
            status("anchor");
        } else if (s.op == "restore") {     // back to the anchor
            face(at<Rot>(g_pawn, o.rot).yaw);
            place(g_anchor);
        } else if (s.op == "allow") {       // release script input locks
            logf("bIgnoreMoveInput %d -> 0", at<uint8_t>(g_pc, o.ignore_move));
            at<uint8_t>(g_pc, o.ignore_move) = 0;
        } else if (s.op == "put" || s.op == "raw") {
            if (s.n >= 4) face(int32_t(s.v[3]));
            put({s.v[0], s.v[1], s.v[2]}, s.op == "raw");
        } else if (s.op == "vel") {
            at<Vec>(g_pawn, o.vel) = {s.v[0], s.v[1], s.v[2]};
        } else if (s.op == "box") {
            move_box(s);
        } else if (s.op == "hide") {        // the actor's own flags do not change
            Obj* a = s.label == "base" ? at<Obj*>(g_pawn, o.base) : g_ref.actor(s.label);
            const int comp = a ? g_ref.prop(a, "CollisionComponent") : -1;
            const bool on = s.v[0] == 0;
            if (comp < 0 || !call_native(at<Obj*>(a, comp), "SetActorCollision", Args().flag(on).flag(on))) ++g_failed_places;
        } else if (s.op == "press" || s.op == "release") {
            if (!send_button(s.label, s.op == "press")) ++g_failed_places;
        } else if (s.op == "setf") {
            const int f = g_ref.prop(g_pawn, s.label.c_str());
            if (f < 0) ++g_failed_places; else at<float>(g_pawn, f) = s.v[0];
        } else if (s.op == "setb") {
            if (pawn_flag(s.label.c_str(), s.v[0] != 0) != (s.v[0] != 0)) ++g_failed_places;
        } else if (s.op == "phys") {        // performPhysics alone, count times
            for (int i = 0; i < int(s.v[0]); ++i) {
                n = {};
                at<Vec>(g_pawn, o.acc) = {s.v[1], s.v[2], s.v[3]};
                auto* table = *reinterpret_cast<uint32_t**>(g_pawn);
                reinterpret_cast<PhysFn>(table[kPerformPhysics])(g_pawn, g_step_seconds);
                sample(s, i, g_step_seconds);
            }
            n = {};
        } else if (s.op == "shot") {
            const int eye = g_ref.prop(g_pawn, "BaseEyeHeight");
            const Rot view{int32_t(s.v[4] * 10430.378f), int32_t(s.v[3] * 10430.378f), 0};
            far_move(g_pawn, {s.v[0], s.v[1], s.v[2] - (eye < 0 ? 0 : at<float>(g_pawn, eye))});
            at<Vec>(g_pawn, o.vel) = {}; at<Vec>(g_pawn, o.acc) = {};
            at<Rot>(g_pawn, o.rot) = at<Rot>(g_pawn, o.desired) = {0, view.yaw, 0};
            at<Rot>(g_pc, o.view) = view;
            if (!g_in_step) logf("eye %.6g", eye < 0 ? 0.f : at<float>(g_pawn, eye));
            if (g_in_step + 4 == int(s.v[5])) request_shot((g_shot_dir + s.label + ".bmp").c_str());
            break;
        } else if (s.op == "look") {        // look - pitch: hold this view pitch while the tape goes on
            g_look = s.v[0] > -7.f ? int32_t(s.v[0] * 10430.378f) : INT32_MIN;
        } else if (s.op == "snap") {        // snap name: a picture of the next frame, without a pause
            request_shot((g_shot_dir + s.label + ".bmp").c_str());
        } else if (s.op == "status") status(s.label.c_str());
        else if (s.op == "call") {          // the pawn may be gone afterwards
            if (!call_script(s.label.c_str())) ++g_failed_places;
            ++g_step; g_in_step = 0;
            return;
        } else if (s.op == "watch") g_watch = s.label;
        else if (s.op == "respawn") g_follow = true;
        else if (s.op == "move") {          // move <actor of the persistent map> x y z
            Obj* a = g_ref.actor(s.label);
            const bool ok = a && far_move(a, {s.v[0], s.v[1], s.v[2]});
            logf("move %s frame %u ok %d", s.label.c_str(), g_frame, ok);
            if (!ok) ++g_failed_places;
        }
        else break;
        ++g_step; g_in_step = 0;
    }
    if (g_step >= g_tape.size()) finish(g_failed_places ? 83 : 0);
    if (g_look != INT32_MIN) at<Rot>(g_pc, o.view).pitch = g_look;
    const Step& s = g_tape[g_step];
    g_override = s.op == "ticks" || s.op == "until" || s.op == "pad";  // <op> label count forward strafe [axis limit sign]
    if (s.op == "drive") {                  // drive label yaw forward strafe jump next_yaw raw_turn: one 1/30 s tick of our engine
        const int parts = std::max(1, int(std::lround(1.f / 30 / g_step_seconds)));
        const float turn = std::remainder(s.v[4] - s.v[0], 65536.f);
        at<Rot>(g_pc, o.view).yaw = at<Rot>(g_pawn, o.rot).yaw = int32_t(s.v[0] + turn * g_in_step / parts);
        if (!g_in_step && (g_held & 1) != (s.v[3] != 0) && !send_button("jump", s.v[3] != 0)) ++g_failed_places;
        // The script derives the acceleration from aTurn, so the turn has to arrive through the input.
        // The yaw is set again at the start of each tick, so an error of the turn does not add up.
        g_turn_from = at<Rot>(g_pc, o.view).yaw;
        g_turn = s.v[5];
        g_override = true;
    } else g_turn = 0;
    g_pad = s.op == "pad";
    g_axis[0] = s.v[1]; g_axis[1] = s.v[2];
}
void after_tick(float dt) {
    const Step& s = g_tape[g_step];
    if (s.op == "ready") {  // ready label max_ticks quiet_ticks: wait for control
        static int quiet;
        const auto& v = at<Vec>(g_pawn, o.vel);
        quiet = at<uint8_t>(g_pawn, o.physics) == 1 && at<uint8_t>(g_pawn, o.state) == 1 && !at<uint8_t>(g_pc, o.ignore_move) && !v.x && !v.y ? quiet + 1 : 0;
        if (g_in_step % 60 == 0) status("waiting");
        ++g_in_step;
        if (quiet < int(s.v[1]) && g_in_step < int(s.v[0])) return;
        status(quiet >= int(s.v[1]) ? "ready" : "NOT READY");
        ++g_step; g_in_step = 0;
        return;
    }
    sample(s, g_in_step, dt);
    if (g_look != INT32_MIN || s.op == "shot") log_camera(s);
    ++g_in_step;
    if (s.op == "drive") {
        const float done = std::remainder(float(at<Rot>(g_pc, o.view).yaw) - g_turn_from, 65536.f);
        if (g_turn != 0) logf("turn frame %u raw %.6g gave %.0f", g_frame, g_turn, done);
        if (g_in_step * g_step_seconds > 1.f / 30 - 1e-4f) { ++g_step; g_in_step = 0; }
        return;
    }
    const auto& l = at<Vec>(g_pawn, o.loc);
    const bool until = s.op == "until";     // until label max forward strafe movement_state
    const bool reached = until ? at<uint8_t>(g_pawn, o.state) == int(s.v[3]) : s.v[4] && (s.v[4] > 0 ? l.y >= s.v[3] : l.y <= s.v[3]);
    if (s.op == "shot" ? g_in_step >= int(s.v[5]) : g_in_step >= int(s.v[0]) || reached) { status(s.label.c_str()); fflush(g_trace); ++g_step; g_in_step = 0; }
}

std::wstring env(const wchar_t* name) {
    wchar_t v[1024] = L"";
    GetEnvironmentVariableW(name, v, 1024);
    return v;
}

// Route mode bypasses the tape interpreter completely, including pose and camera commands.
std::string active_checkpoint() {
    static Obj* manager;
    static int offset = -1, index = -1;
    const auto& all = objects();
    if (index >= all.num || (manager && reinterpret_cast<Obj*>(all.data[index]) != manager)) manager = nullptr;
    if (!manager && g_frame % 30 == 0) {
        for (int i = 0; i < all.num; ++i) {
            auto* obj = reinterpret_cast<Obj*>(all.data[i]);
            if (!obj || g_ref.name_of(at<Obj*>(obj,g_ref.cls)) != "TdCheckpointManager" ||
                g_ref.name_of(obj).rfind("Default__",0) == 0) continue;
            const int field = g_ref.prop(obj,"ActiveCheckpoint");
            if (field < 0 || !at<TArrayRaw>(obj,field).num) continue;
            index = i;
            manager = obj;
            offset = field;
            break;
        }
    }
    if (!manager) return {};
    const auto& str = at<TArrayRaw>(manager,offset);
    if (str.num < 2 || str.num > 64 || !readable(str.data,2*str.num)) return {};
    const auto* p = reinterpret_cast<const wchar_t*>(str.data);
    std::string name;
    for (int i=0; i<str.num-1; ++i) name.push_back(char(p[i]));
    return name;
}

// Inventory only actors in instantiated levels. Do not retain actor pointers across streaming.
void retail_census() {
    auto& r = *report;
    r.actors = r.enemies = 0;
    const auto& all = objects();
    auto object = [](Obj* a, const char* field) -> Obj* {
        int at_offset = a ? g_ref.prop(a,field) : -1;
        return at_offset >= 0 ? at<Obj*>(a,at_offset) : nullptr;
    };
    static const Name level_class = g_ref.find_name("Level");
    static uint32_t bit;
    static const int deleted = g_ref.prop(g_pawn,"bDeleteMe",&bit);
    for (int i=0; i<all.num; ++i) {
        auto* a = reinterpret_cast<Obj*>(all.data[i]);
        if (!a) continue;
        auto* level = at<Obj*>(a,g_ref.outer);
        auto* cls = level ? at<Obj*>(level,g_ref.cls) : nullptr;
        if (!cls || at<Name>(cls,g_ref.name).index != level_class.index || !g_ref.is_a(a,"Actor")) continue;
        if (deleted >= 0 && (at<uint32_t>(a,deleted) & bit)) continue;
        ++r.actors;
        if (g_ref.is_a(a,"TdBotPawn") && at<int>(a,o.health) > 0) ++r.enemies;
        if (!g_ref.is_a(a,"InterpActor") && !g_ref.is_a(a,"TdDoor")) continue;
        const auto& p = at<Vec>(a,o.loc);
        const auto& rot = at<Rot>(a,o.rot);
        const auto path = g_ref.path_of(a);
        Obj* mesh = object(object(a,"StaticMeshComponent"),"StaticMesh");
        r.track(path,path + (mesh ? g_ref.path_of(mesh) : ""),
                {p.x,p.y,p.z,float(rot.pitch),float(rot.yaw),float(rot.roll)});
    }
    PROCESS_MEMORY_COUNTERS usage{};
    if (GetProcessMemoryInfo(GetCurrentProcess(),&usage,sizeof usage)) r.memory = usage.WorkingSetSize;
}

// Read the reflected counters and object variables on each game tick. Re-scan
// for streamed nodes once a second. Only retain an object while its slot agrees.
void watch_sequence() {
    static const auto request = env(L"ORACLE_SEQUENCE");
    if (request.empty()) return;
    static const std::string path = [] {
        std::string text;
        for (auto c : request) text.push_back(char(c));
        return text;
    }();
    static const std::string leaf = path.substr(path.find_last_of('.')+1);
    struct Node { Obj* object; int calls, triggers, value; std::string last; };
    static std::map<int,Node> nodes;
    const auto& all = objects();
    if (nodes.empty() || !(g_frame%60)) {
        const auto seq = g_ref.find_name(leaf.c_str());
        for (int i=0; i<all.num; ++i) {
            auto* obj = reinterpret_cast<Obj*>(all.data[i]);
            auto* outer = obj ? at<Obj*>(obj,g_ref.outer) : nullptr;
            if (!outer || at<Name>(outer,g_ref.name).index != seq.index || g_ref.path_of(outer)!=path)
                continue;
            const auto cls = g_ref.name_of(at<Obj*>(obj,g_ref.cls));
            if (cls.rfind("SeqAct_",0)!=0 && cls.rfind("SeqEvent_",0)!=0 && cls != "SeqVar_Object") continue;
            auto& node = nodes[i];
            if (node.object != obj)
                node = {obj,g_ref.prop(obj,"ActivateCount"),g_ref.prop(obj,"TriggerCount"),
                        g_ref.prop(obj,"ObjValue"),{}};
        }
    }
    for (auto& pair : nodes) {
        auto& n = pair.second;
        if (pair.first>=all.num || n.object!=reinterpret_cast<Obj*>(all.data[pair.first])) continue;
        const int count = n.calls<0 ? -1 : at<int>(n.object,n.calls);
        const int fires = n.triggers<0 ? -1 : at<int>(n.object,n.triggers);
        std::string value = n.value<0 ? "-" : g_ref.path_of(at<Obj*>(n.object,n.value));
        const auto state = std::to_string(count)+" triggers="+std::to_string(fires)+" value="+value;
        if (state!=n.last) {
            logf("watch frame=%u %s calls=%s",g_frame,g_ref.path_of(n.object).c_str(),state.c_str());
            n.last = state;
        }
    }
}

// The conditions of TdPlayerController 0x011c3850, read from the objects.
bool film_to_skip() {
    uint32_t bit = 0;
    const int cinematic = g_ref.prop(g_pc,"bCinematicMode",&bit);
    if (cinematic < 0 || !(at<uint32_t>(g_pc,cinematic) & bit)) return false;
    const auto& all = objects();
    for (int i=0; i<all.num; ++i) {
        auto* op = reinterpret_cast<Obj*>(all.data[i]);
        if (!op || g_ref.name_of(at<Obj*>(op,g_ref.cls)) != "SeqAct_Interp") continue;
        bool set = true;
        for (const char* flag : {"bIsPlaying","bIsSkippable"}) {
            const int offset = g_ref.prop(op,flag,&bit);
            set &= offset >= 0 && (at<uint32_t>(op,offset) & bit);
        }
        if (set) return true;
    }
    return false;
}

void drive_route() {
    watch_sequence();
    const auto& p = at<Vec>(g_pawn,o.loc);
    const auto cp = active_checkpoint();
    const int move = at<uint8_t>(g_pawn,o.state);
    const int yaw = at<Rot>(g_pc,o.view).yaw, pitch = at<Rot>(g_pc,o.view).pitch;
    const bool dead = at<int>(g_pawn,o.health) <= 0;
    const route::View view{p.x,p.y,p.z,yaw,move,dead,cp,pitch,pilot->needs_film() && film_to_skip()};
    controls = pilot->tick(view);
    report->frame = int(g_frame);
    const bool emit = report->checkpoint(cp) || pilot->done() || dead || g_frame%3600 == 0;
    if (emit || g_frame%60 == 0) retail_census();
    if (emit) report->row(view,*pilot,pilot->done() || dead);
    static int last = -1;
    if (last != pilot->line() || g_frame%60 == 0 || dead || pilot->done()) {
        last = pilot->line();
        logf("route frame=%u cp=%s line=%d pawn=%.1f,%.1f,%.1f yaw=%d move=%d deaths=%d",
             g_frame,cp.c_str(),last,p.x,p.y,p.z,yaw,move,pilot->deaths);
    }
    if (pilot->done() || dead) {
        logf("route stop %s",pilot->failure.c_str());
        finish(dead ? 82 : report->failed(*pilot) ? 83 : 0);
    }
    g_pad = true;
}

#include "stream_order.inl"

// The retail Speak event inserts one row at the front of DebugHistory.
// Sample after the tick, even with -nosound. These are choices, not PCM.
void observe_voice() {
    static const bool enabled = !env(L"ORACLE_VOICES").empty();
    if (!enabled) return;
    auto object = [](Obj* a, const char* field) -> Obj* {
        const int offset = a ? g_ref.prop(a, field) : -1;
        return offset >= 0 ? at<Obj*>(a, offset) : nullptr;
    };
    Obj* game = object(object(g_pc, "WorldInfo"), "Game");
    Obj* manager = object(game, "VoiceOverManager");
    if (!manager) return;
    const int history = g_ref.prop(manager, "DebugHistory");
    const int voices = g_ref.prop(manager, "VoiceOvers");
    if (history < 0 || voices < 0) return;
    const auto& rows = at<TArrayRaw>(manager, history);
    static int count = -1;
    if (rows.num == count) return;
    count = rows.num;
    if (!count) { logf("voice ready %u", g_frame); return; }
    // GOG 41238, SoundHistoryItem, AIVoiceOver and CueInfo.
    auto element = [](const TArrayRaw& a, int i, int stride) -> Obj* {
        if (!a.data || i < 0 || i >= a.num) return nullptr;
        return reinterpret_cast<Obj*>(a.data) + i * stride;
    };
    Obj* item = element(rows, 0, 20);
    if (!item) return;
    const int id = *item, variation = at<int>(item, 8), sub = at<int>(item, 12);
    Obj* def = element(at<TArrayRaw>(manager, voices), id, 76);
    Obj* group = def ? element(at<TArrayRaw>(def, 48), variation, 16) : nullptr;
    Obj* slot = group ? element(at<TArrayRaw>(group, 0), sub, 4) : nullptr;
    logf("voice %u %d %d %d %d %s %s", g_frame, id, variation, sub, at<int>(item, 16),
         g_ref.name_of(object(manager, "LastSpeaker")).c_str(),
         g_ref.name_of(slot ? at<Obj*>(slot, 0) : nullptr).c_str());
}

void __fastcall on_tick(void* self, void*, float dt) {
    ++g_frame;
    // -BENCHMARK steps by 1/30 s, like the console; ORACLE_HZ gives the rate of a faster PC
    static const int hz = _wtoi(env(L"ORACLE_HZ").c_str());
    if (hz > 0) dt = g_step_seconds = 1.f / hz;
    if (g_frame == 1 || g_frame == 60)
        logf("tick %u dt %.17g benchmarking %d fixed dt %.17g nullrhi object %d", g_frame, dt, *reinterpret_cast<int*>(0x02020790),
             *reinterpret_cast<double*>(0x01f723e0), **reinterpret_cast<uint32_t**>(0x01ff8af0) == 0x01ca2300);
    static bool failed;
    if (!g_ref.ready && !failed) failed = !g_ref.measure();
    if (failed) finish(80);
    if (!g_pc && g_frame % 10 == 0) {
        find_player();
        if (!g_pc && g_frame > 2400) { logf("no player"); finish(81); }
    }
    if (g_pc) {
        // A respawn or level change replaces the pawn; stop instead of
        // recording a different actor.
        if (at<Obj*>(g_pc, o.pawn) != g_pawn) {
            logf("pawn replaced at frame %u", g_frame);
            g_pc = nullptr;
            if (pilot || (g_step && !g_follow)) finish(82);
        }
    }
    const bool live = g_pc != nullptr;
    n = {};
    if (live) stream_order::observe(true);
    if (live && pilot) drive_route();
    else if (live) before_tick();  // script run by a button press is noted in this tick's row
    real_tick(self, dt);
    if (live) observe_voice();
    if (live) stream_order::observe(false);
    if (live && pilot) {
        if (at<Obj*>(g_pc,o.pawn) != g_pawn) finish(82);
        sample(Step{"route",std::to_string(pilot->line())},g_frame,dt);
    } else if (live && at<Obj*>(g_pc, o.pawn) == g_pawn) after_tick(dt);
    if (!g_watch.empty()) watch();
}

bool load_tape(const wchar_t* path) {
    FILE* f = _wfopen(path, L"r");
    if (!f) return false;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char op[32] = "", label[64] = "";
        int used = 0;
        if (line[0] == '#' || sscanf(line, "%31s %63s%n", op, label, &used) < 1) continue;
        Step s;
        s.op = op; s.label = label;
        const char* p = line + used;
        for (int more; s.n < 12 && sscanf(p, "%f%n", &s.v[s.n], &more) == 1; p += more) ++s.n;
        g_tape.push_back(s);
    }
    fclose(f);
    return !g_tape.empty();
}

// Retail appInit (0x010eb300) discards the user's command line: it copies
// either "-nostartupmovies" or "" into appCmdLine through this import. Hand
// it ours instead, so the engine's own switches work.
constexpr uint32_t kCmdLine = 0x0200e460, kWcscpySlot = 0x01a8b858;
std::wstring g_cmdline;
using CopyFn = int(__cdecl*)(wchar_t*, size_t, const wchar_t*);
CopyFn real_copy;
int __cdecl copy_cmdline(wchar_t* to, size_t size, const wchar_t* from) {
    if (uint32_t(to) == kCmdLine) {
        logf("appCmdLine '%ls' -> '%ls'", from, g_cmdline.c_str());
        from = g_cmdline.c_str();
    }
    return real_copy(to, size, from);
}

LONG CALLBACK on_exception(EXCEPTION_POINTERS* e) {
    static LONG seen;
    const auto& r = *e->ExceptionRecord;
    const auto& c = *e->ContextRecord;
    if (r.ExceptionCode >= 0x80000000u && r.ExceptionCode != 0xe06d7363 && InterlockedIncrement(&seen) <= 20)
        logf("exception %08lx at %08lx info %08lx %08lx eax %08lx ecx %08lx esp %08lx", r.ExceptionCode, DWORD(r.ExceptionAddress),
             DWORD(r.NumberParameters > 0 ? r.ExceptionInformation[0] : 0), DWORD(r.NumberParameters > 1 ? r.ExceptionInformation[1] : 0), c.Eax, c.Ecx, c.Esp);
    return EXCEPTION_CONTINUE_SEARCH;
}

bool start() {
    g_log = _wfsopen(env(L"ORACLE_LOG").c_str(), L"w", _SH_DENYNO);
    if (!g_log || !install_guard() || !install_window_guard()) return false;
    const auto start = env(L"ORACLE_ROUTE");
    if (!start.empty()) {
        try {
            std::ifstream file(env(L"ORACLE_TAPE").c_str());
            std::string point;
            for (auto c : start) point.push_back(char(c));
            auto path = route::read(file);
            pilot = std::make_unique<route::Player>(path,60,point);
            route_table = _wfsopen((env(L"ORACLE_TRACE")+L".tsv").c_str(),L"w",_SH_DENYNO);
            report = std::make_unique<route::Report>(route_table,60,path,point);
            report->handled_actions = report->scripts = report->natives = report->actions = report->streaming = -1;
        } catch (const std::exception& e) { logf("route: %s",e.what()); return false; }
    } else if (!load_tape(env(L"ORACLE_TAPE").c_str())) return logf("REFUSED: no tape"), false;
    char dir[1024] = ""; GetEnvironmentVariableA("ORACLE_SHOTS", dir, 1024); g_shot_dir = std::string(dir) + "/";
    g_trace = _wfsopen(env(L"ORACLE_TRACE").c_str(), L"w", _SH_DENYNO);
    if (!g_trace) return false;
    fputs("label,tick,frame,dt,loc_x,loc_y,loc_z,vel_x,vel_y,vel_z,acc_x,acc_y,acc_z,rot_pitch,rot_yaw,rot_roll,view_yaw,physics,move_state,"
          "floor_x,floor_y,floor_z,base,input_forward,input_strafe,ground_speed,n_perform,n_walk,n_fall,n_step,step_dz,physics_dt,pre_x,pre_y,pre_z,post_y,post_z,events,just_teleported,force_floor,evade_timer,enter_falling,slide_rate,slide_count,rel_x,rel_y,rel_z,health,view_pitch,fov\n", g_trace);
    AddVectoredExceptionHandler(1, on_exception);
    poke(0x01a8bbe4, reinterpret_cast<void*>(pad_state));
    poke(0x01a8bbe0, reinterpret_cast<void*>(pad_rumble));
    g_cmdline = env(L"ORACLE_CMDLINE");
    if (g_cmdline.find(L"-WINDOWED") == std::wstring::npos) return logf("REFUSED: command line is not windowed"), false;
    real_copy = *reinterpret_cast<CopyFn*>(kWcscpySlot);
    if (!poke(kWcscpySlot, reinterpret_cast<void*>(copy_cmdline))) return false;
    real_tick = *reinterpret_cast<TickFn*>(kEngineTickSlot);
    if (uint32_t(real_tick) != 0x011c8150) return logf("REFUSED: unexpected exe, tick slot %p", real_tick), false;
    return poke(kEngineTickSlot, reinterpret_cast<void*>(on_tick));
}
}  // namespace
}  // namespace oracle

BOOL WINAPI DllMain(HINSTANCE, DWORD why, LPVOID) {
    if (why == DLL_THREAD_ATTACH) oracle::watch_windows();
    return why != DLL_PROCESS_ATTACH || oracle::start();
}
