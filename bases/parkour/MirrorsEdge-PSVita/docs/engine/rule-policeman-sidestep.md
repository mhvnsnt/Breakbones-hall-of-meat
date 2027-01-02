---
title: A running policeman passes beside another one
kind: rule
scope: game
status: host-proven
commits: [345c7f19]
files: [src/core/movement.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who touched a colleague stopped against him, then started again. In the Plaza the second policeman ended his
run 14 ticks late, at the point where he meets the third one on the stairs.

## Cause
A character who meets an obstacle looks for a way beside it (`StepUp`, the side probe). Ours refused it against any
character, except for the player.

## Change
- `may_sidestep` (0x01239730, for the player 0x012c3790): a policeman may pass beside another one when he moves faster than
  his walk plus 100, when neither is in a melee the player looks at (0x011e8110), and when the other was not passed in the
  last 1.5 seconds (`EvadedTimeStamp`, 0x011e8140).
- The second test of the step (0x012b858a) takes any slope, not only one too steep to walk on.

## Why it is safe
- The player keeps the rule they had: they never pass beside a character.
- The speeds and the delay are those of the PC. Nothing was tuned.

## Proof
`me_flight_plaza_policemen_start_and_stop_as_on_the_pc`: the second policeman ends his stop at tick 186, as in the PC
recording. It was tick 200.

| Hits / bullets, 8 seeds | PC | Before | After |
|---|---|---|---|
| Lift `Elev_R1-St1` | 38 / 127, 30 % | 25 / 63, 40 % | 25 / 74, 34 % |
| Plaza | 7 / 121, 6 % | 18 / 139, 13 % | 17 / 148, 12 % |

## Limits and reuse
- The test of a contact (0x00d33a7d) compares about -0.06 with -0.1, so hundredths of a unit in his place decide whether he
  steps aside. The policeman of the Plaza stopped 12 units off for that reason, until
  [the clip carried him from the right place](rule-body-keeps-its-place-for-a-tick.md).
- It does not explain the third life of the Office. [The glass](rule-policeman-sees-through-glass.md) does.
- For another game: a crowd that shares one route needs a way past each other, or it queues.
