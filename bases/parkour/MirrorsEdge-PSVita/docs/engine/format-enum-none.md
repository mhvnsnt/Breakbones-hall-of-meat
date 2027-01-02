---
title: An enum value saved as None is the last value of the enum
kind: format
scope: engine
status: host-proven
commits: [0cbcbb8a]
files: [src/core/instance.cpp, tests/unit/test_props.cpp]
games: [Mirror's Edge]
---
## Problem
Every face of a widget that is docked to nothing read as docked to the left side of the scene: 255 of 272 widgets of the
real menus had a wrong place.

## Cause
A byte with an enum is saved as a name. The PC writes the last value (`UIFACE_MAX`), and any above it, as `None`. Our
loader kept 0 for it.

## Change
A name that the enum does not have gives the last value, as `UByteProperty::SerializeItem` 0x011551A0 does: its search
0x00601610 answers -1, which it turns into the last value. A name other than `None` is still reported as missing.

## Why it is safe
MEASURED: the class packages and the 58 levels of Flight (307,183 objects) hold 14 such values, all in classes of the
interface: `UIDockingSet.TargetFace` 8, `UICombinedStyleData.TextClipMode` 5, `UIDataStoreBinding.RequiredFieldType` 1.
No value of the game itself changes.

## Proof
- `instance_reads_none_as_the_last_value_of_the_enum`.
- [The positions of the real menus](rule-interface-positions.md) match only with it.

## Limits and reuse
The other chapters and other games were not counted: count these values again before trusting an old collision cache.
