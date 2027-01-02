---
title: A font of the menus is read from a package that is still open
kind: rule
scope: engine
status: host-proven
commits: [d1ad08c4, a71111a7]
files: [src/core/ui/widget_objects.cpp, src/core/me_menus.cpp, src/core/me_runtime.cpp]
games: [Mirror's Edge]
---
## Problem
In a chapter the texts of the pause had no letters: "short read" for every page of the fonts.

## Cause
Cooked packages carry copies of what they use. The font that the scene names was first found in a package of the level,
whose file is closed once the level stands.

## Change
The packages of the menus stay open. `readable` looks for the object of the same path in an open package when the file
of its own package is closed.

## Why it is safe
Copies of one object in cooked packages have the same content. An object with an open file is taken as it is.

## Proof
MEASURED on the host: the pause of the prologue draws 159 quads with its texts, and no read fails.

## Limits and reuse
The files that stay open cost one handle for each package of the menus, 11 in a level of Mirror's Edge.
