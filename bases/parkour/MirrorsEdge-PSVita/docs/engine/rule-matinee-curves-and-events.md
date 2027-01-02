---
title: How Matinee reads curves, fires events and gives back actors
kind: rule
scope: engine
status: host-proven
commits: [197a87b8, c2f9cb7c, 9e6a7469, 1b3a3e3a, dbdcd064, 978424bc, 0c83b59a]
files: [src/core/kismet.cpp, src/core/matinee.cpp, src/core/matinee.h, src/core/movement.cpp, src/core/movement.h, src/core/actor_collision.cpp, src/core/actor_collision.h]
games: [Alice, Mirror's Edge]
---
## Problem
Event keys at time zero fired twice or never, and camera moves drifted from the original.

## Cause
The meaning of key modes and the limits of time intervals are only in native code.

## Change
- Curve modes: 0 linear, 2 constant (takes the first key), 1, 3, 4 and 5 cubic Hermite with the **stored** tangents
  multiplied by the length of the segment. The cook has already computed automatic tangents.
- `EulerTrack` holds roll, pitch, yaw in degrees.
- Moves relative to the start turn the offset by the first rotation of the actor.
- When an action that has completed plays again, a relative move starts from the key at its current position, and the
  actor from where it stands. This holds for `Reverse` as for `Play`: a door that opened and completed closes from its
  open place. Before, it jumped by the length of the opening.
- An event key fires an output of the Matinee action itself, chosen by name. It does not look for a remote event.
- Going forward, keys in (previous, current] fire; going back, [current, previous). The first key is included once, at
  the first advance and at each loop. Mirror's Edge uses the intervals of its own program, see
  [its input rules](rule-matinee-inputs-against-the-pc.md).
- A looping Matinee never fires `Completed`.
- An actor moved by a track is in `PHYS_Interpolating` and gets its physics mode back at the end.
- Actors based on a moved actor move with it.

**Walking on a moving platform**

The retail movement path used to update only hard attachments and interpolating
children. A walking pawn lost its floor when a track lowered the platform by
more than the next ground probe could reach.

In Mirror's Edge, visit a walking pawn once when its current Base moves.
Apply the translation of the base. Unless bIgnoreBaseRotation is set, also
transform the saved world offset into the old frame and back through the
new frame and add the difference. Sweep the pawn by this displacement,
ignoring its own bases for this sweep. Ordinary walking still hits the floor.
The existing movement code refreshes RelativeLocation after the sweep.

A lift of Mirror's Edge also locks the player to its cabin (`bLockBase`, from
`SeqAct_TdInElevator`). `Kismet` moved a locked player with his floor before Matinee
moved those who walk on it. It now does so only for a locked player who does not walk;
otherwise he would rise twice as fast as the lift.

The lock is not what makes the player rise. A death in the second lift of Flight, just
after its checkpoint, shows it: the streaming that began before the death ends after
the respawn, its event is the second input of the door switch, and the script unlocks
the player before the lift starts. The original keeps running actions through a death
too (`SequenceOp.Reset` is empty). There the lift takes the player up all the same. Here
it left without him, and he fell for ever.

**A track on a mover that moves**

The doors of a lift cabin are attached to it, and here they opened on the way up. A
relative track started from a place in the world, so the leaves stayed behind; at the end
the next move of the cabin put them back where they were attached, closed. Two steps of
the original were missing, for an actor with a base that is not a bone:
- The start of a relative track is stored on the base and read with the base of this tick.
- After each move of a track, `RelativeLocation` and `RelativeRotation` are stored again.

A base that has not moved since the start gives the same bits as before.

This covers position for a walking pawn. View rotation, script callbacks
for base rotation and rollback after encroachment still need separate checks.

**A restart stops the Matinees that play**

`SeqAct_Interp.Reset` rewinds the action and, when it is active, sets the impulse of its third input, `Stop`. The
next update of the original reads the inputs in this order: Play, Reverse, Stop (`UpdateOp` 0x00E522E0, Stop at
0x00E5232A), and clears them all. Here nothing read the impulse. A restart during the cutscene of the Office played it
again from the start: after 0.43 s its event `AttachPlayer` put the player on a rig, 148 units away in a wall of the
first lift. A locked player rose through the ceiling of the shaft. A carried player is swept, as on the PC: the ceiling
stopped him at z 11941 and he fell.
- The action now stops with its next update and ends with the one after it. Its actors stay at the start pose.
- An action that ends at its start fires `Aborted` (0x00E44F80).
- A Play or Reverse of the same frame wins over the Stop.
- All five inputs of Mirror's Edge now follow [one set of rules](rule-matinee-inputs-against-the-pc.md).

## Why it is safe
Exact limits replaced a small tolerance that fired a key early and then again.

## Proof
The PC executable contains the two movement branches at 0x00C127D1 through
0x00C12A54 and refreshes the offset at 0x00C12BF8 through 0x00C12C86.
The host test `matinee_me_carries_walking_pawns_with_a_rotating_and_descending_base`
uses a quarter turn from a nonzero starting yaw and a 44-unit descent.
It checks both rotation policies, the saved offset and an unbased pawn.
The two displacements and the saved offset failed before the change.
All three pass with the change. The actor sweep test checks that the same
obstacle blocks ordinary movement and stops being ignored after detachment.
In a 30 Hz host replay the pawn stayed on its base as it descended 43.6
units in one frame, then remained based for the next 25 frames. Previously
it fell behind immediately. PC gameplay measurements are pending.

Tracks on a base: the start in the frame of the base is stored at 0x00E51AD0 and read at 0x00E3CA00, the
place on the base after a move at 0x00F04761. Unit test `matinee_me_door_opens_on_a_moving_cabin_and_stays_open`.

`me_flight_lift_carries_the_player_after_a_death_at_its_checkpoint` replays that death: with the changes the
player arrives above z 4200, the cabin doors are open at the same place as after a normal ride (x 8372) and he
walks out. Before, he fell from 3346; with him carried but the doors not, he was shut in. `me_flight_lift_carries_the_player_after_a_restart_on_its_way_up`
restarts from the menu 80 ticks after the checkpoint, before the next one: without the change (70485f1b) the lift leaves
without him and he falls for ever, also at 50 and 110 ticks. `me_sp01_kismet_ai_flight_lift` checks that a locked
player stays within 0.02 units of his place in the cabin. That a death there has this end on the PC is read in the
code and the script, not played.

`me_flight_first_lift_starts_again_after_a_*`: six cases for the first lift, restart and death, standing and walking, and
two during the cutscene. In those two he fell from z 11941 before; now he arrives above z 12370 and walks out.

Curve evaluator in the recompiled Xbox code of Alice (sub_82300E08). Unit tests in `tests/unit/test_matinee.cpp`.
Reverse after completion: the lift door of Flight closes on the PC at x 8397.5, 8422.5, 8445.4
(`tools/pc_oracle/tapes/sp01b_lift_death.tape`); ours went to 8296 and 8220 before, and now gives the PC values. Unit
test `me_flight_lift_button_works_after_a_death_and_leads_to_the_plaza`.

## Limits and reuse
The original also reads the keys of a track in world frame (`IMF_World`) on the base of the actor
(0x00E3CA76). Here they are in the world. In the packages none of the 2319 bound move tracks has such an actor
from the start; an actor that a script puts on a base in play was not looked for.
Engine rules. Broken-tangent evaluation (`IMT_UseBrokenTangentEval`) and several actors for one group are not complete;
see [MATINEE.md](../MATINEE.md).
