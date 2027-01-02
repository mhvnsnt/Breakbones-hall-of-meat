---
title: Read material parameters that have no name
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [75efa42f]
files: [tools/me_diffuse_material.h]
games: [Mirror's Edge]
---
## Problem
Lamps that are off glowed green-yellow, and lamps that are white were cyan.

## Cause
A material instance changes a parameter of its parent by name. The artists left some parameters without a name, which
the engine stores as `None`. Our reader skipped these, so the instance kept the default colour of the parent. The
original engine compares the names and does not treat `None` in a special way.

## Change
`None` is a name like any other.

## Why it is safe
Only instances that store a value for an unnamed parameter change. The packages of the first chapters hold 19 of them.

| Instance | Parent colour drawn before | Colour it stores |
|---|---|---|
| `MI_SP01_Lights_04_OFF` (offices) | 0.19, 0.84, 0.05 | 0, 0, 0 |
| `MI_PlazaWallPlates_04` (last zone of Flight) | the one of the parent | 1, 0.22, 0 (orange) |
| `MI_GenericWhite_01` | the one of the parent | 0.59 grey |

## Proof
Unit test `me_material_graph_instance_colour_without_a_parameter_name`. A capture of the PC game in the office of Flight
shows the ring of the lamp that is off as black. The orange wall was read from the package, not captured.

## Limits and reuse
Two unnamed parameters of the same type in one material share the value, as in the original engine.
