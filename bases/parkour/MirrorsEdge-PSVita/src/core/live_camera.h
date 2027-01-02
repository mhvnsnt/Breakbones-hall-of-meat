#pragma once

#include <unordered_set>

namespace amr {

class ObjectSet;
struct Object;
class World;

// director_tracks_off.flag, ME_DIRECTOR_TRACKS_OFF: in a chapter of Mirror's Edge no director track moves the view of the player.
extern bool director_tracks_off;

// Per live camera. The cooked camera updates its own POV from this target.
class LiveCameraTarget {
public:
    Object* select(const World& world, Object* current, Object* controller_view,
                   Object* pawn, Object* camera, bool handoff);
    void clear_references(const ObjectSet& removed);

private:
    Object* previous_ = nullptr;
    Object* directed_ = nullptr;
};

// Whether a mesh with bOnlyOwnerSee is seen: only while the player looks out of its owner. The PC gives the picture of a mesh
// the flag and the owners (0x00d3a460).
bool me_owner_looks(World& world, Object* component);

} // namespace amr
