---
title: Dispatch callbacks in stable object and activation order
kind: rule
scope: engine
status: host-proven
commits: [0a8e543b, ae475a0d]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/actor_collision.cpp, src/core/vm.cpp, src/core/vm.h, src/core/matinee.cpp, src/core/animtree.cpp, src/core/audio_runtime.cpp, src/core/me_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
Two runs of the same host executable destroyed different crowd agents first on the same streaming tick. Contact and simultaneous sequence callbacks could also depend on allocator addresses.

## Cause
Removing a level walked an unordered set of crowd action pointers. The allocation address of a spawner determined which SpawnedList was drained first. Ordered pointer containers have the same problem whenever an iteration has observable effects.

## Change
Remember crowd and dummy actions in order of first activation, ignoring repeats while registered. Retain the existing reverse order within each SpawnedList. Walk Kismet aborts in sequence order. For snapshots without a recorded order, use linker slots followed by VM creation order. The order of simultaneous contact departures, Matinee aborts and seeks, shared graph matches and pooled audio ties uses these ranks. Matinee rigs use first authored target order, then attached children in actor order. The existing missing-clip test requires targets absent from the world actor list. Animation sequences and leaf reductions use traversal and first contribution order respectively.

## Why it is safe
A pointer still identifies a key. Only the order of visiting different keys changes. The rank is used while the objects are live and is never retained across collection. Snapshot before calling script, or recheck the current membership after each callback. The PC evidence establishes reverse removal within one spawner. It does not establish order between spawners. First activation is a runtime choice.

## Proof
The [audit and reproduction](../SCRIPT_ORDER.md) include the varying control, state comparisons and the synthetic contact check. Five runs from the same executable at different addresses produced identical dispatch, graph and membership digests at all 16 checkpoints before the complete build and at all 36 checkpoints in its expanded route tests. Reversing the linked ranks in a private executable failed all three ordering checks.

## Limits and reuse
Use an authored order where it exists. Stable rank is a fallback for simultaneous operations without an established order. The comparison covers the three recorded game paths. New code can reintroduce the fault through pointer sorts or first-match scans even without a hash table.
