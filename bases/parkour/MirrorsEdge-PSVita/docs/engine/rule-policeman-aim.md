---
title: The aim of a policeman closes in on the player he sees
kind: rule
scope: game
status: host-proven
commits: [d0a06dd7, 3e6d9ba6, b3dc51e6]
files: [src/core/me_ai.cpp, src/core/me_ai.h, src/core/me_player.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
No bullet of an ordinary policeman could hurt the player, in any chapter. They fired, always wide.

## Cause
A burst starts wide of the target. `BaseOffset` then falls while the policeman sees the player, and a bullet is dropped
as long as it is above `OffsetThreshold`. The native tick that lowers it was missing (`TdAimBot`, 0x01252040, 0x012537f0,
0x01252610), so the offset stayed at its maximum.

| Aim template | Maximum, by distance | Threshold | Hit before the change |
|---|---|---|---|
| Assault | 50 / 90 / 200 | 40 / 70 / 130 | never |
| `PatrolCop_Remington`, `Assault_Neostead` | 15 / 40 | 10 / 20 | never |
| Gunner of a helicopter | 200 | 80 | never |
| Pursuit cop | 1 | above 1 | always |
| Perfect aim | 0 | | always |
| Sniper | its own class, `TdAimBotSniper` | | not concerned |

## Change
- The offset falls by the rate of the difficulty, 20, 35 or 40 per second, and 1.3 times faster when the player comes
  closer. It keeps still when the player is hidden.
- `bFirstShot` (0x011ea52e): once a wall has stopped the line of fire, the next burst starts wide again.
- The angle of suppression (0x011ea2b8) is measured on the ground. A difference of height no longer counts.

## Why it is safe
- The rates and the thresholds are those of the packages. Nothing was tuned.
- It makes every fight of every chapter harder than before, as on the PC: policemen could not hit at all.

## Proof
One program reads the rows of the PC recordings and ours: same places, same pad, several seeds, normal difficulty on both
sides. Ours has the later changes too: [places](rule-spawn-in-free-space.md), [sidestep](rule-policeman-sidestep.md),
[turning speed](rule-policeman-turning-speed.md) and [glass](rule-policeman-sees-through-glass.md).

| Place | | Bullets | Hits | Share | First hit | Dead |
|---|---|---|---|---|---|---|
| Lift `Elev_R1-St1`, first life | PC, 10 runs | 127 | 38 | 30 % | +144 | +228 |
| | ours, 8 seeds | 71 | 20 | 28 % | +145 | +222 |
| Plaza, route of the automatic player | PC, 6 runs | 121 | 7 | 6 % | +1065 | +1078 |
| | ours, 8 seeds | 152 | 15 | 10 % | +1066 | +1116 |
| Office, first life | PC, 7 deaths | 384 | 54 | 14 % | +441 | +508 |
| | ours, 7 deaths | 385 | 54 | 14 % | +438 | +521 |
| Office, second life | PC, 7 deaths | 358 | 56 | 16 % | +455 | +522 |
| | ours, 7 deaths | 294 | 55 | 19 % | +447 | +518 |
| Office, third life | PC, 7 deaths | 274 | 60 | 22 % | +441 | +599 |
| | ours, 7 deaths | 312 | 54 | 17 % | +502 | +589 |

Again on 24 December with the engine and the cook of f453fd89, the route player and `hit_share.py`, seeds 1, 7, 42, 100,
2026, 3 and 5 (that program counts 53 hits on the PC side, not 54):

| Office, first life | Hits | Share | First round | From it to the first hit | From it to death |
|---|---|---|---|---|---|
| PC, 7 runs | 53 of 384 | 13.8 % | 218 (217-219) | 441 (423-466) | 508 (476-521) |
| ours, 7 runs | 55 of 345 | 15.9 % | 218 (218-223) | 426 (381-440) | 514 (499-542) |
| chance | | p 0.47 | | p 0.14 | p 0.48 |

This is the second run. The first one failed the rule written before it (p above 0.05 and our median inside the runs of
the PC): first round to first hit 421 against 441, p 0.008; the share (14.6 %) and the death were inside. The cause was
the start, 29 ticks before the one of the recording. The new start was read from the recording, not fitted to the result.
Seven runs a side can hide a small difference: our median first hit still comes 15 ticks sooner.

Median ticks at 30 Hz, from the arrival of the squad at the lift and in the Plaza, from the start of the life in the
Office. No difference of share is larger than chance (Fisher, p from 0.17 to 1). The Plaza is the weakest: 7 hits on the
PC. Two other sets of 8 seeds there, before the stick was right, gave 6 of 172 and 12 of 171.

- 17 points per bullet at the lift and 12, 13, 14, 17 or 27 in the Office, on both sides. 8 bullets kill in the Office.
- `me_flight_lift_policemen_shoot_the_player_down`: first bullet that hurts 151 ticks after they appear (PC 123 to 148),
  then 17 points each. No bullet hits without the change.
- `me_sp01_bot_aim_closes_in_on_a_player_he_sees` and `me_sp01_bot_fire_check_restarts_the_aim_and_suppresses_flat` check
  the rules alone.
- Two recorded games of a human player from the start of Flight to the Plaza: 500 and 131 bullets, 3 hits, and the four
  deaths are falls. A player who runs is almost never hit.

## Limits and reuse
- The port always plays at normal difficulty, as the recordings do.
- Earlier versions of this sheet said that ours hit more often: 13 % in the Plaza, 20 and 25 % in the Office. The
  comparison was wrong, not the aim. Our test player kept their gaze locked after a blow, so they were hit from behind
  where the PC player turns. And the same pad file gave another line, because the port cuts 15 % of the stick, on its
  length, where the PC cuts 30 % per axis. Give our player the stick after the cut of the PC before any comparison.
- That error came back on 24 December with `me_auto_player`: 21 % in the Office against 14 %. Without the cut of the PC
  the same route walks another line: up to 940 units away, 40 ticks early, and the first policemen fire at tick 148 to
  183 instead of 203. With it she stays within 41 units and 2 ticks of the PC. One more thing has to be equal: the tick
  she starts to run. The PC game reaches the checkpoint of this route 29 ticks later, so the first `wait 2` is `wait
  2.9667` on our side; without it the first round comes 14 ticks late.
- **Which player for which record:** the recordings of a route (`of-s*`, `e6*`) are only compared with the same route,
  `ME_ROUTE_PC_STICK=1` and the same tick of start. `tools/pc_oracle/hit_share.py` checks both before it counts, and
  refuses the comparison otherwise. A route run without them is good for our build against our build, never for the PC.
- At the lift, the shares and the medians above hid a second burst that the PC never fires. The cause was not the aim but
  the way a policeman stops: [walks or runs](rule-policeman-walks-or-runs.md). Compare the tick of each round too.
- When a policeman sees the player for the first time depends on the search for the nodes around them: 50 nodes per tick,
  19 ticks per round. Compare runs at the same phase of it.
