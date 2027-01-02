// ME_ROUTE_BREAK="d2350,r2400": the player dies (d) or starts again from the last checkpoint (r) before that tick,
// whatever the script allows. TABLE.world then holds two pictures of the world, for tools/world_after_break.py:
// "respawn" in the first tick of the new pawn, and "free" in the tick after a script that held her lets her go.
// "h0" breaks nothing. With any of them stderr names each tick in which a script begins or ends to hold her, or to
// forbid the restart, and each new checkpoint: the moments worth a break.
#pragma once
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "../src/core/me_sp01.h"
#include "../src/core/names.h"
#include "../src/core/player.h"
#include "../src/core/world.h"

namespace amr {
class RouteBreak {
public:
    explicit RouteBreak(const std::string& table) {
        const char* p = std::getenv("ME_ROUTE_BREAK");
        if (!p) return;
        int tick = 0, read = 0;
        char how = 0;
        for (; std::sscanf(p, "%c%d%n", &how, &tick, &read) == 2; p += read + 1) {
            if (how != 'd' && how != 'r' && how != 'h') throw std::runtime_error("ME_ROUTE_BREAK is d or r and a tick, with commas");
            breaks_.push_back({how == 'h' ? -1 : tick, how == 'd'});
            if (!p[read]) break;
        }
        if (breaks_.empty()) throw std::runtime_error("ME_ROUTE_BREAK is d or r and a tick, with commas");
        out_.reset(std::fopen((table + ".world").c_str(), "w"));
        if (!out_) throw std::runtime_error("cannot write " + table + ".world");
    }
    void before(World& w, sp01::Session& story, int frame) {
        for (const auto& b : breaks_) {
            if (b.tick != frame) continue;
            auto* pawn = player(w);
            if (!pawn) throw std::runtime_error("ME_ROUTE_BREAK: there is no player in tick " + std::to_string(frame));
            std::fprintf(stderr, "break frame=%d %s checkpoint=%s held=%d\n", frame, b.death ? "death" : "restart",
                         story.active_checkpoint().c_str(), int(held(w, pawn)));
            victim_ = pawn;
            waits_ = true;
            if (!(b.death ? w.event(pawn, "Suicide") : story.reload_last_checkpoint()))
                throw std::runtime_error("ME_ROUTE_BREAK: the game refused it in tick " + std::to_string(frame));
        }
    }
    void after(World& w, sp01::Session& story, int frame) {
        if (breaks_.empty()) return;
        auto* pawn = player(w);
        if (pawn) {
            const std::string now = "held=" + std::to_string(int(held(w, pawn))) + " forbidden=" +
                std::to_string(int(w.get_bool(w.local_player()->controller(), "bDisableLoadFromLastCheckpoint"))) +
                " checkpoint=" + story.active_checkpoint();
            if (now != said_) std::fprintf(stderr, "moment frame=%d %s\n", frame, now.c_str());
            said_ = now;
        }
        if (waits_ && pawn && pawn != victim_) {
            waits_ = false;
            free_wanted_ = true;
            was_held_ = held(w, pawn);
            write(w, story, pawn, frame, "respawn");
        } else if (!waits_ && free_wanted_ && pawn) {
            const bool now = held(w, pawn);
            if (was_held_ && !now) {
                free_wanted_ = false;
                write(w, story, pawn, frame, "free");
            }
            was_held_ = now;
        }
    }

private:
    struct Break { int tick; bool death; };
    struct Close { void operator()(std::FILE* f) const { std::fclose(f); } };
    static Object* player(World& w) {
        const auto* player = w.local_player();
        auto* pawn = player && player->controller() ? w.get_object(player->controller(), "Pawn") : nullptr;
        return pawn && w.is_live(pawn) ? pawn : nullptr;
    }
    static bool held(World& w, Object* pawn) { return !w.get_bool(pawn, "bAllowMoveChange"); }
    void write(World& w, sp01::Session& story, Object* pawn, int frame, const char* moment) {
        auto* pc = w.local_player()->controller();
        auto* weapon = w.get_object(pawn, "Weapon");
        std::fprintf(out_.get(), "%d %s player checkpoint=%s health=%d weapon=%s move_change=%d restart_forbidden=%d\n", frame, moment,
                     story.active_checkpoint().c_str(), apt::property(pawn, "Health").as<int>(PropKind::Int),
                     weapon ? names().str(weapon->cls->name).c_str() : "-", int(!held(w, pawn)),
                     int(w.get_bool(pc, "bDisableLoadFromLastCheckpoint")));
        for (const auto& level : story.streaming->state().levels())
            if (level.visible) std::fprintf(out_.get(), "%d %s level %s\n", frame, moment, level.name.c_str());
        for (Object* a : w.actors()) {
            if (!a || !w.is_live(a)) continue;
            const Vec3 at = w.get_vec(a, "Location");
            const Rot3 turn = w.get_rot(a, "Rotation");
            std::fprintf(out_.get(), "%d %s actor %s hidden=%d collide=%d block=%d at=%.0f,%.0f,%.0f turn=%d,%d,%d\n", frame, moment,
                         a->path().c_str(), int(w.get_bool(a, "bHidden")), int(w.get_bool(a, "bCollideActors")),
                         int(w.get_bool(a, "bBlockActors")), at.x, at.y, at.z, turn.pitch, turn.yaw, turn.roll);
        }
        std::fflush(out_.get());
    }
    std::vector<Break> breaks_;
    std::unique_ptr<std::FILE, Close> out_;
    std::string said_;
    Object* victim_ = nullptr;
    bool waits_ = false, free_wanted_ = false, was_held_ = false;
};
}  // namespace amr
