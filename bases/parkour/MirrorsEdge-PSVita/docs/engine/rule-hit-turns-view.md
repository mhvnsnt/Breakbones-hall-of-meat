---
title: A hit turns Faith's view
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [421836b7, 67f7955f]
files: [src/core/me_parkour.cpp, src/core/me_world.h]
games: [Mirror's Edge]
---
## Problem
- When a bullet, a blow or a taser hit Faith, only the screen changed. On the PC her view also jerks to the side of the hit,
  up to 8.4 degrees.

## Cause
- `TdHudEffectManager.DisplayHit` (0x01264410) wrote the time of the hit for the screen and did nothing else.

## Change
- Damage kinds 0, 1, 3 and 4 play one of `gethitfront`, `gethitright`, `gethitback`, `gethitleft`, `gethittaser` in the camera
  slot (0x012B0D60). The side is the direction of the hit in her plane (0x01262930), four quarters around her.
- Kinds 0 and 1 share the throttle `SpazzThrottle`: bullets that follow each other do not start the clip again.
- `play_custom_anim` is split, so this code can use the same slot function as the scripts.

## Why it is safe
- The clip and its fade are the game's own. Nothing else reads the new time.
- **It moves the game, as on the PC**: a shot fired during the jerk leaves with the turned view.
- It needs me/arms-follow-view: without the flag of the camera slot the clip does not turn the view.

## Proof
- Recording of the PC with a pistol (ticks 182 to 204): the roll of her view is 1.14, 4.04, 6.50, 8.31, 8.40, 7.23, 6.16 ... -1.82.
  Our clip gives 1.32, 4.20, 6.63, 8.41, 8.49, 7.32, 6.25 ... -1.73: the same curve with the constant 0.09 of her rest pose, within
  0.1 degree after the first four ticks.
- `me_flight_a_hit_turns_her_view`: red on the parent branch (no clip, no turn), green here.
  Its last check was wrong by one tick: the PC takes each tick from `SpazzElapse` (0x01265490) and lets a bullet through at
  exactly zero (0x01264410). Six ticks of 1/30 leave 7e-9 of the 0.2 s, so the seventh is the first. COMPUTED, and both functions
  agree with the PC in the bench (`hud_manager`, `display_hit`).
- Replay of the pistol recording with me/bot-pawn, me/root-motion-order and me/arms-follow-view: the hits of the PC at their
  ticks (172, 202, 241, 267, 319, 327, 357), our policemen's own hits left out. The eight shots leave within 0.0001 degree of
  the PC; three were 8.40, 1.23 and 5.58 degrees off without the hits. Her view stays within 0.07 degree over 400 ticks.

## Limits and reuse
- The side of each hit in the replay was read from the curve of the recording, not from the place of the man who shot.
- Front, left and the taser follow the machine code. The recording shows the clips of the back and of the right.
- Seen in a recording while she hangs from a ledge too; not replayed.
