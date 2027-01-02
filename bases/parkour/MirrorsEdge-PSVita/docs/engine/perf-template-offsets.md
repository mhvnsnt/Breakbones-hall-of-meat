---
title: Reuse ordered object offsets when copying animation trees
kind: perf
scope: engine
status: host-proven
commits: [068b6d7f]
files: [src/core/world.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem

Each bot can copy a large animation graph while its factory tick is still running.

## Cause

Reflection walked all scalar and object properties of each node and nested structure, even when many nodes shared a class.

## Change

Build an ordered list of object and component offsets. Flatten fixed structures in declaration order. Record the stride and element descriptor for dynamic arrays and read the actual storage at each visit. Share layouts on the current thread until the world or linker revision changes.

## Why it is safe

The original depth-first remap, alias map and subobject creation order are unchanged. No object values, array lengths or instance pointers enter the layout. Class and property references are discarded before use in another world or after link or unload.

## Proof

The synthetic template test passed with two array sizes, shared components, self references and an array-only child. Host instrumentation compared every creation index, ID, name index, suffix and path, plus final actor names after assignment. All 12,753 VM creations and 775 spawns matched in order across the five tapes. The full normal suite had 884 passes, two partial, 675 skips and no failures. All 13 targeted checks ran, including five with retail data. Both plain and freshly cooked runs matched aeb0ff5f with ME_CHECK_BINDINGS, ME_CHECK_PATH, ME_CHECK_TELEPORT and ME_CHECK_MUSIC enabled. All frame hashes, draws, traces and prop bytes matched. Vita cross-build passed.

## Gain

Host medians of three alternating runs, total milliseconds in unrestricted template copies per tape. Rooftop 5.90 to 5.21, E3 3.24 to 2.76, Plaza 3.07 to 2.74, move30 4.17 to 3.93 and Paper 1.32 to 1.21. The improvement was about 0.1–0.7 ms over each whole tape. It cannot be credited to each spawn. Object logging was off for these timings. Vita not measured.

## Limits and reuse

A thread retains its current layout tables until the next invalidation or thread exit. Measure the factory scope and free memory on the device. Core changes require a fresh cook.
