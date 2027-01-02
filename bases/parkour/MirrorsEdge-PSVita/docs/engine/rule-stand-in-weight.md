---
title: A stand-in takes its clip with the weight of the track
kind: rule
scope: game
status: host-proven
commits: [0f50b879]
files: [src/core/me_matinee.cpp, src/core/me_matinee.h, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
In two scenes between the roof and the loading bay of the factory chapter, Faith's body and her eyes were up to 18.8 units off
during the first .3 seconds.

## Cause
In such a scene she hangs on a hidden figure, a `SkeletalMeshActorMAT`. The PC gives the slot of that figure the weight curve of
the track (0x00e501a0, 0x00d27140, 0x00cefc10), and the rest is the reference pose of the mesh (0x00cedcb0). Ours showed the whole
clip from the first tick. In the other levels she is hung on the figure when the curve has reached 1, so nothing was seen there.

## Change
`MeMatineeActor::update` blends each bone between the reference pose and the clip while the weight is under .99999. Only for a
`SkeletalMeshActorMAT` whose tree has a slot with the name of the track. This changes the game.

## Why it is safe
From weight 1 on the pose is the one of before, bit for bit. Actors with a single clip and no slot do not take this way.

## Proof
`me_stand_in_takes_the_weight_of_its_track`, on the retail level: 15 ticks of both scenes, 16 of the 30 with a growing weight. Every bone
lies between the reference pose and the whole clip at the weight of the curve, within .01 unit. RED without the blend.
The functions of the PC were READ, no recording of these scenes was compared.

## Limits and reuse
- The case needs `ME_STORY_TABLE`, and `ME_CAMPAIGN_PLAIN` with the factory chapter.
- Not played yet. While the weight grows, one blend of the bones of one figure a tick is the cost, not measured.
