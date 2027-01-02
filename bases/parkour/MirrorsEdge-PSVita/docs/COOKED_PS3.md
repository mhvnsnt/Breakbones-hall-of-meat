# CookedPS3 and CookedXenon on the Vita port

The PS3 disc is a viable input for the host tools. Keep a separate set of
UPKs, TFCs, configuration, pack identity and generated caches per edition.
The native engine and VM run the extracted data. Neither a PS3 executable
nor an emulator is in this path.

The measurements below use BLES01265 and the project's existing Xenon
data. They cover selected routes and offline cooks. Device qualification
and a complete PS3-only game installation are separate tasks.

## Prepare a PS3-only package tree

Start in the source checkout. Use absolute paths outside the checkout for
private inputs and outputs. `PS3` is the directory containing the original
`.XXX`, `.TFC` and `COALESCED_INT.BIN` files. `WORK` should be new. The
Python unpacker uses the standard library. The texture and terrain tools
require the host development files for zlib 1.2.9 or later at configure
time. This adds no zlib requirement to the Vita executable.

```bash
set -euo pipefail
mkdir -m 700 "$WORK"
BUILD="$WORK/host"
cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" --parallel 4 --target amr_world amr_inspect \
  amr_body_cook amr_native_retention_cook amr_meshes amr_textures \
  amr_scene_lod_build amr_scene_qualify amr_scene_lod_proof amr_ch3_ride_fixture
python3 -B tools/amr_unpack_ps3.py "$PS3" --out "$WORK/ps3"
```

The unpacker recovers mixed-case filenames from each package's name
table, including FNames whose numeric suffix is stored separately. A
reference directory of UPKs can override spelling with `--names-from`.
The original data stays intact. Use a fresh destination after an error.

Both editions are big-endian UE3 version 690, engine 6759, cooker 107.
Of 1645 PS3 packages, 1643 use compression flag 1. The 5956 chunks had
74765 independent zlib blocks and 28 verbatim blocks. Block size is
65536 bytes before the final short block. The two plain packages are
GUIDCache and Chapter1_L1_Roof_01_S. The Xenon unpacker uses LZX.

## Compare the inputs

The table measures corresponding names, folded to lower case. The UPK
totals below exclude ten Xenon-only files (nine JPN localizations and
OnlineSubsystemLive) and the PS3-only OnlineSubsystemPC.

| Input | Xenon bytes | PS3 bytes | PS3 change |
| --- | ---: | ---: | ---: |
| 1644 packages on disc | 2,638,053,376 | 2,542,731,264 | −3.61% |
| Same packages expanded | 6,571,747,015 | 4,740,780,348 | −27.86% |
| 27 expanded W1 fight packages | 271,370,155 | 192,012,876 | −29.24% |
| Four texture caches | 864,301,373 | 944,964,064 | +9.33% |
| 118 Bink files | 1,177,380,176 | 1,177,380,176 | 0% |

Only one expanded package is byte-identical across the two editions.
All 118 movie files have identical content, including 91 tiny 4×4 clips.
The movie count alone greatly overestimates the number of large videos.
The two configs agree on 3651 of 3679 common section/key groups. Both
set the texture streaming pool to 110. Shadow volumes and startup package
serialization from memory are enabled in the Xenon config and disabled on PS3.

| W1 export class | Xenon serialized bytes | PS3 serialized bytes |
| --- | ---: | ---: |
| Texture2D | 64,143,150 | 18,518,516 |
| LightMapTexture2D | 28,751,360 | 9,690,776 |
| SoundNodeWave | 43,132,786 | 25,616,339 |
| StaticMesh | 27,761,559 | 27,844,501 |
| ShaderCache | 19,109,327 | 22,000,607 |
| Level | 14,313,627 | 14,313,627 |

Source sizes include platform layout, padding and mip storage decisions.
For the same W1 gameplay selection the AMB1 bodies are 9,440,774 versus
9,438,694 bytes. Both NRM1 manifests occupy 9995 bytes. The large
reduction in package bytes can help cold reads and hashing. It does
little for the selected resident bodies or GPU geometry.

## Compare linked scripts and run both editions

`XBOX` points to the expanded Xenon UPKs. `XCONFIG` is its matching
Coalesced_INT.bin. `KIT` is the private Gate-3g kit used by
[the Chapter 1 runner](../tools/console/README.md). The comparison reads
the kit's controls and package lists, then builds each edition's collision
data from scratch. It never uses the other edition's collision payloads.

```bash
common=(Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame)
maps=()
for path in "$KIT"/stage/w1fight/amr/packages/Chapter*.upk; do
    name=${path##*/}
    maps+=("${name%.upk}")
done
for edition in ps3 xbox; do
    packages="$WORK/ps3"
    if [[ "$edition" == xbox ]]; then packages="$XBOX"; fi
    "$BUILD/amr_inspect" "$packages" "${common[@]}" "${maps[@]}" \
        --check-script-boundaries --script-digests --read-stats > "$WORK/$edition.log"
    grep '^script-sha256' "$WORK/$edition.log" > "$WORK/$edition.scripts"
done
cmp "$WORK/ps3.scripts" "$WORK/xbox.scripts"
python3 -B tools/console/compare_console_cooks.py --build "$BUILD" --kit "$KIT" \
    --ps3-packages "$WORK/ps3" --ps3-coalesced "$PS3/COALESCED_INT.BIN" \
    --xbox-packages "$XBOX" --xbox-coalesced "$XCONFIG" \
    --out "$WORK/comparison" --verify-packed
python3 -B tools/console/replay_chapter1.py --build "$BUILD" --kit "$KIT" \
    --packages "$XBOX" --out "$WORK/receipts" --receipts
```

The W1 comparison resolves package references and interned names before
hashing. All 10,866 linked script digests match, including 10,655 functions.
The walker found 334,997 tokens and 21,471 branches, with zero boundary
findings and zero script link failures. Both report 421 stored context
skip discrepancies, with 41 skips landing inside operands. Twelve unresolved texture imports
remain on both reduced package sets. These checks do not compare the two
native executables.

The six raw runs and twelve additional synchronous/asynchronous packed
runs verify the same gameplay and UI traces across editions. Packed runs
must also reproduce their own raw run's full event order. The comparison
checks every collision bake by reloading its triangle corner hash. Paired
counts and hashes match on all 42 distinct activated levels.

| Chapter 1 route | Pawn and UI frames per edition | Stream events | Xenon package bytes hashed | PS3 package bytes hashed |
| --- | ---: | --- | ---: | ---: |
| W1 fight | 3950 | 29 equal | 214,687,693 | 153,323,469 |
| London | 900 | 16 in order, 10 shifted | 215,912,591 | 158,263,520 |
| W2 hub smoke | 120 | 22 equal | 186,344,791 | 137,722,174 |

The packed synchronous runs also recorded the host engine's memory
accounting with `--memory`. Each cell lists bytes at startup and at the
last tick. The engine releases package images and keeps selected bodies,
so the smaller PS3 packages did not reduce these totals. These are CPU
accounting snapshots from the simulation. Neither GPU memory nor the
peak process footprint is measured here.

| Route | Xenon startup / end | PS3 startup / end | PS3 end delta |
| --- | ---: | ---: | ---: |
| W1 fight | 77,055,039 / 86,270,538 | 77,109,538 / 86,327,598 | +57,060 |
| London | 82,591,994 / 84,095,706 | 82,659,499 / 84,163,211 | +67,505 |
| W2 hub smoke | 70,324,288 / 84,794,614 | 70,373,992 / 84,850,590 | +55,976 |

London's simulated FIFO charges one frame plus one per started 4 MiB of
UPK input. Doctor_Ins2 is ready at frame 26 on PS3 and 28 on Xenon.
The largest cumulative lead is nine frames. All 438 Kismet rows have the
same content and multiplicity after removing frame numbers, with 21 rows
in different positions. The full state hash can differ. The comparison
keeps these differences in `summary.json` even on success.

The PS3 static mesh section trailer contains eight counted arrays. Skipping
it correctly restores the subsequent buffers. The full scan covered 15,800
meshes and 23,479 sections per edition. Both cooks also use unsigned 16-bit
kDOP vertex indices. The W2 HUB_01 collision count rises from 324,716 on
Xenon and 324,571 on PS3 to 325,657 on both. Rebuild stale ALC3 caches and
the corresponding catalog for affected levels. The identity tag
`kdop-u16-1` is conditional on a wide collision vertex range.

## Cook W1 combat scenery from either disc

Pass the original Xenon texture cache directory as `XTFC`. Only the first
command is needed to cook the scene from a PS3 disc.

```bash
python3 -B tools/cook_w1_combat_scene.py --ps3 --build "$BUILD" \
    --packages "$WORK/ps3" --tfc "$PS3" --out "$WORK/w1-ps3"
python3 -B tools/cook_w1_combat_scene.py --build "$BUILD" \
    --packages "$XBOX" --tfc "$XTFC" --out "$WORK/w1-xbox"
cmp "$WORK"/w1-{ps3,xbox}/census.csv
cmp "$WORK"/w1-{ps3,xbox}/levels.csv
for edition in ps3 xbox; do
    root="$WORK/w1-$edition"
    "$BUILD/amr_scene_lod_proof" "$root/scene/W1Combat.vsc" \
        "$root/scene/vita-textures" "$root/lod-view" \
        -149681.95 -87910.14 -130944.27 0.02 0 90 0 0 1 1 0 --render-cull positive
done
```

The recipe builds the flat scene, irradiance pages, character probes and
VSL sidecar, then checks the texture chains with the Vita scene reader.
It fixes the largest retained texture dimension at 512, including source
lightmaps. It resolves eleven additional texture paths in AliceGame. The
scene is only one part of a game installation. Keep it separate from
the owner's installed map, audio, characters, shaders and save files.

* Pass `--ps3` to both `amr_textures` and `amr_meshes` when running them
  separately. TFC payloads use independent zlib blocks. DXT1 and DXT5
  use linear BC blocks without the Xenon halfword swap. The last levels
  can occupy a 4×4 block with a smaller logical size. Power-of-two G8 and
  A8R8G8B8 grids use Morton order, X bit first. The measured terrain
  weight maps use 169 linear grids and one swizzled 8×8 grid.
* The full scan accepted 79,223 of 79,228 Texture2D, LightMapTexture2D
  and ShadowMapTexture2D exports. Four AliceFonts_LOC_INT entries lack
  the required marker. One PF_V8U8 entry is unsupported. Separately, all
  170 terrain weight maps agree with the Xenon reference.
* Both W1 cooks convert all 1614 level texture references, including the
  five terrain weight maps. The short output filenames merge repeated
  references. Two different assets share the short name DustMotes. The
  final file matches the three drawn DustMotes_Mat sections (336 faces).
  Recheck that choice before using this approach on a scene with Snow_Mat.
* The PS3 normals and tangents require a word byte-order correction. The
  W1 mesh probe found 1272 additional repeated-index padding triangles.
  Removing them leaves the same 349,816 nondegenerate source faces on
  277 meshes, including oriented positions, normals, tangents and UVs.
* The scene census and per-level index ranges match byte for byte. Both
  scenes resolve 187/187 materials and load all 87 referenced textures.
  Both still report one missing mesh instance and one section without a
  material. Repeated instances account for much of the difference between
  source face count and full scene size.

| Static scene | Xenon | PS3 |
| --- | ---: | ---: |
| Vertices | 1,782,658 | 1,784,105 |
| Triangles | 2,018,841 | 2,018,841 |
| Draws | 1391 | 1391 |
| Lightmaps / irradiance pages | 984 / 9 | 984 / 9 |
| VSC bytes | 55,091,940 | 55,126,668 |
| Estimated geometry bytes | 54,896,838 | 54,931,566 |
| Estimated texture upload bytes | 52,787,536 | 52,808,208 |

On seven fixed 960×544 views, the existing LOD planner with merging and
16-bit indices reduces the total submitted batches from 2604 to 921 on
both editions. The full-detail views contain 4,144,562 visible triangles
in aggregate. The selected LODs use 2,133,699 on Xenon and 2,139,487 on
PS3. These are host estimates for static scenery, excluding characters
and effects. The rendered colors differ. With positive projected areas
culled, full-detail mean absolute RGB differences range from 6.83 to
12.79 on a 0–255 scale across the seven views. The historical negative
cull option hides the top of the terrain from this camera. This host
switch leaves the Vita rasterizer unchanged.

## Assemble the first combat for host verification

For the full controller test, supplemental effects and standalone Vita
package, continue with [W1 on Vita](W1_VITA_GRAPHICS.md) after staging.

The [W1 staging tool](../tools/console/stage_w1_ps3.py) takes an expanded
PS3 tree, matching disc files, a full W1 audio conversion and the Gate-3g
controls. Only the package names and input settings come from the kit. The
tool reads its executable shaders from this checkout. See the [UI cook
requirements](AUI1.md) for the Python dependencies. Use absolute paths.

```bash
cmake --build "$BUILD" --parallel 4 --target amr_world amr_body_cook \
    amr_native_retention_cook amr_audio amr_skel amr_npc amr_textures \
    amr_meshes amr_scene_lod_build amr_scene_qualify amr_particle_cook amr_ui_source
"$BUILD/amr_audio" --packages "$WORK/ps3" --level-prefix Chapter1_W1_ \
    --locale FRA --convert --out "$WORK/audio-w1-fra"
python3 -B tools/console/stage_w1_ps3.py --build "$BUILD" --kit "$KIT" \
    --packages "$WORK/ps3" --cooked "$PS3" --audio "$WORK/audio-w1-fra" \
    --out "$WORK/ps3-w1"
```

The output contains private game data. Keep it outside the repository.
The host runs the original route first and builds the collision caches.
It then replays the staged subset with synchronous and asynchronous
collision loading. A successful run writes a file inventory, hashes and
measurements to `manifest.json`. The two replay logs sit next to the
`amr` folder. This is a host fixture. No console connection, installation
or save transfer occurs. Device memory, shader behavior and live input
still need separate qualification.

On BLES01265 both replays preserved the 3,950 pawn rows, 3,950 UI rows
and 29 stream events. The combat observer matched 3,950 binding rows
and 4,051 pose rows from an independent Xenon replay. The first draw
was at tick 1952, with at least one combat draw on 1,605 ticks. The
particle worker emitted 100,181 commands and 633,290 quads in aggregate.
The two runs agree on 372 audio events with the base bank, or 542
with the shared effects, including Alice's line at tick 3543. These
are CPU observations. The host scenario does
not submit the staged scene, UI or effects to a Vita GPU.

### What was checked in the asset cooks

* `amr_skel --ps3` and `amr_npc --ps3` reverse the two four-byte tangent
  and normal words in the GPU skin stream. Bone indices, weights, positions
  and UVs retain their original ordering. The automatic default stays Xenon.
  Alice's three animation sets decode all 285 sequences on both editions.
* The table compares VSK1 vertex records and oriented triangles by material.
  A cyclic rotation of a triangle preserves its orientation. The comparison
  permits different triangle order. Vertex records and triangle multisets
  matched throughout, and all 14 corresponding VAN1 files matched byte for
  byte. This check covers exported geometry and clips, excluding textures.

| Selection | Meshes | Vertices | Triangles | Exported clips |
| --- | ---: | ---: | ---: | ---: |
| Wonderland outfit | 5 | 6,816 | 10,455 | 3 |
| London outfit | 5 | 6,085 | 9,403 | 3 |
| L1 DocUp | 5 | 11,786 | 17,667 | 8 |
| W1 VoT 05 and 06 NPC packages | 27 | 38,451 | 54,606 | 0 |

The staged combat library uses all 13 Chapter 1 NPC packages. Both cooks
produced the same 30-template manifest. Particle conversion on the 27 W1
packages found 462 templates and 436 textures on each edition. The separate
fight CSV check covered 68 templates and resolved 80/80 materials.
The interface cook produced 201 display lists and 34 atlas pages on both
editions, with 14,027 quads on PS3 and 14,024 on Xenon.
The [UI frame witness](UI_RUNTIME.md) produced 24 identical host PNGs
and six identical JSONL draw traces. These samples cover part of the UI.
The two serialized UI images differ.

### Route-specific audio experiment

The full PS3 French W1 conversion contains 3,265 waves and 88,042,316
encoded bytes. The mixer read 57 unique assets on the recorded path.
Keeping just those 57 matched the WAV but changed four stop events into
empty requests. Restoring those four assets brought the payload to
12,833,122 bytes. All 325 events, 110 requests, 67 finishes, 12 stops
and the complete 48 kHz stereo WAV then matched the full run. Encoded
resident bytes only fell from 11,966,240 to 11,943,360. The reduction
mostly saves storage. The normal staging tool keeps the complete audio
set because different routes and random choices can request other sounds.

## Test London audio

Follow [the audio guide](COOKED_PS3_AUDIO.md) to generate London INT and
FRA outputs. This layout lets the host test find the matching audio
directory beside its packages. Keep a real directory for `packages`
because the test resolves `packages/../vita-audio` through the filesystem.

```bash
cmake --build "$BUILD" --target amr_audio_level_tests
for locale in int fra; do
    testdir="$WORK/check-$locale"
    mkdir -p "$testdir/packages"
    ln -s "$WORK"/ps3/*.upk "$testdir/packages/"
    ln -s "$PS3/COALESCED_INT.BIN" "$testdir/Coalesced_INT.bin"
    ln -s "$WORK/london-$locale" "$testdir/vita-audio"
    AMR_PACKAGE_DIR="$testdir/packages" AMR_AUDIO_COOK=ps3 "$BUILD/amr_audio_level_tests"
done
```

The four pause and mixer tests passed on Xenon INT, PS3 INT and PS3 FRA.
The Market ambient violin is outside the audible radius on this route.
Its mixer trace begins one tick after the Market becomes visible, at
tick 39 on PS3 or 45 on Xenon. Both run through tick 899. The test
requires every row in the corresponding interval. The default Xenon
expectation remains 855 rows. These checks cover gameplay timing and
the host mix. They cannot establish subjective sound quality on Vita.

## Follow the Ride

Nine Chapter 2 checks ran independently on each cook with fresh retention
data. The result hashes matched for Docks, Depths, Tundra, the completion
graph and the Coral-to-Ride transition. The last fixture checked 87 cases
and 348 graph edges over 27 packages. The live path entered Chapter_27 and
published the arrival checkpoint. This exercises selected transitions.
It does not establish that the chapters are playable from start to finish.

For the Chapter 3 camera and checkpoint regression see
[Matinee](MATINEE.md). The host fixture exercises a neutral live pad and
the headless path with both retained packages and a fresh NRM1 manifest.

## Level unload measurements

`root_profile 1` on Vita or `--root-profile` on the host adds an
`unload detail` line to the activation report. The linker compacts key
storage in place, repairs the affected open-addressing clusters, and
reuses reference-bearing field lists during one unload. The W1 end
snapshot retained 92,286 additional bytes of index capacity.

Linux Release measurements used a warm-up per build, then five paired
replays per build on the Xenon W1 route. The control was e35c60c and the
optimization was b0a6cef. The table gives medians in milliseconds. Each
pair reduced unload time at both points. Scheduling noise affected the
size of the reduction. These are two specific pauses in the simulation.

| W1 event | Control unload | Optimized unload | Control tick | Optimized tick |
| --- | ---: | ---: | ---: | ---: |
| f1080 Cin_121b | 113.758 | 43.147 | 124.111 | 49.856 |
| f1936 VoT_04 | 122.103 | 48.422 | 130.671 | 58.481 |

[Concurrent hashing](alc3-source-receipt.md) is a separate, opt-in
experiment. On the host, a cached 77 MB input took 377.6 ms serially and
443.8 ms with the worker. Injecting a 250 μs delay per 64 KiB read changed
the pair to 719.3 ms and 453.8 ms. A warm identity receipt skips the
source hash altogether. Use the same receipt state when comparing runs.

## Vita W1 measurements on the Xenon data

The device ran a separate experiment on the existing Gate-3h Xenon pack.
The PS3 W1 fixture was exercised on the host only in this series. These numbers
measure engine changes on the same console and storage. Switching to
the PS3 data was not part of this test.

Each pass used a 3,950-tick fixed input trace, paced at 1/30 s, with
the 720×408 scene, 960×544 UI, LOD, threaded audio, GPU pipeline and
root profiling. The reported CPU and GPU clocks were 444 and 222 MHz.
The reduced audio manifest had 23 assets. The device ran A, B, P, B2,
A2 in that order. A2 and B2 repeat A and B. Matching AMB1 and NRM1
outputs were rebuilt for each executable.

- B used `efedd18`. A used the same sources with the five unload-related
  files from `e35c60c` (linker and props headers and implementations,
  plus vm.cpp). The only change for P was `collision_hash_pipeline 1`
  on B. The usual render pipeline remained enabled for every pass.
- Each launch began without an identity receipt. The source checks
  covered 214,687,693 package bytes across 14 activations. Identity
  time sums those checks throughout the run. Collision startup and
  tick 2 each include some of them. These times overlap.
- The window covers frames 1531–3902. Game time comes from the
  `game frames` summary. It excludes part of startup. It is not a
  launch-to-exit measurement.

| Run | f1080 unload ms | f1936 unload ms | Identity s | Collision startup s | Tick 2 s | Window median ms | Window max ms | Game s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A | 1974.4 | 2113.2 | 37.351 | 28.979 | 23.697 | 31.577 | 2289.4 | 229.26 |
| B | 1181.3 | 1204.8 | 37.278 | 28.855 | 22.034 | 31.433 | 1376.7 | 224.11 |
| P | 1202.1 | 1204.4 | 21.123 | 17.800 | 16.907 | 31.467 | 1374.8 | 208.02 |
| B2 | 1178.3 | 1223.7 | 37.175 | 28.774 | 22.041 | 31.448 | 1395.9 | 224.39 |
| A2 | 1974.3 | 1998.4 | 37.261 | 28.847 | 22.039 | 31.544 | 2171.6 | 226.67 |

Averaging the two runs of each build, unloading Cin_121b fell by
40.2% and unloading VoT_04 by 40.9%. The maximum frame duration
in the combat window decreased by 37.8%. The two unloads still
take over a second each. Cin_121b loads again one tick after its
unload. The end-of-run CPU accounting rose from 69,283,451 to
69,365,219 bytes, an increase of 81,768 bytes.

In the single P pass, the worker overlapped reads and hashing for
213,393,351 bytes. Source checks saved 16.10 s
(43.3%) against the mean of the surrounding B runs. Five levels
activate together at tick 2. Streaming and collision activation still
took 14.18 s of that tick, including 8.04 s of collision work. Audio
took another 2.40 s. Testing a verified warm receipt, scheduling those
five activations earlier and reducing audio stalls are useful follow-ups.
The hashing worker remains opt-in.

All five runs reproduced the 3,950-row pawn digest
`1325c0ef1c661beb` and the same 29 stream events. None reported
script errors, collision fallbacks or gameplay package reopens.
The frame median was equivalent to about 30 fps. There were long
stalls and the audio output logged both underruns and overruns.
The scripted test did not exercise live saves.

The subsequent empty-block ACC1 writer fix changes the build's cache
revision. Regenerate AMB1 and NRM1 for that build. The device measurements
above belong to the measured builds and their matching caches.
