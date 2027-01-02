---
title: The sequence actions of Mirror's Edge, compared with the PC program
kind: rule
scope: game
status: host-proven
commits: [bce79366, 64b916dd, 95baeccc]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/me_training.cpp, src/core/me_training.h, src/core/me_fade.cpp, src/core/me_fade.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h]
games: [Mirror's Edge]
---
## Problem
The actions that a level script calls were written one by one, each for the scene that needed it. Nobody had run them
beside the native code of the PC.

## Cause
The PC shares one end between all lasting actions, 00e08420, and a class may add its own output before it. Ours gave each
action one output. Two actions had only the common path, without their native part.

## Change
All of this changes the game, not played yet.

| What a player could see | PC | Ours before |
|---|---|---|
| The disarm of Ropeburn in chapter 4 | one output, by the button of the player, 0125b010 | both outputs, so both scenes started |
| A guard animation that is stopped or interrupted | the output of the update, 012598b2, and the one of the shared end | one output, so a chain after a looping animation could stop there |
| A guard animation without a pawn that can play it | started, then finished by the next update, 012596a1 | aborted |
| The legs of a guard who starts an animation | turned with the body, 012595a5 | the old direction |
| A guard without a controller | gets the place and the rotation of the animation, 012595ab | not moved |
| A sound on a random guard | the first guard between the two distances from the player, or nobody, 01259a60 | the linked guards in turn |
| A fade without a player or a HUD | ends at once, 01258da0 | waited for its own time |
| The breath of Faith | in and out take turns by `bCharacterInhaling`, 012b5e30 | by `bAlternateSound`, which the slide also flips, so two breaths in could follow each other |
| The hair of Faith in a scene | the script event that frees or holds it, 0125aef0 | no effect |

`SeqAct_TdSetTdTimeDilation` now stores `WorldInfo.TdTimeDilation`, 01258d20. Chapter 1 uses it twice. Only the blur of
speed reads it, 012d4424, and ours does not have this blur yet.

## Why it is safe
The rules are those of the classes. There is no name of a map or an actor.

## Proof
`python bench.py` with the cases of `cases_kismet.py`, and `breath` and `character_sound`, 4,000 inputs each. All are the
same bit for bit. Without the repair `breath` was red on 1,031 inputs. `animation_starts` does not compare the new place
and the collision.

## Limits and reuse
In `test_me_sp01_kismet_ai.cpp` the expected count `swat_ends` went from 4 to 5, because a stopped animation now gives two
outputs. That test has not run since the change. For `SeqAct_TdTutorialCompleted` see the entry of the story nodes that wait.

A guard animation counted as "not simulated" in the list of gaps although `activate_input` plays it. It is off that list now. `me_campaign_animation_without_a_guard_ends` holds this and the end without a guard.
