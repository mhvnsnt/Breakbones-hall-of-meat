---
title: The feet of Faith stand on a slope after a crouch
kind: rule
scope: engine
status: host-proven
commits: [c8c96c30, bae6be80, 661819a0, 3c407672]
files: [src/core/foot_placement.h, src/core/foot_placement.cpp, src/core/pose_plan.h, src/core/pose_plan.cpp, src/core/animtree.cpp, src/core/natives_anim.cpp, tools/pc_function_bench/cases_anim.py, tools/pc_function_bench/host_anim.cpp, tools/pc_oracle/feet_on_ground.py]
games: [Mirror's Edge]
---
## Problem
For about 0.4 s after she crouches from a walk or stands up again, on a slope or on a step, a foot floated or sank where the
PC puts it on the floor.

## Cause
`TdSkelControlFootPlacement` (PC 0x01223770) had no control here. The scripts switch it on for a timer of 0.2 s, and it takes
0.2 s to go.

Read in the executable:

1. A ray goes from the hip through the foot, and `FootOffset + MaxDownAdjustment + 10` units further. Its end also leans 10 units
   along the axis of the foot, in X and Y only. It asks what blocks a move, with flags 0x2086 and no thickness (0x012c6a90).
2. The foot goes along that line until its sole is on the ground, from `MaxUpAdjustment` up to `MaxDownAdjustment` down.
   A ground steeper than 60 degrees does not count.
3. On a level floor (`Pawn.Floor.Z` is 1) and with no step under her (`SmoothOffset` is 0) the leg keeps its clip.
4. The hip and the knee turn as those of an arm that is pulled ([the hands](rule-hand-controls.md), 0x00d15120).
5. A control may also turn the foot to the slope, up to `MaxFootOrientAdjust` degrees. Those of Faith do not.

`OnSkelControlActive` (0x012209a0) makes the next tick start from where the clip has the foot. It is registered.

## Change
`foot_placement.h` has the rules without the world. `place_feet` in `animtree.cpp` runs once for a plan of a pose, only while
the strength of a control is above 0: it evaluates the bones from the root to the foot, sends the ray, and puts the result in
the plan as a `LimbPull` along Y. Whoever asks for a bone later gets the leg that stands.

`feet_off.flag` on the console and `ME_FEET_OFF` on the host keep the clip, as before.

## Why it is safe
Only bones change, and no rule of the game reads the feet of Faith while the control is on. The rest of the time the cost is
one comparison for each of the four controls.

## Proof
- Machine code: cases `foot_placement` (the settings of Faith) and `foot_placement_all` (every option, the turn of the foot
  too) give the same ray, goal, flags and three bones on 4,000 inputs each, to 0.02 unit. Goals
  within 8 units of the hip are left out: there the leg has no direction, and the last bits decide. The first version of the ray was
  red on 242 of 300 inputs: it leaned in Z too.
- Recordings: `tools/pc_oracle/feet_on_ground.py` reads the two recordings of the PC where the control is on, 32 pairs of
  feet. In 22 the foot goes where the rule says to 0.04 unit, in 29 to 0.25. The other three, up to 1.5 units, are the two
  ticks where she lands, when the height of the floor under her is not known from the record. In two of the 32 the check is
  weak, because no foot is stretched as far as it may.
- In play (host, Flight): a crouch on landing switches the four controls on for 11 ticks with the same way out as on the PC
  (1, then .833, .667, .5, .333, .167). The rays meet the floor 92.2 to 92.3 under her place.
- Flight from its start to the end of the office, 8,547 ticks: with this control and the end of scenes
  ([rule](rule-actions-clean-up-their-level.md)) taken out, every property of every object (each 60th tick) is as before.

## Limits and reuse
- The cost of the four rays on the console is not measured. They run only while the control is on.
- When the ray meets nothing, the PC reads a normal that nobody has written: what happens then depends on what was in memory.
  Here the leg stretches by `MaxDownAdjustment`, 4 or 5 units. This is a choice.
- The controls of `AT_Cop` have the turn of the foot. The two functions that switch feet on and off belong to
  `TdPlayerPawn`, so no policeman uses them. The bench proves the turn all the same.
- A tree with bones along another axis than Y is left alone, with a note in the log.
