---
title: DelaySwitch, CompareFloat, ForceMaterialMipsResident and the sender of a remote event
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [9568eef2, 41460e59, 94a36247]
files: [src/core/kismet.cpp, src/core/kismet.h]
games: [Mirror's Edge]
---
## Problem
Four actions of the level sequences had no rule of their own. A DelaySwitch opened all its outputs in one tick: groups of
pedestrians in chapter 1 appeared together. This changes the game and nobody has played it yet.

## Cause
The rules are in native code: DelaySwitch 0x00E1EBF0 with its clock 0x00E1ECD0, CompareFloat 0x00E19750,
ForceMaterialMipsResident 0x00E0FB20, 0x00E0BBE0 and 0x00E08420, ActivateRemoteEvent 0x00E36500.

## Change
- **DelaySwitch** opens one output each time its clock runs out. The delay is the sum of the floats linked to "Delay",
  drawn once for each activation. The numbers linked to "Active Link" get the output. An output that is switched off
  keeps its turn.
- **CompareFloat** sums the linked floats, sends each of its five outputs by itself, and sends nothing for a value that is no number.
- **ForceMaterialMipsResident** ends after `ForceDuration`, then sends its output. The textures get no flag: ours need none.
- **ActivateRemoteEvent** gives the world as the originator, and as the instigator when there is none.

## Why it is safe
Only Mirror's Edge uses these paths. Of the 94 maps of the first two chapters, fired event by event, only Edge_Pt1_Peds and
Edge_Pt2_Peds changed. These two hold the 122 DelaySwitch actions of the chapters.

## Proof
`tools/kismet_bench/all.sh`, random sequences run by the original program and by ours, 120 for each seed:
- Seed 6 (DelaySwitch, CompareFloat): no difference. The code before is red on 93 of 120.
- Seeds 7 and 8 (random switches, random floats, remote events): no difference.

Not shown red: ForceMaterialMipsResident and the sender of a remote event. The bench does not compare the sender.

## Limits and reuse
The rules are those of the engine. Another game can use them after its own check against its program.
Cost: at most one more step of an action in a tick. Not measured on the console.

The collection action now has [its own rule](rule-force-garbage-collection.md).
