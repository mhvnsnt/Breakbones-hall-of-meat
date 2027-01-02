# Project state

Last curated: 2026-08-04.

## Stable baseline

- Direct boot reaches gameplay through native loading/save initialization.
- The harness reports stable `gameplay_context=1` and `ready=1`.
- Input injection is disabled after launch until an experiment enables it.
- Source-controlled hooks expose input, animation, action-graph, scoring, and
  lifecycle telemetry.

## Animation authoring

- ABIN VBR decoding and native VBR encoding are implemented.
- RX2 skeleton extraction and ABIN-to-Blender action generation are working.
- Blender actions can be exported back to source-backed frame data.
- Minimal multi-clip banks can be extracted and safely expanded for edited VBR
  payloads.
- Loose custom banks load through the recomp and animation leaves can bind to
  named clips in those banks.
- Board edits require compensation for compact onboard channels 32/33, which
  are board-parented foot targets. The implemented row-vector equation is:

```text
target_edited =
    target_clean
    * target_reference
    * board_clean
    * inverse(board_edited)
    * inverse(target_reference)
```

`target_reference` is the complete channel-specific `RIG_TPOSE` local matrix,
including translation. Fixed signed-axis basis guesses were disproven.

User-confirmed results include an edited double-board 360 Flip and a
Blender-authored rapid arm-flap variant. No game-derived bank or Blender file is
stored in this repository.

## Custom tricks

The native custom `720 Flip` path is paused as work in progress. A distinct
right-stick-circle intent, custom logical ID, action-graph path, custom assets,
and collector instrumentation exist. A native Scorable can be created and can
reach the air collector, but metadata selectors and publication timing are not
fully integrated. Manual runs can still resolve to `Ollie`, a spin-only label,
or omit the intended custom score/name.

Animation replacement does not depend on this unfinished custom identity path.
It is independently usable for replacing retail leaves with locally authored
native-VBR clips.

## Publication boundary

This source tree intentionally excludes runtime assets, DLC, saves, binaries,
ABIN/RX2 data, generated Blender files, IDA databases, logs, videos, and
machine-specific evidence. Local reproducibility uses ignored paths and hashes.

Strict generation with the pinned ReXGlue SDK requires the function map to
match the loaded executable. Loose title-update `.xexp` files now select
`config/skate3_tu_functions.toml`; previously they were detected for runtime
staging but accidentally generated against the base-game map.
