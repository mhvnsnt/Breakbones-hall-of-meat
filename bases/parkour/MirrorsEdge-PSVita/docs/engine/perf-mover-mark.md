---
title: Read the movers of a level again only after a store into one of them
kind: perf
scope: engine
status: host-proven
commits: [0cb6eeee]
files: [src/core/collision.h, src/core/collision.cpp, src/core/linker.cpp, src/core/objects.h, src/core/world.cpp, src/core/matinee.cpp, src/core/natives_engine.cpp, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp, tests/unit/test_matinee.cpp, tests/unit/watched_fields.h]
games: [Mirror's Edge]
---
## Problem
Each cast looked at every mover (door, lift, train) of every level: is its collision on, has its place changed, is
its box in the way. On Flight that was 0.09 to 0.44 million host instructions a tick, and each mover costs up to
four cache lines that are cold on the Vita. Nearly all movers stand still for a whole tick.

## Cause
A script, a native or a Matinee can move a door between two casts, and nothing said so. Only casts of one batch
shared the answer.

## Change
`mover_mark` is a number that changes with each store into a field that places a mover or switches its collision:
Location, Rotation, DrawScale, DrawScale3D, PrePivot and bCollideActors of the actor, Translation, Rotation, Scale,
Scale3D and the three Absolute flags of the component. The store reports of `World` and `Vm` that serve the touch
lists (`Property::watched`) carry it. A store into one part of a vector names only the part, so the parts of Vector
and Rotator report too. The raw stores of Matinee, SetTranslation and SetScale3D now report. A store into an actor
that is no InterpActor does not count, or each step of a pawn would.

A level keeps the list of its movers that collide, with their boxes, and the mark of that time. While the mark stays,
a cast goes through that list only. `mover_mark_slow.flag` (host ME_MOVER_MARK_SLOW) gives the old way back,
boot.log prints `ME mover_mark_slow=0/1`.

## Why it is safe
- The mark exists only inside `World::tick`, and each tick starts with a new one. A store that nobody reported could
  hide for the rest of its tick, not longer. Outside of a tick each cast reads the movers, as before.
- While a function holds the address of such a field, and until the tick ends, nothing is kept.
- Streaming, removal of objects and the binding of new movers drop the list.
- The older idea of a counter in the setters ([rejected](rejected-mover-pose-counter.md)) missed the raw stores. This
  one is written where the fields are linked, and the check below counts what it misses.

## Proof
Same game on Flight, seeds 1 to 3 in the Office fight, on the Avenue and in the tunnels, 14,613 ticks: every actor,
pose and script step the same as with the switch.

ME_CHECK_MOVER_MARK=1 reads every mover again for each cast that trusts the list. The whole of Flight, in five parts
(start to the Office, Office fight, chase and lift, Avenue, tunnels): 824,000 casts, 19.1 million movers, 0 missed
stores. The sharper form never gives a new mark at the start of a tick, so a missed store stays visible for good.
On Office, Avenue and the way between them, 644,000 casts and 15.4 million movers, it finds 0 missed stores as well.

Wrong programs in the sharper form: without the report of the Matinee stores 33,542 misses in the Office, 114,949 in
the chase, and the player no longer arrives on the Avenue. Without the report of the pose fields 57,609 and 138,537,
the same. Without the parts of a mover, or without the collision flag, these stretches stay green, because nothing
there does that in play. The case `mover_mark_hears_every_way_to_move_a_door` finds both. It runs each way to move a
door against the packages of the game: the setters, both interpreters, a part of a vector, SetLocation, Move,
SetRotation, SetCollision, Matinee, a lent address. `alc3_mover_rows_see_each_live_word_and_follow_removal` proves
that a list without a report stays old, and that a new tick, a lent field and a removal end it.

## Gain
MEASURED on the host, million instructions a tick, mean of three seeds:

| Scene | Host | Host, slowest tenth of the ticks | Vita |
| --- | --- | --- | --- |
| Office fight | 3.322 to 3.089, -7.0 % | 5.475 to 5.069 | not measured |
| Avenue | 3.554 to 3.368, -5.3 % | 10.683 to 10.336 | not measured |
| Tunnels | 2.378 to 2.330, -2.0 % | 3.924 to 3.870 | not measured |

A list entry is 28 bytes in a row, a mover was up to four cache lines in four places.

## Limits and reuse
New native code that writes one of these fields through a raw address must call `World::stored`. Run
ME_CHECK_MOVER_MARK=1 after such a change.
