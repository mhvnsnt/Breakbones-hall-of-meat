---
title: The rotor of a low helicopter raises dust from the floor
kind: rule
scope: game
status: host-proven
commits: [bec5c364]
files: [src/core/me_helicopter.cpp, src/core/me_training.cpp, src/core/me_native_gaps.cpp, tools/pc_function_bench/cases.py, tools/pc_function_bench/cases_head.py, tools/pc_function_bench/host_heli.cpp, tools/pc_function_bench/host_head.cpp, tools/pc_function_bench/host_sight.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The script of the helicopter makes an emitter of dust when it starts. Nothing moved it: it stayed in the air at the place
where the helicopter was made, with the amount of its template.

## Cause
The second half of `TickSpecial` (GOG 41238, 0122FB80 from 0122FBE0) was missing. It was a known gap.

## Change
After the flight, one ray goes from the helicopter to 2000 units below. Without a floor the emitter stops to make
particles. With one, the emitter goes to the contact, `FX_HeliHeight_DustAmount` is 1 less the time of the hit, and the
detail follows the distance from the player to the contact: 0 under 1000 units, 1 under 5000, 2 beyond.

In the same commit, a policeman's head without eyelids keeps the strengths of its eight lid controls (012267F0). They were
set to 0. Nothing on the screen changes by it.

## Why it is safe
The ray reads the world. Only the emitter and its particles change. The helicopter needs an enemy and a player, as on the PC.

## Proof
The PC functions run beside ours on 4000 drawn inputs each (`tools/pc_function_bench`):

- `helicopter_tick` (0122FB80 with its flight 01230990): the same, but one input whose turn rate differs by one step. It is
  red with a ray of 2100 units or a limit of 6000 units.
- `pilot_tick` (012300D0): the same enemy after each look, bit for bit.
- `head_focus` (01227270): the same, but one input whose angle differs by one step of 65536.
- `eyelids_blink` (01226E10): the same states and times; the next blink within 4 microseconds.

## Limits and reuse
Nothing was seen on the console, and its cost there is not measured: one ray for each helicopter and tick, and the
particles of one emitter. The picture of the dust was not compared with the PC.
