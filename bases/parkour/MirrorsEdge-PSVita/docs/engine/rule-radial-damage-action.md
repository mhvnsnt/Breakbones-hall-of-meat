---
title: The damage around the target of a CauseDamageRadial
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [ad90171b]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
The action did nothing. It has 122 uses, all in later chapters: three rings of 100, 50 and 1 damage around a light or a
trigger. No map of the first two chapters has one.

## Cause
It had no native part. The rules are in 0x00E2A7A0, with the search 0x0102D620 and 0x0102C540.

## Change
- The search takes each actor once when the sphere touches the box of a component that collides. The owner is left out.
- The actor is hurt only when its centre is inside the radius too.
- The damage is cut to a whole number. With falloff the factor is cut as well, so only an actor at the exact centre is hurt.
  This looks like a fault of the original, and it is kept.
- The momentum goes from the centre to the actor. The hit location is the centre.

## Why it is safe
Only Mirror's Edge uses it, and only when the action runs.

## Proof
`radial.py`, three maps with 400 random cases each, run by the original program and by ours: no difference. A program without the
centre rule and without the cut numbers is red on 181, 216 and 188 cases. `me_radial_damage_reaches_the_actors` runs the whole action.

## Limits and reuse
Not compared: the order of the victims, the geometry of the world, actors with more than one box. The function
`radial_hits` can serve any explosion that follows the same native code.
Cost: one search of the actors for each use. Not measured on the console.
