---
title: Evaluate the AnimTree from flat tables and bound fields
kind: perf
scope: engine
status: host-proven
commits: [d23b2c57, d1c35608, 09c1ca88, 6119c295, 6f3f1854, f6627cbb, 05141210, f6e057cf]
files: [src/core/animtree.cpp, src/core/animtree.h]
games: [Mirror's Edge]
---
## Problem
The player's AnimTree has 86 sequence nodes, of which about 2.5 are active, and three components tick per frame
(`docs/ME_SIM_PERF.md`). Animation was 11.321 ms per frame on the Vita at build Q11, rooftop tape.

## Cause
About 20 maps and sets keyed by node pointer were read on every weight visit, and `Rate`, `bPlaying` or
`CurrentTime` were looked up by name for every node, active or not.

## Change
`AnimTreeRuntime::Impl` in `src/core/animtree.cpp`:
- each node gets a dense index when the tree is bound. Weights, kinds, children, sequence state and bone masks
  are vectors indexed by it. The pointer map remains only for calls from outside;
- offsets and bit masks of the ticked properties are bound once per class;
- `AnimSetName` to clip links, and the quaternions between mesh and component, are resolved once per mesh. A clip
  that is missing is tried again when the anim sets change;
- pose buffers are reused. Within a leaf, tracks that share a key time table share the key search;
- the dense track sampler is inlined.

## Why it is safe
Traversal order and floating-point operations are the same, so bones are bit-identical. Values are always read
from the live object: scripts change `Rate`, weights and synch groups at any time. The tables are rebuilt when
the tree, the mesh or the anim sets change, and released with the level.

## Proof
`me_sim_perf` hashes equal before and after. f6627cbb and 05141210 compare every bone byte, with clips that
disappear and come back. f6e057cf checks eight climb branches at 30 and 60 Hz.

## Gain
Mirror's Edge.

| Scene | Host | Vita |
|---|---|---|
| SP00, 600 ticks, anim (d1c35608 to 6f3f1854) | 0.1073 -> 0.0813 ms per tick (-24.3%) | not measured in isolation |
| Rooftop tape, anim per frame | not measured | whole builds: Q11 11.321, Q12 4.699, Q13 4.072 ms |

f6627cbb entered between Q11 and Q12, 05141210 between Q12 and Q13, each with other changes.

## Limits and reuse
Works for any AnimTree. Native code in `animtree.cpp` still names some `TdGame` node classes. A slow spot is left:
Q14 measured a 210.654 ms frame on a checkpoint reset, 197.570 ms of it in script
(`q14-3e5f668/hardware-report.md`). Detail: [ME_SIM_PERF.md](../ME_SIM_PERF.md).
