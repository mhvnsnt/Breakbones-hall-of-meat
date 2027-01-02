// Which surviving objects point at something that can leave.
//
// A level drop has to clear every reference to the departing objects. UE3
// never visits what was loaded at boot; here nothing that stays is visited at
// all, except the few objects on the linker's holder list. The list is exact
// because every store of an object reference reports it:
//
// - kMayLeave marks the possible targets: exports of a streamed level, and VM
//   objects that leave with their outer, their template or their pawn.
// - kMayDie marks the others that can go in the middle of a session: an actor
//   made by script and what it owns. World::collect_dead_actors frees them.
// - A stored reference to a marked object puts the owner on the list, unless
//   both belong to the same package, or to the same actor, and so leave
//   together.
// - A store that cannot name its target (a whole array or struct) puts the
//   owner on the list anyway. Each drop takes such owners off again.
//
// Native code that writes a reference into a property buffer must therefore
// call one of these after the write. World::set_object and the script VM
// already do. ME_GC=check runs the full walk behind the list and throws on
// the first reference that nobody reported.
#pragma once

#include <cstring>

#include "activation_timing.h"
#include "objects.h"

namespace amr {

// Where the time of one level departure went, in microseconds.
struct DepartureTimes {
    uint64_t check = 0, candidates = 0, kismet = 0, collision = 0, world = 0, vm = 0, linker = 0;
    size_t objects = 0;
    void lap(uint64_t& step) {
        const auto now = activation_clock();
        step += now - last_;
        last_ = now;
    }
private:
    uint64_t last_ = activation_clock();
};

// Puts an object on the holder list of the linker that tracks departures.
void remember_references(Object* owner);

// The actor that owns an object marked kMayDie: the last one made by script
// on the way out. Any other object made by script gives its own last outer.
inline const Object* script_root(const Object* o) {
    const Object* root = nullptr;
    for (; o && !o->id; o = o->outer) root = o;
    return root;
}

inline bool can_outlive_actor(const Object* owner, const Object* target) {
    return (target->lifetime & kMayDie) && script_root(owner) != script_root(target);
}

inline bool can_outlive_level(const Object* owner, const Object* target) {
    return (target->lifetime & kMayLeave) && (owner->package != target->package || !target->package);
}

inline bool can_outlive(const Object* owner, const Object* target) {
    return (target->lifetime & (kMayLeave | kMayDie)) &&
           (can_outlive_level(owner, target) || can_outlive_actor(owner, target));
}

// Even a target that never leaves may widen the package dependency bound.
void note_provider_store(Object* owner, const Object* target);

inline void note_reference(Object* owner, const Object* target) {
    if (!target || !owner || (owner->lifetime & kHolder)) return;
    if (can_outlive(owner, target)) remember_references(owner);
    else if (owner->id && !(owner->lifetime & kMayLeave) && owner->package != target->package)
        note_provider_store(owner, target);
}

// True when a value of this property can hold an object reference.
bool holds_references(const Property* p);

// `value` is the storage of `p` (one element or all) inside `owner`.
void note_store(Object* owner, const Property* p, const uint8_t* value);

inline void store_reference(Object* owner, int32_t offset, Object* value) {
    std::memcpy(owner->props + offset, &value, sizeof value);
    note_reference(owner, value);
}

}  // namespace amr
