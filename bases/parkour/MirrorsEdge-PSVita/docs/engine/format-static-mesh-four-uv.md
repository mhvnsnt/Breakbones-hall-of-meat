---
title: Static meshes with four texture channels
kind: format
scope: engine
status: host-proven
commits: [05e81ddf]
files: [src/core/mesh.cpp, src/core/mesh.h, tools/me_diffuse_material.h]
games: [Mirror's Edge]
---
## Problem
`P_SP07.Clusters.S_SP07_Cluster_CatwalkSplit_01` did not load: `PC attribute stream`. Two zones of
Boat_p had no such object and no collision for it.

## Cause
`me_lod` accepted one to three channels, the most that the first chapters use.

## Change
One to four channels. `RenderMesh::uv(vertex, channel)` returns any of them; channels 2 and 3 are in
`more_uvs`, beside the vertices, because the console vertex holds two pairs. The cook tools read the
channels only through `uv`.

## Why it is safe
The vertex stride is still checked against the channel count, and the count of each array against
the others. Five channels are refused.

## Proof
Unit test `mesh_pc_four_texture_channels`. `tools/me_campaign_survey.py` on Boat_p:
the two zones cook with their collision.

## Gain
Not a speed change.

## Limits and reuse
Four is the limit of UE3 static meshes. Big-endian packages go through another reader, which keeps
two channels.
