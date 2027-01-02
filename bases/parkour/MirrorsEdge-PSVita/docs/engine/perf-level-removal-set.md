---
title: Remove a level in one pass over the native tables
kind: perf
scope: engine
status: host-proven
commits: [7d357218, fccfe207]
files: [src/core/object_set.h, src/core/world.cpp, src/core/streaming.cpp, src/core/linker.cpp, src/core/vm.cpp]
games: [Mirror's Edge]
---
## Problem
Removing a level took up to 52.8 million host instructions on the Flight route.

## Cause
Each departing object needed a hash node. Every native table looked up the whole set of departing objects,
even when the table had only a few entries. Several tables did this twice.

## Change
`ObjectSet` keeps addresses in insertion order and uses a flat array of indices for membership tests.
`World::release_level` runs Kismet, collision and world cleanup together. Small tables check each key
against the set. The [holder list](perf-departure-holders.md) identifies survivors whose base, attachment
or component links need to change.

`fccfe207` puts back one thing the pass had dropped. The components in the list of a leaving actor lose
their owner and `bAttached`, as those of a destroyed actor do.

## Why it is safe
Between release and collection the set can only grow. If its size changed, the final pass repeats cleanup
with the complete set. Membership tests never dereference a key. The collector still clears references and
returns slots in the original order. Check mode also searches every survivor for missed links.

## Proof
The original host comparison of 31681c67 against a99d2216 covered 66,224,466 actor rows over 16,947 frames
and 848 property snapshots. All hashes matched.

Without `fccfe207` a component of a leaving actor stayed attached until the collection. The case
`w1_stream_unload_culls_spawned_pawn_controller_and_owned_meshes` passes on 7d357218^, fails on 7d357218 and
passes again on `fccfe207`. It was skipped on this data, so nobody saw it. Flight from Start to Plaza, seed 1,
218,144 leaving objects and 22,383 leaving components:

| Components | Before | After |
|---|---|---|
| in the list of their leaving owner after the release | 24 | 0 |
| still attached | 0 | 0 |
| that stay in the game, with a leaving owner | 0 | 0 |

All 24 were freed in the same tick, so the game showed nothing. The first course of the prologue unloads no
level. Two cases of Mirror's Edge now hold this and fail without the repair:
`me_flight_a_level_leaves_without_a_script_call` and
`me_flight_story_streams_each_zone_from_the_one_before`. The actor hashes of seeds 1 to 3 did not change.

## Gain
Host measurements from the original Flight runs on the Mac include the
[code check change](perf-departure-code-check.md). One clear of St1_Spt fell from 52.8 to 11.5 million
instructions and R1_Spt from 40.0 to 7.9 million. Counts include concurrent work in the process.
Vita frame times remain unmeasured.

The repair keeps that gain. World step of all 41 departures of the route, PC host with other work on it, best
of three runs per level: 24.4 ms before, 27.6 ms after. The dearest level takes 1.65 and 1.75 ms. Two
runs of one program differ by more than that.

## Limits and reuse
A component that is not in the list of its owner keeps the owner until the collection (350 on that route:
parts made for an actor and never attached). The version before this change left them too.

Use this shortcut only when no script can run between release and collection. A native subsystem that keeps
object pointers outside reflected storage must still register an unload listener.
