---
title: A dead policeman lands without a sound, as on the PC
kind: rule
scope: engine
status: host-proven
commits: [000ac1cc]
files: [src/core/me_ragdoll.cpp, src/core/me_ragdoll.h, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/animtree.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The figure of a dead policeman told nobody what it touched. Its script has three landing sounds, so a first version played them. The PC does not.

## Cause
`Dying.BeginState` of the policeman asks for the contacts of his body (`SetNotifyRigidBodyCollision`, 0x00d46990) from 150 units a second on, and
`Dying.RigidBodyCollision` chooses a sound by `ContactVelocity[1].Z`. The first version took the policeman for side 1, a guess. He is side 0, and
side 1 is the ground, which does not move. The fault is in the game's own script, and we keep it.

## Change
READ in the PC executable 58de3df2 and in the script:
- The script takes the first contact: a normal with |Z| over .5 and `ContactVelocity[1].Z` under -500, -300 or -200 give `BodyFallHard`,
  `BodyFallMedium` or `BodyFallSoft`, at the place of the body.
- 0x00f8d5c0 fills `ContactInfos` with the place, the normal and the speed of the two sides at that place. 0x00ea65d0 hands the list on without a
  swap and tells the script beside it which side is his; the script does not look. 0x00ea6840 compares the threshold with the speed that the body
  of the first bone kept from the tick before, for a contact of any part.

`MeRagdoll` keeps the contacts of a tick, one for each part, support and step, when the component asks for them. `me_tell_fallen` tells them after
the tick of the body, with the figure as side 0 and the ground as side 1. `me_tell_components` fills the third argument of the event.

With `loose_new.flag`, `RigidBodyIsAwake` answers for a figure that fell. The live channel mask applies to each part against
boxes, grenades and dropped weapons (0x00d46630, 0x00d46560). One sphere encloses the parts at their current places. A loose
body outside it by more than its own reach costs no tests against the individual parts.

A pickup used to fall again in each step after the two bodies had exchanged impulses. Its weight woke the figure on the
next tick, restarting the two seconds before the figure settles. Now the contact points support the pickup in each step
after gravity. Only a closing speed above the loose body's sleep energy and a push above the contact threshold wake the
figure. The pickup waits for its support to settle. These thresholds are choices of our solver.

When the box lies underneath, the figure needs that support instead. Each part keeps the most upward contact plane and
its speed for the next pose tick. The joint solver projects the part against that plane and applies friction relative to
the surface. This contact counts towards sleep without sending a second landing event or pushing the box through the floor.

The pickup gets `RigidBodyCollision` after the step, with its own component first, the fallen mesh second and both point
speeds from before the push. Its script plays `CollisionSnd`.

## Why it is safe
- A figure whose component does not ask keeps nothing.
- The pickup must ask for contacts and meet its script threshold. The report keeps the order measured against a weapon,
  with the policeman on side 1. The ground contact still has the policeman on side 0.

## Proof
- MEASURED on the PC, one fall, `reports/ragdoll-pc/parapet-landing.tsv`: in all 8 contacts with the ground the policeman is side 0, with a speed of
  -181 to -346, and side 1 has a speed of 0. None of the three sounds is played.
- `me_sp01_bot_dead_body_lands_without_a_sound_as_on_the_pc` gives these 8 contacts to the script: no sound. With the two sides changed it plays 4,
  so the script and the ear of the test work. Then two falls in our scene: contacts that are fast enough, no sound.
- MEASURED on the host, on g21 127e41f68: green, 7 and 15 landings that are fast enough, no sound. With the two sides changed in `me_tell_fallen`
  the same case is red, 7 and 13 sounds.
- `me_sp01_bot_full_ragdoll_takes_loose_channel` checks the same blow with the channel off and on.
- `me_sp01_bot_full_ragdoll_sleeps_with_a_dropped_weapon` drops a flat pickup across the hips at 30 Hz. Before the fix,
  both bodies were awake at eight seconds, with ten shape tests in that tick. After the fix the weapon plays its cue,
  both sleep by five seconds and stay asleep through eight seconds, with no more sounds or shape tests.
- `me_sp01_bot_full_ragdoll_sleeps_on_a_loose_box` and its `_already_asleep` case drop the figure on a wide loose box,
  initially awake or asleep. With support only for the pickup both tests failed as the box went through the floor.
  Both now check the height of the top and the hips, and three seconds of uninterrupted sleep and silence after five seconds.
- Not run on the console.

## Gain
The policeman lands silently. A dropped weapon can sound on contact and come to rest on him.

## Limits and reuse
- For the ground, `OtherComponent` is empty and the level is not told of the contact. The landing script still receives
  only contacts with the level. On the PC all nine calls to the policeman against his weapon were silent.
- The two solvers exchange impacts once per tick and hold the figure at its current pose during the loose steps.
  The host test uses a box and a level floor. It does not reproduce the trajectory or count of weapon sounds in the
  PC parapet fall.
