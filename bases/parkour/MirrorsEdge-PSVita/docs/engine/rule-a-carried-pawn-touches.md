---
title: A pawn that a scene carries begins and ends its touches
kind: rule
scope: engine
status: host-proven
commits: [d00396eb0]
files: [src/core/movement.cpp, src/core/me_matinee.h, src/core/natives_engine.cpp, tests/unit/test_me_sp01_vita.cpp, tools/routes/jacknife.route]
games: [Mirror's Edge]
---
## Problem
Chapter 6 never ended. In its last scene she hangs under a helicopter, and the level waits until she touches a trigger on the way. Nothing touched it.

## Cause
A scene ties her to a bone. `me_place_attached` wrote her place and looked for no touch, and her own physics is off while she hangs there.
On the PC 0x00d1dad7 moves what hangs on a bone with `MoveActor` (0x00c12050). It begins the touches in the order of time (0x00c12edb), then ends
those that are over (0x00c12ee8), for every actor that collides.

## Change
After the bone has put a pawn somewhere else, the engine records that move and looks for the touches of the pawn, as after a step of its own.
Every touch of this engine is one of a pawn, so the props that hang on a bone need nothing.
`ME_CARRIED_OLD=1` gives the behaviour before on the host. `ME_CARRIED_LOG=1` writes each touch that begins or ends that way.

## Why it is safe
- Only a pawn whose bone moved it in this tick is looked at.
- The scenes that carry her stand in chapters 0 to 9. Ten chapter ends were read back to their events: only the one of chapter 6 needs such a touch.

## Proof
The numbers are MEASURED unless the line says otherwise.
- PC recording of the opening of the Edge (`Edge_p.Edge_Start`, every 6th frame at 30 Hz): the pigeons beside `Trigger_12` sit until frame 1084 and fly
  at 1090, while the film carries her past them. `me_edge_the_opening_film_scares_the_pigeons_as_on_the_pc` compares her place, theirs and the end, when
  they are hidden, in eight frames within 0.2 units. With `ME_CARRIED_OLD=1` she is in the right place and the pigeons never leave. With the change every
  number is the one of the PC.
- READ: 0x00d1dad7 passes flag 1. In 0x00c12e9b that flag only leaves out the actors in the own base chain of the pawn, the other touches go on.
- Flight, the same route before and after: 16,346 ticks both, the same skins and the same helicopter in every tick.
- The Edge, the same route: the last line is done both ways, the player program ends with code 1 both ways, and she dies once in the fight of
  `Rooftop_Action` both ways: at tick 7,047 before (line 138), at tick 6,795 after (line 132). 10,458 ticks before, 10,205 after. The skins are the same until tick 1,089.
- Chapter 2, one new touch: the opening film takes her through the trigger of `Canals_checkpoint_1` at tick 73, 157 ticks earlier. The route has to wait
  for the rest of the film (`wait 5.2` in `jacknife.route`). With that wait it passes in 30,095 ticks, with
  the same skins and the same helicopter in every tick as before. The hash of all properties differs from then on (GUESS: the event keeps the time of its touch).
  Without the wait she starts 2 ticks earlier, the fights go another way, and the route died there.
- The training chapter passes both ways in 8,219 ticks, no scene carries her through anything there.
- Chapter 3 was not played: its stage was in use and the Mac too loaded for the build it needs.
- 105 cases of scenes, bones, touches, triggers and the Edge on the last code: 99 PASS, 2 SKIP, 4 FAIL. The four fail the same way with
  `ME_CARRIED_OLD=1`: the cook of this lane has no `marks.tsv` and no chapter 9.
- The touched objects build for the Vita. The full suite was not run in this lane.

## Gain
None in speed. One more search for touches in each tick in which a scene carries a pawn.

## Limits and reuse
- A trigger that is thinner than the way of one tick can be jumped, because the pairs are found at the end of the way. Volumes are swept.
- A checkpoint on the way of a film is reached while the film still holds her. A route that starts to walk at its checkpoint has to wait.
- She does not stop at a wall on the way of the bone. The PC does.
- No action of the maps ties a pawn with `bHardAttach`, so that way of the PC was not compared.
