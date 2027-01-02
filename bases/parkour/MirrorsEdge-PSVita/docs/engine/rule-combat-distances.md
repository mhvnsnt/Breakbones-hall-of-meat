---
title: A policeman keeps the distance of his weapon, updated every tick
kind: rule
scope: game
status: host-proven
commits: [c4e47cf8]
files: [src/core/me_ai.cpp, src/core/me_player.cpp, src/core/me_path.cpp, src/core/me_training.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Every policeman wanted to come closer, whatever his weapon and his distance. `fMinCombatDistance`,
`fMaxCombatDistance` and `fPreferredCombatDistance` of `TdAIController` stayed at 0 in every chapter. On the PC
the third one goes through 3400, 3000, 1424, 1024, 656 and 256 in one fight.

## Cause
On the PC the native tick writes them, not a script. `PreSuperTick` (0x011ea140) runs before the state code of
each tick and calls `UpdateCombatDistances` (0x011eaa60), their only native writer. Ours registered that name but
only refreshed the vectors to the enemy.

| `AggressionLevel` | Maximum | Preferred |
|---|---|---|
| 0, normal | `GetMaxCombatDistance`, +400 when walking | `GetPreferredCombatDistance`, +400 when `CurrentAdvanceAction` is not 0 |
| 1, armed player | the same +600 | the same, always +400 |
| 2, suppressed | 999999 | 999999 |

The minimum is 400 when `CurrentAdvanceAction` is 2, else 250. A range forced by the level on the pawn
(`ForcedCombatRange_*`, `TemporaryCombatRange`) comes in through the two getters.

## Change
- `PreSuperTick` in the order of the PC: fire condition; nothing more when `bIsImmobile`; anchor; nothing more
  when dead; length of the route (0x011e9550); aggression (0x011ea070); the three distances.
- `PostSuperTick` (0x011ee3e0): whether the player looks at the policeman (cosine above 0.6), the vectors to the
  enemy from the eyes of one to the eyes of the other, the time before melee reach (0x011eb320), `CrouchRange`
  (500 plus 5/7 of the speed at which the player comes closer), the last seen place, and the return of
  `Suppression` to 0. The vectors are refreshed here only.
- `GetCombatDistance` gives the maximum of the pawn (0x011e7e60), not the preferred one.
- The training partner has no team, so the PC never updates it here. It keeps its own update of the vectors.

## Why it is safe
- The values come from the code of the PC. No distance was tuned.
- The vectors to the enemy are still refreshed every tick, after the state code, as before.
- Readers, all in scripts: `UpdateWalking` (run or walk), `ShouldMoveIn` (come closer) and `ShouldBackaway` (step
  back). Every class shares the native, by its virtual table. `TdAI_Pursuit` also has a script
  `UpdateCombatDistances` (300, 1000, 500), which nothing calls on the PC. `TdAI_Riot` replaces `ShouldMoveIn`
  and `ShouldBackaway`.
- Every fight of every chapter is concerned. The gunners of a helicopter and the tutorial partner do not walk.
  Factories of the levels, by class of controller:

| Chapter | Assault | Patrol cop | Support | Pursuit | Riot | Sniper | Celeste |
|---|---|---|---|---|---|---|---|
| SP01 Edge | 1 | 20 | | | | | |
| SP01b Flight | 22 | 7 | | | | | |
| SP02 Jacknife | 1 | 10 | | | | 6 | |
| SP03 Heat | 18 | 8 | | | | | |
| SP04 Ropeburn | 21 | 2 | | | 1 | | |
| SP05 New Eden | 34 | 10 | 6 | | 2 | | |
| SP06 Pirandello Kruger | 5 | 2 | | 11 | | 3 | |
| SP07 The Boat | 8 | | 2 | | | | 4 |
| SP08 Kate | 3 | 3 | 1 | 6 | | | |
| SP09 The Shard | 14 | 4 | 4 | | | 3 | |

## Proof
- `me_sp01_bot_combat_distances_and_firing_state` compares nine cases (aggression, action, walk) with the table.
  Before the change 27 of the 27 values are wrong, all of them 0.
- `me_flight_plaza_policemen_keep_the_distance_of_their_weapon`: 3400 and 3000 both appear in the first five
  seconds of the Plaza. Before the change neither does.
- First policeman of the Plaza, seed 1, 30 Hz: 3400, 3000, 1424, 1024, 656, 256 in the same order as on the PC.
  From 3400 to 1424 at 2.27 s (PC 2.23), 656 at 10.67 s (PC 10.60).
- Five seeds of the PC: deaths at 37.57 to 39.47 s, mean 38.5 (38.6 before, PC 36.0). This change alone does not
  bring the second attack closer: see `rule-paths-between-level-parts`.

## Limits and reuse
- With an armed player the aggression is 1 and `TestCombatTransitions` looks for cover. `TdCover` has nine
  natives and none exists here. `FindClosestUsableCover` (0x012d9440) now answers "no cover", so a policeman
  still never takes cover, as before. On the PC he can, in the 18 levels that have `CoverLink` actors,
  from `Escape_Plaza_Spt` to `Scraper_Roof_Spt`. Without that answer the game stopped there.
- `IsImmobile`, `Suppression` and the forced team level have no recording to compare with. They follow the code.
- For another game, look for a native virtual called by the native tick before the state code: a script class that
  only reads a field may never write it.
