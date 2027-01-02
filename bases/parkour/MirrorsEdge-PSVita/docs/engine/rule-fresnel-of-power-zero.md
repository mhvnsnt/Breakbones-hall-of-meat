---
title: A Fresnel term of power zero is one from everywhere
kind: rule
scope: engine
status: host-proven
commits: [b7ea1d9c]
files: [tools/me_diffuse_material.h, tests/unit/test_me_material_graph.cpp]
games: [Mirror's Edge]
---
## Problem
The gold tower beside the footbridge of Flight was too dark, with half of its reflection.

## Cause
A Fresnel node gives (1 - N.V) ^ Exponent. A baked picture has no eye, so the cook takes 0.5 for it. It did so for an exponent of zero
too, where the answer is one from everywhere. The pixel program of the tower on the PC has no Fresnel term at all (READ).

## Change
The material compiler gives the constant one for such a node, and the material no longer counts as one that depends on the eye.

## Why it is safe
Only an exponent of exactly zero changes. Every other exponent keeps its value.

## Proof
- `me_material_graph_fresnel_of_power_zero_is_one`: red without the rule (2 checks), green with it.
- MEASURED on the retail packages of chapters 0 to 9: three materials have it. `M_C_05_Storefront_SP01Golden` (chapters 1 and 4),
  `M_Glass02` (chapters 1, 6 and 9), `M_Glass02_LowSpec` (chapter 6).
- The tower at the cameras of two PC pictures, mean distance in codes: 17.8 to 14.1 and 57.6 to 50.5. The second PC picture has a
  broken pane in front of the tower. The picture is of the host. Not played, not seen on the console.

## Limits and reuse
No code in the frame. The scenes must be cooked again. The value 0.5 for the other exponents is a guess of the cook: a pane with the
exponent 5 seen from the front has nearly nothing on the PC. The reflection that is drawn with the eye will take the true angle.
