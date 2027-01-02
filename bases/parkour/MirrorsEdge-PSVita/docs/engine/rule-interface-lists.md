---
title: The lists of the menus fill, move and draw as the PC lists do
kind: rule
scope: engine
status: host-proven
commits: [e7bbe25b]
files: [src/core/ui/widget_list.h, src/core/ui/widget_list.cpp, src/core/ui/widget_lists.cpp, src/core/ui/widget_scrollbar.cpp, src/host/ui_list_bench.cpp, tools/ui_tree_bench/lists.py, tools/ui_text_bench/list.py]
games: [Mirror's Edge]
---
## Problem
A UIList takes its rows from a store, keeps a choice, answers the keys, sorts itself and draws only the rows that fit.

## Cause
Our premade menus had fixed rows. The scripts of the real menus ask the list itself.

## Change
`widget_list` has the arithmetic without any object: columns, rows, choice, top row, sort. `widget_lists` joins it to the
store, the keys, the events and the drawing: refresh 0xC8BF40, save 0xC8B9D0, news from the store 0xC8C190, keys 0xC8A8C0,
choice 0xC8B620, layout 0xC98530, drawing 0xC98790. `widget_scrollbar` is the bar, without its mouse.
Facts that a guess would have missed: a new layout is asked only when a row gets another state (0xC90680); a refused row
takes the disabled style only if the list has a disabled state (0xC87CC0); a list that is refreshed answers "no" when the
store holds no choice, although it worked.

## Why it is safe
Only the real menus have a UIList, and they are behind their flag. Nothing runs while no scene is open.

## Proof
MEASURED on the host, the functions of the PC running beside ours. `lists.py`: seeds 1 to 3, 13500 orders of 16 kinds on
whole lists; the rows, the choice, the style of each cell, what the scripts hear and whether a layout is asked, 0 different.
`list.py`: 1400 lists from the resolved faces to the quads, 0 different.

## Limits and reuse
The mouse, the resizing of columns, the headers and the lists that grow with their rows are not written: the 8 lists of
the menus of Mirror's Edge use none of them. Another game must check that first. With every row refused and no choice the
PC looks for a row for ever; ours gives up. Not run on the console.
