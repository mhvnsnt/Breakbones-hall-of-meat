---
title: Draw a lit surface black when no light reached it
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [d1dce41a]
files: [tools/me_sp01_cook.cpp, tools/me_lightmaps.h, tools/me_diffuse_material.h]
games: [Mirror's Edge]
---
## Problem
The outer walls and roofs of level rooms showed as a bright grey checkerboard, the default texture of the engine.

## Cause
The level build gives no light map to a face that no light reaches, mostly faces the artists left untextured. The
renderer binds a white texel to a draw without a light map, so the face had full brightness. The opposite mistake
existed as well: a material that only glows was multiplied by the light map of its mesh.

## Change

| Surface | Light written by the cook |
|---|---|
| level face, solid lit material, no light map | zero, on the vertices |
| solid material with an `EmissiveColor` and no `DiffuseColor` | none: it keeps its full glow |
| anything else | as before |

The cook also reports `diagnostic=no-light` for every solid lit material that is still drawn without light, and
`tools/cook_check` stops on a new one.

## Why it is safe
It uses the existing vertex light path: no new shader, no new texture, no new draw. Glass and other blended surfaces
keep their path.

## Proof
Unit tests `me_transfer_surface_without_light_is_black` and `me_material_graph_glow_without_a_colour_takes_no_light`.
PC captures of 2026-12-22, mean of a window of 300 x 110 pixels, display range 0 to 1:

| Surface | PC | Before |
|---|---:|---:|
| Flight E7, roof at 14368, 70512, 896 | 0.004 | 0.572 |
| Flight E7, roof at 10464, 71472, 896 | 0.004 | 0.572 |
| Flight E2, outside of the office, 4928, 7632, 13824 | 0.010 | 0.318 |

## Limits and reuse
- Moving meshes have their own rule: [rule-moving-mesh-light](rule-moving-mesh-light.md).
- A placed mesh without a light map is reported and not changed: a few cardboard boxes of the first chapter.
  Chapter 5 has two more, still at full brightness (host, 27 December 2026):
  - `StaticMeshActor` #7239 of `Mall_HW`, a hatch under a parked truck. Its component has `bAcceptsLights` = 0, so the PC gives it no light and
    ours is wrong. The truck and its boxes hide it on 18 of 18 lines traced from 6 places around it. The cook can write zero on such a mesh,
    but other chapters have some too, so it needs a comparison of all of them.
  - The ground of the far city (`B_Vista.SP05.M_Vista_Buildings_Cubemap`). It accepts lights and has no light map. Its brightness on the PC is
    not known: no capture yet.
- Alice uses another cook and does not change.
