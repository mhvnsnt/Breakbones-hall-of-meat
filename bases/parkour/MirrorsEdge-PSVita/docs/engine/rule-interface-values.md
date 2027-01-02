---
title: Sliders, option buttons and the boxes of widgets follow the PC
kind: rule
scope: engine
status: host-proven
commits: [21b699a7]
files: [src/core/ui/widget_values.h, src/core/ui/widget_values.cpp, src/core/ui/widget_text.cpp, tools/ui_text_bench/image.py]
games: [Mirror's Edge]
---
## Problem
A widget gives a box to each of its pictures and texts, and a slider or an option button changes a value with a key.

## Cause
Our premade menus had their own rules for this, close to the PC but not taken from it.

## Change
`widget_values` has the boxes of the image, the button, the label, the label button, the slider and the option button
(0xC5B4F0, 0xC5B630, 0xC5B350, 0xC5B7A0, 0xC5C480, 0x0126A7F0), the value of a slider (0xC5C3B0, 0xC214A0, the keys of
0xC849E0) and the choice of an option button (0x0126C1F0, 0x0126C220, 0x0126C260, 0x0126C2C0).
`string_origin` places a text in its widget (0xC93600).
Facts that a guess would have missed: the text of an option button goes down by 15 % of the height, rounded; a text aligned
to the end starts from the edge of the widget even when a clamp region is on.

## Why it is safe
Plain functions without state. Nothing calls them before the real menus are on.

## Proof
MEASURED with `tools/ui_text_bench`: the draw functions of the PC run whole beside ours, and the boxes that their components
get are compared bit for bit, on random widgets. All the same, values and choices too. The bench found one fault of ours:
a value rounded to minus zero.

## Limits and reuse
The mouse on a slider is not written: the console has none. The keys are proven for the value and the order of the calls
(sound, then value changed), not for the names of the aliases.
