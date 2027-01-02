---
title: The plain factory action puts what it made in its variable
kind: rule
scope: game
status: host-proven
commits: [83823ba5]
files: [src/core/kismet.cpp, tests/unit/test_me_kismet_graphs.cpp]
games: [Mirror's Edge]
---
## Problem
What a level makes with a plain `SeqAct_ActorFactory` could not be used by the actions after it. READ in the packages: 13 actions of 6 levels, chapters 2, 4, 6,
7 and 9. In chapter 6 the two trains of `Factory_Pursu_Spt` had no sound, since it plays from the smoke that such an action made. Loose pieces stayed
where the level takes them away.

## Cause
33c798f5 (24 December) gave every action of Mirror's Edge the rule of `SeqAct_ActorFactoryEx`: the first actor goes to the variable `Spawned 1`. The plain action
has one variable, `Spawned`.

## Change
READ: 0x00e26e70, the plain action, writes `Spawned`; 0x00e26f30 (Ex and helicopters) and 0x0125b970 (policemen) write the number.

## Why it is safe
Policemen and helicopters keep their rule. The rest of 33c798f5 was read again: the helicopter calls 0x00e26f30, `SpawnedFromKismet` is written by the script
`TdBotPawn.SpawnedByKismet`, the outputs follow the three functions.

## Proof
MEASURED on the host with `Factory_Pursu_Spt` of the PC, `me_kismet_a_plain_factory_names_what_it_made`: both actions of the trains put their live emitter in
`Spawned`. RED with the line of 33c798f5: both variables stay empty.

## Gain
The things that levels make can be found again by them.

## Limits and reuse
Not played.
