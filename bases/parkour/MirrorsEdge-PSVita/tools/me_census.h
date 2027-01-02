// Our half of the table that tools/pc_oracle/census.inl writes for the PC game: every actor near the
// player, every few ticks, in the same columns.
//   T  tick frame time player_x player_y player_z view_pitch view_yaw
//   A  tick id class name hidden drawn physics x y z pitch yaw roll vx vy vz animation state target
//   S  tick class name rounds      rounds that left the weapon of an actor since the last row (ours only)
//   H  tick time health class name the health of the player each time it falls, and who hit; the first row of
//                                  the table holds the health at the start (ours only)
// `id` stays with an actor for its life. `drawn` is always -1: this host has no renderer.
#pragma once
#include <cstdio>
#include <map>
#include <memory>
#include <string>

#include "core/animtree.h"
#include "core/particle_source.h"
#include "core/world.h"

namespace amr {
class Census {
public:
    Census(const std::string& path, int every, float reach) : out_(std::fopen(path.c_str(), "w"), std::fclose), every_(every), reach_(reach) {
        if (!out_) throw std::runtime_error("cannot write " + path);
    }

    void observe(World& w, Object* pawn, const Rot3& view) {
        const int tick = tick_++;
        if (!pawn) return;
        hit(w, pawn, tick);
        if (tick % every_) return;
        if (!tick) std::fprintf(out_.get(), "S\t0\t-\t-\t0\n");  // this table counts rounds
        const Vec3 eye = w.get_vec(pawn, "Location");
        std::fprintf(out_.get(), "T\t%d\t%d\t%.3f\t%.1f\t%.1f\t%.1f\t%d\t%d\n", tick, w.frame(), w.time(), eye.x, eye.y, eye.z, view.pitch & 0xffff, view.yaw & 0xffff);
        for (Object* a : w.actors()) {
            if (!a || !a->cls || !wanted(a) || w.get_bool(a, "bDeleteMe")) continue;
            const Vec3 p = w.get_vec(a, "Location"), v = w.get_vec(a, "Velocity");
            const float dx = p.x - eye.x, dy = p.y - eye.y, dz = p.z - eye.z;
            if (dx * dx + dy * dy + dz * dz > reach_ * reach_) continue;
            const Rot3 r = w.get_rot(a, "Rotation");
            const bool person = apt::is_a(a, "Pawn");
            Object* brain = person ? w.get_object(a, "Controller") : nullptr;
            Object* target = brain && w.prop_of(brain, "Enemy") ? w.get_object(brain, "Enemy") : nullptr;
            Object* weapon = person && w.prop_of(a, "Weapon") ? w.get_object(a, "Weapon") : nullptr;
            if (weapon && w.prop_of(weapon, "AmmoCount")) {
                const int rounds = apt::property(weapon, "AmmoCount").as<int>(PropKind::Int);
                const auto [last, first] = rounds_.emplace(weapon, rounds);
                if (!first && rounds < last->second)  // a new magazine makes the number grow
                    std::fprintf(out_.get(), "S\t%d\t%s\t%s\t%d\n", tick, text(a->cls->name).c_str(), text(a->name).c_str(), last->second - rounds);
                last->second = rounds;
            }
            const int id = ids_.emplace(a, int(ids_.size())).first->second;
            std::fprintf(out_.get(), "A\t%d\t%d\t%s\t%s\t%d\t-1\t%d\t%.1f\t%.1f\t%.1f\t%d\t%d\t%d\t%.1f\t%.1f\t%.1f\t%s\t%s\t%s\n", tick, id,
                         text(a->cls->name).c_str(), text(a->name).c_str(), w.get_bool(a, "bHidden"), w.get_byte(a, "Physics"), p.x, p.y, p.z,
                         r.pitch & 0xffff, r.yaw & 0xffff, r.roll & 0xffff, v.x, v.y, v.z, animation(w, a).c_str(), state(w, brain ? brain : a).c_str(),
                         target ? text(target->name).c_str() : "-");
        }
    }

private:
    void hit(World& w, Object* pawn, int tick) {
        if (!w.prop_of(pawn, "Health")) return;
        const int health = apt::property(pawn, "Health").as<int>(PropKind::Int);
        if (pawn != player_ || health < health_) {
            Object* brain = pawn == player_ && w.prop_of(pawn, "LastHitBy") ? w.get_object(pawn, "LastHitBy") : nullptr;
            Object* by = brain && w.prop_of(brain, "Pawn") ? w.get_object(brain, "Pawn") : nullptr;
            std::fprintf(out_.get(), "H\t%d\t%.3f\t%d\t%s\t%s\n", tick, w.time(), health, by ? text(by->cls->name).c_str() : "-",
                         by ? text(by->name).c_str() : "-");
        }
        player_ = pawn;
        health_ = health;
    }

    static std::string text(Name n) { return names().str(n); }

    bool wanted(Object* a) {
        auto [kind, added] = kinds_.emplace(a->cls, true);
        if (added)
            for (const char* no : {"NavigationPoint", "Info", "Light", "Brush", "Keypoint", "Note", "StaticMeshActorBase", "HUD"})
                if (apt::is_a(a, no)) kind->second = false;
        return kind->second;
    }

    static std::string state(World& w, Object* a) {
        const auto* frame = w.script_state(a);
        return frame && frame->state ? text(frame->state->name) : "-";
    }

    // The sequence with the most weight, as in the PC table.
    static std::string animation(World& w, Object* a) {
        for (const char* name : {"Mesh3p", "Mesh", "SkeletalMeshComponent"}) {
            Object* mesh = w.prop_of(a, name) ? w.get_object(a, name) : nullptr;
            if (!mesh) continue;
            const auto* tree = w.find_animtree_runtime(mesh);
            Object* best = nullptr;
            float weight = 0;
            if (tree && tree->valid())
                for (Object* node : tree->nodes())
                    if (apt::is_a(node, "AnimNodeSequence") && tree->node_weight(node) > weight) weight = tree->node_weight(node), best = node;
            return best ? text(w.get_name(best, "AnimSeqName")) : "-";
        }
        return "-";
    }

    std::unique_ptr<FILE, decltype(&std::fclose)> out_;
    int every_, tick_ = 0, health_ = 0;
    Object* player_ = nullptr;
    float reach_;
    std::map<Object*, int> ids_, rounds_;
    std::map<const Class*, bool> kinds_;
};
}  // namespace amr
