---
title: The four controller types of the options and the weapon zoom, on a pad with two shoulders
kind: rule
scope: game
status: host-proven
commits: [36dd182f, 39000654, d8600f15]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, src/vita/me_pad.h, src/core/me_hud.cpp, src/core/ui/data_stores.cpp, src/core/ui/data_controls.cpp]
games: [Mirror's Edge]
---
## Problem
The option "controller type" changed nothing: the pad used a fixed table. The zoom of a sniper rifle had no button at all.

## Cause
The script `TdProfileSettings.ApplyGamepadBindings` writes the type in the `Bindings` of the `PlayerInput`. Nothing read
them. The game puts the zoom on the click of the right stick, which this console does not have.

## Change
The pad reads `Bindings` when the scripts have written them (`ClearBoundKeyCache`, their last call), not each tick.

| Type | In the game | On this console |
|---|---|---|
| A | the files as they are | as before |
| B | the sticks change places | the same |
| C | L1 with R1, L2 with R2 | L crouches, R jumps, the others stay |
| D | B and C | B and C |

**C and the zoom are a choice of the owner (24 Dec 2026), a deliberate difference from the PC.** To the letter, C puts
Jump on the right arrow, and the thumb has to leave the stick that moves to reach it.

The zoom is on the up arrow in all types. `GBA_ZoomWeapon` acts on the press only. The script `ZoomWeapon` itself asks
whether the pawn and the weapon can zoom, so the arrow does nothing with another weapon.

The names of the buttons in the texts follow the type, in the hints of the present menus and in the store
`StringAliasBindings` of the real ones. The PC looks for the key of the command (0x012BB060, 0x00C1BBA0), then for its
picture (0x0128AB50). The buttons that the console does not have get another name: a word for an arrow. L and R
have the game's pictures of L1 and R1, the only shoulders without a second row that it has. The PC with a pad draws a
picture there too. The letter alone looked like the picture of the left stick, which is an "L" as well.
The game has no picture of an arrow, and its word is the key of a keyboard: French said "DROIT pour tourner". The word is
ours (`core/me_texts.cpp`): "FLÈCHE DROITE" in a sentence, "DROITE" in the list of the pad. A language that is not in our
table keeps the word of the game.

The page of the pad in the options draws the pad of the PlayStation 3, with twelve labels around it. Here the drawing is
hidden and the same labels make a list, "button: action", in the type that is chosen (decision of 24 Dec 2026; a drawing
of this console may replace it later). The scripts of the game still choose the action of each label; `pad_label` puts
the button before it. No label of the game shows the zoom, so it is a second line under the time button, with the
game's own word. The game's words come from `GetKeyBindingsData` (0x0129F220).

## Why it is safe
- Until a script writes other bindings, all 1,024 sets of buttons give what they gave, plus the zoom.
- The exchange is made before the presses are compared, so a key held during a change is released as usual.
- The sticks are exchanged before the sensitivity and the inversion, which stay on the one that looks.

## Proof
- `me_parkour_controller_types_follow_the_bindings`: in each type each button sends its command, none is lost.
- `me_controls_swapped_sticks_keep_the_options_on_the_one_that_looks`.
- The scripts of the game apply each of the four types on the host, and pad and texts follow.
- The PC function 0x0128AB50 and ours name the button of 25 commands in 300 random lists of bindings: 7,500 answers,
  1,796 with a picture, 0 different (before the own names of this console). The bench answers the casts and the text files.
- The list of the page: four types in French and English, type A in 12 other languages, 260 rows against the PC's own
  table of texts and the table above: 0 wrong, none longer than its row (1280 by 720, host).
- The whole training with the menus, French, host: all lessons drawn, "FLÈCHE DROITE" and "FLÈCHE GAUCHE" fit their box.
- 0x0129F220 and ours on the key bindings of the game, on an empty list and behind an object: 0 different.

## Limits and reuse
- Not seen on the console. The zoom was not tried with a sniper rifle in hand.
- Another UE3 game: the same place to read the bindings, another table of buttons.
