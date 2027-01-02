---
title: Policemen see through what the level marks for them
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [e0f03188]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, tests/unit/test_actor_collision.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
In the Office, policemen lost the player behind clear glass. In the third life the second squad left its window instead of
shooting from there, and the first squad came to kill from 420 units. On the PC the second squad kills from 2,960.

## Cause
The sight test of a policeman (0x011ebaa0) traces with flags 0xa2286. We ignored bit 0x80000. With that bit the PC skips
every actor marked `bIgnoreForAITraces`: windows, glass walls and railings of the Office.

## Change
`ActorLineTrace::accepts` drops such an actor when the trace carries 0x80000 (`kTraceAiSight`).

| Class | `ShouldTrace` on the PC | What hides it from the bit |
|---|---|---|
| Actor, static meshes included | 0x00b92180 | `bIgnoreForAITraces`, or `bIsTransparentToPlayerAndAI` of the component |
| InterpActor, KActor, KAsset | 0x00b92200, 0x00ea0cb0, 0x00bd5030 | `bIgnoreForAITraces` |
| Volume, PhysicsVolume | 0x00b92260, 0x00b92340 | `bIgnoreForAITraces` |

## Why it is safe
- The marks come from the packages. Frosted glass has none and still hides the player.
- Only the sight test of the policemen carries the bit. Bullets, moves and script traces are unchanged.

## Proof
- `me_flight_office_policemen_see_through_the_glass`: ten eye positions of the PC recordings in the real level. Seven see
  the player through the glass, three are hidden by a pillar, as on the PC. Without the change the seven are blind. A
  bullet still meets the glass.
- `actor_trace_ai_sight_goes_through_marked_actors` checks the rule alone.
- 5,253 sight tests of the PC recordings, asked again in our level: 301 answers differed, 117 do now. "The PC sees, ours
  does not" went from 292 to 86.
- 40 runs of the automatic route, 40 seeds: all finish, no blow taken, no death.

| Office, third life | PC, 7 deaths | Before, 5 deaths | After, 7 deaths |
|---|---|---|---|
| Bullets per death | 39 | 19 | 45 |
| Share of hits | 22 % | 31 % | 17 % |
| Median distance | 2,963 | 420 | 2,668 |

The other two lives, the lift and the Plaza are in [the sheet of the aim](rule-policeman-aim.md).

## Limits and reuse
- The 117 answers left were not studied one by one. The eyes of the PC are rebuilt from its rows, not recorded. Where only
  ours is blind, a pillar, a wall or a corner stops the trace.
- In the third life our first hit comes 60 ticks later than on the PC (+502 against +441).
- Two other places of the PC trace with 0xa2286: `TdAIController::CanSeePlayerFromPoint` (0x011eb2c6), which no script
  calls, and a virtual of the navigation points (0x00eafc39). The port has neither.
- For another UE3 game: look for the bits its AI adds to a trace before blaming its decisions.
