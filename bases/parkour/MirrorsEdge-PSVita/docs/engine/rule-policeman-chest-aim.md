---
title: Policemen aim with their chest and arms
kind: rule
scope: game
status: host-proven
commits: [866171a4]
files: [src/core/animtree.cpp, src/core/me_sp01.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman held his rifle level, wherever the player was. With the player 50 degrees above or below him, the rifle
pointed 39 to 44 degrees beside. His chest also followed his legs instead of the player.

## Cause
Two parts were missing:
- The aim nodes of his tree passed the pose of their child through.
- `AimingRotation` of his controller, which these nodes read, stayed at zero.

## Change
- `AimingRotation` turns from the weapon to the focus, at twice the turning speed of the bot (0x012329D0, called by
  0x011E8FE0).
- The aim of each node, from -1 to 1 on two axes: `TdAnimNodeDirBone` from the legs to the body (0x01212E30, 0x0120E130),
  `TdAnimNodeLean` from the curve and the slope (0x012100B0), `TdAnimNodeAimOffset` from the angles or the script
  (0x01212040, 0x01211E50).
- The pose: a profile holds nine poses, as changes of some bones in the space of the component. The four around the aim
  are mixed over the child (0x00CFA8B0, bones 0x00CF6330). The profile follows the weapon.
- With an aim of zero the node costs nothing: the middle pose of every profile of `AT_Cop` is the identity.

## Why it is safe
- Only the trees of policemen use it. The player's nodes are unchanged.
- The pose moves the start of his bullet, the bone `RightHandIndex2` (`TdBotPawn.GetWeaponStartTraceLocation`), as on the
  PC. The bullet still goes from there to the aim point, so the share of hits does not move (see the proof).
- The distance used to skip the policemen out of sight grows by the longest reach of these poses.

## Proof
One program reads the PC recordings and ours. On the PC the recorder refreshes the poses nobody looks at.

Aim turned from -60 to 60 degrees on both sides, policeman on `Stand`, 1,259 rows of ours:

| Aim | -60 | -50 | -30 | -15 | 0 | 15 | 30 | 50 | 60 |
|---|---|---|---|---|---|---|---|---|---|
| Rifle on the PC | -53.5 | -44.4 | -26.4 | -13.2 | -0.3 | 11.2 | 23.0 | 39.0 | 46.7 |

Ours is within one degree at every step of five (median +0.09, 5 to 95 % within 2.2; to the side 0.00).

- Same clip and same aim in ordinary fights, 2,657 rows: pitch +0.03 (-0.72 to +2.88), yaw +0.01 (0.11), the weapon and
  the eyes within 0.75 units.
- Body turned away from the aim, which lowers the rifle: -1.7 against -1.8 on the PC at 15 degrees, -4.1 against -4.0 at
  30, -14.1 against -14.5 beyond 100 (nine and two rows).
- A shot (`standfire`) lifts the rifle for half a second, on the PC as here. 20 shots of the PC with a known start
  against ours, by time in the clip: at each of 27 steps of 1/30 s the medians are within 0.9 degrees.

  | Seconds | 0.07 | 0.13 | 0.23 | 0.30 | 0.37 | 0.50 | 0.70 | 0.93 |
  |---|---|---|---|---|---|---|---|---|
  | Recoil on the PC | 5.9 | 2.8 | 7.6 | 5.9 | 7.7 | 2.0 | -1.6 | 0.0 |
  | Ours | 6.7 | 2.5 | 7.5 | 6.4 | 7.5 | 2.5 | -2.5 | -0.8 |

- `me_flight_policemen_aim_with_their_chest`: six random seeds, seven angles, 143 to 153 rows each, 2.4 degrees from the
  PC at worst; 140 rows in the recoil, 1.4 from the recoil of the PC at worst. Without the change, RED. Seeds 7 to 24: 3.0
  and 3.5. Before, the test took the recoil for an error of the aim: 7.7 to 9.0 with three seeds of six.
- The difficulty does not move. Hits on the player: Plaza 14 of 152 (15 of 152 before), last lift 20 of 73 (20 of 71).
  On the PC, Office: 23 of 152 with fresh poses, 24 of 152 with frozen ones.

Older tests changed: `me_flight_policemen_aim_with_their_chest`, `me_flight_policemen_look_at_her`,
`me_flight_shared_clips_take_the_grip_of_the_weapon` and `me_flight_policemen_do_not_stand_like_boxers` kept her alive with
`set_float` on `Health`, which is an int, so nothing was written and the policemen now shoot her down. They use `bGodMode`. The last
one plays up to eight seeds until it has seen 60 rows of a standing man. The numbers of the PC in them are the same as before.

## Limits and reuse
- The cost on the console is not measured. On the PC host no difference is visible.
- Not compared with the PC: the poses with a pistol or a heavy weapon, and the crouched poses.
- The special case of cover (0x01212E30) is absent, as cover is.
- Another UE3 game has the same `AnimNodeAimOffset` and the same nine poses. Only the source of the aim changes.
