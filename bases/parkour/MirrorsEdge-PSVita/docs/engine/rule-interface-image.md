---
title: Pictures of the interface are fitted, stretched and faded as on the PC
kind: rule
scope: engine
status: host-proven
commits: [5e32990b, 2dddc09f]
files: [src/core/ui/widget_image.h, src/core/ui/widget_image.cpp, src/core/ui/widget_style.h, src/core/ui/widget_style.cpp, tools/ui_text_bench/image.py, src/core/ui/widget_controls.cpp]
games: [Mirror's Edge]
---
## Problem
Panels, buttons and arrows of the real menus are pictures that a style fits to a box: kept in proportion, bound to
their own size, or stretched around their corners.

## Cause
Our premade menus had these rectangles computed by the converter, for a few fixed pages.

## Change
`widget_image` gives the rectangles of a picture as these functions of the PC do: 0xC250C0, 0xC1FA70 for each of the five
adjustments, 0xC24A90 for the stretch in nine pieces, 0xC24510. It also has the fade and the pulse of a component,
0xC8F4B0.
`widget_style` puts the settings of one text or picture over its style: 0xC8D870 and 0xC8D5C0. The opacity is a factor,
and an alignment `Default` leaves the one of the style.
`panel_render` (0x00e99050) draws the picture behind a panel. It was missing. Nine panels of the menus hold one, those of the message
boxes among them.
Two facts that a guess would have missed. The corners of a stretched picture are half of the picture each, and one texel
of the middle fills the rest. A mirrored picture (negative height of its coordinates) takes the width of the box for the
height of that middle: a fault of the PC game, kept here.

## Why it is safe
Nothing calls it yet. It keeps no state and takes no memory but its answer.

## Proof
MEASURED with `tools/ui_text_bench/image.py`: the functions of the PC program run whole beside ours on random boxes, styles
and coordinates. 2,400 of 2,400 pictures and 600 of 600 fades are the same bit for bit, tile by tile and in the same order.
The panel: `image.py` draws random boxes of seven widgets beside the PC functions, 858 of 858 the same bit for bit.
The settings over a style: 800 of 800 are the same, every field of the style compared.

## Limits and reuse
The drawing in five pieces around a protected region (0xC24740) is not written: READ by program, no package of the game
sets such a region. Styles, materials and the draw itself come with the widgets.
