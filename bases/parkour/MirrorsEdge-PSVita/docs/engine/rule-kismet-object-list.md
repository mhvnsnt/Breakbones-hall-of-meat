---
title: An action on a list acts on every object of the list
kind: rule
scope: engine
status: host-proven
commits: [f40f1101]
files: [src/core/kismet.cpp, src/core/kismet.h, tests/unit/test_kismet.cpp]
games: [Mirror's Edge]
---
## Problem
A level can link one Kismet variable that holds many objects, `SeqVar_ObjectList`. An action linked to it acted on one object only.
In chapter 5 a glass sculpture has 72 pieces, each with a volume that kills: one piece of each list answered, the others did not.

## Cause
Ours read the list as any object variable, by its `ObjValue`. The editor leaves the first object of the list there. The PC asks
`USequenceOp::GetObjectVars` (0x00e25e30), and a list gives each entry (0x00e08570). The arrays of an action are filled the same way
(0x00e264a0), at each start of the action.

## Change
`append_objects` gives every object of a list and the one object of any other variable. The three places that collect objects for an
action use it: the targets, the fields that the script reads, and the native actions. For Mirror's Edge only, because only its PC
program was read.

## Why it is safe
Read in the packages: these are all the lists of chapters 0 to 5.

| Chapter | Lists | Used by |
|---|---|---|
| 0 and 1 | none | |
| 2 | 1, `Stormdrain_boss_Spt` | `SetPhysics` on 7 loose objects of the pile |
| 3 | 1, `Cranes_Off_Art` | `Destroy` on 9 skeletal actors |
| 5 | 36, `Mall_Mall_Lw` | `SetPhysics`, `ToggleHidden` and `Destroy` on the pieces of glass and their volumes |

So nothing changes in chapters 0 and 1. In chapter 2 all 7 objects get the new physics instead of one, as on the PC. Chapters 6 to 9 have no list.
An empty entry is passed on only where the caller asked for empty ones before.

## Proof
The unit case `kismet_action_on_an_object_list_reaches_every_object` links a list of three and a plain object to `SetPhysics`, `ToggleHidden` and `Destroy`: the
`Targets` hold the four objects in their order, and so do the objects that a native action asks for. With the old reading it is red, 6 checks.
Neither the pile of chapter 2 nor the glass of chapter 5 was played with it.

## Limits and reuse
`SetPhysics` gives no body by itself: the pile and the glass move once the bodies of the loose props do.
