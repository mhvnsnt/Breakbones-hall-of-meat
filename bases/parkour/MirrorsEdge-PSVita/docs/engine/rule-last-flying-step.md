---
title: The tick that reaches the goal of a move still flies, and a move finds its floor where the PC does
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [476f4984, 2cb3c1d5]
files: [src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
- At the end of a vault Faith stood still for one tick, 25 units (a thirtieth of a second) behind the PC for the rest of the run.
- The place where the vault ends was 1 unit too low.

## Cause
1. When a move that flies to a place reached it, our physics of that tick did nothing. On the PC `APawn::physFlying` (0x00F00D00) still
   carries her with the speed she has.
2. `TdMove.MovementTrace` (0x011F9760) calls the same local trace as the other searches of a move (0x011F3F40). It takes the simple body
   of a mesh and pulls the place back from the contact, by one unit for a box. We did so only for a wall jump looking up.

## Change
1. `advance_precise_flight` runs once more in the tick of the arrival, with the fluid drag of a move that no longer aims.
2. Every `MovementTrace` goes through `pc_local_trace`.

## Why it is safe
- The first change needs a move that aimed at the start of the tick, does not any more, is still the same move and still flies without
  root motion.
- **It moves the game, as on the PC**: she is one step further after a vault, and the ends that scripts look for with this trace
  lie at most a few units nearer to the start of the search.
- 129 movement tests were run with and without it. Three differed: a climb between ledges, the wall with the beam, and a turn on a wall.
  The first two now follow the recording. The third only needed more ticks of walk, because she ends further along.

## Proof
Four recordings of the PC, 30 ticks a second, same stick: the vault, the vault with every trace of the player, the climb out of the vent
and the climb of the wall with the beam. The table is the vault.

| Place, ours against the PC | Before | Now |
|---|---|---|
| Last tick of the vault | 0, -0.01, **-0.99** | 0, -0.01, 0.00 |
| First tick after it | **-24.64, -5.72, 15.47** | 0, -0.01, 0.00 |
| 12 ticks after it | **-24.10, -5.63**, 0.15 | 0.53, 0.08, 0.15 |

- `me_flight_a_vault_ends_with_a_last_step`: red on 7b6857b6, green here. With the first change alone she crouched for a moment.
- `me_flight_ledge_transfers`: she stands at 13267.24 as on the PC, 13274.31 before. Red before, green here.
- `me_flight_wall_beams_are_not_ledges`: with the stick held she climbs over the beam, as on the PC. Before, she hung below it. Red
  before, green here.

## Limits and reuse
- Open: 0.53 units further along her way after the vault. For one tick she is 18 units deep in the floor. The PC meets that floor as a
  wall at time 0 (0x012BF911) and gives back 0.53 units, once. That belongs to the step of the walk, not to this change.
- Open, printed by the test and not checked: after the climb of the beam she stands 0.99 units short of the PC (2086.06, PC 2087.05).
  The swept box meets the wall one float step too far (2034.29285), so the script rounds a length of 47.9999 down to 47 where the PC
  has 48. With the last digit of the PC forced in, she stands at 2087.05. The digit belongs to the collision functions.
- The rule serves each move that aims at a place. Vaults and these two climbs are compared with a recording, other moves are not.
