---
title: Merge packed boolean writes and trivial struct copies during instantiation
kind: perf
scope: engine
status: host-proven
commits: [87ebf9f3]
files: [src/core/streaming.cpp]
games: [Mirror's Edge]
---
## Problem
Building instances spends a large fraction of a synchronous tick copying class defaults.

## Cause
A previously compiled plan grouped scalar fields but called the generic dispatcher for every boolean bit and every vector.

## Change
Coalesce consecutive boolean operations on the same word by OR-ing their masks. Merge byte-contiguous struct copies only for structs the linker proved trivially copyable with matching stride.

## Why it is safe
The source and destination classes must match. Masked writes preserve unrelated bits. Padding, arrays of owning values, strings, delegates and fallback copies keep their previous semantics. The destination is a separate fresh or reset buffer.

## Proof
Graph, dispatch and actor digests matched at all 15 staged checkpoints. Deliberately dropping copied boolean bits failed the R1 staged replay at the placed-input collision identity check during setup, before the first digest.

## Gain
Host measurements follow. Vita performance remains unmeasured.
Callgrind measured 326,305,247 instructions in reset_value before and 119,270,043 after at the Avenue arrival. Inclusive StreamInstancer::ensure fell from 1,051,236,085 to 844,220,949. See the [replay notes](../ME_FLIGHT_GAME_THREAD.md).

## Limits and reuse
Keep copy plans local to the instancer. Rebuild on every transaction. Only merge structs with the linker's exact-copy proof.
