---
title: What every cooked file must say about its origin
kind: format
scope: engine
status: host-proven
commits: [3459acfa, 6c35186a, d8373de2, 7082179c, 790bcdd5, 2526ec43, 050cc91e49]
files: [src/core/cache_hash.h, src/core/collision_revision.h.in, src/core/body_blob.h, src/core/native_retention.h, src/vita/texture_pack.h, tools/amr_stage_pack.py, tools/deploy/trial_cook.py]
games: [Alice, Mirror's Edge]
---
## Problem
A cooked file from yesterday's code or from another copy of the game loads without error and gives a wrong game.

## Cause
The console works with files derived from the packages, and each one depends on the packages, the configuration, the cook
options and the code that made it.

## Change
Each format starts with a magic name and version, then:
- the identity of the source: size, GUID or hash, and the export count when export numbers are used;
- a build-time revision for formats that depend on the same readers and cookers;
- the identity of the pack it was deployed with;
- a checksum of the content.

| Magic | Content | If it does not match |
|---|---|---|
| ACC1, ALC1, ALC3 | collision | ALC: error. ACC1: slow rebuild |
| AMB1 | package bytes | reads the package |
| NRM1 | late assets | missing: old walk. Invalid: error |
| VSC1, VSL1 | scene, LOD | error |
| VTP1 | textures | reads loose files |
| VAP1 | sounds | reads loose files |

## Why it is safe
A fallback is allowed only when the result is the same and the log says it. If the result could differ, stop.

### Shared revision and OTA updates

The VPK marker `cooked.rev` carries `AMR_COLLISION_REVISION`. It compares the
installed updater's build with the incoming build. It covers the shared AMB1, ACC1,
collision source and ANP1 revision, plus the scene, texture and level pack inputs
listed below. It does not verify installed files, cook options or game data.
VSK character meshes, UI, audio and particle formats have no compatibility guarantee
from this marker. Check those separately before publishing an OTA update.

The sorted [AMR_CACHE_INPUTS list](../../CMakeLists.txt) defines the revision.
Host and Vita hash the same records, each consisting of the repository-relative path,
a colon, the lowercase SHA-256 of the file bytes and a line feed. CMake watches every
input for incremental builds. Use the same checkout and line endings on both hosts.

The published v0.0.4 VPK (00300338ef7e) and its updater use
`b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71`.
The updater requires this exact value before it replaces any files. Version 00.05
preserves it for one combination of SHA-256 values.

- The sorted list including the two path helpers hashes to
  `871534f6ccadad56fed1280c1feb86eadcddb70c75e27a37e2d88ea1e29a9ed7`.
- The native retention cooker hashes to
  `3e63c792b44608b700774019d29cf3a849e0d61cdebbe4ed5c4536cb7758c93d`.

If either changes, CMake uses the raw list digest and derives the NRM1 revision
from that digest and the cooker hash. The reader checks are unchanged. Keep LF
attributes on every input. Never refresh the mapping after a format edit.

| Contract | Writers and readers |
|---|---|
| AMB1 v2/v3 | `src/host/amr_body_cook.cpp`, `tools/me_sp01_cook.cpp` and `tools/me_strip_upk.cpp` call `body_blob_cook.cpp`. `package.cpp`, `body_blob.cpp` and [WSN1](format-wsn1.md) provide and read the tables and export bodies. `tools/body_blob_format.py` validates and binds drafts. |
| ACC1 v3 | `collision_cook.cpp` builds and checks the global key. `movement.cpp` calls the serializer. `tools/collision_cook_format.py` checks the staged cache. |
| ALC1/ALC3 | `level_collision.cpp`, `collision_instanced.cpp` and `collision_solids.cpp` handle keys, images and solids. `async_level_loader.cpp` also parses the header and key. Geometry comes from `collision.cpp`, the package, mesh, placement and instance code. The images use their own algorithm version, configuration, source packages and placed inputs. Bump the image version and algorithm for incompatible changes. |
| Collision sources | `me_cook_collision.cpp` (including `MeTitle::cook_collision`), `me_sp01_cook.cpp` and `me_strip_upk.cpp` produce indices through `level_collision.cpp`. It signs and checks every row, checks the optional `@` header and validates the separate local receipt. Headerless indices use the first row's signer throughout. |
| Chapters | `me_main.cpp` calls [chapter_build_problem](platform-chapter-of-another-build.md) after the prologue. It checks installation state, opens every required index and validates the VLP against the staged scenes. `route_stage.h` and `me_stream_pack.cpp` check host inputs. `signed.py` checks AMB1 revisions, index signatures and the inventory of cooked ALC hashes. |
| [ANP1](format-anp1.md), NRM1 and checkpoints | `me_animation_pack.h` writes the revision read in `package.cpp`. `native_retention.cpp` uses a derived revision that also hashes `amr_native_retention_cook.cpp`. `checkpoint_runtime.cpp` stamps the engine slot, `checkpoint_store.cpp` persists it and `scenario.cpp` checks it. ME profiles and settings have separate formats. |
| Scenes and textures | VSC, VSL, VTX1 and VTP1 retain their own binary checks. The shared list tracks their writers, material evaluation, mesh simplification, texture packing and record layouts. |
| VLP and companion files | `me_stream_pack.cpp` uses vertex data from `scene_batch.cpp`, including the two float UVs at bytes 16–23. `mirror_file.h` and `draw_reach.h` define the VMR4 and VDR1 files shipped alongside the level pack. |

The scope is per file. Mixed files such as `me_title.cpp`, `me_world.cpp` and
`me_sp01.cpp` participate in offline cooking, so even a comment there invalidates the
revision. Keep independent changes in UI, HUD, menus, language, texts, profile, updater
and gameplay files. `card_writer.cpp` schedules jobs and logs. If it starts defining
cooked records, add it to the list. A link dependency alone does not establish a
format dependency. Separate release checks still cover content, options and other formats.

The excluded presentation files include `src/core/ui/`, `ui_*`, `me_ui_pack.*`,
`me_hud*`, `me_menus.*`, `me_popup.*`, `me_language.*`, `me_texts.*`, `me_save.*`
and all of `src/vita/updater/`. The upload paths in `me_hud_gxm.cpp` and `render.cpp`
also read VTX1. Change its definition in `texture.h` and `texture.cpp` with any new layout.
The similarly named `me_body.*`, `me_body_pairs.*`, `me_rigid_body.*`, `actor_collision.*`
and `particle_collision.*` run animation and contacts during play.

For a new file under `src` or `tools` in a collision, body or cooker family, add it
to the hash or explain its exclusion in [the classification test](../../tests/tool/test_cooked_revision.py).
The test also scans for direct revision uses and serializer calls. Register new binary
cooker targets in `COOKERS`. The test reads their CMake source lists, follows local
includes recursively even through excluded files and checks matching core implementations
(for example, `anim.cpp` supplies the ANP1 start offset). Document any exception by
exact path and reason. Review code in other linked translation units separately.
Run `ctest --test-dir build/host -R cooked_revision`.

The **installed** [updater](../VITA_UPDATER.md) performs the comparison starting
with v0.0.4. The v0.0.3 updater ignores `cooked.rev` and can skip intermediate
releases. Keep incompatible builds out of its automatic feed.

### Private trials

For private ME trials only, pass `-DME_TRIAL_REVISION=<installed 64 lowercase hex digits>`
to both builds. Empty is the default. The readers additionally accept this one AMB1
and collision source identity. The first signed row fixes the revision of an index
without a header. An index with a header must use that revision throughout. Writers,
global ACC, NRM and checkpoint slot checks keep their normal revision. Trial profiles
live in `ux0:data/MirrorsEdge/trial-save`. Automatic routes use no profile files.

The uncompressed trial SELF carries `ME_TRIAL_ONLY_V1` and logs the installed and
current revisions. The release and installer entry points in this tree refuse that
marker. Never use an older checkout's release wrapper to qualify a trial.

## Proof
Each loader has unit tests with a damaged file, another revision and another source.

At each full release, run the following check on the cook host against the accepted
unpacked output. The host build needs `amr_body_cook`, `me_cook_collision` and
`me_sp01_cook`. This also checks a candidate before any trial.

    python3 tools/deploy/trial_cook.py "$WORK/host" "$OUT" "$WORK/stage/legacy"

The check regenerates SP00, Edge and all installed Flight zones in a temporary
directory. It compares all ALC bytes, and all AMB1 bytes except the separately
checked revision and header CRC. It verifies sample signatures before comparing
every ordered fingerprint and source digest. A missing file, an extra file or an
unsupported ACC or NRM requires a normal release. Different payloads must be cooked
and installed together with their reader.

## Limits and reuse
The host linker maps at c5fb1445 include AI, Kismet and streaming in all four tools.
The Mac linked 91 C++ objects for each of the body and SP00 cookers, 97 for the
story cooker and 92 for native retention. In particular, the offline world registers
an unload listener and the story cooker also supports audio streaming. A file list
that drops those dependencies would fail a link check. Byte equality qualifies
only this staged ME input set. It cannot establish general reader compatibility
or qualify changes to other formats such as scenes, textures or audio. A Mac
recook of a Linux stage failed on the serialized Tutorial_Art mesh even with an
identical source key and triangle corner hash. Use the original host and toolchain.

Cheaper check of the source on the console: [samples](perf-sampled-source-identity.md).
