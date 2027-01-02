---
title: Scenery is left out beyond its own draw distance
kind: rule
scope: engine
status: host-proven
commits: [bd9ebd04, 27c51941]
files: [src/vita/draw_reach.h, src/vita/scene_lod_stream.cpp, src/vita/level_resident.cpp, src/core/player.cpp, src/core/mesh.cpp, tools/me_sp01_cook.cpp, tools/me_decal_cook.h, tools/me_stream_cook.cpp]
games: [Mirror's Edge]
---
## Problem
The makers gave many placed meshes a distance beyond which they are not drawn. We drew them at any distance: more work
than the PC does, and far away things that the PC does not show.

## Cause
The cook joins objects into scene draws and did not keep the distance.

## Change
The PC tests each object once per view, before anything else (0x00CE3070 to 0x00CE30F5). It is left out when the squared
distance from the eye to the centre of its bounds, times the square of F, is above the square of its CachedCullDistance;
0 is no limit. F is the field of view over the DefaultFOV of the camera (0x00B40245), so a closer look shows more.

The cook writes the centre and the distance of each such object to `reach.tsv`, by draw. `me_stream_cook` turns that into
`levels.reach`, beside the level pack. The stream then gives every cluster of a draw that is too far the state "not drawn",
once for each new camera.

- A fence joined from several panels, or a decal on several surfaces, goes only when all of its objects are gone.
- A decal has no distance test of its own on the PC (0x00DB4A70, 0x00DB6D80). It goes with the surface it lies on.
- Level geometry, plastic strip doors and moving objects have no row: they are always drawn.

## Why it is safe
`levels.reach` holds the digests of the scenes that the pack was made from. A missing file, or one of another cook, means
no limit at all, and the log says so. `draw_distance_off.flag` does the same by hand. No draw is split, so the number of
draws can only fall.

## Proof
Unit cases `lod_stream_leaves_out_what_is_beyond_its_draw_distance` and `draw_reaches_file_round_trip`, and the cases of the
stream, the resident levels and the scenes: no failure. The changed console files compile with the console compiler.

The nine scenes of chapter 1 were cooked with it: 3,945 objects have a row. A second reader of the packages, written apart, gives
the same centre (within .08 units) and the same distance for the 3,665 that it can read, and contradicts none. The other 280 take
their mesh from an archetype, which it does not follow. It also finds 29 standing objects with a distance that have no row: they
are always drawn.

Way of a whole console run through the new pack, seven parts, 10,200 frames, the direction of the eye taken from the way, some
frames with a closer look: the rule of the PC, worked out again per object in double precision, against each cluster of the
stream. Nothing drawn that must be gone, nothing missing that must be drawn. A draw that comes back can start at another level
of detail than one that never left, like a draw that was outside the view.

Not proven: a picture beside the PC, a run on a console, a pack that passes `--check` of `level_pack.py` (the trial used
collisions of an older cook, so the check of their source refused it).

## Gain
Small, less than thought before the code. On that way 1 to 8 draws of 300 to 540 and .3 to 1.6 % of the triangles go. The stream
already leaves out what is under 14 pixels, and most objects beyond their distance are that small. The earlier estimate of .3 to .6 ms
is too high. Its worth is to show what the PC shows.

`levels.reach` of chapter 1 is 115 KB.

## Limits and reuse
Only the streamed levels have it. The scenes that load whole (the tutorial, the first zones) keep drawing at any distance.
A distance set by script while the game runs is not followed; none was looked for. The game has none on its moving meshes,
people or particles, in the 9 packages that were read.
