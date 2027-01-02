---
title: Do not pose a looping prop whose whole clip is out of view
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [d66a2753, dfb5d365, 69fd5720]
files: [src/vita/npc_cull.cpp, src/vita/npc_cull.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/me_main.cpp, tools/me_auto_player.cpp]
games: [Mirror's Edge]
---
## Problem

A placed object that plays a looping clip (a flag, a fan) was posed on every frame, wherever it was. On Flight five of six of these poses were thrown away: no bone was in view.

## Cause

[The kept bounds of a prop](perf-prop-pose-bounds.md) hold for one pose. A looping clip gives another pose each frame, so [such props were left out](rejected-prop-loop-bounds.md) until there was a bound over the whole clip.

## Change

`npc_clip_sphere` makes one sphere per prop and clip when the characters load. It holds the bone spheres of every frame, at any time of the clip:

- The root lies between its keys, so the centre is the middle of the box of its keys and its bind place.
- A turn keeps lengths. A bone is never farther from its parent than its longest offset, so the lengths add up from the root.
- Each bone carries the sphere of the whole mesh, as in the test of one pose. Its radius is taken 1.3161 times as large (the fourth root of 3), the most that a turn can add to the radius under an uneven scale.

`capture_props` places this sphere with the matrix of the actor. If it is out of view, the prop is not posed. Otherwise all goes on as before.

`prop_clips_slow.flag` (host: `ME_PROP_CLIPS_SLOW`) poses them all again. The log prints `ME prop_clips_slow=`.

## Why it is safe

The pose goes only to the drawing. It lies in a buffer of the capture that nothing else reads. The one thing that the capture writes into the game is `LastRenderTime` of a prop that is in view, and `PlayerCanSeeMe` reads it. A wrong rejection would hold it back, so the proof looks at it.

## Proof

`ME_CHECK_PROP_CLIPS=1` poses every prop and looks whether a rejected one has a bone in view. Code of 36044aef, on a stage with all nine zones.

| Run | in view | passed over | posed for nothing | wrong |
| --- | --- | --- | --- | --- |
| Flight seed 1 | 18,444 | 90,335 | 2,723 | 0 |
| Flight seed 2 | 18,389 | 89,994 | 2,427 | 0 |
| Flight seed 3 | 18,385 | 90,588 | 2,449 | 0 |
| deaths | 12,794 | 63,688 | 1,155 | 0 |

`ME_ROUTE_STATE_HASH=60` writes a hash of `LastRenderTime` of all actors after each tick and of every property of every object, also of those that the game made, after each 60th. These files are the same, and so are the skinned vertices of every frame:

| Run | ticks | whole states | objects made in the game |
| --- | --- | --- | --- |
| Flight seed 1 | 18,103 | 302 | 529 to 4,082 |
| Flight seed 2 | 17,968 | 300 | 529 to 4,102 |
| Flight seed 3 | 18,111 | 302 | 529 to 4,089 |
| deaths | 10,228 | 171 | 529 to 3,847 |

Two comparisons gave this table. This flag and the [search for the drawn actors](perf-npc-scan.md) on and off, on a stage without the collision of E1, which shifts the arrival of one level by 18 ticks. Then these two together with the flags of the [movers](perf-mover-bindings-kept.md) and the [mesh frame](perf-mesh-frame-from-kept-bytes.md) and the 50 older speed switches that keep the game the same, on the whole stage.

A first version of the hash saw only the objects that came from packages: no guard, controller or weapon. Its results are not used here.

Controls. A program that spoils one timer, one weapon or one enemy of a guard at tick 7075, or takes one tick from him, is red at exactly that tick (`ME_ROUTE_WRONG`). Two runs of one program give the same file. A program that rejects every looping prop gives another one from tick 334 on. The hash of `ME_ROUTE_COST`, places and physics only, is the same on all 18,103 ticks of that wrong program, so it proves nothing here. A program built with `ME_HOST_CHECKS=0` plays the same.

Unit case `npc_clip_sphere_holds_every_pose`: 2,400 random poses of 40 random skeletons, with turns and uneven scales. Every bone sphere lies in the sphere of the clip, and the fullest one reaches more than 80 % of it. Three mutations each make it fail: the parent's reach left out, only the first key read, the bind place left out.

## Gain

Host: MEASURED, Flight seed 1, two runs each way, instructions of the props part of the capture.

| | before | now |
| --- | --- | --- |
| mean of all ticks | 72.4 and 72.4 k | 46.8 and 47.0 k |
| ticks 6,000 to 12,000 | 83.3 and 83.4 k | 47.5 and 47.8 k |

Vita: not measured. COMPUTED: 0.14 to 0.19 ms per frame from the instructions. The memory that the poses no longer touch is not counted.

## Limits and reuse

A long chain of bones makes a large sphere. Such a prop is posed near the edge of the picture and thrown away as before.
