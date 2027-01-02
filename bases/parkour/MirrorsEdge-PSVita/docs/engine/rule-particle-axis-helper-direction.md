---
title: Particle helpers stay unseen, sprites lie on their axis and turn clockwise, pieces point along their speed
kind: rule
scope: engine
status: host-proven
commits: [9b4750b6, 8c2d0d9b, 3b24fb2b]
files: [src/core/particle_turn.h, src/core/particle_visual.cpp, src/core/particle_program.cpp, src/core/particle_program.h, tools/pc_function_bench/cases_particles.py, tools/pc_function_bench/host_particles.cpp]
games: [Mirror's Edge]
---
## Problem
Grey dots showed at the electric fence, the air duct, the subway map and the banged door. Water rings and flashes on glass
faced the camera. Some pieces did not point where they flew. Every sprite with a rotation turned the wrong way.

## Cause
Three settings were never read: EmitterRenderMode, ParticleModuleOrientationAxisLock and ScreenAlignment of a mesh. The sense
of the rotation had not been compared with the PC.

## Change
- An emitter of sprites is drawn only when EmitterRenderMode is 0 (0x00d9b820). The others still live, for LocationEmitter.
- An axis lock from 1 to 6 replaces the two directions of the screen (0x00d8a0b0). In local space they keep the scale of
  the effect, as on the PC. The lock wins over ScreenAlignment (0x0109cd2f).
- A piece with ScreenAlignment 2 gets the turn from its X axis to its speed: added at birth (0x01093b10), then put in place
  of its rotation before each tick (0x01096b30). A speed straight back gives no turn (0x0116f460).
- A positive rotation turns a sprite clockwise on the screen, as the vertex shader of the PC does.

## Why it is safe
Only the drawing side changes: no random number, birth, end of an effect or sound moves.

## Proof
Bench cases `particle_locked_axis`, `particle_piece_along` and `particle_piece_along_birth`: 4,000 inputs each, the same bits.
The left and down of the axis lock come from the shaders of the PC (SM3 cache), read and not run.
The clockwise turn was read there too, then seen in the PC game: one smoke sprite held at 0 and at 0.5 rad, with a long shape.
The corners we draw lie on it; those of the rule before are its mirror image.
Four unit tests, seen red without the changes. A test on the objects of the Flight finds the helper, the sprites on an axis
and the pieces.

## Limits and reuse
The two `particle_piece_along` cases need one maths library on both sides (both on the Mac: the same bits). With the PC side on
Windows and ours on Linux, 46 of 4,000 inputs differ: asin, sin and cos differ there in the last bit for one number in five.
Not seen in the game, cost not measured. RotateX, RotateY and RotateZ (7 to 9) still face the camera: no emitter of chapters
0 and 1 has them. An axis lock on an emitter of pieces is not used. Both faces of a sprite on an axis are drawn; whether the
PC hides the back was not checked.
