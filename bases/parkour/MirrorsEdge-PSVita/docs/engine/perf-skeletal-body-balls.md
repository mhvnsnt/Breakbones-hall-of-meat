---
title: Bound a guard's bodies from his hips before posing him
kind: perf
scope: engine
status: host-proven
commits: [a696d6e8, a0b32d93, fd054897, fbb66554, 6c3c8e09]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/core/animtree.h, src/core/animtree.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
TdPawn.PlayFootStepSound casts a box and then a ray straight down for 80 units. In the Office fight each actor trace of such a
script Trace cost 222,000 instructions. On one Flight run 780 bodies near a footstep got the full test and one was hit.

## Cause
The [reach of a body](perf-skeletal-line-reach.md) is measured from the actor. For a pose that waits it adds the longest root movement of
every active clip, so it was 950 to 4,900 units, and 390 for a sampled pose. A guard's bodies stay within
131 units of his hips. 545 of the 780 had their whole pose built to learn that. The test then
looked up the bone of each body by comparing names.

## Change
Keep the bone and the size of each body per physics asset and mesh. Find the last bone above all bodies, the hips. When the
old reach cannot reject the segment, pose the [chain down to the hips](perf-pose-bone-chain.md) alone, and bound the limbs from there with
their bind lengths and the excursions of the active clips on those bones. Keep that ball until the pose changes. When
the ball does not reject either, pose the bones and test only the bodies whose own ball the segment meets.
ME_SKEL_BALL_SLOW and ME_SKEL_BODIES_SLOW on the host, or skel_ball_slow.flag and skel_bodies_slow.flag, select the old paths.

## Why it is safe
The argument for the limbs is the one of the old reach, on fewer bones. The hips have their exact place. If root motion or the leg
correction moves a bone below the hips there is no ball. The question about the hips keeps the inputs of the waiting pose, so a
later reader gets the pose of that moment, as when the whole pose was built. The nodes visited do not depend on the bones asked for. The
order of the bodies and the exact test are unchanged. Loading and unloading clear the kept bodies.
With the [pose plan](perf-pose-bone-chain.md) the ball reads the clips and the aim of the plan, and the hips come from it, camera controls included. A body
whose BoneName changes makes the list again: me_sp01_patrol_disarm_fire_and_drop clears one and moves one to another bone, and compares with the full loop.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3, and with both switches on seed 1.
ME_CHECK_SKEL runs the old loop over every body beside each answer and compares time, body, place and normal: 25,997
rejected and 1,358 tested on seeds 1 to 3, 0 differences. ME_CHECK_POSE_CHAIN: 634,654 bones and 13,713 later poses, 0 differences. A
quarter of the size, for the hips ball or for the ball of one body, stops the run at the first wrong skip. The first version
kept its list after a bone name had changed, and me_sp01_patrol_disarm_fire_and_drop failed. That case now also ties a body to
another bone and compares six rays with the full loop.

## Gain
Host, mean of seeds 1 to 3, millions of instructions per Office tick. Collision median 1.142 to 1.117, p95 2.352 to 2.192, mean
1.257 to 1.204. Tick p95 6.782 to 6.590, mean 5.773 to 5.727. The new ball reaches 131 units for a sampled pose and 133 to 309, median 189, for one that waits.
The actor part of a script Trace falls from 222,000 to 149,000 instructions. Memory: 20 bytes per body and one byte per bone for each
asset, and 20 bytes per animated mesh.

Vita: not measured yet.

## Limits and reuse
A guard who is drawn needs his whole pose in the same frame anyway, so the console may gain less than the host. What is left of a
footstep is the walk of the animation graph for the old reach, about 20,000 instructions per guard, and the
scan of the candidate actors, once for the box and once for the ray.
