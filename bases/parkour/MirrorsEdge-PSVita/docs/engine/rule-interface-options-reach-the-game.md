---
title: The saved options are given to the chapter when the player logs in
kind: rule
scope: game
status: host-proven
commits: [b180df82]
files: [src/core/player.cpp, src/core/ui/data_stores.cpp, src/core/ui/data_online.cpp, src/core/ui/data_profile.cpp, src/core/me_runner_vision.cpp, src/core/me_menus.cpp, src/vita/me_pad.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---

## Problem
An option worked in the pause where it was changed and was gone in the next chapter. "Restore defaults" stopped halfway.

## Cause
Three things were missing. `PlayerController.ReceivedPlayer`, the last call of SetPlayer (0x00b93616), makes the stores
of the player and reads the profile; `OnProfileReadComplete` then applies every option. The data store client keeps the
classes of a player (0x00ccd8e0), and the script looks for them there. `TdGameEngine.GetLanguage` (0x011c4db0) is asked
by "Restore defaults", which leaves the subtitles on in French.

## Change
LocalPlayer::create sends ReceivedPlayer when the services are there, and then reads the bindings: the profile comes
before the store that tells of new ones. The list of classes is filled, and GetLanguage answers.
What the console did itself is left to the scripts: the sensitivity and the inverted axis were applied a second time on
the stick, the general volume a second time behind the mixer, and the runner vision asked for the easiest difficulty.

## Why it is safe
Without the real menus there are no services, and nothing changes.

## Proof
MEASURED on the host, tools/me_settings_check.py: 15 changes over the 13 lines that act. Each one changes the game, is
there after a new start, goes back with "Restore defaults", and is still restored after another start.
The volume of the console is READ, not measured.

## Limits and reuse
Vibration and tilt have no hardware here, the units show only in races, which do not start yet: the three are disabled.
