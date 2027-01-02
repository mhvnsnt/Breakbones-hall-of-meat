# SP01a / Edge_Start - host cook and gameplay receipt

GOG 41238, PC v536/43, base `f4c2b18`. **Host pass, not a Vita run.**
The 19-map rooftop scene, story login, movement and Kismet package handoff
work in `me_sp01_play` with FRA and INT. The static scene model is **81 MiB**
against a target of 85 MiB. The application still boots SP00. Neither a
device memory peak nor a rendered Pt2 scene is claimed here.

## Reproduce

From this worktree's repository root on Ubuntu 24.04 / WSL, use Python 3.10+
with liblzo2, Ninja, GCC and the existing host zlib/zstd prefix. Keep the GOG
tree read-only. Use a fresh output for a new data revision, not a shared
build or data pack. No game, cooked or generated files belong in Git.

```bash
set -e
export PYTHONUTF8=1 PYTHONIOENCODING=utf-8
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B="$D/wt-sp01-run-build"
O="$D/wt-sp01-run-out"
S="$O/sp01_z0"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE=-O2 -DCMAKE_PREFIX_PATH="$D/deps/usr" \
  -DCMAKE_CXX_FLAGS="-I$D/deps/usr/include"
cmake --build "$B" -j 8 --target me_sp01_audit me_sp01_cook me_sp01_play amr_unit_tests
python3 -B tools/me_sp01_graph.py "$D" "$O" --edge-only
"$B/me_sp01_audit" "$D" "$O" zone0   # optional cold-load audit
"$B/me_sp01_cook" "$D" "$O" --max-diffuse 128
"$B/me_sp01_play" "$D" "$S" FRA
"$B/me_sp01_play" "$D" "$S" INT
(cd "$B" && env -u ME_SP01_DATA -u ME_SP01_STAGE TMPDIR="$B" ./amr_unit_tests)
(cd "$B" && ME_SP01_DATA="$D" ME_SP01_STAGE="$S" TMPDIR="$B" ./amr_unit_tests)
```

`--edge-only` extracts the serialized checkpoint sets, streaming pins and
localized inputs. `zone0.levels` starts with `Edge_p`, followed by the 18
descriptors in `WorldInfo` order, **including `Edge_Pt2_Spt`**. The session
checks the manifest against the live `TdCheckpoint.StreamingLevels` array.
See [the graph and native audit](ME_SP01.md) for the complete lists. Do not
feed the raw audit output or an SP00 pack to the player.

The cook builds the LOD writer as a dependency. `--only boot` stages the
packages and rebuilds AMB1; `--only collision`, `--only scene` and
`--only audio` require that stage. CMake hashes core source and header contents:
**recook after merging core changes**, using the same source revision and
line endings as the target build. A replay after a core change reported
`AMB1=0` with `core revision` misses; the player rejects
fallback instead of calling it a cache hit.

Both full test runs: **1,160 cases, 0 failed, 0 checks failed**. Without
the two variables the private-data test returns early; manifest ordering,
case-folded duplicates and invalid paths are still tested. With them the
test checks the real checkpoint, collision sets, login, camera and 60 ticks.
The two standalone replays below exercise movement and the longer handoff.

## Cook receipt

Fresh `sp01_z0`, `--max-diffuse 128`. Sizes include container headers;
1 MiB = 1,048,576 bytes. Audio totals include each bank's manifest.

| Output | Count / content | Bytes | MiB |
|---|---|---:|---:|
| `plain/*.upk` at boot | 6 scripts + 19 maps | 328,584,429 | 313.363 |
| `plain/*.amb` | 25 AMB1, 25 hits, 0 misses | 9,791,117 | 9.338 |
| `scene/Edge_p.vsc` | VSC1, 1,392,958 vertices | 39,635,298 | 37.799 |
| `scene/Edge_p.vsc.vsl` | 31,343 clusters, 1,201 far groups | 27,384,076 | 26.115 |
| `scene/*.vtex` | 523 VTX1 | 45,440,168 | 43.335 |
| `zone0/*.alc` | 19 level + 2 movement containers | 15,873,277 | 15.138 |
| `audio/FRA` | 1,568 IMA files + manifest | 49,093,180 | 46.819 |
| `audio/INT` | 1,568 IMA files + manifest | 49,725,851 | 47.422 |
| `zone2/*.alc` | 5 arrivals + 1 movement container, not resident at boot | 7,687,339 | 7.331 |

The whole stage, including the five incoming UPKs, both languages, both
manifests, views, maps and reports, is 3,751 files / **682,928,127 bytes**
(651.291 MiB). All 30 UPKs together are 438,127,205 bytes. The AMB1 stamp
in `plain/me-boot.id` identifies the 25 bootstrap sources:
`41506fe7f69812727284deea8bfb74e69133ebefa446752cd0fa2bd22113dbd9`.
Keep the original staged UPKs: native tails do not come from AMB1.

- **Geometry:** 938,148 LOD0 triangles, 4,310 source draws, 4,094 textured,
  1,202 batches in the offline batching check. These are not per-frame GXM
  submissions. LOD1/2 have 630,006 / 525,371 triangles. All 19 models were
  inspected; 14 levels emit LOD geometry. BSP contributes 1,671 faces.
- **Materials:** 710 slots, 890 masked, 203 translucent, 4 additive and 93
  two-sided draws. `M_TestFence_01` uses the green opacity channel at UV0 x30;
  3,263/16,384 texels pass the base-level alpha test. Five byte-identical UV1
  roof tile chains share one VTX1. There are 41 LOI actors / 41 Runner Vision
  draws, 1,847 atlas-lit and 620 vertex-lit placements. The 128 cap applies
  to diffuse sources, not the sky, baked roof tile or nine Beast pages.
  The two `M_TreeA_Branch_01` / `M_TreeA_Leaves_White_01` masks request UV1
  on 38 one-channel placements each. UV0 is the explicit approximation;
  inspect foliage on target. Other missing channels fail the cook.
- **Collision:** 2,588 instances, 72 blocking brushes and 3 movement brushes
  (36 triangles). The two movement files cover `Edge_Pt1` and
  `Edge_Pt1-Pt2_Slc`. Pt2 adds 1,830 instances, 38 blockers and one 12-triangle
  movement brush. ALC3 reload checks the key, corner hashes, enclosure and
  triangle equality. VSC1 reload checks topology, bindings and materials;
  every VTX1 body is read back and compared with the uploader's mip table.
- **Audio:** per language, 847 cues / 2,857 wave keys / 146 subtitle entries,
  0 missing graph edges and 0 wave problems. The six localized packages are
  cook inputs, not required on device. Identical encoded payloads share files
  within a bank. FRA/INT encoded bytes: 48,694,100 / 49,326,680. All manifest
  keys resolve in `AudioRuntime`. This is the Zone 0 bank, not a Pt2 bank.

## Host gameplay

`sp01::boot` links Core, Engine, GameFramework, Ts, Tp, TdGame and the map
closure, applies the selected PC configuration and instantiates 99,771
objects with 11,817 scripts linked. No unresolved imports, failed scripts or
failed tagged properties. The world adopts 4,462 actors; `BeginPlay` sees
4,506 after startup spawns. The real SP01a map provider selects
`TdGame.TdSPStoryGame`. `start_game` runs `InitGame`, `InitGameReplicationInfo`,
`BeginPlay`, `PreLogin`, `Login`, local player/input/camera creation,
`PostLogin` and `RestartPlayer` **inside PostLogin**.

The host seeds the global game data store and checkpoint manager from
`Edge_Start` (persistent export #1802), not a replacement player transform.
The story `FindPlayerStart` path calls `FindCurrentCheckpoint` twice.
The GOG wrapper at `0x011a0ea0` calls `0x012a4a90`: empty string returns
None, otherwise take the first case-insensitive world checkpoint match.
`StartSpot` is `Edge_p.TheWorld.PersistentLevel.TdCheckpoint_5`. The
checkpoint-loaded event is signalled after spawn; later checkpoint actions
update the in-memory manager, not a profile save on disk.

| At 60 Hz, FRA and INT | XYZ | Movement / physics |
|---|---|---|
| Spawn | 32206.533, -4798.866, 15277.209 | 1 / 1 |
| Tick 60, neutral | 32206.533, -4798.866, 15263.186 | 1 / 1 |
| Tick 72, stick forward | 32181.480, -4798.866, 15263.186 | 1 / 1 |
| Tick 73, jump | 32177.312, -4798.866, 15263.186 | 11 / 2 |
| Tick 90 | 32076.520, -4798.866, 15407.686 | 11 / 2 |

`ly=0` on ticks 61-90, `MeL1` on 73-76. At tick 90: FOV 90, near 10,
101/101 mover bindings resolved, 95 visible. Each language mixed 72,000
stereo frames at 48 kHz, 10 requests, 590 IMA blocks, 143,950 nonzero
samples, 879,840 encoded bytes resident and 0 audio errors. This proves
non-silent playback, not that every localized voice played.

| Tick | Kismet activations | Sequences / events | VM calls | Native calls | Steps | Event errors / missing natives |
|---:|---:|---:|---:|---:|---:|---:|
| 0 | 0 | 132 / 299 | 8,713 | 26,649 | 128,311 | 0 / 0 |
| 90 | 82 | 132 / 299 | 27,098 | 67,505 | 392,764 | 0 / 0 |
| 248 | 177 | 142 / 279 | 58,214 | 149,297 | 877,584 | 0 / 0 |

The tick-90 profile identifies 184 native functions. `TdAIManager.Tick` is
script; the existing `UpdatePlayerNavigationPoint` native ran 90 times.
No live bot/controller/cover or door/elevator native needed a speculative
stub. `SkeletalMeshActor.ShutDown` made 12 cloth-disable calls
(`0x00d19f40` -> `0x00d18f20`); enabling PhysX cloth is unsupported and
fails explicitly. Zero misses is a property of this replay, not all of SP01.

## Pt1 to Pt2

The entry stimuli are injected, not a recorded rooftop traversal or movie.
The host sends `IntroCS_Finished` after tick 90 and notifies a touch on
`Edge_p` trigger #2000 after the first delta. It does not call load/unload
directly. The three serialized streaming volumes #1028-1030 are disabled.
Retail one-based switch indices, the original Kismet pins and stock streaming
requests drive the transition. Player ticks continue with a neutral pad.

| Tick | Kismet and residency | Maps |
|---:|---|---:|
| 90 | `Edge_Start`, #1298, 18 of 23 streaming descriptors loaded | 19 |
| 153 | `After_Intro`, #1279:1 removes `Edge_Pt1_CS` and `Edge_Pt1_Bac3` | 17 |
| 246 | #1274 -> #1280:1 unloads the seven Pt1 maps; persistent + nine shared remain | 10 |
| 248 | `Finished` -> #1278:0 loads five new maps; `News_Chopper`, 4,374 actors | 15 |

`Edge_Bac` and `Edge_Bac2` are already shared. The arrivals `Edge_Pt2`,
`Edge_Pt2_Art`, `Edge_Pt2_Lw`, `Edge_Pt2_Bac` and `Edge_Pt2_Aud` are
**loaded, not visible** (`bMakeVisibleAfterLoad=false`). The player checks
the event order, final linker and collision sets, released package bytes,
replacement triggers, possession and 248 player ticks. The fresh input cache
after Pt1 retirement keeps root tracks but not stale beam/zipline pointers.

The generic streaming instancer expects a two-byte latent field; v536 has
four. For these five arrivals only, the graph tool verifies 2,824 empty
state frames (same node/state, full mask, no stack, offset -1), clears the
stack flag in a staged export table and advances its body view by 28 bytes
to NetIndex. Other layouts fail. Package bodies, bulk offsets and source
files are untouched. Cook the incoming ALC3 against **these same staged
views**; do not substitute the cold-load audit files. This is a one-way
package/VM test. It does not cook a second render scene or simulate walking
from the rooftop to the helicopter.

## Vita budget and integration

**Static CDRAM passes the model:** 33,430,992 B of vertices, 5,628,888 B
of 16-bit indices and a 45,352,304 B texture arena. Add the 16-byte sentinel
and round each allocation independently to 256 KiB: 32 + 5.5 + 43.5 =
**84,934,656 B / 81 MiB**, 4 MiB below 85. This replaces the preliminary
80 MiB estimate. It excludes swap/depth targets, shaders, character uploads,
HUD and other GXM allocations. Never keep both full static scenes resident.

**RAM fits the planning model, not a measured target peak.** Using the
prepared FRA graph (101,935,095 B), loaded ALC3 (16,164,064 B) and two
geometry copies (2 x 39,059,880 B) gives **196,218,919 B / 187.129 MiB**.
The cold cook graph was 95,426,403 B. Compare with the 272 MiB newlib heap
and 365 MiB planning envelope, not with the size of the files on disk.
Host replay peak RSS was 235,032 KiB FRA / 235,120 KiB INT. It is not Vita
heap usage. Allocator overhead, VSL scratch, retained animations, dynamic
assets, audio, transient uploads and thread stacks still need device samples.

### After SP00 sign-off

This branch deliberately does not change the Vita entry point or renderer.
There is **no SP01 launch flag in the current VPK**. In the integration branch:

1. Add an opt-in `ux0:data/MirrorsEdge/sp01_z0/live.flag` branch in `me_main.cpp`
   **before** the SP00 `runtime.boot` call. Keep `root=ux0:data/MirrorsEdge` for
   existing `game/` config/localization; `stage=root+"/sp01_z0"`. Use the
   following order and check errors at each step:

   ```cpp
   const auto levels = amr::sp01::read_levels(stage + "/zone0.levels");
   amr::sp01::boot(runtime, root, stage + "/plain", levels, "FRA");
   amr::sp01::Session story(runtime);
   amr::vita::MeAudioBridge audio;
   if (!audio.init(stage + "/audio/FRA")) return false;
   story.prepare(levels, stage);
   if (!audio.bind()) return false;
   const auto game = story.start();
   if (!game.error.empty() || !game.pawn) return false;
   amr::PadSample neutral;
   neutral.dt = 1.f / 60;
   if (!story.tick(neutral)) return false;
   ```

2. Read `read_me_post` for `Edge_p`. Pass `stage+"/scene/Edge_p.vsc"` and
   `stage+"/scene"` to `SceneAppOptions`, enable LOD with `index16`,
   `index_cdram` and `vertex_cdram`, keep `qualification=false`, and reuse
   the live outdoor scale and far clip. Route pad, camera and near clip to
   `story.tick`, `story.player_view` and `story.near_clip` via a story
   adapter; `&story.scene` alone does **not** own the local player. Feed
   `story.scene.world` to bindings and character capture. Replace the
   fixed 29-binding gate with the loaded list size (101 here). Keep the
   checkpoint action observer when wiring the HUD; SP00's `enable_hud`
   replaces it. Do not use the three-view tutorial qualification path.
3. Reuse the separately cooked Faith rigs and textures under
   `sp01_z0/scene/characters/`. `MeCharacters::load` also opens the Celeste
   mesh/stand even without a matching actor; provide those files or make
   that NPC optional. This stage contains no character pack. Before allowing
   the full route, retire Pt1 GPU draws/bindings and add Pt2 scene and bank
   streaming separately. For the first rooftop run stop before that handoff.
4. Build the integrated VPK with VitaSDK and the Vita zstd build from
   [ME_BOOT.md](ME_BOOT.md), not the host libraries. Rebuild the host cook
   from that same integrated revision, especially its AMB1 stamp.

   ```bash
   export VITASDK="$D/vitasdk"
   export PATH="$VITASDK/bin:$PATH"
   Z="$D/zstd-1.5.7/lib"
   V="$D/wt-sp01-run-build/target"
   cmake -S . -B "$V" -G Ninja -DME_VITA=ON -DCMAKE_BUILD_TYPE=Release \
     -DAMR_ZSTD_INCLUDE="$Z" -DAMR_ZSTD_LIBRARY="$Z/libzstd.a"
   cmake --build "$V" -j 8 --target me_vita.vpk-vpk
   ```

5. On the authorized console, keep SP00 intact. Mirror `sp01_z0/` with
   relative paths under `ux0:data/MirrorsEdge/`, add the character files and the new
   flag, and retain `game/{Engine,TdGame}/{Config,Localization}` at the
   existing root. Install the integrated `me_vita.vpk` (`MEDGE0001`), launch
   it and inspect `ux0:data/MirrorsEdge/boot.log` for 25 AMB1 hits, 19 maps, login,
   the first camera and actual heap/user/CDRAM lows. Verify forward + left
   trigger jump, near-fence cutouts, tiles, LOI and audible output. Disable
   the new selector for SP00. None of these device steps ran in this task.
