---
title: A lighting channel that is not written comes from the class
kind: rule
scope: engine
status: host-proven
commits: [3a3f2750]
files: [src/core/instance.cpp]
games: [Mirror's Edge]
---
## Problem
Security cameras, police cars and lift buttons came out black in the shade: no sky light reached them.

## Cause
A package stores only the fields of a struct that differ from the class or the archetype. Our loader first reset the
struct to the defaults of its type, then read the fields. The sky light of Flight writes `BSP`, `Static` and
`Dynamic` = false and nothing else. On the PC it keeps `CompositeDynamic` = true from `LightComponent`, the channel that
lights a moving mesh. In our copy that field became false.

## Change
Lighting channels were read over the inherited value, by name, like the particle spawn rates, which had the same defect
(5056ad3c). The names are gone since: every struct is read that way, see rule-inherited-struct-members.

## Why it is safe
Only lights, meshes and particles hold this struct. In our runtime nothing reads it but the copy to spawned particles.

## Proof
Unit test `instance_structs_keep_the_members_of_the_class`. PC captures of three cameras, a police car and
three shutters: black before, with the shade of the PC after.

## Limits and reuse
The rule of the original engine holds for every struct: rule-inherited-struct-members.
