#pragma once
#include "core/particle_source.h"
#include "automation/report.h"
#include "automation/stream_watch.h"
#include "core/actor_collision.h"
#include "core/crowd.h"
#include "core/engine_clock.h"
#include "core/kismet.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#ifdef ME_VITA
#include <malloc.h>
#include <psp2/kernel/sysmem.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#else
#include <unistd.h>
#endif
#include "core/me_campaign.h"
#include "core/me_menus.h"
#include "core/me_parkour.h"
#include "core/me_trace.h"
#include "core/player.h"
#include "core/me_world.h"
#include "vita/heap_log.h"
#include "vita/me_sp01_vita.h"

namespace amr::vita {
// The game's own test, the one that its skip button does first.
inline bool film_to_skip(World& w, Object* pc) {
    bool found = false;
    if (w.get_bool(pc,"bCinematicMode"))
        w.event_parms(pc,"CheckCutsceneSkippable",{},[&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) found = bool_get(fn->return_prop,parms+fn->return_prop->offset);
        });
    return found;
}

// With the menus of the PC our HUD does not say that a chapter is over: its scripts ask for the map of the next chapter.
inline bool chapter_over(World& w, const MeMenuOrder& order) {
    const auto* chapter = order ? campaign::chapter_for_map(w.world_info()->package->name()) : nullptr;
    return chapter && order.map == NameTable::lower(chapter->completion.map);
}

// The eye, the scope and the target of the step "shoot". The target is named as Package.Object.
inline void aim_at(Sp01VitaSession& game, const route::Step& step, route::View& v) {
    auto& w = game.story().scene.world;
    PlayerCameraPOV pov;
    std::string why;
    if (!game.player_view(pov,why)) return;
    v.eye_x = pov.location.x, v.eye_y = pov.location.y, v.eye_z = pov.location.z;
    v.zoomed = pov.zoom() < .9f;
    const auto dot = step.name.find('.');
    if (dot == std::string::npos) return;
    const auto package = step.name.substr(0,dot), name = step.name.substr(dot+1);
    for (auto* a : w.actors()) {
        if (!a || !w.is_live(a) || !a->package || a->package->name() != package || names().str(a->name) != name) continue;
        const auto shape = actor_shape(w,a);  // a brush can lie far from its pivot
        const auto at = shape.valid() ? shape.location : w.get_vec(a,"Location");
        v.aims = true;
        v.aim_x = at.x, v.aim_y = at.y, v.aim_z = at.z;
        return;
    }
}

inline route::View observe(Sp01VitaSession& game, bool film = false, bool foe = false, const route::Step* target = nullptr) {
    auto& w = game.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    const bool live = pawn && w.is_live(pawn);
    const auto p = live ? w.get_vec(pawn,"Location") : Vec3{};
    const auto view = w.get_rot(pc,"Rotation");
    const int move = live ? w.get_byte(pawn,"MovementState") : 0;
    float lean = 0;
    if (move == 29)
        if (auto* beam = me_move_at(w,pawn,uint8_t(move))) lean = w.get_float(beam,"BalanceFactor");
    route::View v{p.x,p.y,p.z,view.yaw,move,
            !live || apt::property(pawn,"Health").as<int>(PropKind::Int) <= 0,game.story().active_checkpoint(),
            view.pitch,film && film_to_skip(w,pc),
            game.hud() && game.hud()->state().menu == MeHudMenu::Complete,lean};
    if (auto* base = live ? w.get_object(pawn,"Base") : nullptr; base && apt::is_a(base,"InterpActor")) {
        const auto at = w.get_vec(base,"Location");
        v.mover = base;
        v.base_x = at.x;
        v.base_y = at.y;
        v.base_z = at.z;
        v.base_yaw = w.get_rot(base,"Rotation").yaw;
    }
    if (move == 60)
        if (auto* bar = me_move_at(w,pawn,uint8_t(move))) v.swing = w.get_float(bar,"SwingAngle");
    v.completed = game.story().level_completed() != nullptr;
    if (target && live) aim_at(game,*target,v);
    if (foe && live) {
        v.armed = w.get_object(pawn,"Weapon");
        v.disarm = game.hud() && game.hud()->state().disarm_window;
        float nearest = 0;
        for (auto* a : w.actors()) {
            if (!w.is_live(a) || !apt::is_a(a,"TdBotPawn") || !w.get_object(a,"Weapon") ||
                apt::property(a,"Health").as<int>(PropKind::Int) <= 0) continue;
            auto at = w.get_vec(a,"Location");
            const float dx = at.x-p.x, dy = at.y-p.y, dz = at.z-p.z;
            float far = dx*dx+dy*dy+dz*dz;
            if (target && target->op == "gun") {  // the one in clear sight in front of her, nearest to the middle of the view
                SweepHit wall;
                const auto hidden = [&] { return me_trace::world_ray(pawn,{v.eye_x,v.eye_y,v.eye_z},at,0xa2286,wall) && wall.actor != a; };
                if (far > target->radius*target->radius) continue;
                if (hidden()) {  // his head, over the edge that he stands behind
                    at.z += 60;
                    if (hidden()) continue;
                }
                far = std::abs(std::remainder(std::atan2(dy,dx) - float(v.yaw)*6.283185307f/65536.f, 6.283185307f));
                if (far > 1.2f) continue;
            }
            if (v.foe && far >= nearest) continue;
            v.foe = true;
            nearest = far;
            v.foe_x = at.x;
            v.foe_y = at.y;
            v.foe_z = at.z;
            v.foe_move = w.get_byte(a,"MovementState");
        }
        // A jump aside takes her 180 to 290 units.
        const float far = std::hypot(v.foe_x-p.x,v.foe_y-p.y);
        if (v.foe && move == 1 && v.foe_move == 17 && far > 1 && far < 300) {
            const Vec3 right{-(v.foe_y-p.y)/far,(v.foe_x-p.x)/far,0};
            const auto floor = [&](float side) {
                for (const float reach : {150.f, 280.f}) {
                    const float x = p.x+right.x*side*reach, y = p.y+right.y*side*reach;
                    SweepHit hit;
                    if (!me_trace::movement_hit(w,pawn,{x,y,p.z+30},{x,y,p.z-120},{34,34,86},0x20df,hit,true,true)) return false;
                }
                return true;
            };
            v.left = floor(-1);
            v.right = floor(1);
        }
    }
    return v;
}

// The console marks the enemies that it draws. Their list in the controller, and so every melee
// target, comes from that mark. A player without a picture marks those inside the view instead.
inline void see_enemies(Sp01VitaSession& game) {
    auto& w = game.story().scene.world;
    PlayerCameraPOV pov;
    std::string why;
    if (!game.player_view(pov,why)) return;
    constexpr float unit = .00009587379924f;
    const float half = pov.fov * .008726646f, yaw = pov.rotation.yaw * unit;
    for (auto* a : w.actors()) {
        if (!w.is_live(a) || !apt::is_a(a,"TdBotPawn")) continue;
        const auto at = w.get_vec(a,"Location");
        const float dx = at.x-pov.location.x, dy = at.y-pov.location.y;
        if (dx*dx+dy*dy > 300*300 && std::fabs(std::remainder(std::atan2(dy,dx)-yaw,6.283185307f)) > half) continue;
        w.set_float(a,"LastRenderTime",float(w.time()));
    }
    // The disarm window opens only on a target of the HUD, which the console sets as it draws.
    if (auto* hud = game.hud()) hud->set_enemy_targeted(game.story().hud_telemetry().enemy_targeted);
}

inline PadSample controls(route::Pad p) {
    PadSample pad{};
    pad.dt = 1.f/30;
    pad.lx = p.lx;
    pad.ly = p.ly;
    pad.rx = p.rx;
    pad.ry = p.ry;
    for (const auto key : {p.key,p.also}) switch (key) {
        case route::Key::Jump: pad.buttons |= MeL1; break;
        case route::Key::Slide: pad.buttons |= MeL2; break;
        case route::Key::Use: pad.buttons |= MeCross; break;
        case route::Key::Attack: pad.buttons |= MeSquare; break;
        case route::Key::Turn: pad.buttons |= MeR1; break;
        case route::Key::React: pad.buttons |= MeR2; break;
        case route::Key::Weapon: pad.buttons |= MeTriangle; break;
        case route::Key::Zoom: pad.buttons |= MeUp; break;
        case route::Key::Skip: case route::Key::None: break;
    }
    return pad;
}
// The recorder of the PC sends the pad of a route through the PC bindings, which cut 30% of each axis on its own. The
// port cuts 15% of the length of the stick (me_stick), so the same route walks another line. This writes the values of
// the PC back through the cut of the port: the script then gets what it gets on the PC. A corner of the stick that looks is
// the one difference left, because the port keeps that pair inside the unit circle.
inline void stick_as_on_pc(PadSample& pad) {
    const auto pair = [](int& bx, int& by, bool walks) {
        const auto cut = [](int v) {
            const float raw = float(v-128)/128.f, size = std::abs(raw);  // the recorder: both ends of a stick are 128 steps away
            return size <= .3f ? 0.f : std::copysign((size-.3f)/.7f,raw);
        };
        const auto byte = [](float v) { return 128+int(std::lround((v < 0.f ? 128.f : 127.f)*v)); };
        const float x = cut(bx), y = cut(by), length = std::sqrt(x*x+y*y);
        const float scale = length > 1.f && walks ? 1.f : length > 0.f ? (.15f+.85f*std::min(length,1.f))/length : 0.f;
        bx = byte(x*scale);
        by = byte(y*scale);
    };
    pair(pad.lx,pad.ly,true);
    pair(pad.rx,pad.ry,false);
}
// SELECT is not part of a gameplay sample. The game answers to its release (me_pad.h).
class SkipButton {
    bool held = false;
public:
    template<class Session>
    void update(Session& game, route::Key key) {
        if (released(key)) game.press_hud(MeHudKey::Select);
    }
    bool released(route::Key key) {
        const bool down = key == route::Key::Skip;
        return std::exchange(held,down) && !down;
    }
};
// Session invokes this observer after its own checkpoint and HUD handlers.
// Credit only the calls that have a dispatch path in this live session.
// Keep the original Kismet stops intact for diagnostics.
using ActionTrace = void (*)(const route::Report&,Sp01VitaSession&,Object*,int);
inline void watch_actions(route::Report& r, Sp01VitaSession& game, ActionTrace trace = nullptr,
                          StreamWatch* watch = nullptr) {
    game.story().set_action_observer([&r,&game,trace,watch](Object* op, int pin) {
        if (watch) watch->action(game, op, pin);
        auto& world = game.story().scene.world;
        const auto cls = op->cls->path();
        if (trace) trace(r,game,op,pin);
        if ((cls == "TdGame.SeqAct_TdCheckpoint" && op->package == world.world_info()->package) ||
            (cls == "TdGame.SeqAct_TdLevelCompleted" && pin == 0 && op->package == world.world_info()->package) ||
            ((cls == "TdGame.SeqAct_TdDisablePlayerInput" || cls == "TdGame.SeqAct_TdEnablePlayerInput") &&
             game.story().hud() && op->props) ||
            (cls == "TdGame.SeqAct_TdAIPlayAnimation" &&
             (apt::is_a(op,"SeqAct_Latent") || world.get_bool(op,"bLatentExecution"))))
            ++r.dispatched[cls];
    });
}

// A door can open and close between rows. Follow only indexed movers on
// ordinary ticks. Use their paths for the report, but avoid reconstructing
// a path or inspecting a mesh while a mover stays at its previous pose.
struct MeReport : route::Report {
    using route::Report::Report;
    struct Sample {
        const Object* identity;
        Pose pose;
    };
    std::vector<Sample> samples;

    void movers(World& w, bool emit) {
        size_t index = 0;
        for (const char* path : {"Engine.InterpActor","TdGame.TdDoor"}) {
            const auto* cls = w.linker().find_class(path);
            if (!cls) continue;
            size_t cursor = 0;
            while (auto* a = w.next_actor_of_class(cls,&cursor)) {
                if (!w.is_live(a)) continue;
                const auto p = w.get_vec(a,"Location");
                const auto q = w.get_rot(a,"Rotation");
                const Pose pose{p.x,p.y,p.z,float(q.pitch),float(q.yaw),float(q.roll)};
                // Slots can change during streaming. Never dereference a cached identity.
                if (index == samples.size()) samples.push_back({});
                auto& prior = samples[index++];
                if (!emit && prior.identity == a && prior.pose == pose) continue;
                prior = {a,pose};
                const auto name = a->path();
                // Establish the baseline on a report row, after streaming has
                // placed newly arrived actors. Ignore their setup transforms.
                if (moved.count(name) || (!emit && !initial.count(name))) continue;
                auto* component = apt::property(a,"StaticMeshComponent").object();
                auto* mesh = apt::property(component,"StaticMesh").object();
                track(name,name + (mesh ? mesh->path() : ""),pose);
            }
        }
        samples.resize(index);
    }
};

inline void census(route::Report& r, World& w) {
    r.actors = r.enemies = r.scripts = r.actions = 0;
    for (auto* a : w.actors()) {
        if (!w.is_live(a)) continue;
        ++r.actors;
        if (apt::is_a(a,"TdBotPawn") && apt::property(a,"Health").as<int>(PropKind::Int)>0) ++r.enemies;
    }
    for (const auto& e : w.event_errors()) r.scripts += e.second;
    r.natives = int(w.vm().missing_natives().size());
    r.crowd(crowd_on);
    if (w.kismet()) r.action_counts(w.kismet()->stops());
#ifdef ME_VITA
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    if (sceKernelGetFreeMemorySize(&mem) == 0) r.cdram = mem.size_cdram;
    if (heap_log) r.memory = r.heap = logged_heap().used;
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        r.memory = info.resident_size;
#else
    std::ifstream status("/proc/self/statm");
    long long pages;
    long long total;
    if (status >> total >> pages) r.memory = pages * sysconf(_SC_PAGESIZE);
#endif
}

inline void census(route::Report& r, Sp01VitaSession& game) {
    census(r,game.story().scene.world);
    const auto& stats = game.story().streaming->stats();
    r.streaming = stats.failed + stats.tags_failed;
}

// The tutorial has one zone.
inline void census(route::Report& r, MeWorld& game) { census(r,game.world); }
inline World& route_world(MeWorld& game) { return game.world; }
inline World& route_world(Sp01VitaSession& game) { return game.story().scene.world; }
inline int route_zone(MeWorld&) { return 0; }
inline int route_zone(Sp01VitaSession& game) { return game.active_zone_index(); }

template<class Session>
void record(MeReport& r, Session& game, const route::View& v, const route::Player& p, bool timed = false) {
    const bool emit = r.begin_frame(v,route_zone(game),p.done() || timed);
#ifdef ME_VITA
    const auto start = engine_clock_us();
#endif
    r.movers(route_world(game),emit);
    if (emit) {
        census(r,game);
#ifdef ME_VITA
        r.count_ms = float(engine_clock_us() - start) / 1000;
#endif
        r.row(v,p,p.done() || timed,timed);
    }
    ++r.frame;
}
} // namespace amr::vita
