---
title: Finish an arriving level at once while a film holds the player
kind: platform
scope: engine
status: host-proven
commits: [f347a9e8]
files: [src/core/streaming.h, src/core/streaming.cpp, src/core/me_sp01.cpp, tests/tool/test_flight_departures.py]
games: [Mirror's Edge]
---
## Problem
After the skipped film of the Office the console showed the policemen's level 2.2 s after the checkpoint. The PC shows
it after 0.4 s, and the player is free after 1.6 s. The player could see the policemen appear.

## Cause
The level was [prepared ahead](platform-level-preparation.md), so its arrival is 0.2 s of work. The PC does this work in
one [visit](rule-stream-visits.md) and waits ten ticks before the next one. The console has 1 to 18 ms per tick for it.
It cut the visit in four parts, transfer, collision, startup and publication, and waited ten ticks after each part.

## Change
A film holds the player when the controller has `bCinematicMode`, `bIgnoreMoveInput` and `bIgnoreLookInput`. In these
ticks, and only for a level that the game wants now:

- the share of the tick is 60 ms;
- the rest of a visit goes on in the next tick. The ten ticks come after the whole visit, as on the PC.

A level of a hint keeps the normal share, or the film itself would stutter.

`E0/stream-held-us.txt` on the console and `AMR_STREAM_HELD_US` on the host change the 60,000 us. Zero turns it off.

## Why it is safe
The steps and their order are the same. The ticks before the first visit do not change. The player can neither move nor
look during the long ticks. Without a slice time, as on the host by default, nothing changes.

## Proof
The Flight route with the console's delays, from `Office_AfterCS` to the visible level:

| | Before | After |
|---|---|---|
| Film skipped | 44 ticks | 13 |
| Film watched | 44 ticks | 13 |

Three ticks take more than the normal share, all after the film. `test_console_delays_hold_no_level` requires fewer than
33 ticks, at the console's speed and 30 % below it, and no long tick outside the lock.

## Gain
31 ticks, 1.0 s. The console has not played it yet.

## Limits and reuse
The startup of a level cannot be divided. It took 75 ms on the console here, so a tick can be longer than 60 ms.
