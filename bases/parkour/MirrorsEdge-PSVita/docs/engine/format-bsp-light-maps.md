---
title: Where the light maps of BSP surfaces are stored
kind: format
scope: engine
status: host-proven
commits: [bc0c8cc8]
files: [src/core/mesh.cpp, src/core/mesh.h, src/host/amr_meshes.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Floors and walls made of BSP were white, because their surface record contains no light map.

## Cause
Two fields that look like texture vectors are editor fields. The real data is in two other places.

## Change
- Each element of the level's `ModelComponent` holds its light map (pages, scales, coordinate scale and offset), then the
  list of BSP nodes that it lights.
- Each vertex of the BSP (`FVert`, 16 bytes) holds its light map coordinate, in the field named for shadow maps.
- Final coordinate = stored coordinate x scale + offset, the same as for a mesh.

The cook makes one chart per element and surface and puts it with those of the meshes.

## Why it is safe
If the vertex has 8 bytes, the coordinate is absent and the surface is reported as unlit, not guessed.

## Proof
Alice L1: 142 node bindings, 48 surfaces, no BSP surface left without light. The floor went from 45.8 to 19.7 of mean
brightness, for 14.5 in the original picture.

## Limits and reuse
Engine format. The offsets were found in package 690 and used for 536 too.
