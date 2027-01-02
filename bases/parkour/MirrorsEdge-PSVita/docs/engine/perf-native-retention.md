---
title: List at cook time the native assets that must outlive their package
kind: perf
scope: engine
status: host-proven
commits: [446e3c9d, a8f54966, 7849f553, d8373de2]
files: [src/core/native_retention.h, src/core/native_retention.cpp, src/core/linker.cpp, src/core/streaming.cpp]
games: [Alice]
---
## Problem
Package bytes are freed after loading to save memory, but some assets are decoded later, when gameplay first uses
them: animations of enemies to spawn, breakable meshes, terrain.

## Cause
UE3 keeps the whole package file open and seeks to it. A console port cannot keep 100 MB of packages, and walking all
object references at load, to find what may be needed, is slow.

## Change
The cook writes a manifest per map (magic `NRM1`): for each package, the export numbers to keep and their kind
(sequence, skeletal mesh, breakable mesh, terrain). The loader copies these exports, still encoded, and frees the
rest. An asset is decoded on its first use.

## Why it is safe
A manifest is tied to the package size, GUID and export count, and to the pack identity. A missing manifest uses the
old walk. An invalid one is an error: a silent fallback would hide a bad cook.

## Proof
Unit tests delete the package file, then decode the asset for the first time (a8f54966).

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

## Limits and reuse
Mirror's Edge has no such manifest in its cook; it uses its own cooked character files. The list of kinds is the list
of assets that this runtime decodes late: extend it when a new native asset type is decoded late.
