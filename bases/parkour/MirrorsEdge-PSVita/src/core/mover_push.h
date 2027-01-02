// A Matinee mover that comes to stand in a pawn: it pushes the pawn, or its script stops it.
#pragma once
#include <vector>
#include "movement.h"
#include "world.h"

namespace amr {

// What UWorld::CheckEncroachment (PC 0x00c12f50) asks of the world. The game uses mover_check_encroachment;
// the function bench answers these itself.
class PushSteps {
public:
    virtual ~PushSteps() = default;
    // The pawns in the place of the mover that it is blocked by, in one list before the first push.
    virtual std::vector<Object*> reached(Object* mover) = 0;
    // AActor::IsBlockedBy, and still a pawn that can be asked.
    virtual bool blocked(Object* mover, Object* pawn) = 0;
    // AActor::IsOverlapping: the box of the pawn against the shape of the mover.
    virtual bool overlaps(Object* pawn, Object* mover) = 0;
    // The mover alone, from the pawn to the mover. False if the line does not meet it.
    virtual bool line(Object* mover, const Vec3& start, const Vec3& end, Vec3* normal) = 0;
    virtual void move_smooth(Object* pawn, const Vec3& delta) = 0;
    virtual void move(Object* pawn, const Vec3& delta) = 0;
    virtual bool encroaching_on(Object* mover, Object* pawn) = 0;
    virtual void ran_into(Object* mover, Object* pawn) = 0;
    virtual void encroached_by(Object* pawn, Object* mover) = 0;
};

// The mover has its new pose already. True if its script says no: the caller puts the old pose back.
bool push_reached_pawns(World& w, Object* mover, const Vec3& old_location, const Rot3& old_rotation, PushSteps& steps);

// The old way back: who blocks whom before the boxes, the lists of a mover that carries nobody, and its speed stored
// twice. mover_moves_slow.flag on the console, ME_MOVER_MOVES_SLOW on the host.
extern bool mover_moves_slow;

// The same with the collision of the levels. A mover that it does not stop only touches the pawns. `met` is set when the mover
// reached a pawn: only then a script ran or something moved.
bool mover_check_encroachment(World& w, Object* mover, const Vec3& old_location, const Rot3& old_rotation, bool* met = nullptr);
// The end of UWorld::MoveActor (PC 0x00c12b8e): the mover has carried this pawn, and the pawn could not follow it
// all the way. True if the script of the mover stops it.
bool mover_caught_child(World& w, Object* mover, Object* child);

}  // namespace amr
