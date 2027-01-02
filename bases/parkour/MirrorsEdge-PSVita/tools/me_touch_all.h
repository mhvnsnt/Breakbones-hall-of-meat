// Takes the player to everything in the loaded levels that acts on her: triggers, volumes with a script,
// streaming volumes, checkpoints and every actor with a SeqEvent_Touch. Nearest first, one after the other.
// Levels that arrive on the way add their own. It is no play: she is put inside each one without a check of
// the way, with full health, so it finds what the scripts ask of the engine and not whether the way is open.
#pragma once
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/kismet.h"
#include "core/natives_engine.h"
#include "core/world.h"

namespace amr {
inline int actor_int(World& w, Object* a, const char* field) {
    return w.prop_of(a, field) ? apt::property(a, field).as<int>(PropKind::Int) : 0;
}

class TouchAll {
public:
    // `skip`: paths that stopped an earlier run. `log` gets each path before the touch, for a run that dies.
    TouchAll(std::set<std::string> skip, const std::string& log) : done_(std::move(skip)), log_(std::fopen(log.c_str(), "w"), std::fclose) {
        if (!log_) throw std::runtime_error("cannot write " + log);
    }

    // Before each tick. False when nothing is left. `now` is the place of the touch that acts at this time.
    bool step(World& w, Object* pawn) {
        if (wait_ > 0) {
            --wait_;
            if (wait_ == kStay - 3 && target_ && w.is_live(target_)) inside_ += pawn && touches(w, pawn, target_);
            return true;
        }
        target_ = nullptr;
        // A dead player is on her way back to the checkpoint.
        if (!pawn || actor_int(w, pawn, "Health") <= 0) return ++dead_ < 600;
        dead_ = 0;
        const Vec3 at = w.get_vec(pawn, "Location");
        const auto used = used_events(w);
        float best = 0;
        Vec3 goal{};
        for (Object* a : w.actors()) {
            if (!wanted(w, a, used)) continue;
            const auto shape = actor_shape(w, a);
            const Vec3 p = shape.valid() ? shape.location : w.get_vec(a, "Location");
            const float x = p.x - at.x, y = p.y - at.y, z = p.z - at.z, far = x * x + y * y + z * z;
            if (target_ && far >= best) continue;
            if (done_.count(a->path())) continue;
            target_ = a, best = far, goal = p;
        }
        if (!target_) return false;
        now = target_->path();
        done_.insert(now);
        ++touched;
        std::fprintf(log_.get(), "%d\t%s\t%s\t%.0f\t%.0f\t%.0f\n", w.frame(), now.c_str(), names().str(target_->cls->name).c_str(), goal.x, goal.y, goal.z);
        std::fflush(log_.get());
        const int32_t full = std::max(100, actor_int(w, pawn, "MaxHealth"));
        std::memcpy(pawn->props + w.prop_of(pawn, "Health")->offset, &full, sizeof full);
        w.set_vec(pawn, "Velocity", {});
        actor_animation_far_move(w, pawn, goal);
        // Not a fall: the height of the place before does not count.
        if (w.prop_of(pawn, "EnterFallingHeight")) w.set_float(pawn, "EnterFallingHeight", goal.z);
        if (const auto it = used.find(target_); it != used.end())
            for (Object* event : it->second) w.kismet()->activate_event(event, target_, pawn);
        wait_ = kStay;
        return true;
    }

    // Wanted by class, but no collision when the run ended: nothing switched it on.
    std::vector<std::string> asleep(World& w) {
        std::vector<std::string> out;
        const auto used = used_events(w);
        for (Object* a : w.actors())
            if (a && w.is_live(a) && by_class(w, a, used) && !done_.count(a->path())) out.push_back(a->path());
        return out;
    }

    std::string now;
    int touched = 0;
    int inside() const { return inside_; }

private:
    static constexpr int kStay = 30;
    using Events = std::map<Object*, std::vector<Object*>>;

    static Events used_events(World& w) {
        Events out;
        for (Object* e : w.kismet()->events()) {
            if (!e || !e->props || !e->cls) continue;
            const auto kind = names().str(e->cls->name);
            const bool touch = kind == "SeqEvent_Touch";
            if (!touch && kind != "SeqEvent_Used" && kind != "SeqEvent_TdUsed") continue;
            Object* owner = w.get_object(e, "Originator");
            if (!owner) continue;
            auto& list = out[owner];  // an empty list: only a touch
            if (!touch && w.get_bool(e, "bEnabled")) list.push_back(e);
        }
        return out;
    }

    bool by_class(World&, Object* a, const Events& used) {
        if (!a->cls || !a->props) return false;
        auto [kind, added] = kinds_.emplace(a->cls, false);
        if (added)
            for (const char* yes : {"Trigger", "TriggerVolume", "LevelStreamingVolume", "Checkpoint", "TdPlaceableCheckpoint", "PhysicsVolume", "TdTriggerVolume"})
                if (apt::is_a(a, yes) && !apt::is_a(a, "DefaultPhysicsVolume")) kind->second = true;
        return kind->second || (used.count(a) && !apt::is_a(a, "Pawn") && !apt::is_a(a, "Controller"));
    }

    bool wanted(World& w, Object* a, const Events& used) {
        if (!a || !w.is_live(a) || !by_class(w, a, used)) return false;
        // The camera acts on a streaming volume, and a checkpoint is a place.
        if (w.get_bool(a, "bCollideActors")) return true;
        if (apt::is_a(a, "LevelStreamingVolume") || apt::is_a(a, "NavigationPoint")) return true;
        const auto it = used.find(a);
        return it != used.end() && !it->second.empty();
    }

    static bool touches(World& w, Object* pawn, Object* other) {
        if (apt::is_a(other, "Volume")) return volume_encompasses(w, other, pawn) || shapes_overlap(actor_shape(w, pawn), actor_shape(w, other));
        return shapes_overlap(actor_shape(w, pawn), actor_shape(w, other));
    }

    std::set<std::string> done_;
    std::unique_ptr<FILE, int (*)(FILE*)> log_;
    std::map<Class*, bool> kinds_;
    Object* target_ = nullptr;
    int wait_ = 0, dead_ = 0, inside_ = 0;
};

// The faults that one sees in the people of a level: no body, no weapon in the hands, a fall that does not end.
class PeopleFaults {
public:
    std::map<std::string, std::string> found;  // text, where it was first
    void observe(World& w, Object* player, const std::string& where) {
        for (Object* a : w.actors()) {
            if (!a || !w.is_live(a) || a == player || !apt::is_a(a, "Pawn") || w.get_bool(a, "bDeleteMe")) continue;
            const std::string kind = names().str(a->cls->name);
            Object* body = w.prop_of(a, "Mesh3p") && w.get_object(a, "Mesh3p") ? w.get_object(a, "Mesh3p") : w.prop_of(a, "Mesh") ? w.get_object(a, "Mesh") : nullptr;
            auto& seen = seen_[a->path()];
            const bool alive = actor_int(w, a, "Health") > 0;
            seen.bare = !body || !w.get_object(body, "SkeletalMesh") ? seen.bare + 1 : 0;
            if (seen.bare == 30) add(kind + " has no body: " + a->path(), where);
            Object* gun = w.prop_of(a, "Weapon") ? w.get_object(a, "Weapon") : nullptr;
            if (gun) {
                Object* mesh = w.prop_of(gun, "Mesh") ? w.get_object(gun, "Mesh") : nullptr;
                seen.unarmed = !mesh || !w.get_object(mesh, "SkeletalMesh") ? seen.unarmed + 1 : 0;
                if (seen.unarmed == 30) add(kind + " holds " + names().str(gun->cls->name) + " without a mesh", where);
            } else if (alive && w.get_object(a, "Controller")) {
                if (++seen.empty == 90) add(kind + " has no weapon: " + a->path(), where);
            }
            seen.falls = w.get_byte(a, "Physics") == 2 ? seen.falls + 1 : 0;
            if (seen.falls == 90) {
                const Vec3 p = w.get_vec(a, "Location");
                char at[80];
                std::snprintf(at, sizeof at, " at %.0f %.0f %.0f", p.x, p.y, p.z);
                add(kind + " falls for 3 s: " + a->path() + at, where);
            }
        }
    }

private:
    struct Seen { int bare = 0, unarmed = 0, empty = 0, falls = 0; };
    std::map<std::string, Seen> seen_;
    void add(const std::string& text, const std::string& where) { found.emplace(text, where); }
};
}  // namespace amr
