---
title: The graph of a prefab is a template, only the graph of a level runs
kind: rule
scope: engine
status: host-proven
commits: [e67cd5e0]
files: [src/core/kismet.cpp, src/core/kismet.h]
games: [Mirror's Edge]
---
## Problem
A level package also holds the prefabs it places, each with its own Kismet graph. When a level arrived by streaming,
or came back after a death, those graphs were started like the graph of the level. In Mirror's Edge, 156 packages hold
460 of them, with 238 "level loaded" events.

They act on the actors inside the prefab, which are templates. Nothing they move can be seen. They still cost three
things: endless movements on each tick, the sound of a template, and random draws. The script has one random stream, so
two draws by the template of a fan changed the cars and the timing of the guards minutes later.

## Cause
`Kismet::add_level_package` started every root sequence of the package. The levels loaded at the start were filtered
already.

## Change
`Kismet::graph_owner` follows the outers of a sequence up to the first object that is not a sequence. A graph runs only
when that owner is an `Engine.Level`. The filter is on for the Mirror's Edge profile, where all levels were checked.

## Why it is safe
A placed prefab has its own copy of the graph, below the graph of the level. That copy still runs. Over all chapters:
- All 632 levels with a sequence list exactly their own root sequence in `GameSequences`.
- No graph of a prefab refers to an object outside of its prefab.
- 1321 of 1328 placed prefabs have their copy below the level. The seven others are four lifts
  (`SPT_Elevators.MP_Elevator01`) and three fans (`PF_ACRooftop_04`). They have no graph on the PC either, and the old
  behaviour moved their template only.
- The only level with content and without a sequence, `Stormdrain_StdE_Bac`, holds no prefab graph.

## Proof
PC: `UWorld::AddToWorld` (0x00b848a0) walks `GameSequences` of the level (offset 0xa0) at 0x00b84e51. It adds each entry
to the root of the persistent level and calls its `BeginPlay` (virtual, offset 0x198). Nothing else of the package is
started.

`me_flight_prefab_graphs_stay_templates` fails without the change: 7 of the 8 prefab graphs of the Office had started.
It also asks that the graphs of the levels run, with their nested sequences and their events.

Flight, from the start to the Plaza, one binary with and without the rule:
- The rows are the same until frame 8178, when a prefab fan of `Escape_R1` drew two random numbers.
- Later rows differ. At frame 9000 there are 11 enemies and not 7, because a guard event comes earlier.
- With the old behaviour and a random stream of its own for the prefab graphs, all 30 rows and all 3135 actions and
  events of the levels fall on the same frames as with the rule. So the shared random stream was the only effect.

## Gain
Counted on the Mac host on the same route, with the same rows on both sides. Mean of 500 ticks, instructions of the
Kismet tick:

| Zones | Old | New | Fewer |
| --- | ---: | ---: | ---: |
| Rooftops before the Office (no such graph) | 185,558 | 187,416 | none, noise of the count |
| Office, f3500 to f6000 | 64,513 | 61,052 | 3,461 (5 %) |
| From `Escape_R1` to the Plaza, f8500 to f16000 | 271,830 | 257,073 | 14,757 (5 %) |

No effect on memory above the noise between two equal runs. Not measured on a console.

## Limits and reuse
A route recorded before this change can play differently after the first level that holds such a graph.

A comparison with the PC, frame by frame, is not possible here: the original seeds its random numbers with the time.

The rule comes from the engine, so it should hold for other UE3 games. Check that their levels fill `GameSequences`
before the filter is opened to them.
