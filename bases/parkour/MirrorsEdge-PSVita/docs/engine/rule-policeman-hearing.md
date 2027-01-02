---
title: A policeman with an enemy hears nothing
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [b0ff338b]
files: [src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A player who hid from the policemen was still known to all of them. Each of her steps told her place again.

## Cause
`AController::CanHear` had been written from its general form (0x00fa67e0). Policemen have their own (0x011e86c0), and
all nine kinds of `TdAIController` use it:

| | General rule | Policemen |
|---|---|---|
| Has an enemy | hears | hears nothing |
| Range | loudness x threshold x threshold x (1 + alertness) | loudness x threshold x threshold |
| `bUsePlayerHearing` | hears nothing | hears nothing |

Their alertness is 100, so ours heard ten times too far. `HearNoise` calls `AITeam.NoticedEnemy`, which puts
`EnemyNotSeenTime` at zero, and the team takes her live place while that time is under two seconds. We also ignored
`bUsePlayerHearing` for everybody.

## Change
`hears_noise` takes the controller and follows both functions. The pilot of the helicopter is not a `TdAIController`: he
keeps the general rule, as on the PC.

## Why it is safe
Both functions were read whole, and the case below runs our rule against every branch of them. A policeman without an enemy
still hears her: that is how a patrol finds her. The test costs one class check and one read for each man at each noise.
The mean tick of six long runs moves by -0.001 to -0.009 M instructions.

## Proof
- `me_a_policeman_with_an_enemy_hears_nothing`: red on the old rule for each of the three reasons, green now.
- Noises heard, old rule and new rule on the same runs:

| Scene | With an enemy | Without an enemy |
|---|---|---|
| Office, 3 seeds | 11,074 to 0 | 1,080 to 599 |
| Lift, 3 seeds | 3,152 to 0 | 244 to 131 |
| Prologue rooftops, 2 tapes | 1,310 to 0 | 178 to 92 |
| Tunnels | 77 to 0 | 8 to 3 |
| Prologue patrol | 90 to 0 | 56 to 56 |

- **It changes a fight, towards the PC.** 17 seeds against the PC recordings, same stick:

| | PC | Before | After |
|---|---|---|---|
| Office, share of hits | 13.8 % | 13.2 % | 13.2 % |
| Office, first hit (ticks after the first round) | 441 | 432 | 439 |
| Office, her death | 508 | 532 (p 0.03, outside) | 510 (p 0.18, inside) |
| Lift, share of hits | 29.9 % | 39.1 % | 39.1 % |

  In the lift all 17 fights are the same to the tick: the men see her nearly all the time, so the noises told them nothing.
- She hides in the Office (5 PC runs, 4 of ours). Nine seconds after the last man saw her, the men have walked 1,618 units on
  the PC, 2,073 with the old rule and 1,914 with the new one. The point they aim at stays at the old place in all three. These
  are few runs: the direction is right, the size is not proven.
- The whole Flight (3 seeds) and the route with deaths (3 seeds) pass. The checkpoint starts keep the same 1,141 differences
  from the PC.

## Limits and reuse
- `HearingThreshold`, `Alertness`, `bLOSHearing` and `bMuffledHearing` are those of `APawn`. Another UE3 game keeps the general
  rule, unless its own controller overrides `CanHear`: look at that slot of the table of its controllers first.
- No PC recording has her hidden behind a wall in the lift for five seconds with us in the same place.
