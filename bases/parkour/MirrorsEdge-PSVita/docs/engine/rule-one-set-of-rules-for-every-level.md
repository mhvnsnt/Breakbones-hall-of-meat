---
title: The tutorial has the same rules as the chapters
kind: rule
scope: game
status: host-proven
commits: [fe818b65, aacad522]
files: [src/core/me_world.cpp, src/core/me_world.h, src/core/me_sp01.cpp, src/core/me_sp01.h, src/core/kismet.cpp, tools/pc_function_bench/host.cpp, tests/unit/test_me_walking_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Some Kismet actions did nothing in the tutorial and worked in every chapter. `SeqAct_SetFloat` is one of them.

## Cause
A switch, `set_retail_extent`, turns on the rules of the retail game. The first game of this engine needs it off in some of
its levels. `sp01::Session::prepare` turned it on, and only the chapters go through a `Session`. The tutorial is a `MeWorld`
alone, so it kept the old rules. The recordings of the PC did not show it: what she does in them goes through the
movement of `TdPawn`, which does not ask the switch.

## Change
The constructor of `MeWorld` turns the switch on and its destructor puts back what was there. The tutorial, the chapters, the
tools and the tests all go through it. `Session` no longer touches the switch. The host of the function bench, which
builds a world by hand, turns it on too.

These places read the switch and are now the same in the tutorial:

| Where | What the tutorial gets |
| --- | --- |
| `kismet.cpp`, `SetFloat` | 4 nodes work. Two of them set the delay before the picture comes back to .1 s, for the first reset of a lesson |
| `kismet.cpp`, attach and teleport | 4 and 5 nodes, nothing new: a line with the name of the map did it already. That line is gone |
| `kismet.cpp`, cinematic mode, add, subtract, `SetObject`, `SetMesh`, `SwitchClass`, object lists | no such node in the tutorial |
| `kismet.cpp`, `SetInt`, `SetBool`, switches; `matinee.cpp`, path of a move | nothing: they asked for the game already |
| `natives_engine.cpp`, `SetLocation`, `SetCollision`, `SetDesiredRotation`, `Trace`, physics None and Rotating | the retail rule for every script call |
| `movement.cpp`, walking and falling | the general movement, and the tools that use it. Her own steps go through the movement of `TdPawn` and do not change |
| `animtree.cpp`, materials of a static mesh | keeps the short list of materials that a trace reports |

## Why it is safe
The chapters have run with these rules since they exist. No level of Mirror's Edge has other rules on the PC.
The levels of the other game do not create a `MeWorld`.

## Proof
- `me_walking_sp00_the_tutorial_has_the_rules_of_the_chapters`: a delay of the tutorial goes from 0 to .1 s when Kismet sets
  it, and the switch comes back afterwards. It is red when `MeWorld` does not turn the switch on.
- The 90 unit cases of the tutorial, each in its own process, before and after: the same results. 88 are green. Red both
  times are `me_walking_sp00_plank_edge_and_railings` and `me_fall_death_sp00_first_gap` (fallback reads of a sound bank).
- The 11 tapes `sp00_*` recorded on the PC, played by us before and after: the same bytes.
- `me_course`, 6 seeds at 30 and at 60 Hz: 12 runs reach Celeste, with the same bytes before and after.
- `me_sp01_vita_rooftop_escape_sp00` sweeps the roof with the general movement: other contacts, still never trapped.
- Function bench, 459 cases with the switch on: 422 give the bits of the PC and 13 cannot run here. The 24 that differ give
  the same differences with the switch off.
- All 9 attach and teleport nodes of the tutorial, started one by one, move the same actors to the same places.

## Limits and reuse
- `MeWorld` puts the old value back when it goes. Two of them alive at once must go in the reverse order. The console and the
  tools destroy a level before they make the next one.
- The course goes from the start to the meeting with Celeste. The automatic player goes through every lesson to the question
  at the end (`tools/routes/tutorial.route`, [Automatic player](../FLIGHT_PLAYER.md)).
