---
title: A mover that meets nobody and carries nobody takes the short way
kind: perf
scope: engine
status: host-proven
commits: [89f6f685]
files: [src/core/mover_push.cpp, src/core/mover_push.h, src/core/matinee.cpp, src/core/matinee.h, src/core/kismet.cpp, src/vita/me_main.cpp, tests/unit/test_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
Kismet costs about twice what it did in r13 at RPA_Lower. The number of actions is the same: 26 Matinees a tick in both.
Each of them costs twice as much, 4,170 host instructions against 2,190.

## Cause
COMPUTED on the Mac, thousand instructions a tick, for the 23 actors that the tracks move at RPA_Lower and the 28 in the tunnels:

| Step | RPA_Lower | Tunnels |
| --- | --- | --- |
| Who stands in the way of the mover | 15.5 | 40.5 |
| Its speed, stored before and after the push | 11 | 13 |

r13 did neither. Both are [rules of the PC](rule-a-mover-pushes-who-stands-in-its-way.md), so they stay. The way we asked was
dear. For each mover, each pawn of the world got the whole question "does the mover stop you" before his box was compared
with the box of the mover. In the tunnels that is 16 pairs a tick, and one in a thousand touches. Each mover also built the
lists of what it carries, mostly empty, and stored the same speed a second time.

## Change
1. The boxes come first, then the question.
2. A mover that reached no pawn, has nothing in `Attached` and is nobody's `Base` builds no list.
3. Such a mover keeps the speed stored before the move. The second store would give the same one.
4. In a step of the queue, `Targets` is made once, and the last look into the running actions uses the list that the step holds.

`mover_moves_slow.flag` (host ME_MOVER_MOVES_SLOW) gives 1 to 3 back, `kismet_queue_slow.flag` gives 4 back. boot.log prints both.

## Why it is safe
- The questions only read. Their order changes nothing but the cost.
- The speed is made from the place before and the place after. Without a push, a script or a child, the place after is the
  place that the track asked for, and the first store used that one.
- As soon as a pawn is reached, the long way goes on from there, with the push already done.

## Proof
Same actors, state hash, script steps and poses with and without the switch: RPA_Lower, Office, tunnels and Avenue, three
seeds each, 16,000 ticks. The Office runs whole, with the route line of 3707e1eb.

ME_CHECK_MOVER_MOVES=1 asks every pawn both ways and stores each kept speed again: 14,384 movers, 83,264 pawns and 101,425
speeds, 0 differences.

`matinee_me_a_mover_pushes_the_same_from_each_side` pushes a pawn from six sides, with room and against a wall, with a script
that stops the mover and one that does not, and compares both ways in each tick.

`matinee_me_a_mover_carries_who_is_only_in_its_attached_list` carries a lamp that has no `Base`.

Wrong programs, each red: one that never sees a pawn on one side, one that ignores who has the mover as `Base`, one that
ignores `Attached`, one that never stores the second speed. A program that takes the short way after a push stays green: the
lists are read after the push in any case. That guard is there for a script that changes the speed of the mover.

## Gain
Host, thousand instructions a tick, mean of three seeds:

| Place | Kismet | World |
| --- | --- | --- |
| RPA_Lower | 186.2 to 168.9 | -16 |
| Office | 140.6 to 126.5 | lost in the noise |
| Tunnels | 318.6 to 287.4 | -37 |
| Avenue | 284.2 to 252.6 | -41 |

Vita: not measured.

## Limits and reuse
`CollisionGeometry::component_box` still searches the movers of each level in a line, about 2,500 instructions for a mover that
can stop a pawn. Three of them move in a tick at RPA_Lower and in the tunnels.
