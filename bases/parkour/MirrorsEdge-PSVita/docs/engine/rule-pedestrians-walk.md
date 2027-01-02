---
title: The pedestrians of the streets and the station walk
kind: rule
scope: engine
status: host-proven
commits: [78242e01]
files: [src/core/crowd.cpp, src/core/crowd.h, src/core/me_navigation.cpp, src/core/animtree.cpp, src/core/natives_anim.cpp, src/core/me_sp01.cpp, src/core/world.cpp]
games: [Mirror's Edge]
---
## Problem
The people of the station and of the plaza stood still where they were born, without an animation tree.

## Cause
The physics of a CrowdAgent is native on the PC, and ours was only a row in the list of missing natives.
The spawner sets the animation tree before the mesh, and our SetAnimTreeTemplate copied the tree only later.
AnimNodeBlendBySpeed had no rule of its own, and only pawns had a tick of their tree.

## Change
CrowdAgent.performPhysics (0x00fc0240) runs each tick and calls the step of the spawner (0x00fbefd0):
nearest crowd path (0x00fbd450, 0x00fbc610, 0x00fbc500), away from the neighbours, towards or away from the attractors,
damping, clips on the spot (0x00fbc880), the turn to the speed. All the numbers come from the spawner of the map.
SetAnimTreeTemplate (0x00d246d0) copies the tree at once. AnimNodeBlend follows its target (0x00cee1b0, 0x00cee0d0).
AnimNodeBlendBySpeed chooses Stand, Walk or Run by the speed of any actor (0x00ceea50, 0x00ceeb90).
The box of each pedestrian mesh is read when its level arrives, because the search of the neighbours measures to that box.
The optional line to the ground repeats the loop of the PC, which reads only its first hit (0x00fbfdf0).
Off by default, because people who are not drawn would stop shots and cost time: crowd.flag on the console or
ME_CROWD=1 on the host switches them on. The unit tests set it. While it is off, the crowd draws no random
numbers, so the order of the draws is not the one of the PC.
The street spawner and landing recovery both use MSVCR80 rand. For a comparison of visual switches,
keep the crowd setting the same in both runs.
A route of the automatic player does not fail for the spawners while the switch is off. It prints "left out: crowd off" with
their count, on the host and in the log of the console. With the switch on they count as any action without code.

## Why it is safe
Only actors of the class CrowdAgent run it. A pedestrian blocks nobody and is stopped by nobody, as on the PC:
bBlockActors and bCollideWorld are off. Shots hit him (bProjTarget).

## Proof
Function bench: crowd_step, crowd_step_ground, crowd_step_plain, crowd_near (0x0102d620), crowd_path (0x00fbd450),
share_order, share_tick, plain_speed_tick, the same bits as the PC.
Unit test me_sp01_kismet_ai_flight_station_crowd_walks: 32 people at once in the station, 31 walked, 30 looked where they went.
Unit test route_leaves_out_the_crowd_only_while_it_is_off: off, on, and another missing action beside it.
Without the switch no spawner makes anybody (me_sp01_kismet_ai_flight_no_crowd_by_default).
Cost, instructions counted on the Mac with every second tick without the walk: station 31 people 0.58 M per tick, start of the
Flight 37 people 0.60 M, plaza 12 people 0.12 M. With 4.77 ms per million that is 2.8, 2.9 and 0.6 ms on the Vita, COMPUTED.
Less since perf-pedestrians-walk.md.

## Limits and reuse
NOT DRAWN: the console draws guards, helicopters and the cast of the cutscenes. It has no picture of a pedestrian, and it
keeps no mesh and no clip of them in memory, so their tree does not run yet. It starts when they are kept and seen.
The search of the neighbours asks the lists of the spawners and not an octree of all actors. The order of the
neighbours can differ, so the last bit of their sum too. The bench compares who is found, not the order.
A pedestrian who moves does not touch trigger volumes. The spawners of the game do not ask for the line to the ground.
Tutorial_ and Edge_ maps still have no pedestrians: a rule in update_kind of kismet.cpp, older than this change.
Not played on the Vita.
