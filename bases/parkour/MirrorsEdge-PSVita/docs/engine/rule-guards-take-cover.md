---
title: The policemen take cover
kind: rule
scope: game
status: host-proven
commits: [86cb8dbc, f53eec71, debb3210]
files: [src/core/me_cover.cpp, src/core/me_navigation.cpp, src/core/me_ai.cpp]
games: [Mirror's Edge]
---
## Problem
On PC a policeman goes to cover when Faith holds a weapon, or when he is under fire, and she is far enough. Ours never
did: he stayed in the open.

## Cause
`TdCover.FindClosestUsableCover` was a stub that always answered "no place", on purpose: the state `Cover` of
`TdAIController` calls 15 other natives that ours did not have, and with one missing he would enter the state and never
leave it. The list where the search starts, `WorldInfo.CoverList`, was also never built.

## Change
The 16 natives are in `me_cover.cpp` and are registered together; a missing script declaration stops the start.

| Native | PC |
|---|---|
| TdCover.FindClosestUsableCover | 0x012d9440 |
| TdCover.GetCoverQuality | 0x012d9090 |
| TdCover.IsCoverValid | 0x012d8cc0 |
| TdCover.IsWithinRestraints | 0x012d8520 |
| TdCover.GetMinimumEnemyCoverDistance | 0x012d8a30 |
| TdCover.HasValidCoverDirection | 0x012d8610 |
| TdCover.SelectCoverDirectionInternal | 0x012d8a90 |
| TdCover.ShouldIgnore | 0x012d8c30 |
| TdCover.AttemptReclaimCover | 0x012d82f0 |
| CoverLink.GetSlotLocation, GetSlotRotation, GetSlotFireLocation | 0x00ead020, 0x00eb09f0, 0x00ead1a0 |
| TdAIController.SetCoverAction, and its poll | 0x011e7ca0, 0x011e7cc0 |
| TdAIController.HaveAValidCoverPath | 0x011e9d50 |
| TdAIController.WeAreSuppressed | 0x011e7f90 |
| GameInfo.IsTdPaused, asked at the end of a cover | 0x00eedee0 |

- The search goes through every slot of every link. The best quality wins, then the nearest. It leaves out the place he
  has, and the one he left less than 10 s ago.
- A place is good (quality 3) when it is on his way: less than 15 % of detour, nearer than the enemy, no more than 150
  higher or lower. The detour counts only for a policeman with `bUseCoverDetour`. It must face the enemy within 0.85, be 500 away from her at least (or 1.5 s of her run), and have no
  colleague within 50.
- `HasValidCoverDirection` turns one rotator in place. For a slot with both sides, the second test looks along the slot
  itself and not to its right. This is what the PC does, and it is kept.
- `World.CoverList`: a level that arrives puts its chain in front, a level that leaves takes it out (0x00b82c80,
  0x00b82d20). The chain of a level comes cooked in `NextCoverLink`.
- `me_inside_path_limits` (0x0122ec40) now takes its distances in double, as the x87 code does.

The order of the tests is ours, for the cost: none of them changes anything and all must hold, so the cheap ones come first
(distance, facing), and once a place of quality 3 is found only a nearer one is looked at. The PC starts with the claim.
Only the list of ignored places changes in a search; it is asked at the same moment as on the PC.

This changes the game.

## Why it is safe
All or none: no policeman can enter the state while one of its natives is missing. `SetCoverAction` waits for the script
event `PerformCoverAction`; without a controller, or after a script error, the wait ends, so he cannot stay in it.

## Proof
2026-12-24.
- The PC functions run alone beside ours (`tools/pc_function_bench` of `me/guard-cover-bench`, cases `cover_*`): 18
  functions, all the same to the last bit, on 4,000 to 12,000 inputs each (1,000 for `IsTdPaused`). For the whole search: the 63 links and 76 slots
  of `Escape_Plaza_Spt`, a policeman at one of his 9 factories or near a place, Faith on a grid, 4,000 searches: same
  link and same slot each time. One wrong bit in our answer makes a case red.
- These results need the sine table of `me/sine-table` (b0ed2c97), which is not in this branch. Without it
  `GetSlotLocation`, `GetSlotRotation` and `HasValidCoverDirection` differ in the last place on some inputs.
- The whole state, `me_a_policeman_of_the_plaza_takes_cover_and_leaves_it`: Flight from the checkpoint Plaza, a pistol in her
  hands, she runs in, stops, then runs at him. Beside the PC game with the same keys (recordings `cover1` and `cover3`):

| | PC tick | ours |
|---|---|---|
| first policeman claims CoverLink_4, slot 0 | 248, she is 1247 away | 243, 1213 away |
| he fires from it | 295 | 284 |
| he leaves it when she comes | 455, 620 away | 459, 619 away |
| he fights by hand | 24 ticks later | 24 ticks later |
| second policeman claims CoverLink_3, slot 0 | 434 | 438 |
| he gives it up, then claims slot 1 | 462, 489 | 467, 493 |

  The ticks are a few apart: the times of birth and the random numbers are not the same in the two plays.
- Not compared: `Assault_2`, who claims CoverLink_23 from 4960 away on PC at tick 568. The test ends before.

## Gain
A behaviour, not a speed. Its cost in that test, MEASURED on the host: 450 searches in 530 ticks, at most 3 in one tick,
about 26 searches and 1,940 slots a second; 31,000 to 81,000 instructions a search (181,000 to 232,000 in the first version).
COMPUTED for the console with 5.4 ms per million: 0.17 to 0.44 ms a search, about 0.2 ms a tick on average, and 1.3 ms at
the very most in a tick with three searches. Not measured on the console.

Test changed after the merge with the shots of the policemen: he left the place with her 580 to 748 away, by the moment he had taken
it. The place turns bad when she is nearer than the greater of 500 and 1.5 s of her run (0x012d8a30), and the script asks every 0.3 s
(`ClaimCover`). The test now asks that he leaves within 10 ticks after that, with her 500 to 800 away. The recording `cover1` has 620.

## Limits and reuse
- Not played yet on the console.
- `IsValidClaim` has neither the test of the team nor the one of overlapping slots: its only caller skips both.
- Not compared: path limits with a brush, and a slot without marker outside of the bench. All slots of the Plaza have one.
- Two places where the PC reads a null pointer (an anchor but no marker, no enemy) answer "no" in ours.
- The scripts ask for a place very often: a level with many more slots than the 76 of the Plaza costs more in proportion.
- The Plaza is the only level of the first two chapters with cover links. Other chapters may have cover groups: the natives
  Contains, Enable, Disable and Toggle of `CoverGroup` are still missing.
