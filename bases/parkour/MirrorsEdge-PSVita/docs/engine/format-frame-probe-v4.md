---
title: Name every part of the game tick in MEFP version 4
kind: format
scope: engine-in-game-file
status: host-proven
commits: [a436161a]
files: [src/core/perf.h, src/core/world.cpp, src/core/me_sp01.cpp, src/core/animtree.cpp, src/vita/frame_probe.h, src/vita/frame_probe.cpp, src/vita/scene_app.cpp, tools/frame_probe.py, tests/unit/test_frame_probe.cpp, tests/test_frame_probe.py]
games: [Mirror's Edge]
---
## Problem

In the Office fight the console spent up to 5 ms of a tick in "world without a phase". That part had grown by 2.8 ms between two releases, and nothing said what it was.

## Cause

Only script, collision, animation, Kismet and sound had a phase. The native work of the policemen had none. The phases also include each other, so they cannot be subtracted.

## Change

Ten new phases, only for pawns and their controllers:

| Phase | What |
| --- | --- |
| `pawn` | what is left of the tick of a pawn or controller |
| `move` | movement and physics |
| `special` | `TickSpecial` |
| `sight`, `focus`, `aim` | what a policeman sees, faces and aims at |
| `state` | state code and timers |
| `player` | `PlayerTick` and the camera |
| `manager` | the manager of the policemen |
| `pose` | reading clips and blending bones, whoever asks |

Each phase, old and new, is also kept **without the phases inside it**. These add up to the tick of the world, so `own_world` is all that has no name: the actors that are no pawns. `tools/frame_probe.py` prints them as `own ms`, largest first, and writes them as `own_*` in the CSV.

24 values of 16 bits, in units of 2 us, end the record: 216 bytes. The ring keeps its 5.25 MiB and holds 25,480 frames, 14 minutes at 30 FPS.

## Why it is safe

The game never reads these timers. Zones open only for pawns and controllers, about a hundred per tick. `frames.off` closes them all.

## Proof

`frame_probe_phases_without_their_inner_ones_add_up`, the ring tests and the mixed reader test, versions 1 to 4.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Office fight | none | not measured |

## Limits and reuse

A phase opened again inside itself, such as script that calls script through collision, counts for the zone that is open. A phase above 131 ms in one frame reads 131. `tools/frame_probe.py` names such frames, prints `>=131.1` and fills the column `capped` of the CSV; the real time is the tick minus the other phases. Compare `pose` with older files as a part of `anim` and of the unnamed time.
