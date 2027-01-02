---
title: A scene moves lights, fogs, materials and particles, as on the PC
kind: rule
scope: engine
status: host-proven
commits: [aaf1b3e0]
files: [src/core/matinee.cpp, src/core/matinee.h, tools/pc_function_bench/cases_matinee.py]
games: [Mirror's Edge]
---
## Problem
151 tracks of the campaign did nothing. 134 move a lamp or a fog (brightness, reach, falloff, colour), 14 a parameter of a
material (the water that is turned off in `Stormdrain_StdE`, fan shadows, the view from the train, the scan light of the
factory, the light of the lift), 3 the smoke of the vents in `Edge_Pt1`.

## Cause
- A track can name `PointLightComponent0.Brightness`. Ours looked for a property of that whole name in the actor.
- The material and particle tracks were counted and dropped.
- A colour track stored the light value itself as the byte, so 0 to 1 gave black.

## Change
- 0x00e112f0: the part before the dot is a component of the actor, by its own name or by the one it has in the class; the
  part after it is the property of that component. The list `Components` of a placed actor can still hold the
  components of its class, so ours only takes one whose outer is the actor.
- 0x00e42b70 and 0x00e42cb0: `SetScalarParameterValue` and `SetVectorParameterValue` on the `MatInst` of a
  `MaterialInstanceActor`, alpha 1. The last value stays after the scene.
- 0x00e42b00: the parameter of the particle system of an `Emitter`.
- 0x0045e400: a colour byte is `trunc(255 value^0.4545)`, held in 0..255.

## Why it is safe
Only tracks that did nothing before do something now. The one colour track of the maps names a component, so it did
nothing before either.

## Proof
Bench case `colour_bytes`: 3000 inputs, the same bits as the PC program. `me_scenes_move_components_materials_and_particles`
plays each such scene of seven real maps; at three moments 18 lights and fogs, 7 numbers and 3 colours of materials and 12
parameters of smoke hold the value of their curve on every actor of the group. Not played on the console.

## Limits and reuse
The core holds the values. The renderer reads the numbers of materials; colours of materials and lamps that move are its
own work. A path to a struct of the actor (`Struct.Member`) is not read, no scene has one.
