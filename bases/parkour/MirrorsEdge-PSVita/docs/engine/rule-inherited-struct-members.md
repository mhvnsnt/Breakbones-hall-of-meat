---
title: A struct that a package saves in part keeps the other members of its class
kind: rule
scope: engine
status: host-proven
commits: [65c53f78, 28678dc8, 0adf632b]
files: [src/core/instance.cpp, src/core/test_switch.h, src/core/particle_program.cpp, src/host/particle_cook.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
Values of the class defaults were 0 after loading: particles had no random size, speed or rotation, the picture effect of
the slow motion had no fades. The members of the blows, the bursts and the aim were 0 too, but not in play: the settings
files of the game (DefaultWeapons.ini, DefaultAIMeleeAttacks.ini) write them again after loading. The fights do not change.

## Cause
A package saves only the members of a struct that differ from the class or the archetype. Our loader first put the struct
back to the defaults of its type, so every member that was not saved became 0. Three kinds of struct were spared by name.

## Change
UStructProperty::SerializeItem of the PC (0x01154cb0, tagged read 0x01100880) reads the saved members over the inherited
value and resets nothing. The loader does the same for every struct; the list of names is gone. The elements of a list start
from zero, as in UArrayProperty::SerializeItem (0x011558d0). The later engine of Alice was not read for lists: hers keep
the defaults of their type.

28678dc8 adds the test switch `structs_lose_inherited`, which puts the old reset back in builds with AMR_TEST_SWITCHES only,
and a test that writes every value the reset loses, class by class.

A patch had been made for the lost members: a lookup table with operation 0 was read as a constant, which dropped its random
part. It is gone for the packages; the packs of Alice that were cooked before still need it.

Who reads what changed in chapters 0 and 1:
- Our code: tables of the particles, fades of TdHudEffect_ReactionTime, colour curves of WorldInfo, RBCollideWithChannels;
  also the blows, bursts, aim and the other hurt pictures, which the settings files had already restored.
- Scripts only: OffsetThreshold, AiAimPenalties, death animations.
- Nobody found: constants of the material inputs, LensFlare.SourceElement, tables of the sound nodes (the distribution object
  is read instead).
- Cooks: no cooked file of Mirror's Edge holds a changed value, by reading the code. The .apt packs are only made for Alice.

## Why it is safe
It is the rule of the engine, and the values are compared with the running PC game. A member that a package does write is
read as before.

## Proof
MEASURED: `me_inherited_structs_equal_the_running_pc_game`: 2775 values of class defaults and living objects read in the PC
game, 0 differ; with the old reset put back, 852 differ.
MEASURED: `me_inherited_structs_of_a_session_equal_the_pc`, after the settings files: 0 differ; with the old reset 9 differ,
all fades of TdHudEffect_ReactionTime.
MEASURED: `me_edge_a_policemans_blow_hits_as_on_the_pc` and `me_policemen_pause_between_bursts_as_on_the_pc` give the PC
values with this rule and before it.
MEASURED: `me_inherited_struct_members_of_the_game_packages`: 39 values, all lost with the switch.
MEASURED: `me_inherited_structs_dump`: of 114121 lookup tables loaded for chapters 0 and 1, none has the operation 0.
`instance_structs_keep_the_members_of_the_class` tests the reader on a made package.

## Limits and reuse
The PC function was read, not run beside ours: there is no row in the function bench. No list in chapters 0 and 1 tells the
two starts of an element apart. Alice was not played again. A class default that reads 0 where the PC has a value is a reason
to look at the loader first.
