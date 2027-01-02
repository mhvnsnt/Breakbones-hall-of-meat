# Placed skeletal actors (the orphanage children)

The level's `SkeletalMeshActorMAT` actors are not part of the baked scene: they
live in the streamed `Chapter1_L1_LSP_*` packages, which hold no BSP and no
static mesh collections. The Vita draws them from their own converted
`VSK1`/`VAN1` files and a manifest, with the same CPU skinning the Alice
character uses.

## Inventory (Chapter 1, L1)

Skeletal actors per L1 package, from `amr_npc --levels <Pkg>`:

| Package | Actors | Contents |
|---|---:|---|
| `Chapter1_L1_LSP_DocUp` | 8 | the orphanage bedroom: 5 orphan meshes (BoyA/B/C, GirlA/B), all `Engine.SkeletalMeshActorMAT` |
| `Chapter1_L1_LSP_DocLow` | 5 | the same orphan meshes downstairs |
| `Chapter1_L1_LSP_Alley` | 1 | `CH_Cat.SK_Cat` |
| `Chapter1_L1_LSP_Road` | 12 | crowd meshes, `SK_Orphan_BoyC`, pigeons |
| `Chapter1_L1_LSP_Pubs` | 20 | crowd meshes |
| `Chapter1_L1_LSP_Market` | 33 | crowd meshes, an `SK_AliceL` duplicate, violin props |
| `Chapter1_L1_Cin_114` / `_115` / `_117` | 5 / 11 / 14 | cinematic duplicates (`AliceGameSkeletalMeshActorMAT`, doors, `SK_Bumby`) |

109 in total; the checkpoint route adopts 80 of them into the world by frame
~120 (measured with `amr_world --actor-paths`), the rest stay in packages that
level streaming never loads on that route.

The bedroom set (the one the BK pairs show) is `Chapter1_L1_LSP_DocUp`:

| Actor | Mesh | Location | Yaw | Scale |
|---|---|---|---|---|
| `...SkeletalMeshActorMAT_0` | `CH_Kids.CH_Orpha.SK_Orphan_BoyB` | 33826, 2640, 116704 | -29696 | 1.25 |
| `..._3` | `SK_Orphan_BoyA` | 35798, 2224, 116704 | -25600 | 1.25 |
| `..._4` | `SK_Orphan_GirlA` | 35744, 2256, 116704 | -10240 | 1.25 |
| `..._5` | `SK_Orphan_BoyA` | 35406, 2108, **116862** (top bunk) | -29696 | 1.25 |
| `..._6` | `SK_Orphan_BoyC` | 34872, 1434, 116704 | 8192 | 1.25 |
| `..._7` | `SK_Orphan_GirlB` | 34434, 1320, 116704 | 17408 | 1.25 |
| `..._8` | `SK_Orphan_GirlB` | 33754, 2634, 116704 | -3072 | 1.25 |
| `..._9` | `SK_Orphan_BoyC` | 35756, 2166, 116704 | -45056 | 1.25 |

`bHidden`/`bHiddenGame` are false on all eight. The meshes are 49-bone
skeletons, 2,221–2,750 vertices and 3,225–4,365 triangles each (11,786
vertices, 17,667 triangles, 245 bones for the five meshes), with three masked
or opaque material sections; the material instances name a diffuse map
(`OrphanBoyBody_DM`, `CH_Boy_Head?_DM`, `OrphanGirlBody_DMA`,
`SK_Girl_Head?_DMA`, `OrphanNumber_DMA`).

## Animation: the level Matinee, not the AnimTree

The actors' components have an empty `AnimSets` array and their
`LD_AnimTree_Matinee.AT_Matinee` nodes all have `SeqName = None`. The sequences
come from the level's Kismet Matinee:

```
Main_Sequence.SeqAct_Interp_N -> InterpData_N.InterpGroup_K
  -> InterpTrackAnimControl_1.AnimSeqs[]  (StartTime, AnimSeqName, AnimPlayRate, bReverse)
```

`AnimSeqs` keys sequence names over time; the last key is the steady state the
room settles in. The groups are named `Boy`, `Girl`, `Boy2`, `Drawing_girl`.
The level packages also embed the two AnimSets the children use,
`CH_Kids.AS_Kids_LSP_Generic` (`Kids_LSP_Idle_a/b`, `Talk_a/b`, `Walk`) and
`CH_Kids.AS_Kids_LSP_1_2` (`SitOnBed_a/b`, `Drawing_a/b`).

The cooked Kismet links (which actor each group drives) are not in the package:
the sequence ops carry empty `LinkedVariables`. `amr_npc` therefore pairs the
groups with the actors of the same gender in order (InterpData number, then
group index; actors sorted by path):

| Actor | Group | Steady clip |
|---|---|---|
| MAT_0 (BoyB) | InterpData_0/Group_0 | `Kids_LSP_Idle_a` |
| MAT_3 (BoyA) | InterpData_1/Group_0 | `Kids_LSP_1_2_SitOnBed_a` |
| MAT_5 (BoyA) | InterpData_5/Group_0 | `Kids_LSP_1_2_SitOnBed_b` |
| MAT_6 (BoyC) | InterpData_11/Group_0 | `Kids_LSP_Idle_a` |
| MAT_9 (BoyC) | InterpData_11/Group_1 | `Kids_LSP_Talk_a` |
| MAT_4 (GirlA) | InterpData_0/Group_2 | `Kids_LSP_Talk_a` |
| MAT_7 (GirlB) | InterpData_10/Group_0 | `Kids_LSP_1_2_Drawing_b` |
| MAT_8 (GirlB) | InterpData_11/Group_2 | `Kids_LSP_Idle_b` |

The pairing is consistent with the geometry (MAT_5 sits on the top bunk at
z 116862; MAT_3 faces the wardrobe; MAT_7 stands on the `KidsDrawings` decal)
and with the BK captures, but it is an inference, not cooked data. The
manifest, not the runtime, carries the decision; a wrong clip is a manifest
edit, not a code change.

## Converter: `amr_npc`

```
./build/host/amr_npc --packages ../amr-data/packages --tfc ../mac-run/game/AliceGame/CookedXenon \
    --levels Chapter1_L1_LSP_DocUp --out ../amr-data/vita-npc --convert
```

Writes, under `../amr-data/vita-npc/` (game data, never in git):

* one `VSK1` per unique mesh: `SK_Orphan_BoyA.vsk` … `SK_Orphan_GirlB.vsk`
  (5 files, 461,810 B; 388,866 B of vertex/index payload);
* one `VAN1` per (mesh, clip): 8 files, 401,169 B, named
  `<Mesh>_<Clip>.van`; `write_vita_anim` maps the AnimSet's tracks to the mesh
  skeleton by bone name, as for Alice;
* `textures/*.vtex`: the eight diffuse maps, 918,048 B of container files
  (916,992 B of mip payload the Vita uploads, 42 levels);
* `npc.manifest`: one `|`-separated row per actor:

```
npc|<vsk>|<van|->|<phase>|<rate>|<scale>|<x>|<y>|<z>|<yaw>|<actor path>|<mesh path>
```

`phase` is a deterministic per-actor start offset (`0.29*i + 0.13` mod 1) so
identical clips do not march in step. Without `--convert` the tool only prints
the census (actors, meshes, materials, AnimSets, AnimTree, Matinee keys) and
does not write anything.

## Runtime

`src/vita/npc_file.{h,cpp}` parses the manifest (host-tested by
`test_npc_manifest.cpp`). At the first game frame `game_app.cpp` loads the
unique `VSK1`/`VAN1` files and calls `Renderer::upload_npc_meshes`, which
allocates:

* one user-RW block for the index buffers and one 24-byte vertex stream per
  manifest row;
* one CDRAM block for the union of the meshes' textures.

Rows bind to world actors lazily by exact actor path (`World::actors()`), every
15 frames until all are found, because the streamed levels only adopt their
actors after their packages load (frame ~120 on the checkpoint route). A row
whose actor never appears is never drawn. Each visible row is skinned every
frame into its own vertex buffer:

```
palette = actor_matrix(live Location, Rotation.yaw, DrawScale) * pose * inverse(bind)
```

The pose samples the row's clip at `world_time * rate + phase * duration`,
looping, with the root translation kept (the Matinee plays these clips with
`bDiscardRootMotion`; the clips themselves are in place). Rows are drawn after
Alice as `24` draws with the lit character program (`tex_char_v`/`tex_char_f`),
the same sections and texture slots as the character pass, and are skipped when
their streaming level is not visible or the actor is hidden.

### Culling and lanes (BR)

Before posing, each row is tested against the frame's view frustum with a
sphere built from the mesh's bind-pose vertices (`src/vita/npc_cull.cpp`),
grown by 25% plus 6 UE units for animation and placed by the live actor matrix
(uniform `DrawScale`). A row whose sphere is outside every plane is not posed,
not skinned, and not drawn; it is skinned again on the frame it re-enters the
view, before the draw, so no stale vertices can be sampled. A sphere that only
straddles an edge is kept. The remaining rows are posed and skinned across the
existing three `SkinWorkers` lanes (no new threads, same synchronous join
before submit): whole rows go to the least-loaded lane, each lane owns its pose
and palette scratch, and the output is byte-identical to the serial loop. Rows
with no clip still use the manifest's bind pose.

`game npc skin:` at exit prints the per-frame skinned/culled counts (mean,
median, min, max) so a hardware run measures the effect.

Host replay of the checkpoint camera path (`amr_npc_cull_replay`): the 8
bedroom instances are kept 2 (median) of 8 per frame, 5,541 of 18,537 vertices
(29.9%); per-instance kept frames 177/98/104/202/623/613/177/101. The animated
vertices stay within 0.70 of the cull sphere radius, and every vertex of a
culled row is outside the frustum on 759,605 checks.

Measured for the bedroom set: 24 draws/frame, 18,537 vertices (444,888 B of
dynamic vertex buffers), 106,002 B of indices, 916,992 B of CDRAM mip chains
(918,048 B of `.vtex` containers),
1,781,027 B of data files (1.70 MiB) plus the 1,821 B manifest. The skinning is
18,537 vertices x 4 influences per frame on top of Alice's 4,757; with culling
it is 5,541 on the checkpoint route.

## Character light from the baked irradiance

The original lights these actors with each actor's own
`DynamicLightEnvironmentComponent` (`bIsCharacterLightEnvironment` true,
`bSynthesizeDirectionalLight` and `bSynthesizeSHLight` true, black
`AmbientGlow`/`AmbientShadowColor`, `BouncedLightingFactor` 1): the engine
synthesizes a directional light plus SH ambient at the actor and lights the
skeletal mesh per bone, which is why the children sit in the room's dim, warm
exposure in the original. Those update passes are engine natives, not script:
they are absent from this build (no compat-matrix entry), so the renderer
approximates them.

`amr_meshes --bake-irradiance` also writes `irradiance.probes` next to the
atlas: the baked irradiance of every lit level vertex scattered onto a
world-space grid with 96 uu cells (41x17x9 for Chapter1_L1, 1,424 occupied
cells; 25,692 B on disk as a sparse list, 81,549 B dense in memory). It is the
same value the level shader shows at that vertex, so a character lit from it
sits in the room's units.

Per draw the renderer samples seven points at room scale (the actor's centre
and six axis offsets of one cell half-extent plus a cell, i.e. at least 192 uu),
rejects samples above twice the median luminance (one cell can hold a bright
emissive or window texel), and derives an ambient colour plus one dominant
direction from the gradient across those points:

```
light(n) = ambient * (1 + strength * (2 * (0.5 * dot(n, dir) + 0.5) - 1))
```

with `strength` = 0.6 x |gradient|/mean luminance, clamped to 0.55. The vertex
program (`tex_char_v.cg`) evaluates that half-Lambert wrap per vertex and the
fragment program (`tex_char_f.cg`) applies the same Xbox PWL transfer as the
level pass to textures the cook tagged SRGB. No extra texture fetch (one
diffuse read); compiled: vertex 652 B / 28 instructions, fragment 828 B / 44
instructions / 1 texture read (the level's lit fragment is 53 / 2).

Normals: every character mesh caches smooth bind-space normals at load (the
same area-weighted face normals, oriented outward by a centroid vote, applied to
its own vertices; 4 bytes per vertex next to the 24-byte stream). The CPU skin
rotates each one by the palette rotation of the weights that moved the vertex,
normalizes, and writes the packed byte with the position, so the vertex buffer
is only ever written: nothing reads the skinned stream back or walks its
triangles. The children's normals follow their clips and Alice's follow her
pose, every frame, on the same lanes as the positions. A zero normal word still
falls back to +Z in the shader. `character_world_normals` remains in
`npc_light.cpp` as the reference rule the unit test measures against.

The children's light is sampled once, not per frame; Alice's follows her
skinned bounds every frame (24 strided vertex reads and 7 grid samples). Draw
counts are unchanged: 24 NPC draws, four Alice sections and three outfit
pieces.

## Host preview

`amr_meshes --npc <dir>` appends the manifest's actors to the software scene as
world-space draws (same `VSK1`/`alice_pose`/`alice_skin_palette` path, same
textures) so a preview shows the level and the children together:

```
./build/host/amr_meshes --packages ../amr-data/packages --scene <dir> --preview <dir> \
    --textures ../amr-data/vita-textures --npc ../amr-data/vita-npc \
    --width 960 --height 544 --camera 34870 2150 116880 0 -3 85 --camera-name beds
```

`REPORT-BQ.md` lists the four BK viewpoints used and their pairs.

## Limits

* Only `Chapter1_L1_LSP_DocUp` is converted. `LSP_DocLow` (5), the crowd
  levels (66) and the cinematic duplicates (30) are identified but not drawn;
  the same command converts them once their clips are chosen.
* The cull bound is a conservative bind-pose sphere grown by 25% plus 6 UE
  units, not UE's per-bone or animated component bounds; a row at the very edge
  of the view can therefore be kept one frame longer than the original. The
  margin is measured on this set's clips (every animated vertex stays within
  0.70 of the radius over the route), so it does not drop a visible row here.
* The Matinee's actor binding is inferred (see above), and Matinee playback
  (movement tracks, fades, `MAT_SetAnimPosition`) is not simulated: the runtime
  always plays the group's steady clip.
* The MAT actors' dynamic light environment is approximated (see "Character
  light"): one probe ambient plus one dominant direction per actor, not per-bone
  adaptive lighting, no SH and no shadowing. The probe cannot tell an actor in
  shadow from one standing on a brightly lit surface, and it has no occlusion
  test, so a sample can come from behind a wall. `amr_meshes --character-unlit`
  reproduces the previous full-tint draw for comparison.
* The AnimTree is not ticked for these actors; `SkelControlLookAt` and the
  Matinee-driven slot weights are ignored.
* No cloth/hair simulation: the meshes have none.
## Live combat actors

Use the combat mode of the same converter with the unmodified cooked `.upk`
and `.tfc` sources. Pass the NPC packages for the maps to be supported (for
Chapter 1, the W1 and W2 NPC packages, excluding localized variants).

```sh
amr_npc --packages "$packages" --tfc "$tfc" --levels "$npc_packages" \
    --combat --convert --out "$combat_pack"
```

The combat cook exports meshes from pawn templates and the weapon components
and upgrade tables. Its `mesh|vsk|object_path|pitch|yaw|roll` and
`weapon|vsk|object_path|pitch|yaw|roll` rows use the full cooked asset path and
the mesh's authored rotation basis. It limits texture base levels to 256 px and
keeps the usable cooked mips. The texture filenames are namespaced so deploying
the pack cannot replace the London textures.

Copy the `.vsk` files and `textures/` into `ux0:data/amr/vita-npc/`. Copy the
combat pack's `npc.manifest` there as `combat.manifest` to keep the original
London `npc.manifest` in place. The two manifests can be loaded together or
independently. The observer methods in the core change the build's native
retention revision. Regenerate the NRM1 manifest and optional AMB sidecars for
the chosen run profile when upgrading the executable. The ALC3 geometry keys
are unchanged.

The game thread snapshots visible live pawns into 16 reusable rows after the
simulation tick. Culled, hidden and removed actors are never submitted. A
visible corpse can finish its death pose before script hides or destroys it.
The equipped weapon gets its own row and uses the actual attachment to
Alice's mesh. The live Vorpal Blade uses the `knife` socket in W1. Attached
weapon components follow their own visibility and their parent rather than the
inventory actor's default hidden state. The weapon anchor uses the same
in-place bone basis and world matrix as Alice's drawn body.

The render thread receives only copied poses and matrices. Both combat and
placed rows use the existing character draw and CPU skinning lanes (NEON on
Vita). Their vertex buffers reuse the two-slot skin ring, with immutable mesh
indices and mip chains shared across instances. Missing live poses use the
VSK1 bind pose instead of creating or ticking AnimTrees from the renderer.

Add `--combat-visual "$combat_pack"` to `amr_world` to log bindings,
frustum selection, pose digests and sampled skinned vertices during a host
replay. Without that switch the simulation does no combat rendering work.
