---
title: Let a falling ragdoll land on simple collision
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [b1ae6cee]
files: [src/core/me_ragdoll.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Nine dead bots kept falling below the street during Flight's Office vent. Their bodies stayed awake
and traced the world twice per frame. The lowest body reached Z ?156950 on the host.

## Cause
The support ray forced complex collision (0x20000). The street under the bots is the BodySetup box
of Escape_Off-R1_Slc StaticMeshActor_40. With the box excluded, no body recorded a contact, so
the solver could never accumulate the 0.4 seconds of quiet supported motion needed to sleep.

## Change
Clear that bit on the ragdoll support ray alone (0x20086 to 0x86). Keep the existing world filter,
sleep test, pawn lifetime, collision file format and every other caller unchanged.

## Why it is safe
PC GOG executable, image base 0x400000, from the Office review's static disassembly.
The StaticMesh registration at 0x00BE94EA and 0x00BE954C associates UseSimpleRigidBodyCollision
with offset 0xCC. The default initializer sets it to true at 0x00BE3DE6, as it does for
UseSimpleLineCollision at 0x00BE3DDA. StaticMeshComponent tests the rigid flag at 0x00D4D3E8.
True goes to BodySetup via 0x00D463C0, with no body if it is absent (0x00D463FB).
False allows per-polygon collision for fixed bodies (0x00D4D413). This establishes the source
of the collision shape. Our per-bone support rays remain an approximation of the physics solver.

## Proof
The original disarm and two floor cases in `me_sp01_bot_disarmed_body` use the retail bot,
16 bodies and 15 joints at 30 and 60 Hz. The old code failed 16 checks on a box tagged as
CollisionSource::Box. A synthetic group alone had hidden the defect. A second mutation rejecting
StaticMesh hits failed 16 checks on the two-triangle floor alone. All three cases now sleep
within three seconds, with a stable final pose and a working return to animation.

Replay `tools/routes/flight.route` at 48e28c75 with the host player from f2a3af65, 30 Hz,
AMR_STREAM_UNITS=0 and the stages cooked from each build. Count awake advances, fixed steps and
actual support rays after the cached-plane check in frames 8319 through 8950 inclusive.
The nine assault bots all sleep by frame 8358. At the first touching body of each sleeping bot,
the support plane and a pawn sweep (radius 30, half-height 90, subtract 90 from the hit center)
both give the street at Z ?32. Frames 8100?16200 inclusive agree on zone, death flag and
player position to the logged 0.001 units on all 8,101 samples.

## Gain
Host, eff0e748 versus this change, over the same 632 ticks. Frames with awake bots fall from
620 to 39, fixed steps from 11,052 to 580 and support rays from 156,665 (zero hits) to 249
(249 hits). Vita timing is pending. Repeat the Office vent and the solar panels on the console.

## Limits and reuse
The ordinary line groups are a proxy. Reading the tagged booleans on every non-default StaticMesh
in 641 campaign packages (2,201,848 exports) gave 38 line-false and 39 rigid-false meshes.
15,800 of 15,801 agree. The exception is Engine export 25038, EditorMeshes.TexPropPlane
(line true, rigid false). Edge_Pt2 and Factory_Arena import it, but neither has a mesh component
referencing those import indices. Legacy groups can admit both shapes. Before reusing this in
another game or changing the cook, carry the rigid flag separately and test overlapping shapes.

The automatic route crosses E6 at frames 11059?13591. Its one PatrolCop_691 starts at 11767
and sleeps at 11798 on Escape_R1_Bac StaticMeshActor_11 at Z ?32 in both builds. It does not
reproduce the owner's roughly 480 slow animation frames near the solar panels. That case needs
a console replay. The normal core revision changes, so use a fresh cook of the integrated build.
