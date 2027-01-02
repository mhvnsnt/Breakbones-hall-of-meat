#pragma once

namespace amr {
class World;
struct Class;
struct Object;

// Names, once each, the native behaviour of an actor class of the PC executable that this runtime
// does not have. The generic tick still runs its script, so without a line the actor looks alive.
void me_note_tick_gaps(World& w, const Class* cls);
// The generic MoveToward slides this pawn in a straight line.
void me_note_move_gap(World& w, const Class* cls);
// The actor is in a physics mode that nothing integrates here.
void me_note_physics_gap(World& w, const Object* actor, int physics);
}  // namespace amr
