---
title: Initialize a lens flare from its template before checking visibility
kind: rule
scope: game
status: host-proven
commits: [123352c0, e74ab9df]
files: [src/core/me_flare.cpp, src/core/me_flare.h, src/core/me_flare_proxy.h, src/core/natives_engine.cpp, src/core/world.cpp, src/vita/render_flare.cpp, tests/unit/test_me_flare.cpp, tests/tool/flare_proxy_oracle.py, decomp/g30-water-effects-rules.tsv]
games: [Mirror's Edge]
---
## Problem

An attached lens flare can stay dark if its component misses the template initialization that precedes the display guards.

## Cause

At RVA `0x9a1690` the PC proxy entry copies the template fields and applies automatic activation before it checks
display and detail. Repeating that initialization on every frame would undo a later manual deactivation.

## Change

On attachment or template replacement, copy ReflectionsDPG and the four cone values when a template is present.
The automatic activation bit sets the active bit. Frame collection respects the current active bit and visibility.

## Why it is safe

An absent template leaves the component alone. The detail comparison preserves the signed limit.
Initialization stays outside per-frame collection.

## Proof

`me_flare_attach_precedes_display_and_preserves_manual_state` checks manual deactivation.
`tests/tool/flare_proxy_oracle.py` compares the compiled helpers with the full x86 entry including its guards.
Seed 430028 covered 384 grid inputs, 304 component snapshots and 4096 random inputs with zero differences.
All ten compiled mutations produced differences. The [audit](../../decomp/g30-water-effects-rules.tsv) records
the function addresses, byte counts and hashes.

## Limits and reuse

The oracle models the outgoing heap initialization, allocation and constructor calls. It does not verify the
constructor body or the resulting pixels. Check the template layout and flag bits for each engine build.
