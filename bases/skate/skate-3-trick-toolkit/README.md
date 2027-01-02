# Skate 3 recomp research and animation toolkit

This is an independent, source-only research repository for extending the
Skate 3 recompilation with custom inputs, animation loading/replacement,
telemetry, and an ABIN ↔ Blender authoring pipeline.

The practical centerpiece is `skate3-anim`: a non-interactive CLI that lets an
agent or power user export selected animations from a user-supplied Skate 3
ABIN into Blender, edit the generated actions, encode those actions back into a
small native-VBR ABIN, and generate the loose-file replacement fixture consumed
by this recomp.

The animation-replacement path works. The full custom-trick system is still
experimental: a full-circle right-stick gesture and custom animation assets
exist, but a custom trick is not yet 1:1 with a retail trick across HUD naming,
native scoring publication, stats, missions, and every lifecycle consumer.
Expect fallback labels such as `Ollie` or spin-only text while that work is in
progress.

## Legal and safety boundary

This repository intentionally contains no game executable, extracted game
data, DLC, saves, ABIN/RX2 files, generated Blender files, decompiler database,
or proprietary animation asset. You must provide your own legally obtained
files locally. The relevant extensions and local runtime directories are
ignored, and CI audits the tree for accidental additions.

Do not redistribute converted animations or `.blend` files produced from
retail assets. A generated custom bank still embeds hierarchy/reference data
from the user's source ABIN and should be treated as local game-derived data.

This repository is not affiliated with Electronic Arts.

## What is here

- Recomp source with custom trick/input/animation/scoring research hooks.
- Source-level loose ABIN loading and animation-leaf replacement.
- Full-circle right-stick gesture recognition and internal telemetry.
- A repeatable direct-boot input/experiment harness.
- ABIN parsing, native VBR decoding/encoding, minimal-bank extraction, and
  relocation handling.
- RX2 skeleton extraction and Blender rig/action generation.
- Blender action export with source-channel preservation.
- Correct compensation for the compact onboard hierarchy's board-parented foot
  targets when the skateboard channel is edited.
- A CLI designed for unattended agent use, including JSON results, dry runs,
  hashes, receipts, explicit mappings, and deterministic failures.

## Repository layout

```text
.
├── src/                     recomp application and research hooks
├── cmake/                   recomp code-generation patches
├── third_party/rexglue-sdk  Skate-specific rexglue SDK submodule
├── skate3_anim/             Python CLI and low-level animation tools
├── harness/                 direct boot, input replay, telemetry experiments
├── docs/                    state, pipeline, formats, and agent guidance
├── dev/                     public-tree audit
├── runtime/                 local game data; ignored and never published
├── Build-Recomp.ps1
└── pyproject.toml
```

## Initial setup

Requirements:

- Git with submodules
- Python 3.11 or newer
- Blender 3.6 or newer; current development uses Blender 5.x
- CMake 3.25+, Ninja, and a supported C/C++ toolchain for the recomp
- A legal local Skate 3 game-data extraction

Clone and initialize the SDK:

```bash
git clone <repository-url>
cd <repository-directory>
pwsh ./Initialize-Dependencies.ps1
python -m pip install -e .
```

The pinned Skate SDK contains an obsolete imgui gitlink whose object is no
longer served by the public imgui remote. The initializer skips that broken
gitlink, checks out the documented known-good public replacement, initializes
the remaining nested dependencies, and applies the source-controlled input
harness overlay under `rexglue_overrides`.

Copy `skate3-anim.example.toml` to the ignored `skate3-anim.toml` and set only
your local asset paths. Blender is auto-detected; alternatively set
`BLENDER_EXECUTABLE`.

```bash
skate3-anim --json doctor
```

`doctor` requires Python, Blender, and the packaged scripts. Game paths are
reported separately because `clips` does not need an RX2 rig and other commands
may receive paths explicitly.

## Agent quick path: game to Blender

First inspect a bank:

```bash
skate3-anim --json clips \
  --bank runtime/game/data/anim/OnBoard.abin
```

Export all four 360 Flip leaves into one Blender file:

```bash
skate3-anim --json to-blender \
  --bank runtime/game/data/anim/OnBoard.abin \
  --rx2 runtime/game/data/char/characters \
  --clip 360FLIP_D_LOW_G \
  --clip 360FLIP_D_LOW_A \
  --clip 360FLIP_D_HIGH_G \
  --clip 360FLIP_D_HIGH_A \
  --output work/360flip.blend
```

The generated file contains the Skate RX2 rig and a Blender action for every
requested clip. This is the viewer/importer research expanded into a
Blender-ready authoring path; the original animation viewer by itself was not
an end-to-end exporter.

## Agent quick path: Blender to game

Edit duplicated actions in the generated `.blend`. Keep the rig, action frame
range, bone names, and source relationship intact. Then encode all variants:

```bash
skate3-anim --json from-blender \
  --blend work/360flip-edited.blend \
  --reference-bank runtime/game/data/anim/OnBoard.abin \
  --rx2 runtime/game/data/char/characters \
  --map CUSTOM_360_LOW_G,360FLIP_D_LOW_G,CUSTOM_360_LOW_G \
  --map CUSTOM_360_LOW_A,360FLIP_D_LOW_A,CUSTOM_360_LOW_A \
  --map CUSTOM_360_HIGH_G,360FLIP_D_HIGH_G,CUSTOM_360_HIGH_G \
  --map CUSTOM_360_HIGH_A,360FLIP_D_HIGH_A,CUSTOM_360_HIGH_A \
  --output work/Custom360Flip.abin
```

The command:

1. Evaluates each named Blender action against its named source clip.
2. Preserves source channels that the Blender rig cannot represent.
3. Extracts only the required clips and hierarchy into a small working bank.
4. Re-encodes edited channels as native VBR.
5. Expands per-part VBR allocation when required.
6. Verifies decoded output within the requested tolerance.
7. Writes a SHA-256 and machine-readable `.receipt.json`.

For a board-only edit, use `--board-with-foot-targets`. It exports
`SKATEBOARD_ROOT`, preserves unrelated channels, and compensates compact
onboard target channels 32/33 so the skater's feet do not inherit the extra
board rotation. Add complete edited body chains with repeated `--include-bone`
arguments when intentionally combining a board edit with selected body edits.
`--board-only` intentionally preserves the old local target values and is
provided as a diagnostic control, not the recommended board workflow.

Stage the loose bank and create a fixture:

```bash
skate3-anim --json install \
  --bank work/Custom360Flip.abin \
  --game-data runtime/game \
  --fixture harness/experiments/fixtures/custom-360flip.local.toml \
  --asset-name custom-360flip \
  --database-name CUSTOM_360FLIP_DB \
  --replace 360FLIP_D_LOW_G=CUSTOM_360_LOW_G \
  --replace 360FLIP_D_LOW_A=CUSTOM_360_LOW_A \
  --replace 360FLIP_D_HIGH_G=CUSTOM_360_HIGH_G \
  --replace 360FLIP_D_HIGH_A=CUSTOM_360_HIGH_A
```

The command copies only to the local loose `data/anim` directory and prints the
exact `--skate3_trick_override_file=...` launch argument. It refuses to
overwrite files unless `--force` is explicit. Use `--dry-run` to inspect the
fixture first.

See `docs/ANIMATION_PIPELINE.md` for authoring contracts, validation controls,
and lower-level commands.

## Why a trick usually has four animations

Skate's onboard flip tricks commonly select among low/high-pop and
ground/air-transition leaves:

```text
LOW_G   low-pop ground phase
LOW_A   low-pop air phase
HIGH_G  high-pop ground phase
HIGH_A  high-pop air phase
```

The importer exports only the clips named by repeated `--clip` arguments; it
does not silently choose one variation or synthesize the other three. For a
complete retail-trick replacement, author/export/map all four. They can live in
one Blender file as four actions—you do not need four separate `.blend` files.
If a custom motion graph deliberately uses fewer leaves, export only the leaves
that graph consumes.

Low/high pop is not simply a runtime blend between two arbitrary Blender
animations. The retail graph chooses authored leaves and may blend at graph
boundaries. Start by preserving the four source actions and edit each. Shared
motion can be copied or generated across actions with a Blender script.

## Building and running the recomp

Put legal game data under ignored `runtime/game`, then:

```powershell
.\Build-Recomp.ps1 -Configuration Release -Jobs 4
.\harness\Launch-Agent-Harness.ps1
```

`Build-Recomp.ps1` configures, applies source-controlled codegen patches,
builds, hashes the executable/runtime pair, and stages them into the harness.
If the game is open, it writes a pending pair that the next launch verifies and
installs.

Strict code-generation validation is enabled by default. The build selects the
title-update function map whenever adjacent loose `.xexp` files are present;
using the base-game map against title-update code produces invalid merged
boundaries. `SKATE3_FORCE_KNOWN_CODEGEN_ERRORS=ON` exists only for agents doing
function-boundary research and should not be used to label a normal build as
valid.

The direct-boot harness waits for stable `ready=1`, leaves injection disabled,
and exposes replay/observation commands through `Skate3-Input.ps1`. Read
`harness/README.md` before changing experiments.

## Current custom-trick status

Working:

- Source-level hooks in the recomp.
- A distinct full clockwise right-stick-circle gesture.
- Custom logical trick definitions and positive custom IDs.
- Loose custom animation bank loading and native-VBR playback.
- Custom animation leaf replacement.
- Input, animation, graph, scoring, and lifecycle telemetry.
- User-verified Blender-authored body and board animation edits.

Not complete:

- Reliable native HUD identity for a custom `720 Flip`.
- Guaranteed custom score publication through the complete native collector
  lifecycle.
- Retail-equivalent stats, goals, missions, replay, and every metadata
  consumer.
- A final generic custom-trick registration ABI.

The current code is preserved because it is useful infrastructure and records
real progress, but it must not be presented as finished custom-trick support.
Read `docs/CUSTOM_TRICKS_WIP.md`.

## Validation and contribution hygiene

Before publishing:

```bash
python -m unittest discover -s tests -v
python dev/audit_public_tree.py .
python -m skate3_anim --json doctor
```

Never accept animation output solely because the game booted or an ABIN loaded.
Use matched identity/body/board controls, decoded per-frame error, runtime
binding/stream telemetry, and final in-game visual confirmation.

## Upstream and licensing

The recomp foundation was derived from
[`mchughalex/skate3recomp`](https://github.com/mchughalex/skate3recomp) at
commit `f6e0ae87fdfecbadb5c1e36c55d66a744187a3cd`. This repository has independent
Git history and is not a GitHub fork.

At the time this standalone repository was prepared, no license file was
present in the upstream repository. Consequently this repository does not
invent a license grant for upstream-derived code. Review
`docs/UPSTREAM_AND_LEGAL.md` before redistribution or reuse.
