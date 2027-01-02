---
title: A jump between ledges searches with both hands, from a ledge as from a ladder
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [cc57e978]
files: [src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
In the vent of Flight, a jump to the left from one ledge to the next (3505.8, 2065.3, 13091.7) brought
Faith 46.7 units too low: z 12997.0, 13043.7 on the PC. She then climbed into the floor: at the end of the
pull-up her centre was at z 13182.7, 46 units below its place, and she rose out of the floor by 2 units
per tick for 22 ticks (0.7 s). She did not fall and did not stay stuck.
The error was the same with one and with two presses of jump. The same search also found ledges where the
PC finds none: a jump to the right from (4218.7, 1535.0, 13059.7) went to another wall, 64 units lower, and a
jump to the left from (3310.9, 2065.0, 13043.7) went to a point without a hold, and she fell to the
ground 230 units below.

## Cause
`TdMove_GrabTransfer.CheckContextMove` had two searches of our own. From a ledge, one sweep of a box
as high as `AllowedZTransferDistance` on both sides of the present edge, from the centre of the body, and
the height came from the first top under that box. From a ladder, two sweeps with the size of the hands.
The high box touches a wall before the hands could, and takes any edge in its range.
The game has a single search for both, the one of the hand plant, and it needs both hands to find
the edge (result 2).

## Change
`grab_transfer` calls `plant`, the search the grab and the wall climb already use:
- direction: the facing, a quarter turn from it for a hint to a side, the view when there is no hint;
- start: the pawn, two half heights higher for a jump up; reach: `Allowed2DTransferDistance`, two radii for
  a jump up;
- a grip without a wall for the feet (`IsHangingFree`) only takes the hint up, except from a ladder;
- without a hint, a view more than 4096 up and less than 8192 to the side is the hint up (it was 16382 for
  a ledge);
- a jump up needs an edge between 1 and `AllowedZTransferDistance` higher. The others need another
  wall: the normals may not agree by more than .99;
- the destination is the edge, plus the radius of the body along the flat normal, less
  `TdMove_Grab.GrabDesiredLedgeOffset.Z`. `bFoundLedge` follows the result.

The tall box search (`trace_lip`) and the ladder search (`ladder_exit_lip`) had no other caller and are gone.

## Why it is safe
A second press of jump during a transfer runs the native again, and it writes `TransferLocation` of the
transfer under way. The script then places the pawn there on arrival. So the result must not depend on
where the pawn is in the flight as long as it names the same edge: that holds for the search with the hands,
and did not for the box. A failed search leaves the four outputs unwritten.

## Proof
- PC, functions 0x0120c1a0, 0x01208060, 0x012053a0 and 0x011f2e90, read in the retail executable.
- PC recordings at 60 Hz of the ledges of Flight, with the inputs of the test:

  | Hang, jump | PC arrives at | Before | Now |
  | --- | --- | --- | --- |
  | (3505.8, 2065, 13091.7) left | 3729.0, 2065.0, 12980.2 | 3730.0, 2065.0, 12979.2 | 3729.0, 2065.0, 12980.2 |
  | the same, right | 3310.9, 2065.0, 13043.7 | 3310.0, 2065.0, 12997.0 | 3311.0, 2065.0, 13043.7 |
  | first height on her feet after it | 13229.45 | 13182.7 | 13229.45 |
  | the same, up | 3505.8, 2073.0, 13204.2 | 3505.8, 2074.0, 13203.2 | 3505.8, 2073.0, 13204.2 |
  | (4218.7, 1535, 13059.7) right | no transfer | 64 units lower | no transfer |
  | (3310.9, 2065, 13043.7) left | no transfer | a fall | no transfer |

  Eleven other cases have no transfer in the PC game, before and now.
- `me_flight_ledge_transfers` holds these 16 cases, each with one and with two presses. 18 checks fail
  without the change.
- 189 other movement tests (`me_ladder_*`, `me_parkour_*`, `me_flight_*`, `me_controls_*`, `me_sp00_*`
  and others) give the same lines with and without the change. The ten `me_ladder_sp00_*` pass.

## Gain
Not a performance change. Not measured.

## Limits and reuse
- The arrival to the right is .1 further from the wall than on the PC, as are other hangs at walls with that facing.
- From a jump or a fall, our Faith also held a lower lip of the same walls (z 12980.2 and 12995.7), where the PC
  goes on to the upper one. That was another rule: see rule-ray-starts-in-solid.md.
- A route recorded with the old search leaves the vent at another place. The route of the automatic
  player has to change with it.
- The ladder side is covered by the tests of the prologue, not by a new PC recording.
- Not seen on the console.
