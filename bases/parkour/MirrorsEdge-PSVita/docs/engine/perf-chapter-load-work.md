---
title: Reuse package bytes and avoid repeated work during chapter loads
kind: perf
scope: engine
status: proposed
commits: [0f210a05c, ff0f96a5e, db1c12c3d, ad58505db]
files: [src/core/package.cpp, src/core/package.h, src/core/instance.cpp, src/core/streaming.cpp, src/core/streaming.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_runtime.cpp]
games: [Mirror's Edge, Alice]
---

## Problem

Loading a chapter and preparing later levels repeats file positioning, object lookups and audio list construction.

## Cause

A direct read lost the record of the file position. A refill could read part of the previous window again. Full instantiation allocated a hash node per object. Predictive import binding looked up the same live provider twice. The game discarded a wave list that the reader built again.

## Change

Track the stdio cursor separately and retain the overlapping suffix when refilling the window. Store a byte of instantiation state per linker slot during a full load. Record the live import result before private resolution. Check only for the cue label on the game thread when the reader owns the list.

## Why it is safe

A failed seek or short read invalidates the cursor. The reader still bounds the request before copying. Slot lookup requires pointer identity, and partial rebuilds and foreign objects keep the pointer map. Admission still verifies the original live provider, including a miss or a placeholder. Both audio lookups use the same sorted bank rows and chain. An absent label leaves the old plan intact.

## Proof

Four regression tests cover mixed reads, an archetype cycle with overlapping object ids, predictive imports and chained audio banks. In two host comparisons across five routes, the tick, camera and state files matched byte for byte within each pair. The chapter 4 and 5 coverage checks failed equally on both versions. See the [measurements and remaining checks](../../reports/g30-load-stutters/README.md).

## Gain

Host measurements across five pairs per cached chapter show 71–73% fewer package seeks after open and 76–94 thousand fewer C++ allocations on the game thread during boot. The median wall time fell on Flight and Mall and rose by 11 ms on Factory. Predictive imports used about half as many live lookups. The 42 zone preloads during play made zero allocations on the game thread, down from 498. Vita measurements are pending.

## Limits and reuse

Assumes one owner for each open package stream and stable linker slots during full instantiation. The dense table costs one byte per slot even for objects that need no construction. Recheck cache identities and compare cold and warm runs separately. The changes do not bound GPU uploads, collision work or the first frame.
