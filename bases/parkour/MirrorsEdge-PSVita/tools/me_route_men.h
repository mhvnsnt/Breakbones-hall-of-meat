// ME_ROUTE_MEN=file: each policeman at the end of each tick, one row: frame, order of birth, name, hidden, place,
// speed, ammunition of his weapon, health. Then the player as man -1: the name is that of the last man who hit her,
// and the ammunition is -1. tools/men_compare.py reads two of these files.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>

#include "core/names.h"
#include "core/player.h"
#include "core/world.h"

namespace amr {
class RouteMen {
public:
    RouteMen() {
        const char* path = std::getenv("ME_ROUTE_MEN");
        if (!path) return;
        out_.reset(std::fopen(path, "w"));
        if (!out_) throw std::runtime_error(std::string("cannot write ") + path);
        std::fprintf(out_.get(), "frame\tman\tname\thidden\tx\ty\tz\tspeed\tammo\thealth\tmove\n");
    }

    void after(World& w, int frame) {
        if (!out_) return;
        auto* type = w.linker().find_class("TdGame.TdBotPawn");
        for (auto* pawn : w.actors()) {
            if (!pawn || !w.is_live(pawn) || !pawn->is_a(type)) continue;
            const auto [man, born] = men_.try_emplace(pawn, count_);
            count_ += born;
            const auto at = w.get_vec(pawn, "Location"), v = w.get_vec(pawn, "Velocity");
            auto* weapon = w.get_object(pawn, "Weapon");
            std::fprintf(out_.get(), "%d\t%d\t%s\t%d\t%.3f\t%.3f\t%.3f\t%.1f\t%d\t%d\t%d\n", frame, man->second,
                         names().str(pawn->name).c_str(), int(w.get_bool(pawn, "bHidden")), double(at.x), double(at.y),
                         double(at.z), double(std::hypot(v.x, v.y)), number(w, weapon, "AmmoCount"),
                         number(w, pawn, "Health"), int(w.get_byte(pawn, "MovementState")));
        }
        auto* player = w.local_player() ? w.get_object(w.local_player()->controller(), "Pawn") : nullptr;
        if (!player || !w.is_live(player)) return;
        const auto at = w.get_vec(player, "Location"), v = w.get_vec(player, "Velocity");
        auto* by = w.get_object(player, "LastHitBy");
        auto* body = by ? w.get_object(by, "Pawn") : nullptr;
        std::fprintf(out_.get(), "%d\t-1\t%s\t0\t%.3f\t%.3f\t%.3f\t%.1f\t-1\t%d\t%d\n", frame,
                     body ? names().str(body->name).c_str() : "none", double(at.x), double(at.y), double(at.z),
                     double(std::hypot(v.x, v.y)), number(w, player, "Health") - lost_, int(w.get_byte(player, "MovementState")));
        // ME_ROUTE_HEAL=1: she never dies, and the column counts all that she lost.
        static const bool heals = std::getenv("ME_ROUTE_HEAL") != nullptr;
        const auto* p = heals ? w.prop_of(player, "Health") : nullptr;
        const int32_t now = number(w, player, "Health"), full = 100;
        if (!p || p->pk != PropKind::Int || now <= 0 || now >= full) return;
        lost_ += full - now;
        std::memcpy(player->props + p->offset, &full, sizeof full);
    }

private:
    static int number(World& w, Object* o, const char* name) {
        const auto* p = o && o->props ? w.prop_of(o, name) : nullptr;
        int32_t value = -1;
        if (p && p->pk == PropKind::Int) std::memcpy(&value, o->props + p->offset, sizeof value);
        return value;
    }
    struct Close { void operator()(FILE* f) const { if (f) std::fclose(f); } };
    std::unique_ptr<FILE, Close> out_;
    std::map<const Object*, int> men_;
    int count_ = 0, lost_ = 0;
};
}  // namespace amr
