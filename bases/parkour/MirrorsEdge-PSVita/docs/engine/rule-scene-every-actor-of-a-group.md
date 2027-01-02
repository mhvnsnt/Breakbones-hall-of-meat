---
title: Real maps that show every actor of a scene group at work
kind: rule
scope: engine
status: host-proven
commits: [9a05e15d, d2b4ed96]
files: [tests/unit/test_me_kismet_graphs.cpp]
games: [Mirror's Edge]
---
## Problem
A group of a scene can name several actors: the two gates of the metro station, the two doors of a lift, five fans, four
sparks. The rule that all of them play is in `rule-matinee-doors-of-a-barge.md` (9af50667), which had it first.

## Cause
That rule was proven on two movers of a test graph and one door of the Edge, not on other maps.

## Change
Two unit cases on real maps. No code of its own.

## Why it is safe
Tests only.

## Proof
`me_scene_moves_every_actor_of_a_group` plays the scenes of four maps: 8 groups of several movers, no actor stays behind.
`me_scene_switches_every_emitter_of_a_group` plays the scenes with four sparks of `Edge_Pt2_Spt`: all four run after.
Not played on the console.

## Limits and reuse
The movers cost their collision tick on the console, six fans at most in one scene; not measured. The PC fires the
events of a group once for each actor; ours once in all. In the whole game the toggle tracks switch emitters, except
two lens flares; no lamp and no sound has one.
