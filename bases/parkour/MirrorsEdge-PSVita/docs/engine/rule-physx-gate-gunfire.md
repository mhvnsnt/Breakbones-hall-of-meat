---
title: A gate for the PhysX hardware may let gunfire through
kind: rule
scope: game
status: host-proven
commits: [503af49d]
files: [src/core/kismet.cpp, src/core/kismet.h, src/vita/me_main.cpp, tests/unit/test_me_glass.cpp]
games: [Mirror's Edge]
---
## Problem
On a PC with PhysX the glass of the footbridges before the Plaza breaks under gunfire while Faith runs across. Without the
hardware it stays whole. That gunfire sits behind `SeqAct_TdPhysXGate`, though bullets and panes do not need the hardware.

## Cause
The gate (PC 0x0125e6a0) gives no output without the hardware. Ours did the same.

## Change
A switch, off by default: `physx_gate_shots.flag` on the console, `ME_PHYSX_GATE_SHOTS` on the host. With it a gate opens
when everything behind it is gunfire: `SeqAct_TdDummyWeaponFire`, with `SeqAct_Gate` and `SeqAct_Delay` between. One
action of another kind keeps it shut. So does a shot at a `SkeletalMeshActor`, which is a cloth.

The splinters are the plain ones. The second template of the effect is still for the hardware alone (PC 0x00ee2260).

All chapters have 45 such gates in 11 levels. Nine open:

| Level | Open | Shut | What the shut ones do |
| --- | --- | --- | --- |
| Escape_St1_Spt | 4 | 0 | |
| Escape_R1_Spt | 4 | 5 | force fields of the helicopter, one with shots too |
| Cranes_Off_Spt | 1 | 3 | force fields with shots, a remote event, shots at cloth |
| Stormdrain_All_SPT | 0 | 3 | a shot at cloth, force fields |
| Mall_Mall_Lw | 0 | 18 | glass sculptures that fall as loose pieces |
| Cranes_Puzz-Off_Building, Edge_Pt1-Pt2_Slc, Edge_Pt2_Spt, Factory_Ren, Mall_HW_Spt, Subway_Roof-RenCo_Spt | 0 | 7 | a material, force fields, emitters |

## Why it is safe
Off, no line of the game changes. On, the panes break by their own script: the first hit cracks one, the second breaks it.

The shooters have no controller, and `TdAIController.HearNoise` asks for one, so nobody hears them. As on the PC, a shot
that meets Faith would hurt her, and one that passes a policeman who sees her makes him duck.

## Proof
`me_glass_volley_waits_for_the_switch`: Faith in the four volumes, switch off, no shot. `me_glass_volley_cracks_and_breaks`:
switch on, six seeds, all 53 shots, 12 to 20 panes cracked and 13 to 19 broken, her health unchanged. A cracked pane has
its cracked glass left and a broken one nothing. `me_glass_gate_lets_only_gunfire_through` counts the gates of two levels,
and fails when any action may stand behind an open gate.

The route from the elevator to the Plaza, seeds 2, 3 and 6, with and without the switch: the place of Faith is the same in
every tick, and nobody hits her. 29 panes are hit instead of 5 with seed 2. The policemen fire a bullet more or less and
then walk a little differently. The shots take numbers from the generator that they use too.

## Gain
None, it costs. MEASURED in host instructions, seed 2, from the first volume to 25 seconds later: 0.25 million a tick on
average, 0.02 at the median, 1.4 at p95, 4.9 in the worst tick, where the whole tick is 8.5. Script, line traces and timers
share it. The tick of the first shot takes 20 million once, half of it to decode the mesh of the rifle. At most 24 emitters
and 286 particles more are alive, which is too few to need a cap.

COMPUTED for the console with 4.8 ms for a million instructions: 1.2 ms on average, 7 ms at p95, 23 ms in the worst
tick and about 100 ms once. Not measured there, so the switch is off.

## Limits and reuse
- Mirror's Edge draws no particles in our engine yet. The panes crack and vanish without visible splinters.
- Not compared with a recording of a PC with PhysX.
- Shots of the gates in Escape_R1_Spt and Cranes_Off_Spt were not played.
