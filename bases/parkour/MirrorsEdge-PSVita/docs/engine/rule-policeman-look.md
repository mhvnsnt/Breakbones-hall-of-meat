---
title: A policeman looks at what he follows, and he blinks
kind: rule
scope: game
status: host-proven
commits: [570dafc8, 5cdc8c4d, 4d6ab639, 43917ef6, fb5fbef5]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/pose_plan.cpp, src/core/pose_plan.h, src/core/me_training.cpp, src/core/me_player.cpp, src/core/me_world.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The policemen kept the head and the eyes of their clip. They stared ahead while Faith ran past them, and never blinked.

## Cause
Two things were missing.

- `TdHeadFocusHandler.Tick` finds the angles of the look. On the PC the controller calls it itself, before the rest of its
  tick (0x011EA140). Nothing called it here.
- The controls of the skeleton that use those angles had no code: `TdSkelControlHeadAim`, `TdSkelControlLookAt`, and the
  controls of the lids.

## Change
All of it follows the machine code of the PC (GOG addresses).

- 0x01227930, 0x01227270: the point he follows, seen from his chest, gives two angles. The head takes 0.6 of each, within limits.
  The look starts and stops at two different angles, so that it does not flicker.
- 0x012249B0, 0x00D134C0: the pitch turns the head in its own space, the yaw turns it around the axes of the chest. What the
  clip already turns the head from the chest is taken off the yaw.
- 0x00D13920, 0x01221B80: each eye turns to the point, at most 30 degrees away from its place at rest.
- 0x012270A0, 0x01226E10, 0x01226630: the lids follow the eyes. A blink closes in 0.05 s, stays shut for four images and
  opens in 0.05 s.
- 0x00D24BF3: a body that was not drawn for one second keeps its last pose, so its chest and its eye height are those of the
  last pose somebody saw. The lids are worked out only when somebody asks for them.

## Why it is safe
- A man without a target, or a body without these controls, pays one test.
- **A bone of the head drives the game in one place**: the point a policeman in cover sees from (`GetViewpointLocation`, the bone
  `EyeJoint`). The boxes that stop bullets follow the bones too. Ten seeds of both fights, before and
  after: in the Office 438 hits of 1507 shots became 440 of 1566, and the last hit falls between 134.5 and 139.4 s (133.0 to
  138.3 before). In the lift 222 of 1623 became 226 of 1631. Four seeds of the Office and six
  of the lift do not change at all.
- `ME_CHECK_POSE_CHAIN=1` builds each pose both ways: 24618 plans and 133469 bones, none different.
- **Cost, counted in instructions on the Mac and turned into console time by the formula of the tick, not measured on the console**:
  0.53 ms a tick in the Office and 0.29 ms in the lift when nobody is in view. If every policeman were in view all the time, 1.0 and
  0.3 ms. The peak of a tick with many of them in view was not measured. In the recordings 0.7 of 5.3 of them are in view.
- **Cost of one policeman on the Mac, MEASURED** in the lift: 6.2 microseconds a tick for the angles (5,258 calls), and 1.3 more each time
  his pose is built, 0.7 to read the controls and 0.6 to turn the bones.
- `ME_OLD_POSES=4` gives the old poses of the policemen.

## Proof
- `me_flight_policemen_look_at_her`: policemen who stand still in the lift fight. Their eyes are 0.01 degree from her (half of the
  poses) and their head 0.12 degree from the rule. With `ME_BOT_HEADS_OFF` the case is red: nobody looks at her.
- Bench cases on 4,000 inputs each: `head_focus` (0x01227270), `eyelids_blink` (0x01226E10), `eye` (0x00D13920, 0x01221B80) and
  `eye_tick` (0x00D13860). The last is the same bit for bit, and red on every input when the eyes are not ticked.
- `me_lids_blink_as_on_the_pc`: a blink recorded on the PC, image by image, within 0.001.
- The rule itself was read back from 380 poses of three men recorded on the PC in the Office: 0.02 degree for the eyes, 2 units
  of 65536 for the yaw of the head.
- The 67 cases of the movement pass. The cases of the policemen give the same list as before the change.

## Limits and reuse
`bot_heads_off.flag` (`ME_BOT_HEADS_OFF`) brings back the angles alone: no control of the head or of the eyes has a pose.

- **It changes a fight.** On seeds 1 and 2 of the whole Flight Faith is at another place from about tick 14,400. The point a
  policeman in cover sees from and the boxes that stop bullets follow the bones of the head, as on the PC. The share of the
  rounds that hit stays: Office 24.1 % with it and 24.7 % without (24 seeds), lift 34.6 % and 34.2 % (48 seeds).

- The tick of an eye (0x00D13860) also blends `LookAtAlpha`, the strength of the look. READ: no script sets it, and none of the three
  controls of the policemen changes it, so it stays 1. Ours leaves that half out.
- The side to which the yaw turns comes from the machine code alone: the men recorded on the PC turn the head too little to tell.
- One of the men of the PC has eyes up to 11 degrees away in some poses. Not explained.
