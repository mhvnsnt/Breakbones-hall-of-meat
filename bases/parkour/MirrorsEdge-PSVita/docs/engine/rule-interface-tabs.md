---
title: Pages behind tabs keep their places, their focus and their keys
kind: rule
scope: engine
status: host-proven
commits: [306b26e0, 25a034e4]
files: [src/core/ui/widget_tabs.cpp, src/core/ui/base_navigation.cpp, src/core/ui/base_position.cpp, tools/ui_tree_bench/bench.py]
games: [Mirror's Edge]
---
## Problem
The bonus page, the objectives and the key bindings have tabs. Without the native part of the tab control no page was
shown and the scripts stopped on an empty page.

## Cause
`UITabControl`, `UITabPage` and `UITabButton` ask native functions for the pages, the tab that is aimed at and the
places of the buttons.

## Change
The control ties its buttons in a row along one face, shares the width among them and ties each page to its button. It
gives the focus to the page that is shown, or to the last tab when pages can be looked at first. Left and right run the
scripts that change the page.

## Why it is safe
Nothing calls it yet outside the host tool: the present menus do not change.

## Proof
MEASURED: `amr_me_ui <dir> drive` and `tools/ui_tree_bench/bench.py` run the PC functions beside ours on TdUnlocks and
TdGameObjectives: seeds 1 to 10, 8,000 random orders, 0 different. The bench found three mistakes of ours before that: the
focus of the control is the last one it had, a state entered again restyles once, and IsTargeted gives the place of the state in its stack.
MEASURED: `amr_me_ui <dir> places` throws away the ties and places of 9 buttons and 9 pages, lays them out again, and finds
the bounds saved in the packages: 4 scenes, 215 widgets, 0 different.

## Limits and reuse
READ, not in the bench: the first steps of the control and its pages, and the styles it hands to its buttons. The
automatic width of the buttons is used by no scene of this game. Making a page at run time is not written: no scene does.
