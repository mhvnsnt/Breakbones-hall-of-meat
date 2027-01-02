#pragma once

#include "automation/route.h"
#include "core/particle_source.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "core/player.h"
#include "vita/me_sp01_vita.h"
#include <cstdio>
#include <fstream>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif

namespace amr::vita {

// clear:X,Y,Z,R,S: no train or car is within R of the point, or will be in the next S seconds. A person looks and listens.
inline bool clear_of_traffic(World& w, const std::string& name) {
    const route::Crossing crossing(name);
    auto* mover = w.linker().find_class("Engine.InterpActor");
    if (!mover) return true;
    for (size_t next = 0; auto* actor = w.next_actor_of_class(mover,&next);) {
        const auto v = w.get_vec(actor,"Velocity"), p = w.get_vec(actor,"Location");
        if (crossing.blocked(p.x,p.y,p.z,v.x,v.y,v.z)) return false;
    }
    return true;
}

// Read-only QA markers. The route file identifies authored actions, never
// drives a pin or changes which actor gets loaded.
struct StreamWatch {
    struct Marker { std::string package; int index; std::string key; };
    std::vector<Marker> markers;
    std::string destination;
    uint64_t ride = 0, landing = 0, loaded = 0, signal = 0, exit = 0, request = 0;
    FILE* log = nullptr;

    static uint64_t clock(World& w) {
#ifdef __vita__
        return sceKernelGetProcessTimeWide();
#else
        return uint64_t(w.frame())*1000000/30;
#endif
    }

    void open(const char* path, FILE* out, Sp01VitaSession& game) {
        if (!path) return;
        log = out;
        std::ifstream input(path);
        Marker m;
        while (input >> m.package >> m.index >> m.key) {
            if (m.key == "destination") destination = m.package;
            else markers.push_back(m);
        }
        if (destination.empty()) return;
        game.set_stream_observer([this,&game](const StreamingEvent& e) {
            if (!exit || !e.visible || e.package != destination) return;
            auto& w = game.story().scene.world;
            const auto t = clock(w);
            std::fprintf(log, "stream_exit_ready world=%d level=%s from_touch_ms=%.3f from_request_ms=%.3f\n",
                         w.frame(), destination.c_str(), (t-exit)/1000., request ? (t-request)/1000. : -1.);
            exit = request = 0;
        });
    }

    // Interps bypass the queued action observer. Sample their actual plays
    // without holding any object across an unload or Continue.
    route::Pad drive(Sp01VitaSession& game, route::Player& player, const route::View& v) {
        auto& w = game.story().scene.world;
        auto& lk = w.linker();
        if (log && !upper && player.step() && player.step()->op == "check") {
            for (const auto& m : markers)
                if (m.key == "upper_floor" && player.step()->name == m.package && v.z >= m.index) {
                    upper = clock(w);
                    std::fprintf(log,"stream_lift_wait_begin name=%s world=%d us=%llu z=%.1f\n",
                                 m.package.c_str(),w.frame(),(unsigned long long)upper,v.z);
                }
        }
        if (log && !done && w.kismet() && w.kismet()->matinee()) {
            for (const auto& m : markers) {
                if (m.key != "ride" && m.key != "door") continue;
                if ((m.key == "ride") == bool(ride)) continue;
                const auto& packages = lk.packages();
                for (size_t i = 0; i < packages.size(); ++i) {
                    if (!packages[i] || packages[i]->name() != m.package) continue;
                    const auto& objects = lk.package_exports(i);
                    if (m.index <= 0 || size_t(m.index) > objects.size()) continue;
                    auto* op = objects[m.index-1];
                    if (op && w.kismet()->matinee()->wants_update(op)) {
                        action(game, op, 0);
                        if (m.key == "door" && !ride) done = true;
                    }
                    break;
                }
            }
        }
        auto ready = [&](const std::string& name) {
            if (name == "door") return done;
            if (name.rfind("clear:",0) == 0) return clear_of_traffic(w,name);
            if (name == "open_x") {
                for (const auto& m : markers) if (m.key == name) {
                    auto* a = lk.find(m.package);
                    return a && w.is_live(a) && w.get_vec(a, "Location").x <= m.index;
                }
            }
            return game.story().streaming->level_visible(name);
        };
        auto pad = player.tick(v, ready);
        if (!log) return pad;
        const auto* step = player.done() ? nullptr : player.step();
        const bool waiting = step && (step->op == "until" || step->op == "check" || step->op == "wait" ||
                                      step->op == "barge" || step->seconds == 60);
        if (upper && !left && step && step->op == "enter") {
            left = clock(w);
            std::fprintf(log,"stream_lift_wait_end world=%d us=%llu ms=%.3f z=%.1f\n",w.frame(),
                         (unsigned long long)left,(left-upper)/1000.,v.z);
        }
        if (waiting && step == current && !(w.frame()%30) && step->seconds == 60) {
            for (auto* a : w.actors()) {
                if (!w.is_live(a) || !apt::is_a(a,"TdBotPawn")) continue;
                const auto p = w.get_vec(a, "Location");
                if (std::abs(p.x-v.x)<180 && std::abs(p.y-v.y)<180 && std::abs(p.z-v.z)<120)
                    std::fprintf(log,"route_bot world=%d line=%d xyz=%.1f,%.1f,%.1f\n",
                                 w.frame(), step->line, p.x, p.y, p.z);
            }
        }
        if (current && current != step) {
            const auto t = clock(w);
            std::fprintf(log, "route_wait line=%d op=%s name=%s start=%d end=%d ms=%.3f xyz=%.1f,%.1f,%.1f "
                         "us=%llu result=%s\n",current->line,current->op.c_str(),current->name.c_str(),first,w.frame(),
                         (t-began)/1000.,v.x,v.y,v.z,(unsigned long long)t,player.failure.empty() ? "ended" : "failed");
            current = nullptr;
        }
        if (!current && waiting) {
            current = step;
            began = clock(w);
            first = w.frame();
            std::fprintf(log,"route_wait_begin line=%d world=%d us=%llu xyz=%.1f,%.1f,%.1f\n",
                         step->line,first,(unsigned long long)began,v.x,v.y,v.z);
        }
        return pad;
    }

    void action(Sp01VitaSession& game, Object* op, int pin) {
        if (!op || !op->package) return;
        for (const auto& m : markers) {
            if (m.index != op->export_index+1 || m.package != op->package->name()) continue;
            auto& w = game.story().scene.world;
            const auto t = clock(w);
            auto* pc = w.local_player() ? w.local_player()->controller() : nullptr;
            auto* pawn = pc ? w.get_object(pc, "Pawn") : nullptr;
            const auto pos = pawn ? w.get_vec(pawn, "Location") : Vec3{};
            std::fprintf(log, "stream_marker world=%d action=%s pin=%d us=%llu xyz=%.1f,%.1f,%.1f\n",
                         w.frame(), m.key.c_str(), pin, (unsigned long long)t, pos.x, pos.y, pos.z);
            if (m.key == "ride" && pin == 0) {
                ride = t;
                joined_early = false;
                landing = loaded = signal = 0;
            } else if (m.key == "loaded") loaded = t;
            else if (m.key == "signal") signal = t;
            else if (m.key == "join" && ride && !signal && !landing) landing = t;
            else if (m.key == "join" && ride && signal && !landing) {
                // A fast load can supply the first impulse before the lift arrives.
                if (joined_early) landing = t;
                joined_early = !joined_early;
            } else if (m.key == "door" && pin == 0 && ride && landing) {
                std::fprintf(log, "stream_door world=%d ride_ms=%.3f wait_ms=%.3f wait_levels_ms=%.3f "
                             "wait_signal_ms=%.3f\n", w.frame(), (landing-ride)/1000., (t-landing)/1000.,
                             loaded > landing ? (loaded-landing)/1000. : 0.,
                             signal > landing ? (signal-landing)/1000. : 0.);
                ride = 0;
            } else if (m.key == "exit") {
                exit = t;
                request = 0;
                std::fprintf(log, "stream_exit world=%d level=%s missing=%d\n", w.frame(), destination.c_str(),
                             int(!game.story().streaming->level_visible(destination)));
            } else if (m.key == "request") request = t;
        }
    }

private:
    const route::Step* current = nullptr;
    int first = 0;
    uint64_t began = 0, upper = 0, left = 0;
    bool joined_early = false, done = false;
};

} // namespace amr::vita
