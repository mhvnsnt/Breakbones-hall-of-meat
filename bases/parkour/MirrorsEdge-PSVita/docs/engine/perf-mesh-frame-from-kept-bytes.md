---
title: Read the frame and the bones of a mesh without decoding it
kind: perf
scope: engine
status: vita-measured
commits: [0b9fa631, dea8a0ab]
files: [src/core/package.cpp, src/core/package.h, src/core/anim.cpp, src/core/anim.h, src/core/skelmesh.cpp, src/core/skelmesh.h, src/core/animtree.cpp, src/core/animtree.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem

On two frames of Flight, ticks 10,077 and 17,210, the picture capture cost 16.7 M host instructions instead of 0.7 M. Both are the first frame on which a helicopter of a new level is drawn.

## Cause

To place an aircraft the renderer needs two fields of its mesh, the import origin and rotation (`animtree_mesh_import`). The same table serves the sockets. It reads the bones from the first 16 KB of the mesh, but only while the package is open. Once it is closed the engine has only [the bytes that it kept](perf-retain-animations-in-steps.md), compressed, and a read of those used them up. So the table decoded the whole mesh, vertices included, to have it once for all.

## Change

`Package::peek_native_export` gives the first bytes of a kept export and leaves the export as it is. A zstd stream decodes only the blocks that it needs. `load_skeletal_bind_pose` reads the frame, the bones and the materials from the first 16 KB with the same parser as before, and from the whole export if they do not fit there. Neither read uses up the bytes. If they are gone, the mesh is asked from the shared cache as before.

Matinee uses the same function. Until dea8a0ab its question used up the bytes of a mesh of a closed package, and those of a mesh below 16 KB of any package, so a tree could not decode that mesh afterwards.

`mesh_frame_slow.flag` (host: `ME_MESH_FRAME_SLOW`) brings the decode back. The log prints `ME mesh_frame_slow=`.

## Why it is safe

The parser and the bytes are the same, it only stops earlier. The kept bytes stay, so a tree that needs the whole mesh later still finds it. The stream has its own decoder, freed after the read: the one of the full reads would keep the window of the stream.

## Proof

- `me_skel_pc_sp00` (needs `D`, the data root): 22 retail meshes of closed packages give the same frame, bones, parents and bind pose as the decoded mesh, bit for bit. The question decodes nothing, the kept bytes stay, and the whole mesh can still be read after it. It fails with `ME_MESH_FRAME_SLOW=1`. It then asks for the bones as Matinee does, before and after the package closes, and reads the whole mesh. This fails without dea8a0ab.
- `package_retained_native_export_survives_release_and_is_consumed`: the first byte, 100 bytes and all of an export, too many bytes, an export that was not kept.
- Flight seeds 1 to 3 and the deaths route: same ticks, same skinned vertices, same flight and drawn place of every helicopter with the flag on and off.
- Whole unit suite of 342af09e on the Mac: 1,424 pass, 18 fail. The base alone, bca96b84, fails 18 too. A program compared the two lists: the same 18 names.

## Gain

Host: MEASURED, Flight seed 1, two runs each way, instructions of the part of the capture that holds the guards and the aircraft.

| | before | now |
| --- | --- | --- |
| tick 10,077 | 16.88 and 16.84 M | 0.77 and 0.77 M |
| tick 17,210 | 17.01 and 16.81 M | 0.82 and 0.79 M |

The decode does not come back on another tick.

COMPUTED for the Vita: at most 86 ms less on each of the two frames (16 M at 5.4 ms per million). This is an upper estimate. A decode takes many new pages of memory, and the counter of the Mac includes the work of its kernel, about 7,800 instructions per page.

### Vita, trial 12
MEASURED, trial 12, run 3, 24 December, 10,260 ticks from the checkpoint `Office_AfterCS`, one launch with
`mesh_frame_slow.flag` and one without. There is no spread, so read the two frames only.

| First picture of a helicopter | Capture | Picture |
| --- | --- | --- |
| frame 2,983 of the window | 67 -> 9 ms | 99 -> 41 ms |
| frame 9,985 of the window | 62 -> 2 ms | 94 -> 26 ms |

The seven pictures around them take 260 -> 234 ms and 304 -> 233 ms: the time does not come back beside them.

## Limits and reuse

Who uses up kept bytes, MEASURED with a probe in `read_native_export` on Flight seed 1 and the deaths route: `decode_sequence` (231 and 139 clips) and `ensure_mesh` (12 and 5 meshes). Both keep what they decode in the shared cache. No question found its bytes gone.

The other order, a tree first and then Matinee, is closed by [the bones of a mesh do not depend on who asked before](rule-mesh-bones-asked-twice.md).
