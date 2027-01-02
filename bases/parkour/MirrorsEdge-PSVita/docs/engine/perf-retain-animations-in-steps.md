---
title: Keep the animations of an arriving level in steps
kind: perf
scope: engine
status: host-proven
commits: [398194b6, 7b86380f, df16490b]
files: [src/core/me_sp01.cpp, src/core/me_sp01.h, src/vita/me_main.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
The first tick that binds a level took 23 to 54 ms on the Vita. The budget of a tick could not cut it.

## Cause
`retain_story_animations` keeps the clips and meshes that the story of a level can ask for after its package bytes are
gone. It read the bot templates of all packages, looked at every object of the level (14,086 in `Escape_R1_Spt`), and
kept the assets, all in one call.

## Change
The call has a cursor, `StoryRetention`. It looks at the clock after the templates, after every 64 objects and after
every 4 assets, and goes on in the next tick. The walk over the bots and weapons at the end is still one step.

## Why it is safe
The level is linked but not adopted. Its actors, its collision and its story start only after the last step, and no other
level can come or go before that. The bytes of the package stay until then, so a clip that something asks for before its
turn is decoded at once, as today.

## Proof
- `me_campaign_aitemplate_cross_package_arrival_and_shadowing` asks for the last animation after the first step, then
  finds every clip after the package bytes are gone. It fails with `ME_RETAIN_WHOLE=1`.
- Flight with fixed arrivals: without a deadline the host stops at every point and goes on in the same tick. The state is
  the same on seeds 1 to 3, with and without the switch.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Longest step | does not apply | 23 to 54 ms before, not measured after |

## Limits and reuse
`retain_whole.flag` on the Vita and `ME_RETAIN_WHOLE` on the host bring back the single step.
