---
title: Speed curve, size by speed, spin by life and kill box of the particles, as on the PC
kind: rule
scope: engine
status: host-proven
commits: [e72ad7cd, 6d52a5aa, 244ee2f6, 50b2cc9f, 5d1c00a99, 8c5917f4f]
files: [src/core/particle_visual.cpp, src/core/particle_visual.h, src/core/particle_life.cpp, src/core/particle_program.cpp, src/core/particle_program.h, src/core/particle_kill_box.h, tools/pc_function_bench/cases_particles.py, tools/pc_function_bench/host_particles.cpp]
games: [Mirror's Edge]
---
## Problem
Debris, dust and smoke of a turned effect flew the wrong way, into the wall for some. Four modules had no effect at all.

## Cause
The drawing side turned the multiplier of VelocityOverLife with the effect. A multiplier of 0.5 on one axis became -0.5, or
moved to another axis. Nobody read SizeMultiplyVelocity, RotationRateMultiplyLife, MeshRotationRateMultiplyLife and KillBox.

## Change
- VelocityOverLife multiplies the speed by the plain value (0x00d6f540, branch 0x00d6f746). Only `Absolute` turns it.
- SizeMultiplyVelocity multiplies the size by the curve and the length of the speed (0x00d6bea0, 0x00d6bf70).
- The two rate modules multiply the rate of a sprite (0x00d6c550, 0x00d6c590) or of a piece (0x00d764d0, 0x00d76590).
  The rate starts again from its base in each tick. A piece turns after its modules, and its first tick multiplies its rate
  twice: the PC sets the rates back before the births (0x01096b30).
- KillBox (0x00d6fb60) takes away what is strictly inside, or not inside. The box follows the component and does not turn.
  The PC turns the local place of a particle but does not add the place of the component, so ours does not either.
- LocationEmitter that takes the particles of its source in turn counts first (0x00d71e80), so it starts at the second one. READ, not
  compared with a recording. Ours started at the first.

## Why it is safe
The first three points are on the drawing side, which has its own random numbers: births, ends and landing sounds stay the
same. KillBox is also on the game side. An emitter that has one is now followed there, so it takes more random numbers
from its own stream and the end of its effect can move a little. Two templates of chapters 0 and 1 have one.

## Proof
Eleven cases of the function bench, 4,000 inputs each: the same bits. A program with the old rules differs in nine of
them; `particle_speed_birth` and `particle_piece_spin_sprite` stay the same there because the module does nothing. Four unit
tests; those of the speed and of the game-side box were seen red on the old rule.

## Limits and reuse
Not seen in the game, on the host or on the console, and the cost was not measured. The curves are answers of the cases, and
the common tick inside the tick of a piece is one too. The generic particle cook does not list the four modules; Mirror's
Edge does not use it.
