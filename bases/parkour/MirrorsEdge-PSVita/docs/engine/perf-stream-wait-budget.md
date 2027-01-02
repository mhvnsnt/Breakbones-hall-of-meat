---
title: Give a requested level more time the longer the game waits for it
kind: perf
scope: engine
status: host-proven
commits: [ce632bb5]
files: [src/core/streaming.h, src/core/streaming.cpp, src/vita/scene_app.cpp, src/vita/scene_app.h, src/vita/me_main.cpp, tools/me_console_stream.h, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
On the host model with a console 1.3 times slower, six levels of the plaza were shown only at tick 3,084, 683 ticks after
their request.

## Cause
The streaming time of a tick comes from the frame before, at least 1 ms. Full frames leave it at 1 ms for as long as the game
waits.

## Change
While the game waits for a level that it asked for, the time is at least 1 ms, plus 1 ms for every 60 ticks of waiting, up to
`Streaming::kWaitMostUs`, 8 ms. A frame that has more room still gives it. Levels that nobody asked for get nothing from it.

## Why it is safe
Only the time at which private work happens changes. The visits, the publications and their order come from the game.

## Proof
- `me_campaign_budget_rises_while_the_game_waits`: 1 ms while nobody waits, each step of 60 ticks, the cap over 600 ticks, a
  larger budget kept, and the old rule with the rise off.
- Host model, seed 1, from `Office_AfterCS`, `Chase`, `Chase_SolarPanels` and `Avenue`. Only the plaza from `Avenue` moves,
  asked for at tick 2,401. Last level shown:

| Speed of the console | Before | After |
|---|---|---|
| 1 | 2,702 | 2,680 |
| 1.3 times slower | 3,084 | 2,932 |
| 1.5 times slower | 3,084 | 2,989 |

From the other three checkpoints the ticks are the same at speed 1. No level is ready or shown later at any speed.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Last level of the plaza, 1.3 times slower | 152 ticks sooner, 5 s | not measured |

At speed 1 it costs nothing: the time beyond the room of the ticks and the number of ticks that the streaming alone makes
late are the same from the four checkpoints (`ME_STREAM_SPENT`). From `Avenue` 16 ticks differ, 9 of them late before and
after. On a slower console a full frame gets up to 7 ms longer while the wait lasts.

## Limits and reuse
`stream_wait_flat.flag` on the Vita and `ME_STREAM_WAIT_FLAT` on the host bring back the flat time. The
[room of the frame](perf-elastic-preparation.md) has a rise of its own.
