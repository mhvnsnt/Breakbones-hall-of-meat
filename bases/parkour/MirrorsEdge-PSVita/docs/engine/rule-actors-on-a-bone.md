---
title: What a scene hangs on a hand stays in the hand
kind: rule
scope: engine
status: host-proven
commits: [ab97378b]
files: [src/core/natives_engine.cpp, src/core/me_matinee.cpp, src/core/me_matinee.h, src/core/animtree.cpp, src/core/animtree.h, src/core/world.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The bag that Faith gets in the first chapter and the paper that she takes in the office were not attached to her. A second
sample of their own clip put them near her hand, but only while the scene ran.

## Cause
`GetSocketByName` always answered none, and `WeaponSocket` is a socket and no bone. So `Pawn.DoKismetAttachment` found neither
and fell back to an attachment to the actor. Beside that, ours moved only look points and pawns with the bone they hang on.

## Change
- `GetSocketByName` answers the socket of the mesh (0x00d26f80).
- `SetBase` first looks for a socket of the name, takes its bone, and starts from its place and turn (0x00b94381). It keeps
  the skeleton only for a bone that exists, in a component that moves its own bones.
- `me_place_attached` puts every actor of the `Attached` list on its bone, place and turn, and what hangs on it with it
  (0x00d1d770). It runs after the scene rigs and after an animation tree.
- `follow_player_bone` is gone. Only the bag and the paper used it.

For the bag and the paper the component is `Mesh1p`, the arms that the player sees, because `Pawn.Mesh` is `Mesh1p` in first
person. The socket turns them by 90 degrees twice (16384, 16384, 0).

This changes the game. The same rule holds these, read in the packages:

| Where | What | On |
|---|---|---|
| Scraper_Heli, Scraper_Lobby, Subway_Roof | weapons, handcuffs, a helicopter | sockets of scene bodies, never found before |
| Scraper_Shaft, Boat_Chase | props | the weapon bone of scene bodies |
| Stormdrain_StdP, Subway_Elev | the lamps of policemen | their weapon bone |
| Stormdrain_StdP-StdE | an emitter | her left foot |

## Why it is safe
An actor without attachments costs the read of one number. The attachments of the level itself are placed as before.

## Proof
`me_cinematic_cast_flight_office_and_player` compares the paper with the memory of the PC game at 15 ticks: 0.46 units off
at most, both axes within 0.02. `me_scene_fades_into_her_body_and_out_of_it` finds the bag on the bone at
0.0000 units on each of 534 ticks, and that bone 0.0005 units from the one in the recording while she holds the bag.

Not played yet. The table above was read, not run.

## Limits and reuse
The intro of the first chapter now takes her along from its first tick, also in a test that has no scene mode. The three tests
of the first roof switch the intro off (`without_intro`). The Flight ladder test
(`me_ladder_flight_12037_contact_mix`) switches off the action that hangs her on the scene. Its four levels moved by up to
0.6 dB, because the sounds before it draw from the same random stream. The build without this rule gives the same new levels. The real start has the same ticks as before: control at 1896 of 30 Hz.

The PC places them each time the component moves, ours once a tick, after the pose. An actor that another one moves later in
the same tick would leave them one tick behind. A first version placed them again at the end of the tick. In the bag, the
office and the training with the partner that moved nothing in 25,028 placements, so it is gone.

The PC moves the actor with a sweep, ours writes its place. `SetBase` with a skeleton has no bench case.
