---
title: Keep the drawn movers resolved when packages come or go
kind: perf
scope: engine
status: host-proven
commits: [10e1a08c, 880df990]
files: [src/core/scene_binding.cpp, src/core/scene_binding.h, src/vita/scene_app.cpp, src/vita/me_main.cpp, src/vita/me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem

On 156 of the 18,024 frames of Flight the picture searched all its moving parts by path again, about 95 at a time. The game thread did this in one piece, at the moment when a level arrives or leaves.

## Cause

[The binding plan](perf-scene-binding-plan.md) forgot every resolved mover in two cases: a new draw list was published, or a package was linked or unloaded. A departure of any actor also moved the rest of the list down, so each slot was wrong and each path was searched.

## Change

| Event | Before | Now |
| --- | --- | --- |
| New draw list | new plan, all paths searched | `replace` carries over each binding with the same component, actor and level. If its baked place differs, the matrix is computed again |
| Packages came or went, same world | all paths searched | the class of the actor is read again at its slot, and the names are compared |
| Actors left the list | all paths searched | the actor is looked for downwards from its old slot |
| Path not known | search from the start of the list | search from the last actor found: the actors of a level stand together |

The field offsets of a class are looked up once per search and shared by its movers.

`mover_bind_slow.flag` (host: `ME_MOVER_BIND_SLOW`) brings the old way back. The log prints `ME mover_bind_slow=`.

## Why it is safe

The plan now keeps the pointer of the actor, for one use: to compare it with the pointers in the live actor list. It is never followed before it has been found there. After that the names from the component up to the package are compared, as before. An actor that took a freed place, or a script that gave the actor another component, fails that test and the path is searched. Another world generation still drops everything.

## Proof

`ME_CHECK_MOVER_BIND=1` compares every binding of every frame with a search by path.

| Run | frames | bindings | wrong |
| --- | --- | --- | --- |
| Flight seed 1 | 18,024 | 2,583,052 | 0 |
| Flight seed 2 | 18,099 | 2,587,450 | 0 |
| Flight seed 3 | 18,148 | 2,592,352 | 0 |
| deaths | 10,259 | 1,833,873 | 0 |
| Flight seed 1, original scripts | 18,024 | 2,583,052 | 0 |

Actors, ticks and skinned vertices are the same on every frame with the flag on and off.

Unit case `mover_bindings_follow_actors_and_packages` (retail tutorial): an actor below leaves, one joins, packages come, the list changes order, length or baked place, a living mover gets another component, another name, or the deleted mark, and a level leaves in the tick of a spawn. Six mutations of the code each make it fail.

## Gain

Host: MEASURED, Flight seed 1, two runs each way.

| | before | now |
| --- | --- | --- |
| frames with a full pass | 156 | 101 |
| movers searched by path | 14,830 | 626 |
| instructions of the full passes, whole route | 271 M | 19 M |
| the mean of them | 1.74 M | 0.19 M |
| the longest | 4.35 to 4.38 M | 2.11 M |
| frames above 1 M | 96 | 3 |

The mean of all frames was 15.06 k instructions in both runs before, and 1.05 and 1.06 k now. The frames without a full pass pay 1.1 k more (54.3 to 55.5 k). On the deaths route the full passes go from 42 to 27 and the searches from 5,337 to 687.

Vita: not measured. COMPUTED from the instructions, 1.6 M less on average on each of the 156 frames: 5 ms at the rate measured on text work (3.3 ms per million), 9 ms at the mean rate of a tick (5.4).

## Limits and reuse

The longest one left (tick 2,723) is a level whose movers are new, so they have to be searched. Path questions forced no entry of [the delayed path index](perf-unload-first-tick.md), before or after.
