---
title: Cast the long line of the camera only when its answer can matter
kind: perf
scope: game
status: vita-measured
commits: [28eed248, 3ca19f72]
files: [src/core/me_player.cpp, src/core/me_fade.h, src/core/world.cpp, src/core/actor_collision.h, src/core/actor_collision.cpp, src/core/collision.h, src/core/collision.cpp, src/core/level_collision.h, src/core/level_collision.cpp, src/core/movement.h, src/vita/me_main.cpp, tools/pc_function_bench/host_view.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Since [the game knows what is under the crosshair](rule-what-the-crosshair-sees.md), each tick casts a line of 10,000
units from the camera through every level. On the host it costs 125,000 to 152,000 instructions a tick, more than all
other casts of a quiet tick together. On the console "world" at RPA_Lower grew from 7.48 to 8.99 ms between r13 and
g11, collision from 1.37 to 2.08 ms (MEASURED), and this line is the largest part of it.

## Cause
The game keeps four things of the line, and three of them need something rare on it: `TargetingActor` a living pawn or
an `InterpActor` with `bIsStickyWhenAimedAt`, `bCrosshairOnEnemy` a living pawn, `ActivateLOI` an actor with
`bLOIObject` while the player's `bCanSeeLOI` is on. The fourth is the distance. `TargetingHitLocation` has no reader,
in script or native. `TargetingHitDistance` has two, both in the next script tick of the HUD: `UpdateDOF`, to which
every distance from `AutofocusMaxDistance` (150) on is the same, and which returns before it while she is faster than
300, and `NormalizedTargetingDistance`, which counts only while the slow time runs.

## Change
`look_matters` asks first, without a level:
1. The places of the marked actors. A level names them once: the boxes of what stands still, the number of a mover,
   whose box is read with its place of now. The list goes when a level comes or goes, or when an object is removed.
2. The bodies, with the same test as the line itself, not a box: a living pawn, a marked actor, or any body within
   the distance of the lens.
3. Below 300, a line of `AutofocusMaxDistance` + 8 units.
One yes, and the whole line is cast as before. Without one the target is null, the crosshair is off, and the distance
is the one of "nothing ahead". The line is kept: `me_settle_look` runs before the script tick of the HUD, and casts it
when the distance will be read after all (she has slowed down, the slow time or a zoom has begun).

The lens runs with hit pictures (on by default) or `near_focus.flag` ([the rule](rule-the-lens-focuses-on-what-is-near.md)).
Without both, nothing reads what `UpdateDOF` works out: the pictures do not, and the blur that a hit starts from is one
of them. Then step 3 is left out, and the line is not kept for the lens. The slow time still gets its distance.
`look_lens_slow.flag` (host ME_LOOK_LENS_SLOW) brings the line back.

`look_ahead_slow.flag` (host ME_LOOK_AHEAD_SLOW) gives the old way back, boot.log prints `ME look_ahead_slow=0/1`.

## Why it is safe
The target, the crosshair and the shown object are the same by the three tests above. This is not the same:
- `TargetingHitLocation` keeps an older value, and `TargetingHitDistance` says "far" for a wall that is far. Nothing
  reads either.
- A line cast late sees the movers one tick later. In 14,701 looks this changed the distance once: InterpActor_4 of
  Escape_St1_Spt at 60 units instead of 46, for one tick of the lens. Three script steps differ, no actor and no pose.
- With the camera inside a BSP solid the old line gives the lens the distance 0, now it says "far". None of her own
  looks started there.

## Proof
ME_CHECK_LOOK_AHEAD=1 does both ways each tick and stops at the first difference of the target, the crosshair, the
object for `ActivateLOI`, or a near wall. She seldom looks at one of the few on her own, and the first three wrong
programs stayed green. So the check also aims at each living pawn and each marked actor, from her eyes and from a
place close to it, up to a tenth past its edge, and four times somewhere else. The whole of Flight in four parts:
14,701 looks and 249,211 aimed lines, of them 5,383 on a living pawn, 8,607 on an object of the runner's vision and
159,038 left out. 0 differences.
Wrong programs: without the places of the marked actors it stops at the first ticks (StaticMeshActor_23 in the Office),
without the bodies at a helicopter over the chase and on the Avenue. With the box that a mover had at first the unit
case is red. Without `me_settle_look` the lens reads another distance 22 times between the Office and the lift. A
program that forgets a near body which is no target stays green, no such body came close to the line.
No sticky mover exists on Flight. `alc3_mover_rows_see_each_live_word_and_follow_removal` moves a mover in each way
that changes its place, and each line that meets it must also come near the place that the level names for it.

Same actors, poses and hashes with and without the switch: Office, RPA_Lower, Avenue and tunnels with three seeds,
start to Office fight and Office to lift with one.

## Gain
MEASURED on the host, million instructions a tick, mean of three seeds (start to Office fight one, -5.7 %, Office to lift
one, -3.7 %):

| Scene | Host | Host, slowest tenth of the ticks | Vita |
| --- | --- | --- | --- |
| RPA_Lower | 1.239 to 1.186, -4.3 % | 1.829 to 1.757 | not measured |
| Office fight | 3.025 to 2.951, -2.5 % | 5.016 to 4.923 | see below |
| Avenue, without the ticks that load a level | 2.772 to 2.684, -3.2 % | 4.829 to 4.702 | not measured |
| Tunnels | 2.318 to 2.219, -4.3 % | 3.874 to 3.783 | not measured |

Without the line for the lens, on g15, mean of three seeds: RPA_Lower 1.147 to 1.114 (-2.8 %), Avenue 2.768 to 2.749. In the
Office and the tunnels the change is smaller than the noise (0.02 to 0.05). All actors and poses are the same, `UpdateDOF`
runs 13,625 to 20,293 script steps less.

Vita, MEASURED: trial program ad858fdd, 90 s from Office_AfterCS on the same ticks, one run with this and [the steps of a pose](perf-pose-steps.md) off against two
with both on. A tick falls from 21.55 to 20.81 ms on average and from 31.20 to 30.73 in the slowest tenth, the collision from 4.67 to
4.14 and the poses from 7.63 to 7.39. Two equal runs differ by 0.06 and 0.18. The two switches were not measured apart. The collision part most likely
belongs to this one.

The look itself: 155,000 to 39,000 instructions in the Office, 126,000 to 65,000 at RPA_Lower, where she stands still
for six seconds and the short line is cast each tick.

## Limits and reuse
The two flags of the lens must be set at the start. A check of the lens needs ME_LOOK_LENS_SLOW=1 or one of the two flags.
Native code that starts to read `TargetingHitDistance` or `TargetingHitLocation` must ask for the whole line. Code that
writes `bLOIObject` or `bIsStickyWhenAimedAt` in play must drop the list of the levels.
