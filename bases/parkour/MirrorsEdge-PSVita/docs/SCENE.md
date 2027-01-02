# The first level's render geometry

Status: host implementation (`src/core/mesh.{h,cpp}`, `src/core/material.{h,cpp}`,
`amr_meshes`). The Vita-side draw loop owns the scene file consumer; this file,
the layouts and the converter are the seam. Data: `Chapter1_L1_P` (persistent
level) and `Chapter1_L1_Doctor_Ins` (the orphanage hallway), package version
690 / engine 6759, big-endian Xenon, cooked for Xbox 360.

## Inventory

`Chapter1_L1_P` has no render meshes or textures; the BSP is empty. The hallway
package has everything the level draws.

| Export class | Count | Render use |
|---|---:|---|
| `StaticMeshCollectionActor` | 3 | 100 + 100 + 48 placed components, one 4x4 matrix each |
| `StaticMeshComponent` | 249 | 248 collection instances + 1 door on an `InterpActor` |
| `StaticMesh` | 82 | LOD0 vertex/index streams, 114 sections |
| `Model` | 44 | 1 non-empty level BSP (`Model_17`), 42 brush models, 1 lightmass brush |
| `ModelComponent` | 5 | all five have `Model=None`, 0 nodes, 0 elements (placeholders) |
| `Material` | 9 | parent materials with expression graphs |
| `MaterialInstanceConstant` | 66 | 65 carry texture parameter overrides |
| `Texture2D` / `LightMapTexture2D` | 188 / 6 | 194 converted by `amr_textures` |

The 82 meshes have 39,534 local vertices and 40,589 local triangles in total.
Sections per mesh: 57 have one, 18 have two, 7 have three. UV sets: 78 meshes
store 2, three store 1 (`Books_RowD`, `Paper_Pile`,
`Volumetric_Lightbeam_Plane`) and one stores 3 (`OrphanPropM`). Every LOD0
position is 12-byte float32; every index is uint16. The largest mesh is
`OrphanBunkB` (4,735 vertices); the largest index count is 14,607. All 249
placed instances together add up to 108,602 triangles.

The level BSP is `Model_17` under `PersistentLevel`: 142 nodes, 68 surfaces,
2,119 vertex-pool entries and 416 stored fan triangles; 23 are degenerate and
393 remain (the collision reader's count). The persistent model is empty.

`StaticMesh` internal version is 18 and every mesh has one LOD, so only LOD0
is read. Section material 0 (`None`) does not occur in any non-empty LOD0 section: all
114 sections name a material, and 66 distinct material objects are used by the
meshes and BSP surfaces.

## Static mesh LOD0 layout

After the tagged property list and the kDOP tree (see `docs/COLLISION.md`):

| Field | Bytes |
|---|---:|
| `InternalVersion` (18) | 4 |
| LOD count (1) | 4 |
| LOD0 `FByteBulkData` header (empty in this cook) | 16 |
| section count | 4 |
| per section: 9 x int32, `f30` count, `f30` x 2 int32, 1 platform byte | 41 + 8n |
| `VertexSize` (12), `NumVerts` | 8 |
| position bulk: `[12][NumVerts][3 x float32]` | 8 + 12n |
| UV stream: `NumTexCoords`, `ItemSize`, `NumVerts`, `bUseFullPrecisionUVs` | 16 |
| UV bulk: `[ItemSize][NumVerts][items]` | 8 + ItemSize*n |
| colour stream: `ItemSize`, `NumVerts` (no array when 0) | 8 |
| `LOD.NumVerts` | 4 |
| index buffer: revision (2), count | 8 |
| indices | 2 x count |

A section is `Material, f10, f14, bEnableShadowCasting, FirstIndex, NumFaces,
f24, f28, Index`; `FirstIndex` is in indices, `NumFaces` in triangles. The
`f30` array is `[first, last]` index ranges (usually one, sometimes empty).

A UV item is two `FPackedNormal`s (tangent, normal) followed by one UV pair per
texture coordinate. `bUseFullPrecisionUVs` is 0 for all 82 meshes, so UVs are
half floats. `FPackedNormal` is four bytes; in this console layout x is byte 3,
y byte 2, z byte 1 (byte 0 is the spare/sign byte) and each component is
`byte / 127.5 - 1`. The binormal (the third packed normal) is not stored; the
GPU reconstructs its sign, so the converter keeps tangent and normal only.

The colour stream is empty (`ItemSize=0`, `NumVerts=0`) in all meshes: no
vertex colours. The index buffer in this cook starts with a revision word of 2
and then the count (no element-size word).

## BSP layout

`UModel` is: `FBoxSphereBounds` (28), bulk `Vectors` (12), bulk `Points` (12),
bulk `Nodes` (64), one object ref, surface count, 60-byte surfaces, bulk
`Verts` (16). A node is `FPlane` (16), `iVertPool`, `iSurf`, `iVertexIndex`,
two u16 component indices, `ComponentElementIndex`, `iChild[3]`,
`iCollisionBound`, `iZone[2]`, `NumVertices` (u8), `NodeFlags` (u8),
`iLeaf[2]`. Triangles are the nodes' `Verts[iVertPool..+NumVertices)` fan
triangulated through `Points[pVertex]`, oriented to the node plane.

The 60-byte surface record in this cook is not the editor `FBSPSurface`: the
editor's `Base`/`TextureU`/`TextureV` vectors are replaced by indices into the
model's `Points` and `Vectors` arrays. The observed fields are:

| Offset | Field |
|---:|---|
| 0 | material object ref |
| 4 | `PolyFlags` (0x100 = two-sided) |
| 8 | base point index into `Points` |
| 12 | normal vector index into `Vectors` |
| 16 | diffuse TextureU vector index |
| 20 | diffuse TextureV vector index |
| 24 | `iBrushPoly` (editor brush polygon index) |
| 28 | brush actor reference (0..15 in this level) |
| 32 | plane normal (`FVector`, float32 x3) |
| 44 | plane W (float32) |
| 48 | lightmap scale (4, 8 or 32 in this level) |
| 52, 56 | 3 and 0 in all 68 surfaces (unread) |

The texture coordinates are `U = dot(P - Points[base], Vectors[U]) / 128` and
likewise V. The vectors are unit axis directions or 1/4, 1/16-scaled variants,
so dividing by 128 gives a 128-unit tile for a unit vector. A surface whose
material tiles its coordinate (see Materials) multiplies this result by that
material factor before the UV is baked; the wallpaper's 1/16 vector combined
with `BasicTexCoord=32` is 64 units per tile. Because some bases are deliberately the world origin,
long surfaces can reach dozens of tiles; the converter subtracts an integer
part per triangle (texture repeat makes it invisible) so the half-float UVs
stay precise. 142 node fans become 393 triangles; `ModelComponent`s are empty.

## Materials

Resolution is implemented in `src/core/material.cpp` and applied at each level
of the instance chain:

1. `MaterialInstanceConstant.TextureParameterValues` (array of
   `FTextureParameterValue`: `ParameterName`, `ParameterValue`): pick a
   parameter whose name contains diffuse/basecolor/albedo and not
   normal/specular/mask. In this level those are `DiffuseMap` (63 overrides),
   `TilingDiffuseMap` (12) and `DiffuseTexture` (1).
2. If the instance has no such override, follow `Parent` (another MIC, then a
   `Material`) and repeat.
3. On a `Material`, walk `Expressions` for `MaterialExpressionTextureSample*`
   with a `Texture` that is a 2D `Texture2D`: first a diffuse-named parameter,
   then the first sample whose parameter/texture name is not
   normal/specular/mask/opacity/emissive/tint/height/cube/falloff/detail.

Flags come from the whole chain: `TwoSided`, `bIsMasked`, and `BlendMode`
(0 opaque, 1 masked, 2 translucent, 3 additive, 4 modulate, 5 soft-masked,
6 alpha-composite). The object's `BlendMode` enum is cooked as a byte; the
values above are the order of `Engine.Material.EBlendMode`. `PolyFlags & 0x100`
adds two-sided for BSP surfaces. Additive and modulate are carried to the Vita
so the window rain shafts are added rather than drawn as an opaque sheet; a
material whose only colour texture is the G8 `Noise_Clouds_A` mask is treated as
additive (its real opacity chain is not represented by the diffuse picker).

The static scene cooker also handles unlit `BLEND_Translucent` materials with
an opacity expression and no connected or constant diffuse/emissive input. If
the resolved VTEX has alpha 1 in every stored mip, it cannot stand in for the
opacity graph in an alpha blend. The cooker reuses the existing attenuated
additive pass for these cards, or omits them if the texture is unavailable.
This keeps the scenery visible beneath W1 and W2 lightbeams without evaluating
their animated UE3 graphs. Ordinary translucent textures with real alpha and
other blend modes keep their existing treatment. The fallback needs no shader
or texture changes and stays in the sorted, depth-write-off scene pass.

The instance that supplies the diffuse also supplies its coordinate tiling:
`BasicTexCoord`/`BasicTexCoordV` for `DiffuseMap`,
`TilingTexCoord`/`TilingTexCoordV` for `TilingDiffuseMap` (defaults 1; the V
value falls back to the U value). The converter multiplies the source UV0 by
this factor for static-mesh sections and BSP surfaces alike. In this level only
`Short_IntWallSet_A_Mat_INST` (32) and three curtain materials (2 or 3) are
non-unit. Without it the wallpaper is one damask motif every 2048 units, which
is the stretched, blurry wallpaper seen on hardware; with it the same surface
tiles every 64 units. The factor is material state, not a brightness or art
change, and it does not touch UV2, positions, normals or indices.

Measured use: 286 of 294 placed mesh sections (97.3%), 115 of 142 BSP node
draws (81.0%) and 315 of 393 BSP triangles (80.2%) resolve a texture that has a
`.vtex` file. By unique material object, 63 of 66 resolve (95.5%). The three
unresolved are `DefaultMaterial` (BSP surfaces without a material),
`Transparence_Mat` (no texture expression) and `IntLampFrie_Mat`
(emissive-only). The name fallback resolves `WoodFloor_Mat -> WoodFloor_DM` and
`KidsDrawings_Mat -> Kids_Drawings_DM`; the latter is what restores the eight
children's drawings visible in the hallway. One more material,
`LightBeam_Window_Rain_Mat_INST`, resolves to `Noise_Clouds_A`, which lives in
`AliceGame`; `amr_meshes --alice-textures` accepts it from the character
texture folder and adds it to the scene's texture table.

## Lightmaps

`LightMapTexture2D` exports in this cook come in three directional pairs:
`DirectionalMaxComponent0_2`/`NormalizedAverageColor0_2`,
`_25` and `_100`. The suffix is the lightmap page. Their pixels are the cooked
directional lightmap: `NormalizedAverageColor` is the normalized light colour
(warm where lit, blue where shadowed) and `DirectionalMaxComponent` stores the
three unsigned per-basis maximum-component coefficients. BN uses both scale
vectors and flat tangent-normal RNM weights; see [LIGHTING.md](LIGHTING.md). `amr_textures` already converts all six to `.vtex`.

A `StaticMeshComponent` carries the binding in its cooked native tail:
`LODData[0]` has two empty object arrays (shadow maps and shadow vertex
buffers), an inline `FLightMap` with type 2 (2D), its `LightGuids`, then the
`FLightMap2D`: three `{texture ref, scale vector}` slots (NormalizedAverageColor,
DirectionalMaxComponent, empty), a `CoordinateScale` pair, a `CoordinateBias`
pair and one byte. `read_static_mesh_component_lightmap` in `src/core/mesh.cpp`
decodes it. Of the 249 placed components, 242 bind a lightmap pair; the other
seven have no cooked lightmap (the three collection components whose native tail
uses a different layout are counted here).

The second UV is transformed as `uv2 * CoordinateScale + CoordinateBias`
per component, once, at conversion. The coefficient reference pass bilinearly samples
both coefficient textures, applies both scale vectors, and uses squared RNM
weights for a flat tangent normal. Batch identity includes the directional
scale vector: 77 table entries and 150 draws in Chapter1_L1, with the same
106,318 vertices and 108,887 triangles. Xbox PWL transfer replaces the old
encoded-space multiply; the arbitrary 2x exposure and ambient floor are gone.
[LIGHTING.md](LIGHTING.md) gives sources, cost and the remaining normal-map,
SH, BSP and final tone/LUT limitations. Rebuild both VSC and shader/binary.

The device renderer now requires the `--bake-irradiance` conversion described in
[LIGHTING.md](LIGHTING.md#irradiance-bake-from-f5935ea). It evaluates both filtered
coefficient atlases with each component's scales on a 2x grid and packs private
chart rectangles/gutters into one linear RGB9E5 atlas. VSC v3 header flag 8
marks this representation; lightmap flag 2 makes `uv_scale`/`uv_bias` an affine
from the unchanged source half UV2 to the new atlas. The directional texture
is -1 and both scales are unity. The file has 242 chart entries / 285 draws;
upload remaps UV2 into float32 at bytes 16/20 of the same 24-byte vertex,
replacing unused normals, and batches to 78 submissions (including 19 preserved
translucent boundaries). Runtime-only flag 16 marks remapped vertices; those
must not be written back as the on-disk half-UV layout. All 106,318 on-disk
vertices and 108,887 triangles preserve source bytes and ownership. Old VSC
versions remain readable by host diagnostics, but the new device pipeline fails
closed on coefficient data. Rebuild/deploy the data and both lit shader images.
The legacy format/count descriptions below describe coefficient scenes.

The BSP (`Model_17`) is lit by its cooked lightmaps (CV). The per-surface
rectangle is not in the 60-byte surface record -- offsets 24/28 are the editor
brush fields, and an earlier note read them as lightmap vectors. The cooked
`UModelComponent` elements hold each zone's `FLightMap2D` (page textures, both
`ScaleVectors`, `CoordinateScale`/`CoordinateBias`) plus the node list, and the
`FVert` vertex pool stores each vertex's lightmap group coordinate. The
converter maps that coordinate with the element's affine and gives every
(binding, surface) its own chart, so BSP draws bake and batch with the static
meshes. See [VITA_RENDER.md](VITA_RENDER.md#bsp-surfaces-sample-the-cooked-lightmap-cv-host-only).

## Scene file

`amr_meshes` writes `../amr-data/vita-scene/Chapter1_L1.vsc`, little-endian,
96-byte header. Positions and UVs/tangents are already in world space; the
lightmap affine transform is baked into each vertex's second UV; the draw list
is sorted by texture so the Vita only binds a new texture and material state
between draws.

Header: `"VSC1"`, u16 version 2, u16 header size 96, u32 flags (1 = 16-bit local
indices, 2 = Z up, 4 = baked world transforms), then u32 `vertex_count`,
`index_count`, `draw_count`, `material_count`, `texture_count`, float
`bounds_min[3]`, `bounds_max[3]`, u32 offsets for vertices, indices, draws,
materials, textures and strings, u32 string bytes, u32 `lightmap_count`, u32
`off_lightmaps`, one reserved u32. Version 1 files remain readable: their
reserved words are ignored and draws have no lightmap.

Vertex, 24 bytes: `float pos[3]` (world units), `half uv[2]` (diffuse),
`uint8 normal[4]` (x, y, z, 0; decode with `b/127.5 - 1`, then normalise),
`half uv_lm[2]` (second UV set, already `uv2 * CoordinateScale +
CoordinateBias` when the component has a lightmap). Local mesh vertices are
transformed by the instance matrix and component `Scale3D` at conversion time.

Index: u16, **local to the draw's `first_vertex`**. A draw's global vertex is
`first_vertex + index`. Chunks are cut at 65,535 vertices, so no 32-bit indices
are needed.

Draw, 32 bytes: `first_index`, `index_count`, `first_vertex`, `vertex_count`,
`material_index` (i32, -1 = none), `flags` (low bit: 0 static mesh, 1 BSP),
`lightmap_index` (i32, -1 = unlit), one reserved u32.

Material, 24 bytes: `texture_index` (i32, -1 = none), `flags` (1 two-sided,
2 masked, 4 translucent, 8 additive, 16 modulate), `name_offset` into the
string blob, 12 reserved bytes. Texture table: one u32 string offset per entry;
the string is `<Name>.vtex`, resolved under `../amr-data/vita-textures/`.
Lightmap colour (and optional directional) textures are entries in the same
table.

Lightmap, 56 bytes: `texture_index` (NormalizedAverageColor, i32), directional
`texture_index` (i32, -1 = none), `color_scale[3]` and `directional_scale[3]`
(float, the cooked ScaleVectors), `uv_scale[2]`, `uv_bias[2]` (the cooked
affine, kept for the record; already baked into `uv_lm`), `flags` (1 =
directional pair), `name_offset`. The draw's `lightmap_index` selects one.

Measured output: 106,318 vertices, 326,661 indices, 108,887 triangles, 68
draws, 68 materials, 2 lightmap entries, 60 textures (56 diffuse + 4 lightmap
pages), 3,212,304 bytes. The lightmap merge keeps one draw per
(material, texture, blend, lightmap page) because the affine transform is baked
into the vertices, so 242 components with 242 distinct bindings collapse to two
lightmap table entries and 68 draws instead of one draw per component. BSP
draws remain unlit; the two window-shaft/emissive materials whose opacity graph
is not represented are omitted. Source: 82 meshes / 249 instances (108,602 triangles) and
393 BSP triangles.

## Visual check

`amr_meshes` also writes `../amr-data/scene-preview/scene.obj` + `scene.mtl`
with 56 PNGs in `scene-preview/textures/`, and renders views with its own
software z-buffer rasteriser from `PlayerStart_0` (36633, 2159, 116785.54,
rotation yaw -18944 = about -104 degrees):

* `playerstart_0.png`: the hallway's left side. A panelled door with a carved
  frame stands in a plaster/wallpaper wall; the floor is wide dark wooden
  planks running away from the camera; a bunk and a painting hang on the right
  wall. The door frame, door panel and floor are recognisably textured.
* `playerstart_0_back.png`: the opposite wall, plaster with damp streaks, and
  the same plank floor; the left third is the open end of the loaded hallway.
* `playerstart_0_corridor.png`: the side wall close to the player (the level
  end behind the start point).
* `overhead.png` (`--views 4`): a ceiling-cutaway plan of the corridor: a long
  wood floor, beds and chairs along both walls, paintings and small props, a
  door and a light shaft at the top.
* `hallway_center.png`, `hallway_center_back.png` (`--views 5`, `6`): from the
  middle of the corridor, looking both ways. These show what the reference
  game screenshot shows: patterned black wallpaper, dark wood doors with
  panels and brass handles, a dresser with a skull, a gilt portrait, six
  children's drawings pinned to the wall and the plank floor. The drawings are
  the name-fallback material; the light shaft is the unresolved
  `Noise_Clouds_A` material.

The images are game data and stay under `../amr-data/`; they are not in git.

## Build and use

```
cmake -S . -B build/host-p && cmake --build build/host-p
./build/host-p/amr_meshes                       # scene + OBJ + 3 views
./build/host-p/amr_meshes --views 4             # adds the overhead plan
./build/host-p/amr_meshes --no-obj --no-render  # scene only
./build/host-p/amr_unit_tests
```

Unit tests cover the half-float, packed-normal, position and UV decoders, a
synthetic LOD0 stream (including a truncated-stream rejection) and a synthetic
BSP model with its vector-based UVs. The converter is a host tool; the Vita
renderer consumes the scene file and the `.vtex` containers.

## Limits

* Static geometry only; skeletal meshes, particles, decals and fog are not
  converted (skeletal meshes are a separate subsystem).
* Static mesh and BSP lightmaps are applied. The six `LightMapTexture2D` are
  selected per component from its cooked `FLightMap2D` binding and the affine
  transform is baked into `uv_lm`; BSP draws take the same binding from their
  `UModelComponent` element and the per-vertex coordinate from `FVert`.
* The directional lightmap's normal-modulated channel
  (`DirectionalMaxComponent` and its ScaleVector) is carried but not sampled; the
  pass multiplies by the NormalizedAverageColor channel only. The scene preview
  and the Vita pass use the same multiply, with a small ambient floor.
* The unresolved `DefaultMaterial` faces are drawn dark (or skipped where they
  are structural); the light-beam/transparence/lamp/mirror materials whose
  opacity graph is not in the diffuse picker are omitted so they cannot draw as
  white sheets. Their textures are still available for a later opaque pass.
* BSP texture/lightmap basis indices are empirical (the editor vectors are
  cooked away); the UV formula was checked visually, not against a renderer.
* `amr_meshes` loads both level packages whole (about 1 s and 3.2 MB of scene
  data on an M5); memory during conversion is dominated by the runtime objects.

## Version 3: one runtime door binding

The converter now writes VSC1 version 3. The reader still accepts versions 1
and 2 as entirely static scenes, and rejects other versions. Vertex, index,
material and lightmap layouts and filter selection stay unchanged. Draw offset
28 is now a binding reference: zero means static, otherwise binding index + 1.
Header offset 92 points at a little-endian count followed by 76-byte records:
three u32 string-blob offsets (actor, component, level), then 16 float32 values
for the baked actor matrix. This bounded format accepts at most one binding;
table ranges, strings, draw references and finite, nonsingular TRS poses are
validated. Old readers reject version 3 rather than drawing a misplaced door.

The selected object is
`Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.InterpActor_0`, component
`StaticMeshComponent_1`, mesh `IntDoor.IntDoor_C`. Conversion inspects the actual
cooked pose `(36224, 1664, 116704)` and emits the full actor, component and level
paths. Its material slot includes the binding index, so material sorting and
batching cannot merge the door into static geometry. It is initially hidden;
the cooked Doctor_Ins touch sequence unhides it (see KISMET.md). It has no
Matinee movement track. Tests explicitly move this real door through the
registered Actor.SetLocation native; this is a world-to-render proof, not
proof of a naturally moving gameplay door or of controller-driven completion.

Positions remain baked in UE centimetres, Z up. Per-frame synchronization uses
`D = A_live * inverse(A_baked)` and draws with `VP * D` (column-vector notation;
the shader receives the equivalent row-vector matrix). Actor Location,
Rotation, DrawScale and DrawScale3D are read afresh. The inverse includes the
original scale and pivot translation, so baked world placement is never applied
twice. Negative actor scales are supported; singular baked scales fail closed.
The inspected component has zero Translation/Rotation, unit Scale/Scale3D and
the actor has zero PrePivot and no Base. These constraints are checked at
capture and synchronization; unsupported parent/local transforms fail closed
rather than inventing attachment semantics. Component animation is not covered.

`sync_scene_bindings(bindings, world, streaming_state)` returns one delta,
resolved flag and visibility per binding. Identity matching includes all three
full paths, direct outer relationships, the real component property (including
ComponentProperty storage), and actor membership/lifetime in World. Visibility
requires a resolved live actor, no actor bHidden/bDeleteMe, no component
HiddenGame, and a loaded AND visible level in the supplied StreamingState.
Null streaming state explicitly selects the initially adopted-level case.
Missing bindings hide only their draws; static draws remain unchanged.
No other level's static draws acquire streaming visibility through this API.

Validation uses AMR_PACKAGE_DIR (default `../amr-data/packages`),
AMR_BOUND_SCENE (converted v3 path) and AMR_OLD_SCENE (converted v2 path).
Required fixture absence fails the dedicated test instead of silently skipping.
