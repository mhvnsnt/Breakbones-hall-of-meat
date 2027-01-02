---
title: A prop held by the player uses the rotation rule of a child bone
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [1bbce7ac, 6e1eed83, b925aa28]
files: [src/core/me_matinee.cpp, src/core/me_matinee.h, src/core/anim.h, src/core/anim_sampling.h]
games: [Mirror's Edge]
---
## Problem
In a cinematic, the sheet of paper that the player takes was turned the wrong way in the hand.

## Cause
In PC animation data (package 536), rotation keys are stored in one way for the root bone and in the opposite way
(conjugate) for all child bones. `AnimBasis::PcRoot` and `AnimBasis::PcChild` say which one applies. A prop can share
the clip of the player: the root of the paper is track 74 of that clip, a bone of the player. Its keys are those of a
child bone, but for the prop it is a root.

## Change
`MeMatineeActor::follow_player_bone` samples the prop's root with the child rule only if:
- the prop plays the same sequence as the player's track, and
- its `Base` is the player's actor.

Every other prop keeps the root rule, **even if its root is not track 0**.

## Why it is safe
The first fix looked only at the track number (6e1eed83). It broke the flags of another scene, whose root is on track
21 but which are attached to nothing. The attachment decides, not the number (b925aa28).

## Proof
Memory of the running PC game, recorded in two scenes. Unit test `me_edge_flags_hang_as_on_pc` compares three flags:
axes within 0.001 and positions within 0.1 unit. `me_cinematic_cast_flight_office_and_player` covers the paper.

## Limits and reuse
Expected in other UE3 games with props animated in the clip of a character, not checked. Xbox 360 clips (package 690)
use `AnimBasis::Legacy`. A prop held by someone other than the player was not observed.
