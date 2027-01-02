---
title: An effect that a startup class names is found in the level that carries it
kind: rule
scope: engine
status: host-proven
commits: [c0e8bf00]
files: [src/core/linker.cpp, src/core/linker.h, src/core/particle_life.cpp, src/core/particle_life.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The muzzle flash, the tracer and the shells of a weapon had no emitter at all: the effect started, lived for no time and
made nothing.

## Cause
The weapon classes are in a package that loads at startup. They import their effects by path, and no startup package
holds them: only the levels do. The linker makes an empty object for such a name. When the level arrives, its copy is
another object, and the default of the weapon keeps the empty one. The particle code read "no emitter" from it and
remembered that for the whole game.

## Change
- `Linker::loaded_copy` gives the export that stands behind such a name, when a loaded package has one that did not leave.
- `ParticleLife` asks it each time a component is given a template, is attached, is taken from a pool or is activated.
  The component keeps the name itself, so that it finds the next copy when the level goes and another one comes.
- The early reading of the templates of a level looks behind the name too.

## Why it is safe
An object that comes from a package is given back as it is. Only an object that the linker made up is looked up. The
same is done already for the skeletal meshes of the characters (`animtree_loaded_mesh`).

## Proof
- `me_flight_weapon_effects_find_their_templates`: she fires the Minimi in the Office. The shell effect has 1 emitter and
  live particles, the muzzle flash 16 emitters. Without the look-up the case gives 0, 0 and none.
- The particle and weapon cases give the same results as before. Three of them were red before this change too: they need
  the cooked mesh of a weapon that the stage of the lane does not hold.

## Limits and reuse
Not measured on the console. Mirror's Edge draws no particle yet: this gives the right clocks, and the branch that draws
them needs it. An effect that no loaded level carries stays empty.
