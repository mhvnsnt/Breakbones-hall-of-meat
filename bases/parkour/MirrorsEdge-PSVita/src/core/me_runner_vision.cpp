#include "me_runner_vision.h"
#include "me_loi_level.h"
#include "me_menus.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "me_world.h"
#include "particle_source.h"
#include "props.h"

namespace amr {
namespace {
uint64_t group_key(Name name) {
    return uint64_t(name.index) << 32 | uint32_t(name.number);
}

// RegisterLOIGroups and ActivateLOIGroups take an array of FNames. Keep
// the numeric suffix, e.g. two consecutive railings can use Group_0/1.
template<bool activate>
void groups(Vm& vm, Frame& f, Object* self, uint8_t*) {
    ScriptArray tmp{};
    auto* ref = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp));
    ScriptArray a{};
    std::memcpy(&a, ref, sizeof a);
    std::vector<Name> names;
    if (a.data && a.num > 0) {
        names.resize(size_t(a.num));
        std::memcpy(names.data(), a.data, names.size() * sizeof(Name));
    }
    array_free(tmp);
    vm.finish(f);
    if (!vm.me_state || !vm.world) vm.fail(&f, "LOI group outside a live game");
    auto& vision = vm.me_state->runner_vision;
    for (Name name : names) {
        if constexpr (activate) vision.activate_group(*vm.world, name);
        else vision.add_group_member(name, self);
    }
}
}  // namespace

void register_me_runner_vision(Vm& vm) {
    if (!vm.register_native("Engine.TdLOIAddOnObject.RegisterLOIGroups", groups<false>) ||
        !vm.register_native("Engine.TdLOIAddOnObject.ActivateLOIGroups", groups<true>))
        throw std::runtime_error("missing PC Runner Vision group declarations");
}

bool MeRunnerVision::Proximity::contains(Vec3 point) const {
    const Vec3 d{point.x - center.x, point.y - center.y, xy ? 0.f : point.z - center.z};
    const float r2 = d.x * d.x + d.y * d.y + d.z * d.z;
    if (!(r2 < distance_squared)) return false;
    if (angle <= 0) return true;
    if (r2 < 1.e-8f) return false;
    const float inv = 1.f / std::sqrt(r2);
    return d.x * inv * direction.x + d.y * inv * direction.y + d.z * inv * direction.z >= angle;
}

void MeRunnerVision::start(World& w, Object* controller) {
    controller_ = controller;
    if (!controller) return;
    // The profile/difficulty check and per-class InitLOI are script.
    // Training forces its own vision level even without a saved profile.
    // With the options of the player the profile has set it, for the difficulty that it names.
    if (!me_real_menus) w.event(controller, "UpdateFaithOVisionFlag");
    refresh(w);
}

bool runner_vision_moves(const Object* actor) {
    // TickSpecial of the three: 00EA0C10, 00D255D0, 00E3C010. The PC copies nothing for another class.
    return apt::is_a(actor, "KActor") || apt::is_a(actor, "SkeletalMeshActor") || apt::is_a(actor, "InterpActor");
}

void runner_vision_follow(World& w, Object* actor) {
    if (!w.get_bool(actor, "bLOIObject")) return;
    if (auto* addon = w.get_object(actor, "TdLOIAddOn")) w.set_vec(addon, "CachedLocation", w.get_vec(actor, "Location"));
}

void MeRunnerVision::refresh(World& w) {
    entries_.clear();
    slots_.clear();
    ++revision_;
    dirty_ = false;
    Property* eligible = w.prop("bLOIObject");
    if (!eligible || !controller_ || !w.get_bool(controller_, "bCanSeeLOI")) return;
    const auto assign = names().make("AssignPlayerToLOI");
    for (Object* actor : w.actors()) {
        if (!w.is_live(actor) || !bool_get(eligible, actor->props + eligible->offset)) continue;
        Object* addon = w.get_object(actor, "TdLOIAddOn");
        if (!addon || w.get_object(addon, "PlayerRef") != controller_) {
            w.call_with_object(actor, assign, controller_, "AssignPlayerToLOI");
            addon = w.get_object(actor, "TdLOIAddOn");
        }
        if (!addon) continue;
        Entry e;
        e.actor = actor;
        e.addon = addon;
        e.proximity.center = w.get_vec(addon, "CachedLocation");
        e.proximity.direction = w.get_vec(addon, "CachedDirection");
        e.proximity.distance_squared = w.get_float(addon, "DistanceSquared");
        e.proximity.angle = w.get_float(addon, "ActivationAngle");
        e.proximity.xy = w.get_bool(addon, "bUse2DDistance");
        e.strength = w.get_float(addon, "ActualLOILevel");
        e.no_delay = w.get_float(addon, "LookAtDelay") < 0.f &&
                     w.get_float(addon, "ProximityDelay") == 0.f;
        e.moves = runner_vision_moves(actor);
        slots_.emplace(actor->path(), int(entries_.size()));
        entries_.push_back(e);
    }
}

void MeRunnerVision::remove(const ObjectSet& removed) {
    if (removed.count(controller_)) controller_ = nullptr;
    for (auto& pair : groups_) {
        auto& members = pair.second;
        members.erase(std::remove_if(members.begin(), members.end(), [&](Object* o) {
            return removed.count(o) || removed.count(o->outer);
        }), members.end());
    }
    dirty_ = true;
}

void MeRunnerVision::add_group_member(Name group, Object* addon) {
    auto& members = groups_[group_key(group)];
    if (std::find(members.begin(), members.end(), addon) == members.end()) members.push_back(addon);
}

void MeRunnerVision::activate_group(World& w, Name group) {
    const auto it = groups_.find(group_key(group));
    if (it == groups_.end()) return;
    for (auto* member : it->second)
        if (w.is_live(member->outer)) w.event(member, "ActivateThisLOIObject");
}

int MeRunnerVision::find(const std::string& path) const {
    auto it = slots_.find(path);
    return it == slots_.end() ? -1 : it->second;
}

float MeRunnerVision::strength(int index) const {
    return size_t(index) < entries_.size() ? entries_[size_t(index)].strength : 0.f;
}

float MeRunnerVision::strength_of(const Object* actor) const {
    for (const auto& e : entries_)
        if (e.actor == actor) return e.strength;
    return 0.f;
}

void MeRunnerVision::update(World& w, float dt) {
    if (dirty_) refresh(w);
    if (!controller_ || entries_.empty()) return;
    const bool enabled = w.get_bool(controller_, "bCanSeeLOI");
    Object* pawn = enabled ? w.get_object(controller_, "Pawn") : nullptr;
    const Vec3 pos = w.get_vec(pawn, "Location");
    const float countdown = 2.f * w.get_float(w.world_info(), "DeltaSeconds");
    // Every concrete class inherits both flags from TdLOIAddOnObject.
    // Avoid a reflected lookup per idle prop on the Vita.
    auto* kismet = w.prop_of(entries_.front().addon, "bIsKismetActivated");
    auto* active = w.prop_of(entries_.front().addon, "bIsActivated");
    if (!kismet || !active) return;
    for (auto& e : entries_) {
        Object* add = e.addon;
        if (!w.is_live(e.actor)) { e.strength = 0; continue; }
        if (e.moves) {
            runner_vision_follow(w, e.actor);
            e.proximity.center = w.get_vec(add, "CachedLocation");
        }
        // PC 00FFA700, 00FFADE0. A Kismet command bypasses both proximity
        // and the hold countdown until OnDeactivateLOI explicitly releases it.
        const bool driven = bool_get(kismet, add->props + kismet->offset);
        if (!driven && pawn && e.proximity.contains(pos)) {
            const float left = w.get_float(add, "ProximityTimer") - countdown;
            w.set_float(add, "ProximityTimer", left);
            if (left <= 0) w.event(add, "ActivateLOI");
        }
        const bool on = bool_get(active, add->props + active->offset);
        if (!driven && !on && e.settled) continue;
        MeLoiLevel level{w.get_float(add, "LOILevel"), w.get_float(add, "ActualLOILevel"),
                         w.get_float(add, "LOILevelTimer"), w.get_float(add, "LookAtTimer"),
                         w.get_float(add, "ProximityTimer"), on};
        const bool publish = level.step(driven, dt, w.get_float(add, "LookAtDelay"), w.get_float(add, "ProximityDelay"),
                                        w.get_float(add, "FadeInSpeed"), w.get_float(add, "FadeOutSpeed"));
        if (!driven) {
            w.set_float(add, "LookAtTimer", level.look);
            w.set_float(add, "ProximityTimer", level.proximity);
        }
        e.settled = !publish && e.no_delay;
        if (!publish) { e.strength = 0; continue; }
        if (!driven) w.set_float(add, "LOILevelTimer", level.timer);
        w.set_float(add, "LOILevel", level.target);
        if (on && !level.active) w.set_bool(add, "bIsActivated", false);
        w.set_float(add, "ActualLOILevel", level.actual);
        e.strength = enabled ? level.actual : 0;
    }
}

}  // namespace amr
