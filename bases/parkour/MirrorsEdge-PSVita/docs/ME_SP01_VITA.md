# SP01 Vita adapter, Pt2 cook and extended host audit

GOG 41238, PC v536/43, integrated on `392e6fe`. **Host and VitaSDK
cross-compile evidence only: no PS Vita was touched and no device frame,
memory low-water mark or rendered SP01 scene is claimed.**

This document is the integration receipt for the SP01 work added on top of
[the Zone 0 host receipt](ME_SP01_ZONE0.md). It covers three separate gates:

1. the host-testable `Sp01VitaSession` adapter in `src/vita/me_sp01_vita.*`;
2. the rendered Zone 2 (`Edge_Pt2` / `News_Chopper`) scene and localized Pt2
   audio banks in `sp01_z2`;
3. the longer rooftop/streaming/gameplay probes, including the stimulated
   post-`News_Chopper` epilogue.

## Reproduce

Use Ubuntu 24.04 / WSL, Python 3.10+ with liblzo2, Ninja, GCC, the existing
host dependency prefix and a fresh external output directory. The retail data
root remains read-only. No game or generated data belongs in Git.

```bash
set -e
export PYTHONUTF8=1 PYTHONIOENCODING=utf-8
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B="$D/wt-sp01-vita-build"
O="$D/wt-sp01-pt2-out"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE=-O2 -DCMAKE_PREFIX_PATH="$D/deps/usr" \
  -DCMAKE_CXX_FLAGS="-I$D/deps/usr/include"
cmake --build "$B" -j 8 --target \
  me_sp01_audit me_sp01_cook me_sp01_play me_cook_characters amr_body_cook amr_unit_tests
python3 -B tools/me_sp01_graph.py "$D" "$O" --edge-only
"$B/me_sp01_cook" "$D" "$O" --max-diffuse 128 --zone all
"$B/me_cook_characters" --sp01 "$D" "$O/sp01_z0" \
  "$O/sp01_z0/scene/characters"
cp "$O/sp01_z0/plain/me-boot.id" "$O/sp01_z0/pack-id"
"$B/amr_body_cook" --packages "$O/sp01_z0/plain" --out "$O/sp01_z0/plain" --pack-id "$(cat "$O/sp01_z0/pack-id")"
"$B/me_sp01_play" "$D" "$O/sp01_z0" FRA
"$B/me_sp01_play" "$D" "$O/sp01_z0" INT
"$B/me_sp01_play" "$D" "$O/sp01_z0" FRA --epilogue
(cd "$B" && env -u ME_SP01_DATA -u ME_SP01_STAGE TMPDIR="$B" ./amr_unit_tests)
(cd "$B" && ME_SP01_DATA="$D" ME_SP01_STAGE="$O/sp01_z0" TMPDIR="$B" ./amr_unit_tests)
```

`--zone z0` remains the default. `--zone pt2` cooks only the Pt2 scene/audio
phase into `sp01_z2`; `--zone all` performs the Zone 0 boot/collision/scene/
audio work and then the Pt2 phases. The measured receipt in this worktree was
assembled by phase (the unchanged Zone 0 scene/audio cook, the post-core
boot/collision recook, then the two Pt2 phase cooks); `--zone all` is the
fresh-copy driver, not a separately byte-compared end-to-end run. The Zone 2
ALC3 files are still generated with the Zone 0 collision pass because they
are the delta of the authored Pt1-retirement handoff, not an independently
booted collision scene.

The AMB1/ALC3 cache identity includes the core source revision. After core
changes, rerun at least `--only boot` and `--only collision`; the receipt
below uses AMB1 stamp
`41506fe7f69812727284deea8bfb74e69133ebefa446752cd0fa2bd22113dbd9`, 25 hits
and zero misses.

## Cook and budget receipts

### Zone 0 (`sp01_z0`, unchanged contract)

The full Zone 0 receipt remains the one in `ME_SP01_ZONE0.md`: 19 maps,
`Edge_p.vsc` 39,635,298 B, 523 VTX1 / 45,440,168 B, static model **81 MiB**
(84,934,656 B) against the 85 MiB static-CDRAM gate, 101 mover bindings,
19 ALC3 files / 15,873,277 B, and 1,568 localized audio files per language.

The recooked post-integration collision containers are unchanged in content
and size: Zone 0 ALC3 19 files / 15,873,277 B, 2,588 instances, 72 blockers,
3 movement brushes / 36 triangles; Pt2 arrival ALC3 5 files / 7,687,339 B,
1,830 instances, 38 blockers, one movement brush / 12 triangles.

### Zone 2 scene and audio (`sp01_z2`)

The Pt2 scene was cooked from the 15-level `News_Chopper` restore set with
checkpoint `News_Chopper`, output stem `Edge_Pt2` and `--max-diffuse 128`.
The persistent checkpoint camera view is `Edge_Pt2.vsc.views`; the scene is
not a second simultaneous resident scene. Its cook-time host linker receipt
is **4,304 actors and 89,039,775 accounted graph bytes (84.915 MiB)**. This
is a host object-graph census before any Vita renderer/runtime overlays, not
a device memory measurement.

| Output / counter | Value | Bytes | MiB |
|---|---:|---:|---:|
| placements | 2,423 (17 hidden, 1 component without a mesh asset) | - | - |
| source draws / textured | 4,041 / 3,822 | - | - |
| LOD0 vertices / triangles | 1,055,305 / 716,078 | - | - |
| LOD1 / LOD2 triangles | 480,617 / 395,178 | - | - |
| BSP models / faces | 15 / 1,933 | - | - |
| material slots / masked / translucent / additive / two-sided | 544 / 776 / 152 / 1 / 71 | - | - |
| LOI actors / draws | 31 / 31 | - | - |
| moving bindings | 80 | - | - |
| material override lists / slots / non-null | 370 / 442 / 358 | - | - |
| `scene/Edge_Pt2.vsc` | VSC1 | 30,166,720 | 28.769 |
| `scene/Edge_Pt2.vsc.vsl` | 26,010 clusters, 923 far groups | 20,979,099 | 20.007 |
| `scene/*.vtex` | 391 VTX1 | 35,901,656 | 34.238 |
| geometry payload | vertices + indices before alignment | 29,623,788 | 28.251 |
| aligned static CDRAM model | geometry + texture arena + sentinel | **65,798,144** | **62.750** |

The Pt2 static scene therefore fits the same 85 MiB CDRAM gate with
**23,330,816 B / 22.25 MiB** spare. As with Zone 0, this excludes render
targets, shaders, HUD, characters, streaming scratch and dynamic effects;
it is a static upload model, not a measured device peak. The one meshless
placement is preserved as an audit fact rather than hidden. It did not
prevent topology, material, texture or sidecar verification.

Pt2 localized audio census:

| Bank | Cues / wave keys | Files | Bytes | Encoded bytes | Undeduplicated | Subtitles |
|---|---:|---:|---:|---:|---:|---:|
| FRA | 778 / 2,566 | 1,526 | 45,336,655 | 44,979,740 | 66,439,880 | 135 |
| INT | 778 / 2,566 | 1,526 | 45,966,986 | 45,609,980 | 67,070,640 | 135 |

Both Pt2 banks have zero missing graph edges and zero wave problems. Pt2
audio is **not** part of the Zone 0 `me_sp01_play` mixer receipt; it is a
cooked and indexed bank awaiting the separate scene/bank streaming step.

### Characters

`me_cook_characters --sp01` was run into `sp01_z0/scene/characters`. The mode
keeps the legacy two-argument SP00 invocation unchanged, boots the SP01
package closure, and takes its enemy mesh/animation references from the real
`Edge_Pt2_Spt` factory templates rather than hardcoded object names. The
factory census was exactly 10 PatrolCop head-2, 6 PatrolCop head-4, 4
PatrolCop head-5, 1 Assault/SWAT and 1 helicopter factory, with zero
unexpected template or mesh references.

Faith's first-person upper/lower meshes remain mandatory for the adapter.
Celeste, patrol cops, SWAT and the helicopter are optional runtime rigs:
missing meshes are simply not bound, while malformed or mismatched loaded
pairs are rejected by `load_characters`. Enemy and helicopter diffuse
textures are capped at 256 pixels; Faith/Celeste retain the existing 512 cap.
The helicopter window material is preserved as untextured because its source
material has no diffuse texture expression.

| Rig | Bones | Vertices | Triangles | `.vsk` bytes |
|---|---:|---:|---:|---:|
| `faith-upper.vsk` | 74 | 4,037 | 6,876 | 161,765 |
| `faith-lower.vsk` | 74 | 3,120 | 5,378 | 127,122 |
| `celeste.vsk` | 102 | 8,689 | 15,050 | 344,000 |
| `cop-patrol.vsk` | 88 | 7,253 | 11,416 | 280,443 |
| `cop-patrol-head4.vsk` | 88 | 7,067 | 11,316 | 274,635 |
| `cop-patrol-head5.vsk` | 88 | 7,055 | 11,316 | 274,299 |
| `cop-swat.vsk` | 88 | 7,776 | 12,413 | 300,973 |
| `helicopter.vsk` | 6 | 6,914 | 6,997 | 236,726 |

The patrol meshes merge the body with the authored head attachment after
verifying an identical 88-bone skeleton and bind frame. The cook wrote five
patrol clips (`stand`, `walk`, `run`, `fire`, `hit`), five equivalent SWAT
clips, six helicopter clips including the fixed `helicopter-hover.van`, and
Celeste's SP01 loop as `celeste-stand.van`: **17 sequences total**. Faith is
driven from the live first-person AnimTree in SP01, so the SP01 character
pack does not duplicate her cinematic clip set.

Aggregate receipt: 8 meshes, 18 textures, VSK1 **1,999,963 B**, VAN1
**256,226 B**, VTX1 **1,491,552 B**, total binary output **3,747,741 B**.
Enemy plus helicopter cost is VSK1 **1,367,076 B** + VTX1 **353,728 B** =
**1,720,804 B** against the **8,388,608 B** budget: **PASS**. The exact
manifest is `sp01-characters.txt`; verification covered three poses per clip
per mesh, with maximum source-vs-VAN1 vertex L1 error **0.111084** and zero
CPU-vs-portable-NEON delta.

## Host runtime receipts

Final command outputs are retained outside Git in
`$D/wt-sp01-pt2-out/*.log` and `$D/wt-sp01-vita-build/unit-*.log`.

### Unit tests

- Public/no-data run: **1,174 cases, 0 failed, 0 checks failed**.
- Real-data adapter filter (`me_sp01_vita`): **5 cases, 0 failed,
  0 checks failed**.
- Full real-data run: **1,174 cases, 0 failed, 0 checks failed**.

The real adapter tests boot `Edge_Start`, start login, verify the initial
checkpoint observer, load `Edge_p.vsc`, synchronize **101/101** mover
bindings, tick the pad, read a finite FOV-90 camera and positive near clip,
check telemetry, and load/capture/skin Faith. Initial telemetry is 19 active
and 19 visible maps: persistent `Edge_p` plus the 18 streamed sublevels. Nine
Pt1-phase maps and zero Pt2 arrival maps are resident at that point; there
are no pending loads/unloads.

The multi-NPC/zone-swap test activates every actor factory, observes exactly
25 live `TdBotPawn` actors and one `TdVehicle_Helicopter`, and binds ten NPC
rows (eight bots, the helicopter and Celeste). After moving the pawn beside a
bound cop for one capture and restoring its exact story position, the receipt
is **9 visible rows, 8 live AnimTree poses and 1 cooked fallback pose**; the
fallback is the meshless helicopter component using `helicopter-hover.van`.
`skin_multi` then emits finite vertices for every visible row on the balanced
two-lane path. The same world drives the Pt1 retirement/Pt2 residency
transition and `commit_zone_swap()`: **80/80 Pt2 mover bindings resolved, 0
audio errors**, with pawn, HUD, streaming state and NPC rows preserved.

### Zone 0 replay and physical movement probe

The replay now runs a physical input probe before injecting the scripted
streaming stimuli. It is still not a complete rooftop route: forward is the
spawn roof's straight negative-X direction, with no navigation/turn planner.

Observed FRA/INT movement at 60 Hz:

| Probe point | XYZ | Move / physics |
|---|---|---|
| spawn | 32206.533, -4798.866, 15277.209 | `TdMove_Walking` / walking |
| tick 49, before jump | 32139.096, -4798.866, 15263.186 | `TdMove_Walking` |
| tick 51 | 32124.277, -4798.866, 15273.463 | `TdMove_Jump` |
| tick 89 | 31808.809, -4798.866, 15499.352 | `TdMove_Jump` |
| tick 139, falling | 31387.643, -4798.866, 15307.691 | `TdMove_Falling` |
| tick 144 | landing | `TdMove_Walking` |
| tick 161, crouch held | 31251.652, -4798.866, 15234.186 | **`TdMove_Slide`** |
| tick 219 | 30867.750, -4798.901, 15263.042 | `TdMove_Walking` |

Thus real SP01 rooftop collision/movement reached walk, jump, falling,
landing and slide with zero VM errors/missing natives. No vault was entered:
the straight probe lane did not intersect a vault obstacle, and there is no
authored route input for the turns and obstacles leading to the interior
trigger. That is a probe limitation/blocker, not evidence that vaulting is
broken in SP01.

After the movement probe the test injects `IntroCS_Finished` and the touch on
persistent trigger #2000. At 60 Hz the handoff now completes at tick 378
rather than 248 because the physical probe is longer: intro retire at 283,
Pt1 unload at 376, five hidden Pt2 arrivals at 378. The final state remains
15 resident maps, 4,374 actors, checkpoint `News_Chopper`, 101/101 bindings
resolved / 95 visible before streaming, 0 VM event errors and 0 missing
natives. FRA mixed 176,000 frames / 1,032 IMA blocks / 334,793 nonzero
samples / 1,015,040 encoded bytes with 0 errors before capture was disabled;
INT uses the same playback path.

### Extended post-`News_Chopper` epilogue

The probe is `me_sp01_play ... FRA --epilogue` and is explicitly a
gameplay-stimulus audit, not a physical completion of the rooftop route.
After package closure it places the existing player pawn on traced floor
geometry near each persistent trigger/volume before injecting the touch,
because the straight movement probe does not walk the whole level. It then
exercises, in order, `Cops` (#1996), `Rooftop_Action` (#1930),
`SWAT_Response` (#1995), remote `Activate_SWAT2_Checkpoint`, all loaded
`Engine.SeqAct_ActorFactory` actions, finish trigger #1999 and remotes
`Final_VO_Finished` / `Finish_Level`.

The corrected floor-placement harness completed with **zero VM event errors
and zero missing VM natives** through frame 1,818:

| Phase | Frame | Checkpoint | Accepted stimuli | Live AI / bots / cover | Errors / missing |
|---|---:|---|---:|---:|---:|
| Pt2 settle | 438 | `News_Chopper` | - | 0 / 0 / 0 | 0 / 0 |
| `Cops` trigger #1996 | 618 | `Cops` | 3 touch events | 0 / 0 / 0 | 0 / 0 |
| `Rooftop_Action` volume #1930 | 798 | `Rooftop_Action` | 2 touch events | 0 / 0 / 0 | 0 / 0 |
| `SWAT_Response` trigger #1995 | 978 | `SWAT_Response` | 1 touch event | 0 / 0 / 0 | 0 / 0 |
| remote `Activate_SWAT2_Checkpoint` | 1,158 | `SWAT_Response2` | accepted | 0 / 0 / 0 | 0 / 0 |
| direct actor-factory probe | 1,398 | `SWAT_Response2` | 22 / 22 actions accepted | **0 / 0 / 0** | 0 / 0 |
| finish trigger #1999 | 1,518 | `SWAT_Response2` | 1 touch event | 0 / 0 / 0 | 0 / 0 |
| `Final_VO_Finished` | 1,638 | `SWAT_Response2` | accepted | 0 / 0 / 0 | 0 / 0 |
| `Finish_Level` | 1,818 | `SWAT_Response2` | accepted | 0 / 0 / 0 | 0 / 0 |

Final VM counters: 361 Kismet activations, 142 sequences, 279 events,
273,005 script calls, 763,354 native calls, 4,705,407 bytecode steps, 207
profiled native functions, **0 event errors, 0 VM missing natives**. The
total actor count remained 4,374 because no factory produced an actor.

That zero-AI result is the audit's main blocker. All 22 loaded factory
actions (21 `SeqAct_TdActorFactory` plus one `SeqAct_TdHelicopterFactory` in
`Edge_Pt2_Spt`) accepted input 0, but Kismet logged that
`TdGame.SeqAct_TdActorFactory` and `TdGame.SeqAct_TdHelicopterFactory` need a
system this runtime does not have and complete at once. The same log reports
`TdGame.SeqAct_TdCrowdSpawner`, `Engine.SeqAct_CrossFadeMusicTracks`,
`TdGame.SeqAct_TdPlaySound` and `Engine.SeqAct_AIMoveToActor` as immediate
completions. Consequently the probe validates the checkpoint/finale Kismet
path, but not real combat, AI movement, helicopter behaviour or their
natives. This is not a missing-VM-native failure; it is an unimplemented
latent-action/factory system boundary in the shared Kismet runtime.

Kismet registration also logged these absent helper natives (again, not
counted as VM missing natives because the epilogue never called them):
`AliceGame.AlicePawn.GetContextEvents`,
`Engine.Sequence.FindSeqObjectsByName`,
`Engine.SequenceOp.ActivateOutputLink`,
`Engine.SequenceOp.ActivateNamedOutputLink`,
`Engine.SequenceOp.ForceActivateInput`,
`Engine.SequenceOp.GetInterpDataVars`, `Engine.Actor.FindEventsOfClass`,
`Engine.SeqAct_Delay.ResetDelayActive`,
`Engine.SeqVar_Player.UpdatePlayersList` and
`Engine.SeqVar_PlayerPawn.UpdatePlayersList`. They are integration blockers
or explicit non-goals to adjudicate before claiming full Pt2 gameplay.

## Vita adapter contract

`src/vita/me_sp01_vita.{h,cpp}` is new and self-contained. It does not edit
`me_main.cpp`, `scene_app.cpp`, `me_characters.*` or any core SP00 runtime
file. Its responsibilities are:

- opt-in deployment probe `sp01_live_flag_present(root)`, looking exactly for
  `<root>/sp01_z0/live.flag`;
- ordered boot of config/package closure, `sp01::Session`, collision,
  streaming, retail Kismet extent, audio bank and optional HUD;
- FRA/INT validation, `Edge_p` post-processing extraction, login/start error
  propagation and a non-reusable failure state;
- pad tick, player camera view, near clipping plane, HUD ticking and HUD key
  forwarding;
- checkpoint observer chaining (the session's streaming/checkpoint recorder
  remains installed) and streaming-event observer draining;
- variable mover binding synchronization through `SceneBindingPlan` using the
  live streaming state, with a resolved-count gate rather than SP00's fixed
  29-binding assumption;
- memory/streaming telemetry: active and visible maps, pending loads and
  unloads, resolved/visible movers, Pt1-phase residents, Pt2 arrivals, linker
  graph bytes, collision bytes, movement-volume bytes, audio queue counters
  and checkpoint name;
- Faith upper/lower rig load, live AnimTree capture and parallel two-lane
  CPU skinning;
- optional multi-NPC rig loading for Celeste, the three patrol-cop head
  variants, SWAT and the helicopter. Live `TdBotPawn` actors are bound by
  their actual pawn mesh and patrol-head attachment, up to eight bots plus
  one helicopter and Celeste. Component-property mesh fields are read with
  the UE3 component ABI, mismatched factory AnimTrees are reinitialised once
  after `SetupTemplate` swaps the class-default Fixer mesh, distant NPC pose
  capture is throttled to 20 Hz, and missing animation input falls back to
  the cooked clip or reference pose;
- forward-only Pt1-to-Pt2 render-zone state: `pending_zone_swap()` becomes
  true only when no Pt1 map remains resident and at least one Pt2 arrival is
  loaded; `zone_scene_path()`/`zone_audio_dir()` expose the sibling `sp01_z2`
  assets; `commit_zone_swap()` validates all 80 Pt2 mover bindings against
  the live streaming world, restarts the mixer on the Pt2 localized bank with
  rollback on failure, reinstalls the HUD caption observer, and preserves the
  world, pawn, HUD, Kismet state and spawned NPCs.

The small core additions in `me_sp01` are observer chaining and HUD support.
They are SP01-local: `Session::set_action_observer` runs after the existing
checkpoint/streaming recorder, `set_checkpoint_observer` is called by the
same checkpoint selection path, and `enable_hud` installs the tutorial HUD
voice observer without replacing the Kismet action observer. No shared SP00
runtime file changed.

## Vita integration patch (not applied here)

The shared entry/render files were outside this task's write scope, so the
following is a reviewed integration shape rather than a measured patch. It is
deliberately explicit about ownership because `Sp01VitaSession` owns its own
`MeRuntime`: the SP01 branch must not also run the existing outer SP00 boot.

1. In `scene_app.h`, forward declare the adapter and add one option beside
   the existing SP00 pointers:

   ```cpp
   namespace amr::vita { class Sp01VitaSession; }
   // SceneAppOptions, under ME_VITA and inside namespace amr::vita:
   Sp01VitaSession* me_sp01 = nullptr;
   ```

2. In `me_main.cpp`, add an SP01 sibling to `render_sp00` and call it before
   the existing SP00 `runtime.boot` path when
   `sp01_live_flag_present(AMR_VITA_DATA_ROOT)` is true:

   ```cpp
   #include "vita/me_sp01_vita.h"

   bool render_sp01(FILE* file) {
       amr::vita::Sp01VitaSession session;
       amr::vita::Sp01VitaOptions boot;
       boot.root = AMR_VITA_DATA_ROOT;
       boot.stage = std::string(AMR_VITA_DATA_ROOT) + "/sp01_z0";
       boot.language = "FRA";
       std::string why;
       if (!session.boot(boot, why) || !session.start(why)) {
           report(file, "SP01 boot failed: " + why);
           return false;
       }
       amr::PadSample neutral;
       neutral.dt = 1.f / 60.f;
       if (!session.tick_pad(neutral)) {
           report(file, "SP01 first tick failed");
           return false;
       }
       amr::PlayerCameraPOV first_view;
       if (!session.player_view(first_view, why)) {
           report(file, "SP01 first view failed: " + why);
           return false;
       }

       amr::vita::SceneAppOptions options;
       options.scene_path = session.stage() + "/scene/Edge_p.vsc";
       options.texture_dir = session.stage() + "/scene";
       options.qualification = false;
       options.me_post = &session.post();
       options.me_hud = session.hud();
       options.me_audio = &session.audio();
       options.me_sp01 = &session;
       options.far_clip = 1000000.f;
       options.render_scale = 2.f / 3.f;
       options.lod.bias = 1.f;
       options.lod.enabled = true;
       options.lod.index16 = true;
       options.lod.index_cdram = true;
       options.lod.vertex_cdram = true;
       options.presentation.log = amr::vita::PresentationOptions::Log::Cadence;

       SceneClocks clocks(file);
       scene_log = file;
       const int rc = amr::vita::run_scene_app(options, render_log, nullptr);
       scene_log = nullptr;
       return rc == 0;
   }
   ```

   The deployment keeps the existing `ux0:data/MirrorsEdge/game/` config/localization
   root and adds `ux0:data/MirrorsEdge/sp01_z0/live.flag` only for SP01. Removing the
   flag must return the same VPK byte-for-byte to the old SP00 behavior.

3. In `scene_app.cpp`, route the existing live-loop operations through the
   adapter when `options.me_sp01` is set:

   | existing SP00 operation | SP01 adapter operation |
   |---|---|
   | `me_world.press_hud(key)` | `me_sp01->press_hud(key)` |
   | `me_world.tick_pad(sample)` | `me_sp01->tick_pad(sample)` |
   | `me_world.player_view(view, why)` | `me_sp01->player_view(view, why)` |
   | `me_world.near_clip()` | `me_sp01->near_clip()` |
   | `plan.sync(me_world.world, streaming)` + fixed 29 count | `me_sp01->sync_bindings(plan)` + `bindings_complete()` |
   | `cast.capture(me_world.world)` | `me_sp01->capture_characters(why)` |
   | `cast.skin(...)` | `me_sp01->characters().skin_multi(...)` |
   | `cast.visible` | `me_sp01->characters().visible` |

   `MeHud`, `MeHudGxm`, `MeAudioBridge`, `AliceMesh` and the renderer upload
   calls are already shared types. Use `options.texture_dir + "/characters"`
   for the rig files. For SP01 NPCs, upload every `sp01_cast.npcs` mesh once
   and allocate `Sp01VitaCharacters::kMaxLiveNpcs` dynamic rows with a
   capacity at least the largest cooked NPC vertex count. After each capture,
   call `set_npc_dynamic_mesh(row, live_npc(row).mesh)` for bound rows, push
   the row visibility through `set_npc_visible(sp01_cast.visible)`, gather
   one `renderer.npc_vertices(row)` pointer per row and pass that array to
   `skin_multi`. Rows with no live actor remain hidden; never skin a row into
   a static mesh slot merely because it happens to be index zero.

4. One honest integration note: the current `scene_app.cpp` is concretely
   typed around `MeWorld` and `MeCharacters`, including the skin-owner
   lambda. The first real wiring patch must either make that small block
   type-generic (for example a local generic lambda/`std::variant` over the
   two story types) or accept a short SP01 branch. That mechanical
   renderer-owner edit is larger than the idealized 15-line boot wiring even
   though no additional SP01 logic belongs in `scene_app.cpp`. Do not pass
   `&sp01.story().scene` as a `MeWorld*`; it is the wrong input/local-player
   owner.

5. `enable_hud` currently reuses the tutorial-style resume-only HUD shell.
   `press_hud` forwards menu keys but does not implement SP00's
   objective-notification or restart-current-challenge side effects. Before
   opening the menu path in an SP01 build, decide and test the corresponding
   story-checkpoint behavior instead of copying the tutorial's
   `ActiveMovementChallenge` logic.

6. Pt2 rendering is intentionally **not** wired by this patch. The adapter
   now has a host-tested streaming, mover-binding and audio-bank handoff, but
   the scene renderer still owns one uploaded static scene. Before opening
   `Edge_Pt2.vsc` on device, the integration must retire Pt1 draw/binding/GPU
   references, upload the second scene within the CDRAM budget, and then call
   `commit_zone_swap()` only after `pending_zone_swap()` reports Pt1
   retirement plus Pt2 residency. The cooked Pt2 static budget above is
   evidence that the asset can fit, not proof of live GPU scene swapping.

## VitaSDK cross-compile

Use the VitaSDK zstd static library, not the host dependency prefix:

```bash
export VITASDK="$D/vitasdk"
export PATH="$VITASDK/bin:$PATH"
Z="$D/zstd-1.5.7/lib"
V="$D/wt-sp01-3d-vita"
cmake -S . -B "$V" -G Ninja -DME_VITA=ON -DCMAKE_BUILD_TYPE=Release \
  -DAMR_ZSTD_INCLUDE="$Z" -DAMR_ZSTD_LIBRARY="$Z/libzstd.a"
cmake --build "$V" -j 8 --target me_vita.vpk-vpk
```

The final incremental Release cross-compile completed with zero compile or
link errors and no warnings in the modified files: `me_sp01_vita.cpp`
rebuilt, `me_vita` linked, `me_vita.velf`, `eboot.bin`, `param.sfo` and
`me_vita.vpk` generated. Final artifact:
`$D/wt-sp01-3d-vita/me_vita.vpk`, **2,923,109 bytes**. This proves only
that the SP01 sources link into the VPK; without the wiring patch above the
entry point still follows the SP00 path.

## Non-claims and remaining blockers

- No physical PS Vita, FTP, vitacompanion or shared console slot was used.
- No rendered SP01 frame on device is claimed. The VPK still needs the
  documented entry/scene wiring before `live.flag` has any effect.
- No device RAM/CDRAM low-water measurement exists. Host replay peak RSS and
  static upload models are not device memory proof.
- The straight input probe validates run/jump/landing/slide on the first
  roof, but does not vault and does not navigate to the interior elevator or
  trigger #2000. A route input/recording or navigation script remains needed
  for end-to-end physical traversal evidence.
- The epilogue stimulates the authored checkpoint/AI/finale events after
  teleporting the pawn to their trigger positions. It is useful native/VM
  coverage beyond tick 248, but not a gameplay completion proof.
- Pt2 scene and bank streaming have a host-tested adapter contract, but no
  live GPU scene swap is wired in the renderer. Never keep Zone 0 and Pt2
  static scenes resident together.
