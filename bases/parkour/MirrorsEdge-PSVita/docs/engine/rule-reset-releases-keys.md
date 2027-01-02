---
title: A respawn releases the keys that the player holds
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [941f9ad0]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/natives_engine.cpp, src/core/me_sp01.cpp, src/core/me_world.cpp, src/core/me_world.h]
games: [Mirror's Edge]
---
## Problem
The player slides or crouches with R, opens the pause menu, lets R go and restarts from the last
checkpoint. Faith then stays crouched until R is pressed and released once more. With R still down
after a restart or a death, she comes back crouched too, where the PC has her standing.

## Cause
`Crouch` runs on the press and `StopCrouch` on the release. `TdPlayerController.Reset` calls
`PlayerInput.ResetInput`. On the PC that native first sends a release for every key in `PressedKeys`,
so `StopCrouch` runs inside the reset. Ours only emptied the array. The pad levels sit in
`MeParkourInput`, and the reload of the script levels then set them to 0 without telling the script.
`bDuck` stayed 1 and nothing was left to clear it.

A death did not show it with R released, because the game runs during the fade and saw the release.
No tick runs while the menu is open.

## Change
- `ResetInput` calls `MeParkourInput::flush`: each button whose press was sent gets its release, once,
  in the order of the bindings.
- `MeParkourInput` keeps two masks. `down_` is the last sample of the pad, `held_` the presses that the
  script still knows. A button that is down when the reset runs does nothing until it is pressed again:
  on the PC the key repeats, and only a press counts.
- The reload of the script levels no longer touches the buttons, and `Session` no longer keeps its own
  copy. At the change of input object in Edge, the new one takes both masks (`take_keys`).

## Why it is safe
Without a reset the two masks are always equal, and the commands sent are the same as before, in the
same order. A reset from inside a command is handled: each mask bit changes before its command runs.

## Proof
- PC, `UPlayerInput::ResetInput` 0x00c1aee0 and `UInput::FlushPressedKeys` 0x00c1c1e0.
- Unit tests with the pad and the menu of the console, on Flight:
  `me_restart_from_the_menu_in_a_slide_stands_up`, `me_restart_from_the_menu_while_crouched_stands_up`,
  `me_restart_with_the_crouch_button_still_held` and `me_death_with_the_crouch_button_still_held` fail
  before the change (move 15, `bDuck` 1) and pass after it (move 1, `bDuck` 0).
  `me_death_in_a_slide_stands_up` passes on both sides. Each also checks that R still crouches afterwards.
- `me_parkour_flush_releases_every_key_once_and_waits_for_a_new_press` and
  `me_parkour_flush_inside_a_command_leaves_no_key_behind` for the masks alone.

## Limits and reuse
Not played on the console yet. The PC picture of this case is not recorded: the rule is read from its
program. The PC also empties the input when a menu opens; here an ordinary Resume keeps the old rule,
where a button that is still down is pressed again. Another UE3 game needs the same: whatever holds the
levels of the pad must send its releases in `ResetInput`.
