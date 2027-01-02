---
title: Use the VitaSDK creation mode for temporary save files
kind: platform
scope: engine
status: host-proven
commits: [cb9f5abb9]
files: [src/core/vita_paths.h, src/core/me_save.cpp, src/core/checkpoint_store.cpp, tests/tool/test_vita_file_modes.py]
games: [Mirror's Edge]
---
## Problem
The updater-enabled v0.0.3 build created the save directory but failed twice at
`open-temp` with `0x80010016` (EINVAL) on the first profile save.

## Cause
Both direct file creators passed `0600`. The failing build used an UNSAFE eboot
and could still write the boot log through `fopen`. The host cannot establish
whether the authority alone explains the difference.

## Change
Pass `AMR_VITA_FILE_CREATE_MODE` (`0777`) to `sceIoOpen` with `SCE_O_CREAT`,
matching VitaSDK stdio. The profile and settings share this writer. The shared
checkpoint store uses the same mode.

## Why it is safe
Only Vita file creation changes. The paths, bytes, backup order, sync calls,
read-only opens and host permissions stay the same.

## Proof
Run `ctest -R ^vita_file_modes$`. On `34b4f1e2` the guard reports `0600` in
`me_save.cpp:291` and `checkpoint_store.cpp:99`. It also checks the constant
and the mode of every direct `sceIoMkdir` call.

## Gain
Both direct writers now request the same mode as the boot log.

## Limits and reuse
The guard inspects source. Confirm creation, replacement and reload on the
console under each authority before drawing a hardware conclusion.
