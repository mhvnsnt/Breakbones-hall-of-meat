---
title: Widgets of the interface are docked and placed as on the PC
kind: rule
scope: engine
status: host-proven
commits: [95d5b85b, b474fcac, 72b1c438, b6077f61, 53dba2bc]
files: [src/core/ui/base.h, src/core/ui/base_position.cpp, src/core/ui/runtime.cpp, src/host/amr_me_ui.cpp, src/core/ui/base_binding.cpp, tests/unit/test_me_menus.cpp]
games: [Mirror's Edge]
---
## Problem
The real menus have no list of positions: a widget says to which face of which other widget each of its four faces is
docked, with a padding, and the engine finds the pixels.

## Cause
We had only the premade menus, placed by the converter.

## Change
`base_position` follows the functions of the PC: the order of the faces (0x00C5AC40, 0x00C5FAE0), the value of each one
(0x00C241A0), what a moved face makes wrong again, a changed resolution, the panel that aligns its children, and the panel
of the safe region. The address stands beside each function. Tables by class path replace the virtual functions, and an
empty entry takes the one of the super class.
The script ties a widget with `SetDockTarget` (0x00adf290, 0x00c74ca0) and `SetDockPadding` (0x00adf460), which were missing. The
panel of the safe region takes no tie, because it lays itself out (0x00c62680, 0x00e9c400). A padding for an edge without a target
is now turned into pixels: ours kept it in the unit of the script.
The scene of the package is not touched: the client works on a copy with all the objects it holds (0x00C22C40).

## Why it is safe
When copying a scene, the address of an object identifies its copy. Walking that address table to create inherited
components made their creation order depend on allocation addresses. In TdCredits this changed the numbers of
three ButtonBarStringRendererDS objects and the references to them from ButtonTemplate1, 3 and 5 in a pair of runs.
The VM visits objects in creation order when numbering them for the world hash.

The copy now records each new object once, including any outer copied recursively. Both remapping and component
creation follow that order. The table still answers lookups, and component ownership, layout and hashing use the
same rules as before.

## Proof
MEASURED: the packages keep the pixels that the editor of the game had found for each docked face at 1280 x 720.
`amr_me_ui <dir> places 1280 720 <scenes>` compares them with ours: 14 scenes, 272 widgets, 0 different by more than
0.01 pixel.
MEASURED: `tools/ui_tree_bench/bench.py` gives random ties to the widgets of nine scenes, seeds 21 to 23, beside the PC functions:
0 different.

MEASURED on Mac with the game packages. The test me_credits_components_follow_their_buttons checks the owners of
all six string renderers in VM creation order. It failed on g27 and passes after the change. Two complete chapter 9
runs with menus previously ended at 595fcf1ef2c4df41 and 00f659feba252026. With the change both reach End_game at
tick 24,301 without a death, with identical state samples every 1,000 ticks and final world hash bb95e7f23ecc7845.

## Limits and reuse
The comparison tests repeatability of this port. It does not establish the creation order of the PC executable.
Four labels of the option scenes keep a target without a face. The PC program reads past its table there; ours leaves
the face undocked, which gives the saved pixels.
Rotated widgets are not proven.
