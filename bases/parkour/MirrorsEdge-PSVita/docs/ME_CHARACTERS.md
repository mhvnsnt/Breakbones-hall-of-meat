# SP00 character cook (GOG 41238)

Host only. The input is the same data root as `me_boot`: expanded script
and level packages in `plain/`, original `game/TdGame/CookedPC/` owners for
external texture mips, and the PC config tree. No extra character packages
need to be expanded. Keep both input and output outside the repository.

```sh
export D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B="$D/wt-skel-build"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH="$D/deps/usr" -DCMAKE_CXX_FLAGS="-I$D/deps/usr/include"
cmake --build "$B" -j 8 --target amr_unit_tests me_cook_characters
(cd "$B" && ./amr_unit_tests)
"$B/me_cook_characters" "$D" "$D/wt-skel-out" >"$B/cook.log" 2>&1
```

Use a dedicated output directory. Only consume a successful cook (exit 0).
`report.txt` lists mesh, material, set and byte totals. `clips.tsv` has one
row per sequence: actor, set, sequence, filename, frames, seconds, mapped
tracks, bytes. Look up the first three fields together, case-insensitively;
sequence names repeat between sets. Filenames use the owning package and
one-based export number, not the display name. The VAN1 duration is the
authoritative float; the table is for indexing and diagnostics.

### Adding the tutorial weapon to an existing SP00 pack

The full SP00 cook includes the weapon. To prepare just its files, use the
same host build and private data root as above. This makes a new test
directory and leaves the existing pack untouched.

```sh
addon=$(mktemp -d "$D/sp00-weapons-test.XXXXXX")
"$B/me_cook_characters" --sp00-weapons "$D" "$addon" &&
  wc -c "$addon"/weapon-*.vsk "$addon"/*.vtex
```

For GOG 41238 the two files are `weapon-TdGame-42524.vsk` (90,854 bytes)
and `TdGame-46525.vtex` (87,624 bytes). Stage both alongside
`faith-upper.vsk` in the private SP00 scene's `characters/` directory.
The loader checks the texture, bone names and parents. An older pack
without the files keeps the original character streams and logs one
`SP00 weapon visuals disabled` message. Keep generated files out of Git.
With `ME_SIM_PERF_PACK`, `ME_SIM_PERF_ALC` and `ME_CHARACTER_DIR` set,
`me_weapon_visual_sp00_disarm_and_fire` exercises the staged models on host.

## Measured inputs

`MeRuntime::Use::OfflineCook` keeps the native export data accessible after
linking and reflection. The normal boot releases that storage. Decode before
release or load the cooked files below; do not attempt to decode released
packages during a frame.

| Source | File | Bones | Vertices | Triangles | Sections |
|---|---|---:|---:|---:|---:|
| TdGame: CH_TKY_Crim_Fixer_1P.SK_UpperBody | faith-upper.vsk | 74 | 4037 | 6876 | 2 |
| TdGame: CH_TKY_Crim_Fixer_1P.SK_LowerBody | faith-lower.vsk | 74 | 3120 | 5378 | 3 |
| Tutorial_p: CH_Celeste.SK_Celeste | celeste.vsk | 102 | 8689 | 15050 | 6 |
| TdGame: WP_Colt1911.SK_Colt1911 | weapon-TdGame-42524.vsk | 8 | 2728 | 2256 | 1 |

The two Faith meshes have identical bone order, parents and bind transforms.
Celeste includes the head, hair, eyes and teeth. `TdGame` also contains 3P
`CH_TKY_Crim_Fixer.SK_TKY_Crim_Fixer` (108 bones, 12001 vertices, 19997
triangles); the integration test decodes it, but the 1P cook excludes it.
`Tutorial_p`'s `CINE_Female1p` is a one-bone cinematic mesh, not the arms.
Sockets are tagged `Sockets` references to separate `SkeletalMeshSocket`
objects, not trailing bone records. The test resolves the upper body's and
Celeste's socket through `AnimTreeRuntime`; VSK1 does not store sockets.

### Native LOD0

All fields here are little-endian. Array counts are 32-bit. The v536/43
native tail starts with word 1, then bounds (origin xyz, extent xyz, radius),
material object references, mesh origin float3, rotator int3, and the
reference skeleton. Each 52-byte bone contains FName, flags, quaternion xyzw,
position xyz, child count, parent and one trailing word. Root parent 0 maps
to -1. The next words are skeleton depth, LOD count and LOD0 section count.

* Sections are 10 bytes: u16 material, u16 chunk, u32 first index, u16
  triangles. Raw indices have stride 2, count, then u16 data. Separate counted
  shadow indices (u16), active bones (u16) and shadow flags (u8) follow.
* Each chunk has a base vertex, counted rigid / soft arrays, u16 bone map,
  rigid count, soft count and maximum influences. CPU vertices are 49 / 56
  bytes: float3 position, three packed basis vectors, float2 UV, 16 opaque
  licensee bytes, then one local index or four local indices and four weights.
* LOD size and vertex count precede a counted 16-byte edge array, required
  bone bytes and a 16-byte raw point bulk header (flags, count, byte size,
  offset). The four audited character meshes use inline uncompressed data.
* GPU header words are `1, 0, 32, vertex_count`. The 32-byte vertex contains
  float3 position, tangent and normal (XYZ in the low three bytes), four
  chunk indices, four weights, half2 UV. The CPU and GPU copies agree on
  positions, weighted indices, weights and UVs to half precision. The reader
  skips CPU payloads and remaps the GPU palette once, validating every section.
  It does not need the post-LOD name-to-bone map.

### Native animations

The sets are `TdAnimSet` subclasses of `AnimSet`. Read `TrackBoneNames`
and `Sequences` from reflected properties. PC bool tags use four bytes and
byte tags have no extra enum type FName. `CompressedTrackOffsets` contains
four int32 values per track: translation offset/count, rotation offset/count.
The native tail starts **directly** with byte count and compressed bytes.
Offsets are relative to byte zero after that count.

SP00 uses uniform times, float3 translations and positive-W rotations. Single
rotations always use Float96NoW. Multiple rotations have a 24-byte float3
min/range prefix, followed by Fixed48NoW (three u16, `(v-32767)/32767`) or
Float96NoW (three floats), rounded up to a 4-byte boundary. Keep compressed
key orientation until `sample_track` or the VAN1 writer conjugates it once.
The optional `D` test decodes all 1491 sequences in the closure (1485 Fixed48,
6 Float96), not just the character subset. It also evaluates a one-leaf UE3
AnimTree with real `runfwd` clips on all three parts. This is not a test of
the game's full blend selectors, scripted choreography or procedural IK.

The cook includes 17 `AS_C1P_*` sets plus the two 1P sets embedded in
`Tutorial_p` (609 clips), and seven `AS_AI_Celeste_Unarmed*` sets (96 clips,
including FaceFX bone tracks). `AS_BF_SP00_Celeste_Character1p` previews
the upper body; `AS_BF_SP00_Celeste_Faith` previews **3P** Faith and is not
used for Celeste. Extra tracks without a mesh bone are dropped by name; no
mesh bone may be missing. The animation files do not serialize notifies,
FaceFX curves or other non-transform effects.

## Runtime contract

No new binary format. All integers and floats are little-endian. Offsets
are from file start except for VSK1 string offsets, which are relative to
the NUL-terminated string pool.

* **VSK1**: 112-byte header, 84-byte bind records, 28-byte vertices, u16
  indices, 16-byte sections, 12-byte materials, u32 texture-name offsets
  and strings. See [Vita files](SKELETAL.md) and `src/host/vsk_write.cpp`.
  In particular, material word 0 is the **texture string offset** (or
  `0xffffffff`), not a texture ordinal. The other words are flags and material
  name offset. The reader resolves the ordinal and prepares `skin_stream`
  and smooth `bind_normals`. Use those normals, not a raw reinterpretation
  of the writer's packed `[255,Z,Y,X]` bytes.
* **VAN1**: 48-byte header and variable-length tracks as in
  [Vita files](SKELETAL.md). Each 40-byte record is immediately followed by
  `6 * position_keys + 8 * rotation_keys` bytes. Positions decode as
  `min + (i16 + 32768) / 65535 * range`, local quaternion components as
  `i16 / 32767` then normalize. The final NUL-terminated sequence name is
  located by header words at offsets 28 and 32 (offset, length).
* **VTX1**: [texture container](TEXTURES.md), 24-byte header, name, 16-byte
  mip records, 16-byte aligned linear levels. The eight character diffuse
  textures are DXT1, capped at 512. Append `.vtex` to each VSK1 texture
  basename. The uploader swizzles once. No PC material graph is executed.

The cook reloads every file through the runtime readers. At start, midpoint
and end it checks source versus quantized local transforms, finite matrices,
root-relative bounds and final vertex loss. It compares scalar skinning
against the portable NEON implementation on host, not ARM execution.

## Wiring into the render loop

1. After scene upload, `run_scene_app` loads `MeCharacters` from the scene's
   `characters/` directory. It uploads Faith's upper and lower parts as
   player streams. `upload_npc_meshes` receives row `{0}` for Celeste or
   `{0,1,1}` with the local and partner weapon instances. The cook follows
   `AITemplate_Tutorial.MainWeaponClass` to both mesh components, which
   share one skeletal mesh export in this build.
2. `MeCharacters::capture` snapshots the poses after each world tick. The
   weapon follows its active component's socket and the visibility flags
   of that view. The arm and gun use separate bone mappings for the same
   firing clip. The attached mesh discards root motion as specified by
   its component while retaining the slide and magazine tracks.
3. Faith's upper and lower parts share a pose and palette. Both rigs have
   mesh origin `(0,94,0)` and RotOrigin `(0,-16384,16384)`. The mesh-to-
   component basis from `rot_axes` maps `(x,y,z)` to `(z,-x,-y)`; apply
   the origin before rotation, then the component and pawn transforms.
   Do not use `alice_actor_matrix` or the `Bip01` +Y root-motion shortcut.
   For pawn-driven motion lock the relevant root axes to frame zero; for
   route playback keep the authored travel and do not apply it twice.
4. After retiring the prior GPU use or acquiring a free skin slot, write
   `alice_skin_vertices_range` to `character_vertices()`,
   `character_part_vertices(0)` and visible `npc_vertices(i)` before
   `draw_frame`. Use `set_skin_impl(SkinImpl::Neon)` once before worker
   startup. At 24 bytes per vertex the three original draw streams total
   380,304 bytes per in-flight slot. The two weapon rows add 130,944 bytes.
