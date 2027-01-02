---
title: Stop visibility rays on the first accepted world obstacle
kind: perf
scope: engine
status: host-proven
commits: [83a3bb98, 01e2a514, b7433d07]
files: [src/core/collision.cpp, src/core/collision.h, src/core/level_collision.cpp, src/core/level_collision.h, src/core/me_ai.cpp, src/core/me_helicopter_route.cpp, src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_path.cpp, src/core/me_trace.h, src/core/movement.h, src/core/natives_engine.cpp, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Bot sight, CanSeeByPoints and zero-extent FastTrace only ask whether
the world blocks a segment. On the Office route a guard can ask again
about the same wall on successive ticks.

## Cause
The nearest-hit implementation walked every level and continued through
each mesh after finding an acceptable obstruction.

## Change
Give collision worlds a boolean ray query with nearest-hit fallback. On
instanced levels, stop at the first accepted obstacle. Try the last static
instance for this observer and query purpose first. Each world has 64
direct-mapped slots. Clear them when changing the level set. Skip the
sweep memo for these rays. Keep actor tests after a clear FastTrace.

01e2a514 adds the callers that still asked for the nearest hit and used only yes or no: both rays of
TdAIController.PointReachable, the clear rays of the path search, and LineOfSightTo when the target is a
pawn. Each has its own purpose, so one does not evict the hint of another.

b7433d07 adds two more, which came with the PC rules of sight and of the helicopter route:
AController::CanSeeByPoints (00FA52A0) and the clear line to a near point (00F35BE0). sight_points_slow.flag, or
ME_SIGHT_POINTS_SLOW on the host, asks for the nearest hit again.

## Why it is safe
A hint stores indices, never a hit. It must pass the new bounds, triangle,
collision policy and live filter tests. A miss runs the whole query,
including live movers. Extra brush and replacement colliders retain their
normal merge. Sight targets are pawns outside the level geometry. Worlds
that trace actors use the nearest hit to distinguish a visible target.
Extent queries, contact details and hit collection retain their old paths.

## Proof
The obstacle test changes the live filter, drops the level and loads a
different wall. The mover test moves a door between casts. Skipping the
filter and skipping movers in two private builds failed the corresponding
assertions. ME_CHECK_ANYRAY compared against the nearest hit on Mac.
Office deaths gave 5951 casts, 3604 hint hits. Start to Plaza gave 15283
casts, 11901 hint hits. Zero differences. All gameplay rows and player
observations matched 6c9bc096 on both routes.

01e2a514: ME_CHECK_ANYRAY compared 68,920 rays from Start to Plaza on seeds 1 to 3, 0 differences. Every
actor is the same on all 56,093 ticks.

b7433d07: ME_CHECK_ANYRAY compared every ray of the Office fight, the Avenue and the tunnels, seeds 1 to 3: 35,751
rays, 0 differences. Every actor, pose and script step is the same on all 14,612 ticks. Two wrong programs were red: a
line that is always clear changes the game at tick 1638 of the Office, and a hint that is not tested again
stops the check at tick 70.

## Gain
b7433d07, host, whole tick, mean of seeds 1 to 3, both sides in one program with the switch: Office 3.334 to 3.230
million instructions (3.1 %), its slowest tenth 5.480 to 5.338. Avenue 3.559 to 3.508 (1.4 %), slowest tenth 10.670 to
10.513. Tunnels 2.381 to 2.352 (1.2 %), slowest tenth 3.929 to 3.889. Not measured on the Vita.

01e2a514, host, collision in millions of instructions per tick, mean of seeds 1 to 3: Plaza median 0.615 to 0.554
and p95 1.534 to 1.456, Office fight median 1.392 to 1.345, Avenue mean 1.284 to 1.262. No memory: the
64 hints existed.

Host, three pairs with the [window comparison](perf-trace-window-leaves.md)
protocol. Mean whole-tick instructions in millions fell from 4.835 to 4.651
in the fight (3.80%) and 5.578 to 5.314 in the climb (4.73%). The slowest
22 climb frames averaged 9.788 versus 9.500. Of 433 climb frames, 23 cost
more, at most 0.495 M on frame 7893. On the Vita it was measured
with two other repairs only, see [the leaves of a mover](perf-standing-mover-leaves.md).

## Limits and reuse
LineOfSightTo keeps the nearest hit for a target that is no pawn: the level can hold that actor.
Use this shortcut only where the identity and distance of the obstacle are
irrelevant and the filters are predicates. Slot collisions can lose reuse.
Set ME_ANYRAY_SLOW on host or create anyray_slow.flag at the Vita data root
before boot to force nearest hits. The boot log records the selected mode.
