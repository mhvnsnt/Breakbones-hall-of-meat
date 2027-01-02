---
title: A mover pushes who stands in its way
kind: rule
scope: engine
status: host-proven
commits: [574ea50c, 7e9c30cd, fcc7a6f0, 0e8d9fd6, 32439075, b7912461]
files: [src/core/mover_push.cpp, src/core/mover_push.h, src/core/matinee.cpp, src/core/matinee.h, src/core/movement.cpp, src/core/collision.cpp, src/core/level_collision.cpp, src/core/pc_matrix.h, tools/pc_function_bench/cases_movers.py, tests/unit/test_matinee.cpp, tests/unit/test_me_walking_collision.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A door that opened went through her, and a lift door closed on her without a word. A jump from a lift or a train that moves
left the speed of the mover behind.

## Cause
A Matinee sets the pose of its actor. On the PC the same actor goes through `UWorld::MoveActor` (0x00c12050), which calls
`CheckEncroachment` (0x00c12f50) before the new pose is final. Ours had only the part that carries the actors on the mover.

`AActor::physInterpolating` (0x00ef9870, 0x00f04130) also writes `Velocity`, the way of the tick divided by its time, and 0
when no track moves the actor any more. Ours never wrote it. `TdMove_Jump`, `DodgeJump`, `WallClimbDodgeJump`,
`WallrunDodgeJump` and the spring board add `Base.Velocity` to a jump.

A third fault hid the first two in the tutorial. The start of a single level does not switch the retail profile on, and
without it `Matinee::set_move_pose` only wrote the pose. Nothing that stood on a mover went with it there.

## Change
`mover_check_encroachment` runs for a mover that collides, blocks actors and has no `bNoEncroachCheck`. For each pawn that
the new pose reaches:

1. The mover stops blocking for a moment, and the pawn goes the way of the mover with `MoveSmooth` (0x00efa280). A turn
   counts one and a half times.
2. If they still touch, a line from the pawn to the mover gives a normal, and the pawn goes out along it by its radius.
3. If it is free, it goes back against the push, up to the contact.
4. If it is not free, `EncroachingOn` of the mover decides. True puts the mover back to its old pose, with everything it
   carried. Else the pawn hears `RanInto` or `EncroachedBy`.

The children of a mover now move depth first, as on the PC. A child that is caught by its own base also stops it
(0x00c12b8e), which is how a lift stops when the ceiling holds her.

`Matinee::set_mover_velocity` and `rest_movers` write the speed. A Mirror's Edge level always takes the full path of
`set_move_pose`.

A player sees it: doors, shutters, police cars and lift doors move her.

Two faults showed when this met the new clock of a Matinee and the hulls of the movers:

- The clock stops playing before its last step (0x00e51dd0). The push asked for a Matinee that plays, so the last step of
  a door left her 0.2 units inside the leaf. The push now asks only for a step that takes time.
- A move did not read `bBlockActors` of a mesh, only that of a brush. `AActor::IsBlockedBy` (0x00b91db0) asks both. The
  mover that stops blocking for a moment therefore still held her when she had to step up during the push. Triangles hid it,
  because a box inside a leaf crosses no face.

One more fault, found by a case that failed once in some 180 runs on Linux. The three flags of a mover were kept for the
address of its class. A later game can get the memory of that class for a class of its own, with its properties elsewhere.
Then the flag was read by a dead property, and the mover pushed nobody. Now `class_generation()` clears what was kept.

## Why it is safe
A mover that touches no pawn costs one box test per pawn in each tick in which it moves, and changes nothing. MEASURED on
the Mac with the door of the tutorial: 0.2 microseconds. Seeks, resets and a Matinee that is stopped do
not push. Alice keeps its path, and so do its replays.

## Proof
Bench case `mover_push`: 4,000 inputs, same calls, same places bit for bit. Bench case `move_smooth`: about 5,000 inputs,
bit for bit but the sign of a rest in a corner. Wrong programs that are red: another factor for the turn, another height of
the normal, the way back turned round, the script asked too early, the mover that keeps blocking.

Unit cases on boxes: a push, a squeeze with and without `bStopOnEncroach`, a lift under a ceiling, a seek of the track.

`matinee_me_a_mover_reads_its_flags_again_when_a_class_was_freed`: while a mover pushes her, the name of a flag in its
class leads to another property. The kept one holds until `class_generation()` rises, then the new one counts. MEASURED on
the Mac: red without the change. An earlier case opened games until a class came back at an old address, which happened on
the Mac in 4 of 5 tries and never with the allocator of Linux.

Unit cases on the data of the game:

- `me_walking_sp00_a_door_that_opens_pushes_her`: the barge door of the tutorial takes her round its hinge, and she is never
  inside the leaf. It is red without the change of the profile. It is also red when the query for the mover stops at the
  first hit, a fault that the boxes did not show.
- `me_flight_a_jump_in_the_second_lift_has_the_speed_of_the_lift`: the speed of the lift is its way in each tick, and a jump
  has it.
- `me_walking_sp00_a_mover_that_cannot_push_her_further`: a leaf closes on her in front of a flat wall. With
  `bStopOnEncroach` it brings her to the wall (30.1 units, her radius is 30) and waits there. Without it the leaf goes on
  through her and she ends on its other side, after a throw up along the wall: the line of step 2 starts inside the hull then,
  and its normal points back along it (0x00dd2060). With `bNoEncroachCheck` it passes her and moves nobody. She never enters the
  wall and loses no health, because every push is a sweep and no script of a mover hurts her. Red when the answer of the
  script is ignored, when `bNoEncroachCheck` is ignored, when the push is not a sweep, and when a move does not read
  `bBlockActors` of a mesh. The case of the door is red when the last step does not push.

The roll-up door of the mall, which closes behind the chase (Escape_St1-Plaza_Spt.InterpActor_1), with three unit cases:

- `me_flight_the_door_of_the_mall_waits_for_a_late_player`: it presses her to the floor, waits over her head and lets her
  walk out without a tick lost. Red without the push and when the answer of the script is ignored.
- `me_flight_the_door_of_the_mall_waits_no_longer_than_its_script`: `InterpActor.EncroachingOn` says stop only while the
  mover comes towards her. The PC asks it with the new place written (0x00c1304e, put back at 0x00c13778), and the track
  runs on. After 59 ticks the middle of the door would be under hers, and the door goes on through her. Red when the script
  is asked with the old place.

MEASURED with the route of Flight, she 0 to 20 ticks late at that door. Without the push the door holds her inside itself
for about 90 to 120 ticks when she is 0 to 6 ticks late (r13: 6 to 12). With it, never. From 8 ticks late on she finds it
shut in every build. The men behind her end it, and the checkpoint opens the door again. The 90 to 120 ticks are with the
stick pushed on through the door. Pushed back she is out after about 10. With no input the door keeps her until the men
shoot her, 730 to 810 ticks later: two of five runs ended in her death, in three a blow threw her out.

The real game was recorded at the same place, crouched, without input (30 ticks a second, two runs alike):

- `me_flight_the_door_of_the_mall_puts_her_out_as_on_the_pc`: the door rests on her for 55 ticks at 378.067566 and falls to
  317.082214 in one. Three pushes of 30 units along the wall and one across put her out of the doorway, to
  (11876.586, 68777.836), unhurt. Ours takes the same path to .0001 in x and y. It is red with a mesh of triangles in place
  of the hull of the door: she then stays in the doorway, 40 units from that path in the first tick. (The 59 ticks above
  begin at the contact, a few ticks earlier.)

## Limits and reuse
- The mover is asked with the query of `point_check`, so its hulls answer
  ([a box meets the hulls of the package](rule-box-meets-hulls-of-the-package.md)). The case of the door was red with
  `ME_HULL_TRIANGLES=1`, a switch that is gone: triangles do not see a small box inside the leaf.
- In a corner with a ledge, a leaf that does not stop can lift her along its face. A slow leaf put there by hand did it by
  200 units. MEASURED on the host for the doors of the tutorial, The Edge and Flight that push and have `bStopOnEncroach`
  off, 10 that swing and 16 of lifts, each at its own speed and in the direction in which it really opens: two lift her,
  and from places where she cannot be. The upper door of Escape_R1-St1_Spt (InterpActor_7) does it from the hall, when she
  stands in the cabin. The second lift of the Office (Escape_Off_Spt.InterpActor_3) does it from the wall between the
  cabins.
- Only pawns are pushed. Projectiles and loose objects are not.
- A mover that blocks nobody pushes nobody and [touches whom it covers](rule-a-mover-touches-whom-it-covers.md).
- Pawns are taken in the order of the actor list. The PC takes them in the order of its hash, which shows only when two
  pawns touch the same mover in the same tick.
- After a seek the PC divides the whole jump by one tick. Ours leaves that way out, so no jump gets such a speed.
- A Matinee moves its movers before the actors tick. The heights of the recorded door fit the other order, her step first
  and then the door: in three ticks of the throw she stands up to 2.5 units higher on the PC, and at the first contact .2
  lower for two. The place where she ends is the same.
- `AngularVelocity` is not written. No script of the game reads it.
