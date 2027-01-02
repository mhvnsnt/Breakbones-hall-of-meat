---
title: Labels, buttons and images of the menus make what to draw
kind: rule
scope: engine
status: host-proven
commits: [0373d411, b300ee0b, 7ba16eba, b0414e89, 0470237d, 5a0de269, 9093390f, faa4d22b, b6c2017e, 3f72ce68, 6c0b06d7, 7a3c4864, 0caf66a3, 46d3e7a3, 0502dd1d, 6cf72fef]
files: [src/host/ui_rest_bench.cpp, tools/ui_tree_bench/rest.py, src/core/ui/widget_race.cpp, src/core/ui/widget_race.h, src/host/ui_race_bench.cpp, tools/ui_tree_bench/race.py, src/core/ui/base_position.cpp, tools/ui_tree_bench/tabs.py, tools/ui_text_bench/capture.py, src/core/ui/widget_tabs.cpp, src/core/ui/data_online.cpp, src/host/ui_tab_bench.cpp, src/core/ui/widget_column.cpp, src/core/ui/widget_choice.cpp, src/core/instance.cpp, src/core/ui/widget_objects.h, src/core/ui/widget_objects.cpp, src/core/ui/widget_controls.cpp, src/host/ui_picture.cpp, src/core/texture.cpp, src/core/ui/base_scene.cpp, src/core/ui/widget_values.cpp, src/core/ui/runtime.cpp, tools/ui_text_bench/scene.py, src/core/ui/widget_style.cpp, src/core/ui/draw_batches.h, src/core/ui/draw_batches.cpp, src/host/ui_widget_bench.cpp, tools/ui_tree_bench/widgets.py, tools/ui_text_bench/image.py]
games: [Mirror's Edge]
---
## Problem
The scenes of the PC opened and were laid out, but no widget had a text or a picture, so nothing could be drawn and the
widgets that take their size from their text had none.

## Cause
The rules of texts, pictures and styles existed as functions on numbers. No object used them.

## Change
- `widget_objects`: one component of a widget. Its text 0xC99B90 with the style 0xC8D870 and the markups that change it,
  laid out again when a side moves (0xC8D6A0, 0xC90090, 0xC8FA20), docking 0xC92790, size of the widget 0xC931A0. Its picture
  0xC8F5D0, 0xC8F770.
- `widget_controls`: label, button, label button and image; the walk over the scenes 0x011E6EB0, 0xC230C0, 0xC55A80,
  0xC5F770 and over the widgets 0xC79A70, 0xC77ED0. `Runtime::draw` gives a list of rectangles with a texture.
- The scenes of the game get `OnPreTick` and `OnPostTick` around their update (0x0129EAE0), the main menu its `Tick` too
  (0x0129F070). Without it the four columns of the main menu stayed open together.
- The copy of a scene gives each widget its own components: a component that the class got after the scene was saved is
  still the one of the archetype. The six buttons of the button bar had one text for all.
- `TdUtils.CosineInterp` 0x011B3B80. Its half turn is 3.14, not pi.
- The small pictures of the interface are packed inside their own package (mip flags 0x10): the texture reader takes them.

- `widget_column`: the material behind the columns and the title bar (M_MainMenuStick_01), its four moving masks and its colour.
  `Quad.column` names it, `DrawList.columns` holds its parameters.
- `widget_choice`: the option button (rows 0x0126AA10, element 0x01270290, choice 0x01272C60 and 0x01273210, arrows 0x0126BEE0 and
  0x012681C0, keys 0x0126E060, save 0x01270530, refresh 0x01273140) and the slider (GetValue 0xC57100, SetValue 0xC5C3B0, refresh
  0xC6DA80, save 0xC688A0), with their natives.
- The picture of the host writes the colours as the PC does (0x01047E30): texel read as sRGB, times the colour, power 1/2.2.
- `SetColor`, `SetOpacity`, `SetAlignment` of the components and the functions of the widgets that use them (`widget_style`).
- Found by running the PC functions beside ours: names in a store compare without case (0x45ADD0); a material counts as 272x272
  (0x00D5F530); the button bar wears `TdImageButtonBarBackground` (0x01268600), its red band was missing; a clamp region that
  is switched on asks for a new layout; an unknown field shows nothing, not its markup; a range inside a text prints as a number;
  UIEvent_SliderValueChanged gets its value; the option button reads `Field.CellTag` only when the first read fails.
- `draw_batches`: the list of rectangles as few draws, grouped by texture where the order allows it, with the colour per vertex.
  The host tests it; nothing draws with it on the console yet.
- A structure of the interface that a package saves in part keeps the other members of its class (rule-inherited-struct-members). The
  slider of the mouse had lost its step of 1 and did not move.

## Why it is safe
No scene opens in the game yet: the present menus do not change. The texture reader refused the packed pictures before, so
no texture that it read changes.

## Proof
MEASURED: the main menu opens on the host at 1280x720 and 960x544 with the texts, fonts and scripts of the player's files, and
after 60 updates shows one open column out of four. `amr_me_ui <packages> open` with `ME_PICTURE` writes the image.
The rules below are compared with the PC program, see rule-interface-text and rule-interface-image; `CosineInterp`: 300 of
300 the same bit for bit (`tools/ui_text_bench/image.py`).
MEASURED, whole main menu, at 1280x720 and at 960x544: `tools/ui_text_bench/scene.py` takes the settings of each of its 25
texts and runs box, layout, origin, shadow and characters again with the PC functions. 25 of 25 the same bit for bit in both,
260 characters. The 145 docked sides of its 43 widgets are where the editor of the PC left them (`amr_me_ui places`).
The style given to a text is the input here: rule-interface-styles proves that one.

MEASURED, columns: `tools/ui_text_bench/column.py`, 2,000 pixels against the three compiled programs of the material found in the
game's shader file: at most 1.6e-5 on the masks and 1e-7 on the colour.
MEASURED, option button and slider: `image.py`, 6,000 random cases, the same bit for bit for the rows, keys, arrows and values, GetCurrentValue (0x0126C330) and SetCurrentIndex (0x01273210) too.
MEASURED, widgets as a whole: `tools/ui_tree_bench/widgets.py` runs the functions of seven classes on both sides with random parts,
stores and values and compares each call to a part or the store, the answers and the state left: 52 pairs of call and class,
seeds 1 to 6, about 1,150 calls each, 0 different. The super classes and the components answer nothing there, their own benches prove them.
MEASURED, tabs: `tools/ui_tree_bench/tabs.py`, seeds 1 to 3, 1,500 rounds each: docking of the buttons, order of their sides, the
width they share, new screen, key, start of a page and five script functions, 22,639 values, 0 different.
MEASURED, the rest: `tools/ui_tree_bench/rest.py`, seeds 1 to 4, 400 rounds each: start, styles and docks of an upright scroll bar
(0x00c846d0, 0x00c82330, 0x00c789a0), styles of the tab buttons (0x00e9aec0), docks of a list (0x00c867e0), AddedChild (0x00c55e50),
Registered and Unregistered of a store (0x00cb11f0, 0x00cb1230), its empty list (0x00c46be0) and the name Images (0x00cb93c0): 9,391
values, 0 different. Seven faults put in on purpose were found. READ: 0x00c56f10 and 0x00c6d8a0 only serve the mouse, 0x00c1e950 an
effect that the game never draws (rule-no-blur-when-a-menu-opens.md).
MEASURED, bar of a time trial: `tools/ui_tree_bench/race.py`, seeds 1 to 3, 1,000 bars each, lying or upright: texts, pictures, each
tile, text and shadow of 0x0127A450 and 0x01279360, and the four edges of the safe region 0x00E996B0: 88,166 values, 0 different.
Found by it: the yard is 1.0936133, the upright bar has a shadow without width, four constants of the safe region were rounded.
MEASURED, by script: colour, opacity and alignment, 375 cases, the same bit for bit (`image.py`).
Texts of the pages pause, video, audio and game: 6, 10, 12 and 16, the same bit for bit.
Texts of the Options column, the Difficulty page and the Controls page: 25, 32 and 21, the same bit for bit (`scene.py`).
MEASURED, against 7 pictures of the PC at 640x360: `tools/ui_text_bench/capture.py` lays each text, bar and column of ours over
the picture and looks for the shift with the smallest difference. Pause, its options (two rows), Audio, Options column, main
menu, Settings and Difficulty: every text and bar on the same pixel, the titles of Audio apart, white and red the same
within 1 to 5 of 255 where the ground is flat. The bands of the closed columns slide with the time on both.
Two answers of the services were wrong and are fixed by it: a pad is there (`LastInputDeviceConnectedMask`, 0x011CECD0:
no red band behind the keys, CHOISIR in the pause) and the local profile is signed in (0x011CDB10: REGLAGES SAUV.).

MEASURED: the sign that the disk is at work takes the text of its kind (`UILabel.SetValue`, 0x00c5fe40, was still a stub that kept the
text where nobody read it, so it always said LOADING), test `test_the_sign_of_the_disk_has_the_text_of_its_kind`.

`0502dd1d` (an include that the console compiler asks for) and `6cf72fef` (the address in a comment, 0x00c568a0) change no result.

## Limits and reuse
The picture of that sign while it loads, `AnimationLoading`, is drawn as two turned rectangles, the white circle over its shadow. READ in
the expressions of the material; the rows of the turn in 0x00bf1a40. The mix of the two at a soft edge is COMPUTED, and no picture of the
PC exists to compare. Not seen on the console. While it saves: rule-save-sign-arrow.md.
`widget_race`: the bar of a time trial (0x01278E30, 0x0127A450, 0x01279360), four corners that lie on their side in `Quad`. No race runs
in the host: `ME_RACE=1` gives it four stretches for a picture. The tabs of the game send their key to the plain button (0x012687E0).
READ, not run against the PC: which style a component takes (0x00C8FC90, 0x00C8F6B0, 0x012790B0) and the subscriptions of a widget
to its store (0x0126E1F0, 0x01276730, 0x00C68840, 0x00C800F0). An option button without arrows only runs its `Initialize`: the PC stops there.
The empty race time of the chapter page is not compared, the bench cannot run it. The slider does not follow a mouse.
The titles of the Audio page are one pixel left of the PC's (640x360), the only place that differs; not explained.
The lists do not draw yet. Nothing was tried on the console.
