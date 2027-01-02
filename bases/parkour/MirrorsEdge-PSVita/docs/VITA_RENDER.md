# GXM renderer, free camera and game mode on the Vita (M3/M6)

Status: full-asset console passes on3862e51/7940e0e/ae7bf54 complete normally.
Alice and outfit are visible; black/material defects remain and M3 is open.
The360-frame sampler audit has a settled host-matched camera. The900-frame
public-input route reaches all stops and its raw pawn/controller/route bit rows
match host. Numeric overlay glyphs are corrected in ae7bf54. Visible UI/camera
effects, physical-pad control and whole-engine fidelity remain unqualified.
See ../REPORT-CONSOLE-7940e0e.md. Vita3K figures below remain emulator measurements.

`src/vita/render.{h,cpp}` is a small GXM renderer; `src/vita/scene_app.{h,cpp}`
runs the scene loop; `src/vita/scene_file.{h,cpp}` reads the converted level;
`src/vita/game_app.{h,cpp}` is the game loop; `src/vita/alice_file.{h,cpp}`
reads Alice's VSK1/VAN1 files; `src/vita/camera.{h,cpp}` is the camera and
matrix math. The headless world run in the same executable is unchanged when
`run.cfg` does not ask for scene or game mode.

## Run mode

`ux0:data/amr/run.cfg` gains one key:

    mode=scene      # draw the level with the free camera
    mode=game       # draw the level and Alice, play the world (see Game mode)
    mode=headless   # the existing world run (also the default)

`mode` is removed from the text handed to `parse_run_config`, so all existing
keys (`ticks`, `input`, `every`, `dt`) keep their meaning. A second Vita-only
key, `autopilot`, is removed the same way; game mode uses it to replay the run
file's `input` (or `route`) at a fixed step. Scene mode does not load the
packages, link or run the world; it reads the scene and texture files and
renders. A `autoexit` marker makes it run 300 frames and exit (the Vita3K
runner's functional check); without it the loop runs until START is pressed.

`autopilot paced` keeps the same fixed simulation step and public-input replay,
and sleeps before each tick until its absolute wall-clock deadline. The epoch
starts at frame zero after loading. This mode allows audio queue checks against
the device clock; late frames continue immediately. It requires finite dt in
(0, 1] seconds. Existing `autopilot 1` remains unrestricted by presentation
pacing. Frame work-cost counters exclude the pacing sleep; interpret them with
wall duration and the logged pacing mode. Hardware pacing acceptance is pending.

    scene ux0:data/amr/Chapter1_L1.vsc: 106610 vertices 326985 indices
      68 draws 68 materials 60 textures; baked yes, Z-up yes
    scene bounds (33174 1149 116442)..(37045 2745 117248), load 8.0 ms
    render: textures 56 loaded, 4202496 B base levels, 4456448 B arena
    render: scene upload vertices 2558640 B, indices 653970 B, draws 66,
      triangles 108995
    render totals: 60 textures, vertex 2551632 B, index 653322 B,
      cdram 8650752 B, user 10481664 B, shaders 2088 B, draws/frame 75,
      triangles 108887
    camera start (36633 2159 116786) yaw -104.06 deg pitch 0.00 deg
    scene frames 300 in 4.99 s, frame ms min 5.89 median 16.29 p99 24.96
      max 25.18, 60.1 fps

These numbers are from the final Vita3K run; the heap lines (`mallinfo`) are in
`amr.log`.

## Memory layout

All GXM-visible allocations are memblocks created with `sceKernelAllocMemBlock`,
mapped with `sceGxmMapMemory` (except the two USSE regions, which use
`sceGxmMapVertexUsseMemory` / `sceGxmMapFragmentUsseMemory`).

| block | type | bytes | use |
| --- | --- | ---: | --- |
| `amr_display` x2 | USER_CDRAM_RW | 2,097,152 each | 960x544 A8B8G8R8 color surfaces, double buffer |
| `amr_tex` | USER_CDRAM_RW | 5,767,168 scene app; 14,155,776 game | 56 DXT1/DXT5 scene mip chains, 16-byte aligned; the game adds the irradiance atlas |
| `amr_alice_tex` | USER_CDRAM_RW | 786,432 | 3 Alice mip chains (742,544 B used), game mode only |
| `amr_alice_parts_tex` | USER_CDRAM_RW | 524,288 | 3 outfit mip chains (440,848 B used), game mode only |
| `amr_npc_tex` | USER_CDRAM_RW | 1,048,576 | 8 NPC mip chains, 42 levels (917,008 B used), game mode only |
| `amr_depth` | USER_RW_UNCACHE | 2,093,056 | S8D24 depth, tiled, 960 samples/row |
| `amr_stencil` | USER_RW_UNCACHE | 2,093,056 | S8D24 stencil |
| `amr_vertices` | USER_RW_UNCACHE | 2,560,000 | scene vertices, 24-byte stride |
| `amr_alice` | USER_RW_UNCACHE | 163,840 | game mode: 4,757 dynamic x 24 B vertices + 23,727 uint16 indices |
| `amr_indices` | USER_RW_UNCACHE | 655,360 | 326,985 uint16 indices |
| `amr_ui` | USER_RW_UNCACHE | 122,880 | font atlas, UI vertices/indices, clear quad, white texel |
| `amr_vdm`, `amr_vring`, `amr_fring`, `amr_fusse` | USER_RW_UNCACHE | 65,536 each | GXM context rings |
| `amr_patch`, `amr_patch_v`, `amr_patch_f` | USER_RW_UNCACHE | 65,536 each | shader patcher buffer and USSE code |

CDRAM is 8,650,752 B in the pre-scene-mip scene app (56 base levels); the
scene-app chains add 1,310,720 B to `amr_tex` (5,767,168 B). Game mode adds the
character texture blocks `amr_alice_tex` (786,432 B CDRAM, 742,544 B used),
`amr_alice_parts_tex` (524,288 B, 440,848 B used) and `amr_npc_tex` (1,048,576 B,
917,008 B used) plus the `amr_alice`, `amr_alice_parts` and `amr_npc` user
blocks, the only additional GXM memory it uses. With `render_scale 0.85` the
game also allocates `amr_scene` (1,572,864 B CDRAM); the 816x462 depth and
stencil are USER_RW_UNCACHE. The game's CDRAM blocks total 22,282,240 B —
20,971,520 B before the scene mips — against the 117,440,512 B CDRAM free at
startup, so the chains use 19.0% of it and leave 95,158,272 B. No cap, LOD bias
or dropped top level is needed for this level; one would only appear if a
scene's chains outgrew that headroom. The scene file (3.2 MB)
and the `.vtex` reads use the newlib heap only while loading; the vertex/index
vectors are freed after the copy. Texture chains are copied into their CDRAM
arena one level at a time and the `TextureData` is released.

## Shaders

`shaders/tex_v.cg` (vertex) and `shaders/tex_f.cg` (fragment) are the unlit
pass, used by the clear quad and the debug overlay. Characters use
`shaders/tex_char_v.cg` and `tex_char_f.cg`: the same 24-byte stream with the
packed world normal at offset 16, a per-vertex half-Lambert wrap of the
instance's probe light, and the level pass's Xbox PWL transfer. See "Character
light" in docs/NPC.md. `shaders/tex_lit_v.cg`
and `tex_lit_f.cg` are the level pass: the vertex program takes `aPosition`
(F32x3), `aTexcoord` (F16x2), `aLightmap` (F32x2) and `wvp` F32x4x4.
Upload repacks the irradiance UV into offsets 16/20 of the same 24-byte stream;
the unused packed normal is replaced. No scale stream remains. The fragment
samples diffuse and a pre-baked linear RGB9E5 irradiance atlas bilinearly,
multiplies and applies the existing Xbox PWL transfer. The surface remains
GAMMA_NONE. Neutral white irradiance serves unbound draws. The converter's
`--bake-irradiance` mode is required by this device pipeline; deploy the VSC,
its generated texture folder and both lit GXPs with the executable. See
[LIGHTING.md](LIGHTING.md) for the equation, chart isolation, measured pixel
error, memory cost and remaining BSP/SH/material-normal/tone limitations.
`tex_vc_v.cg` is the optional vertex-colour
variant; the converted level has no colour stream, so it is registered but not
drawn.

Compilation: `psp2cgc` is not installed on the build machine. The GXP images
are compiled offline, once, with the firmware's own Cg compiler
(`SceShaccCg`, SDK 3.0.0, shacc r13225) through VitaShaRK by the small Vita tool
in `shaders/tool/` (see `shaders/README.md`). The GXPs are packaged in the VPK
under `shaders/` and loaded from `app0:shaders` (fallback
`ux0:data/amr/shaders`). Start-up verifies each program with
`sceGxmProgramCheck`, logs its size and whether the fragment program uses
discard:

    render: shader tex_v      360 B, discard no
    render: shader tex_f      428 B, discard yes
    render: shader tex_lit_v  380 B, discard no
    render: shader tex_lit_f  960 B, discard yes
    render: shader tex_vc_v   384 B, discard no
    render: shader tex_char_v 652 B, discard no
    render: shader tex_char_f 828 B, discard yes

The fragment programs are patched into blend variants at start-up: blending
disabled (opaque and masked), source-alpha (translucent), `ONE/ONE` (additive)
and `DST_COLOR/ZERO` (modulate). The alpha test is inside the program, so
masked materials cut out in every variant.

Default uniforms are reserved per draw with
`sceGxmReserveVertexDefaultUniformBuffer` / `...Fragment...`; the WVP matrix and
the 4-float tints are written into those buffers. A persistent CPU uniform buffer
is not used (GXM's `sceGxmSet*UniformBuffer` is for shader uniform buffers, not
the default block).

## Textures

`.vtex` containers (docs/TEXTURES.md) are read by `read_vita_texture`. GXM
linear layout is used for the G8/L8 mask; **compressed DXT levels are uploaded
with `sceGxmTextureInitSwizzled`**,
because the console rejects `sceGxmTextureInitLinear` for DXT
(`0x805B0009 SCE_GXM_ERROR_UNSUPPORTED`, seen on the first console runs while
Vita3K accepted them). `src/core/gxm_swizzle.*` rearranges each DXT mip as
Morton/Z-order 4x4 blocks (the same layout Vita3K's
`resolve_z_order_compressed_image` and the GXT tools use); the host unit test
`test_gxm_swizzle` covers the permutation, the 4x4 block order, rectangular
512x128 and the round trip. Linear GXM layout has no twiddle pass and accepts
the 1024x512/512x128 sizes; swizzled layout requires power-of-two dimensions,
which every stored level satisfies. The irradiance scene references 57
textures:
56 unchanged diffuse pages (4,202,496 B) plus one 2048x1024 RGB9E5 atlas
(8,388,608 B), 12,591,104 B total. The native SE5M9M9M9_BGR format uses linear
layout and hardware decode before bilinear filtering. No shader decode is
needed. The old four coefficient DXT1 pages were 327,680 B; the removed scale
stream was 2,551,632 B. See LIGHTING.md for allocation-rounded memory deltas.

This swizzled DXT path has not been run on the console yet (another agent holds
it); Vita3K renders the swizzled uploads, but the hardware check is the next
step because Vita3K accepted the old linear DXT uploads too.

The scene textures upload their whole stored chain through the same
`scan_vita_texture_chain` / `upload_texture_chain` path as the character sets:
each DXT level swizzled on its own, levels 16 B apart, `mipCount` = stored
levels, min/mag linear and `MIP_FILTER_ENABLED` (trilinear). `run.cfg
scene_mips 0` (default 1) keeps the base levels and disables the mip filter, for
a one-slot A/B of the GPU time and the image. The irradiance atlas stays a base
level by format (`vita_texture_mip_capable`: DXT1/3/5, A8R8G8B8, B8G8R8A8 and
G8 only): it is a 2048x1024 chart pack whose 242 component rectangles each carry
a private one-texel gutter of their owner's scale (REPORT-BN), so any filtered
level would average across chart owners, and the converter stores a single
level anyway. Scene sets log
`render: scene texture chain <N> levels, <B> uploaded, <B> base, <B> containers,
<k> base-level` and `render: textures <n> loaded, <B> levels, <B> arena, <n>
missing, mip filter on|off`. For the irradiance scene that is 282 levels,
13,988,736 B uploaded against 12,591,104 B of base levels; the 57 files are
13,996,000 B. The arena block goes 12,845,056 → 14,155,776 B. The scene alone
(56 diffuse pages, no atlas) is 5,600,128 B against 4,202,496 B of base levels,
arena 4,456,448 → 5,767,168 B. `amr_vtex_chain` prints both sets' level/byte and
arena totals on the host from the same reader. The multi-level swizzled layout
still awaits a console or Vita3K check.

The character sets upload their whole stored chain: Alice's live tree mesh, the
outfit pieces and the NPC rows. `scan_vita_texture_chain` (src/core/texture.cpp)
reads a container's header and mip table without its payload, and
`Renderer::upload_texture_chain` swizzles each DXT level on its own, places the
levels one 16-byte boundary after another (the alignment `write_vita_texture`
pads level starts to), then creates the sampler with `mipCount = levels` and
`SCE_GXM_TEXTURE_MIP_FILTER_ENABLED` (`..._DISABLED` when a container carries a
single level). A level that is not a power of two in its block counts truncates
the chain to the levels that are. Each set logs
`render: <set> texture chain <N> levels, <B> uploaded, <B> base, <B> containers`.
For the bedroom NPC set that is 42 levels: 916,992 B uploaded against 688,128 B
of base levels, the eight `.vtex` files being 918,048 B (their 993 B headers and
63 B of level-start padding are not uploaded). Alice's tree mesh is 742,528 B
of chain (17 levels, 557,056 B base) and the outfit pieces 440,832 B (12 levels,
331,776 B base, the hair map carrying a single level). `amr_vtex_chain` prints
the same totals on the host from the same reader. The chain upload has not run
on the console or in Vita3K yet; the multi-level swizzled layout is written to
GXM's rule (levels contiguous, 16 B apart, base level first) and needs that
hardware check.

## Camera

World is UE3: X forward, Y right, Z up, 1 unit = 1 cm. `Camera` starts at
`PlayerStart_0` from the level: location (36633, 2159, 116785.54), rotation
(pitch 0, yaw -18944, roll 0). Rotators convert with
`radians = rotator * pi / 32768` (65536 per turn). Yaw turns about +Z, pitch
about the horizontal right axis; roll is ignored (the level's start has none).

Input: left stick moves forward/strafe, right stick looks (yaw/pitch), L1/R1
move down/up. Speed 800 UE units/s, 2.4 rad/s look at full deflection, 18%
dead zone. Movement is free-fly: forward includes pitch, strafe stays
horizontal, up is world +Z.

Basis: `forward = (cos yaw cos pitch, sin yaw cos pitch, sin pitch)`,
`right = normalize(cross(world_up, forward))`, `up = cross(forward, right)`.
This is a right-handed camera basis over the UE world axes. The view matrix is
the transpose of the usual column-vector view matrix because points are row
vectors: `clip = world * view * projection`.

Clip space: GXM uses OpenGL-style NDC (`x,y` in [-1,1], `z` in [-1,1]); the
projection is the GL perspective, `fov_y = 60 deg`, near 16, far 20000 UE units.
This was checked on the host: a point 1000 units ahead maps to NDC (0,0,0.9696,
w=1000), 100 units right maps to x=0.0981, 100 units up to y=0.1732.

## Draw list

Each `.vsc` draw is one `sceGxmDraw` with a 16-bit index range and a vertex
stream based at `first_vertex`. The whole 2.55 MB vertex blob and 0.65 MB index
blob are uploaded once. The level is drawn in one lit pass per material: the
fragment program samples the diffuse texture and the cooked lightmap at the
baked second UV, then multiplies. Draws without a lightmap bind the white texel.
Opaque and masked draws write depth; translucent, additive and modulate draws
run after them, sorted back to front by draw centroid distance, with depth
write off. Material state:

* two-sided flag: cull none; single-sided: `CULL_CCW` (the converter's triangle
  order is clockwise seen from the normal side, so CCW culling drops back faces);
* masked: alpha test in the fragment program;
* translucent: source-alpha blend, depth write disabled;
* additive: `ONE/ONE` blend with a 0.12 tint (the window rain shafts);
* modulate: `DST_COLOR/ZERO` blend;
* `texture_index < 0`: 8x8 white texture with tint 0.18 (the two remaining
  unresolved materials without a texture are skipped at conversion).

Draws are sorted by texture in the file, so texture changes are minimal. The
clear pass is a full-screen quad with the unlit shader pair, white texture and
the sky tint, drawn with depth test ALWAYS and depth write enabled at z=1; it
also initialises the depth buffer to 1.0.

## Frame loop

`sceGxmInitialize` uses double buffering and two display sync objects, a 960x544
`A8B8G8R8` linear color surface per buffer and the tiled depth surface above.
Each frame: wait for the previous display (`sceGxmDisplayQueueFinish`), begin the
scene, draw the clear/scene/overlay, end, queue the display entry, wait for
vblank in the display callback. The debug overlay uses a generated 128x32
5x7 font atlas and an orthographic WVP; it is submitted every frame, but it did
not appear in the Vita3K window capture (see Limits), so the frame times below
come from `amr.log`:

    scene frame 60 16.2 ms (interval 16.7 ms, 59.9 fps)
    ...
    scene frames 300 in 4.99 s, frame ms min 5.89 median 16.29 p99 24.96
      max 25.18, 60.1 fps

## Visual check

Vita3K run `20261114-scene` (window captures
`../amr-data/vita3k-runs/20261114-scene/start_0.png` and `moved_0.png`): the
camera stands at PlayerStart_0 looking down the orphanage hallway. The floor is
wide dark wooden planks with visible plank seams, lit flat by the unlit shader.
On the left a panelled door with a carved frame and a stone pillar; the near
wall is stained plaster/wallpaper with large damp patches. On the right the
wall carries paintings and a bed/bench silhouette; the far wall is pale plaster
with vertical damp streaks. Two long white streaks run across the floor toward
the lower right; they are the unresolved light-beam/unknown-material geometry
(the scene converter draws those sections with the default material), not a
z-buffer error. The scene ends at the open side of the loaded two-package
hallway, as in the scene preview.

Camera check: holding W (the left stick's forward axis in the isolated Vita3K
config) for 2 s moved the camera 16 m forward; `moved_0.png` shows the camera
outside the hallway, looking at the end of the box, which also shows where the
streamed next room would attach. The log's per-frame positions show y falling
from 2,159 to below 1,000 over the same interval.

Headless check in the same build: `run.cfg` without `mode`, 900 ticks, 3,808
steps per tick, 0 script errors, pawn final location (36470.95, 1512.07,
116782.99), rotation (0, -18944, 0); the Vita3K log matches the previous
Vita build's figures. The host `amr_world`/`amr_run` baselines and 174 unit
cases pass.

## Game mode

Status: `mode=game` runs the scenario's world, draws the level and Alice with
GXM, follows her with a collision-checked third-person camera and logs a
per-frame timing split. It has been run in Vita3K only; the figures below are
emulator figures, not console measurements.

### Run file and loop

    mode game
    autopilot 1              # optional: fixed-step replay, no pad
    ticks 900
    input forward:30-150     # or: route chapter1_first_event
    every 30
    dt 0.0333333

`main.cpp` hands `mode=game` to `vita/game_app.{h,cpp}`. The app loads the
level scene, starts the renderer, loads Alice's files, then calls the same
`run_scenario` the headless run uses. `ScenarioOptions::frames` (two callbacks
around `World::tick`) is the only addition to `scenario.*`: `begin` replaces
the frame's delta time and writes the pad axes, `end` reads the measured tick
time and draws. The world startup, the script, Kismet, streaming, the pawn
physics and the summary lines are the headless ones.

Live input: left stick up/down is `aBaseY` (forward = -Y), left/right `aStrafe`
(right = +X), right stick left/right `aTurn` (right = +), right stick up/down
`aLookUp` (up = +; the script's `LookUpScale=-250` applies the sign). The dead
zone is 18% of 0..255, the scene camera's value; the remainder is rescaled so
full deflection is 1. START stops a live run. Without `autopilot` the loop uses
the measured frame time clamped to 0.0005..0.1 s (`kMinFrameDt`/`kMaxFrameDt`;
the scene loop's 0.1 s upper bound); `autopilot` uses `dt` from the run file and
the `input`/`route` schedule, so the tick sequence is the headless one.

### Alice: assets, pose, draw

Data is staged in `ux0:data/amr/alice/`: `alice.vsk`, `alice_idle.van`,
`alice_run.van`, `alice_walk.van`, and `textures/{AliceW_Skin_DM,
AliceW_Eye_DM, AliceW_Cloth_DM}.vtex` (docs/SKELETAL.md has the formats). The
three textures are not written by `amr_textures` (it only converts the level
packages); `amr_alice_assets` reads the `AliceGame` texture objects and writes
them, 557,056 B of base levels (1024 and 2048 DXT5 -> 512, 256 DXT1; cap 512).
Staging for a console or Vita3K copy:

    ./build/host-y/amr_alice_assets          # ../amr-data/vita-skel/textures
    mkdir -p ux0:data/amr/alice/textures
    cp ../amr-data/vita-skel/alice*.vsk ../amr-data/vita-skel/alice*.van ux0:data/amr/alice/
    cp ../amr-data/vita-skel/textures/*.vtex ux0:data/amr/alice/textures/

Pose source, in order:

1. **The AnimTree in the world** (the active path): after the world tick,
   `animtree_runtime(world, Pawn.Mesh)->skinned_vertices()` returns SK_AliceW's
   4,757 component-space vertices at 104 bones for the tree's current blend
   (idle/walk/run slots selected by the game's own script). The final route run
   used this for 900/900 frames. The lean/sequence state, blending and slot
   selection are the AnimTree agent's (docs/SKELETAL.md, `src/core/animtree.*`).
2. **The `.van` fallback**, used only when the component or runtime is missing
   or the pose call fails (logged once): `AliceW_Idle` when the pawn's speed is
   <= 20 uu/s, `AliceW_Run` above it; the clip's baked root translation on
   `Bip01`'s +Y axis is replaced by the bind value so the pawn's world location
   supplies the movement, and playback is scaled by speed/340 (0.5..2.0). The
   final runs used 0 fallback frames.

Skinning and upload are on the CPU: the AnimTree pose is transformed by the
actor matrix (origin at `Location - CollisionHeight` because
`bTranslateMeshByCollisionHeight` is set, yaw = pawn yaw - 90 degrees; the
cooked mesh's `RotOrigin` is (0,-16384,0), which confirms the -90) and written
into a GXM-visible 4,757 x 24 B RW-uncached buffer (114,168 B); the 23,727
uint16 indices (47,454 B) are static. The four sections are drawn with the
`tex_char_v`/`tex_char_f` pair, cull none, alpha test for the three masked
materials, source-alpha blending for `AliceW_FakeEyeShadow`. Her light comes
from the baked-irradiance probe grid sampled around her skinned bounds every
frame; her normals are re-derived from the pose every 8th frame (docs/NPC.md). Cost in the final run: skinning (AnimTree pose + transform +
upload) 3.42 / 3.56 / 4.27 ms min/median/p99. No GPU skinning: 104 bone
matrices would not fit the default uniform block, and a palette texture was not
needed.

### Outfit: skirt, bow and ribbon

`alice.vsk` is only the `Mesh` component (`SK_AliceW`). The pawn's other cloth
components are separate meshes with their own skeletons and AnimTrees
(`AliceSkirt`/`AliceW_Skirt`, `AliceBow`/`AliceW_Bow`,
`AliceRibbon`/`AliceW_Ribbon`; `AliceEar` has no mesh and the hair
`Template=None`). `amr_skel` also writes `alice_skirt.vsk` (37 bones, 449
vertices, 734 triangles), `alice_bow.vsk` (16/248/368) and `alice_ribbon.vsk`
(19/342/546) plus their material textures (`AliceW_Skirt_DMA`, shared
`AliceW_Cloth_DM`). The meshes are authored in the body's bind space (skirt
z 44.5..108.5, bow 101..116, ribbon 70..115), so the game loop binds every
outfit bone to the nearest body bone in the bind pose and skins it with the
body's live `component_bones()` pose:
`palette = actor * body_anim * inverse(body_bind)`. No cloth simulation is run;
the skirt follows the pelvis/legs rigidly. The three pieces are uploaded as
three extra 24-byte vertex streams (1,039 vertices, 4,944 indices) in one
`amr_alice_parts` block and drawn with the lit character shader, with the body's
probe light. The apron is
the `AliceW_Cloth_DM` section of `SK_AliceW`, not a separate mesh.

### Placed skeletal actors (NPCs)

The level's `SkeletalMeshActorMAT` actors (the orphanage children) live in
streamed packages with no BSP or static mesh collections, so the .vsc bake
cannot carry them. `src/vita/npc_file.cpp` reads `ux0:data/amr/vita-npc/
npc.manifest` (produced by `amr_npc --convert`, docs/NPC.md), the game loop
loads the named `VSK1`/`VAN1` files, resolves each row's actor by path, and
skins it every frame with `alice_actor_matrix_scaled(live Location,
Rotation.yaw, DrawScale)` into one 24-byte vertex stream per row. Two extra
memblocks hold them: `amr_npc` (idx + dynamic vertices, user RW) and
`amr_npc_tex` (their diffuse mip chains, CDRAM). For the bedroom set that is 24
draws, 18,537 vertices, 106,002 B of indices and 916,992 B of CDRAM mip chains
(918,048 B of `.vtex` containers; the headers and level-start padding are not
uploaded),
drawn independently of Alice's visibility and skipped when the row's streaming
level is invisible. Each row's light and normals are taken once, on the first
frame it is drawn, from the baked-irradiance probes (docs/NPC.md).

### Camera

The camera uses the game's own values where an object exposes them: the live
`AlicePawn` (`BaseEyeHeight` 50, `ViewPitchMin/Max` -5488/10977) and
`AlicePlayerCamera` (`DefaultFOV` 70 horizontal, `ClosestCameraThreshold` 20).
The preset `GameFramework.GameThirdPersonCameraMode_Default` is a CDO, not an
actor, so its measured `ViewOffset.OffsetMid` (-160, 48, 16) is a constant:
160 UE units behind, 48 right and 16 above the eye pivot, in camera space. The
pivot is the pawn location plus `BaseEyeHeight`; the view direction is the
controller's yaw/pitch (right stick), clamped to the pawn's view limits. FOV is
converted to GXM's vertical angle (`2*atan(tan(70/2)/aspect)` = 43.6 degrees at
960x544); near 16, far 20000.

The boom is traced with `line_trace` from the pivot to the desired point against
`movement_collision_for(pivot)` (the world the pawn walks on; the trace world
holds streamed sublevels whose furniture overlaps the hallway and produced
phantom hits inside the pawn). A hit pulls the camera to `time - 0.03`; the
`ClosestCameraThreshold` is then a minimum distance. The final route run had 0
pulls; the `forward:30-150` run pulls to 0.27 m (233/300 frames) once Alice
stands in the doorway at the end wall, so the last frames are a close
over-the-shoulder view (the `game_wall_close_0.png` capture). That is the
expected behaviour for a boom with a wall 25 cm behind the eye, not a z-buffer
error.

### Frame timing

Every frame the app measures `World::tick` (script, Kismet, streaming, pawn),
the pose/skin/upload step, `sceGxmDisplayQueueFinish` + `sceGxmFinish` (GPU
wait) and the scene submit (`draw_frame`, GXM recording + display-queue add).
Every 300 frames it logs the window's min/median/p99 for each, plus the whole
frame; the final line repeats them over the run:

    game frames 1..300: tick ms 1.02/3.22/3.96 skin 3.78/3.81/3.90
      submit 0.99/9.57/17.86 gpu wait 0.00/0.01/0.01
      frame 8.35/16.66/24.91 (min/median/p99), 60.0 fps

The submit figure includes the vsync-paced display queue: Vita3K reports a
16.66 ms median frame (60 fps) with a 3.2 ms tick, 3.8 ms skin and 108,887 level
triangles + 7,909 character triangles. The lit pass is one draw per material
(68 level draws) plus 4 body sections and 3 outfit sections, so 75 draw calls
per frame. The 30 fps target is met with about half the frame free; this is not
a console figure.

### Reproducible run and checks

`tools/vita3k_run.py build/vita/amr_vita.vpk` with the route run file in
`amr-data/vita-stage/data/amr/run.cfg` (Vita3K run `20261114T104636`, 22.2 s):

* 900 frames, 60.0 fps median frame, tick 1.02/3.22/3.96 ms, skin
  3.78/3.81/3.90 ms, submit 0.99/9.57/17.86 ms, GPU wait 0.00/0.01/0.01 ms.
* Alice pose source animtree 900/900; 3 outfit pieces (1,039 vertices); 0
  camera pulls; 0 pad errors.
* final pawn loc (35798.38, 1584.69, 116783.00), rot (0, -18944, 0); the host
  `amr_world --route chapter1_first_event --ticks 80` reports the same.
* Kismet: 1 touch firing, 22 event activations, 43 op activations; 0 script
  error groups.

`forward:30-150` with `autopilot 1` and `dt 0.0333333` (Vita3K run
`20261114T090422`, 300 ticks; run `20261114T084834`, 900 ticks): final
(36470.95, 1512.07, 116782.99), rot (0, -18944, 0), identical to the host
`amr_world` with the same input and step; 3,808 steps per tick, 0 script
errors. The 900-tick headless Vita3K run in the same build is unchanged
(3,808 steps per tick, same final point). Host `amr_unit_tests`: 190 cases,
0 failed; `amr_run` two runs identical.

### Screenshots

Window captures with `screencapture -l<window>` at 960x544 (window scaled by
the emulator); `../amr-data/vita3k-runs/ad-final/` holds the before/after pair:

* `game_hall_before.png`: the pre-lightmap follow-camera frame from
  `20261114T090422` (`game_hall_0.png`): flat unlit planks and plaster, two
  opaque white light-beam streaks across the floor.
* `game_hall_after.png`: the same hallway with the cooked lightmaps. The
  wallpaper and plaster are now lit warm on the left and fall into blue-grey
  shadow on the right, the floor planks keep their grain under the lightmap, the
  door frame and pillar read as lit stone, and the two thick opaque beam streaks
  are gone. One thin bright window-glass/shaft edge remains across the far
  table; it is a translucent/additive edge, not the old opaque beam sheet.
  Alice stands at the lower centre with the full outfit: black bob, blue puffed
  sleeves, white apron, blue skirt, and the white back bow with the skull.
* `game_alice_after.png`: the same frame; the skirt reaches the thighs, the
  back bow and skull are visible and the apron falls to the hem. The cloth is
  rigidly attached to the body, not simulated.
* `forward_300_60fps.log`: the 300-frame forward run measured 60.0 fps,
  tick 5.59/6.18/8.32 ms, skin 3.77/3.82/4.26 ms, submit 0.37/6.56/20.27 ms,
  frame 10.06/16.68/33.28 ms (min/median/p99).
* `forward_300_30fps.log`: the final combined build (with the audio agent's
  48 kHz output thread) measured 30.3 fps and 33.05 ms median on the same
  forward input; the tick/skin windows rose to 10.5/11.1 ms under that thread.
  The renderer submit stayed at 0.47/10.29/20.34 ms. The 16.68 ms figure above
  is the renderer/feature run; neither is a console measurement.

## Limits

* Static mesh lightmaps are applied (242 of 249 components, 59 of 68 draws); the
  BSP stays unlit because its per-surface atlas rectangle is not recovered. The
  `DirectionalMaxComponent` channel is carried but not sampled; the pass uses
  the normalized light colour only. No fog.
* Scene textures: base mip only; linear (non-swizzled) textures; no MSAA.
  Character and NPC textures upload their stored chain with the mip filter on,
  which no console run has exercised yet.
* The debug overlay is drawn but was not visible in the Vita3K window capture;
  frame times are logged instead.
* Translucent, additive and modulate draws are sorted back to front by centroid;
  very large coplanar surfaces can still order incorrectly.
* Game mode's follow camera is the preset's close over-the-shoulder boom: at
  160 units the 1.62 m character does not fit the 43.6 degree vertical frame, so
  the view shows head-to-hips and the lower body is cropped. There is no
  shoulder switch or camera fade when the boom is pulled in.
* Alice has no shadow and no per-pixel dynamic lighting: her light is one probe
  ambient plus one dominant direction with a per-vertex wrap term. Her textures
  and the NPCs' now sample their stored mip chains, but no console run has shown
  the filter change, and the cloth pieces are rigidly attached to the nearest body
  bone rather than simulated. The long hair strands are still
  absent (`AliceHairComponent.Template=None` at cook).
* The camera trace uses the pawn's walking collision world, not every streamed
  sublevel: streamed furniture overlaps the hallway and put phantom walls inside
  the pawn in the trace world.
* The `.van` fallback selects only `AliceW_Idle` and `AliceW_Run` by speed; it
  does not blend, and its baked root motion is discarded. It was not used in the
  recorded runs (the AnimTree was available).
* No console run: CDRAM/heap figures and frame times are Vita3K only.

## Bounded door synchronization (version 3 scene)

`Renderer::synchronize_scene(World&, const StreamingState*)` refreshes the
Doctor_Ins door's binding states independently of VM tick cadence. Call it after
world/streaming changes and before every `draw_frame`, including render-only
frames. Bound draws start hidden until synchronized. Both opaque and blended
passes apply the delta matrix; blended sorting uses the moved centroid. Static
passes, texture filters and cooked lightmap UVs retain their existing behavior.
Baked lighting follows the door and is not recomputed when it moves.

The coordinator integrated the game loop call and CMake sources in 19e9590;
`../HOOK-AN.patch` is now a historical handoff artifact. The renderer, scene
reader and binding compile with VitaSDK. The original binding implementation
used host tests; no end-to-end hardware door behavior is accepted.
See SCENE.md for the exact identity, supported transform constraints and tests.

## Checkpoint renderer differential audit

The 2026-11-14 hardware image is **not** a match for the older PlayerStart
hallway captures: its run file explicitly says `start checkpoint`, `dt 1/30`,
`forward:30-150`; the older reference used PlayerStart and decimal dt. Host
`amr_pose_replay` reproduces the hardware final pawn
(35832.86,1584.69,116783.00) and camera (35918.3,1728.2,116849.0), both with
Pubs present and with `--omit-pubs`. That is pose evidence, not a GPU image match.
The wall-close PlayerStart captures cannot establish whether checkpoint geometry
is legitimately occluding the view. The `during-65` capture has no frame ID.

Confirmed submission defects are corrected: Alice/outfit and overlay explicitly
bind `tex_v` before reserving vertex uniforms; each vertex shader uses its own
reflected WVP parameter; fragment programs are selected before tint reservation.
The overlay orthographic translation now occupies the row-vector matrix's final
row. The level's static and bound-draw transforms, depth/cull/projection settings,
swizzled uploads, lightmap filtering and per-frame scene synchronization remain.

Both fragment shaders now reflect `uAlphaCutoff`: 0.5 only for masked materials
and font, -1 for opaque/translucent/additive/modulate draws. Opaque diffuse alpha
is not an opacity mask. In the exact v3 fixture, opaque `IntSmallProps_DM` has
252548/262144 texels below 0.5; the previous shader incorrectly discarded them.
This is a concrete material defect, not proof that every black region in the
hardware capture has that cause. The regenerated fragment programs must travel
with the binary (456/568 bytes); stale shaders fail parameter validation.

Run `python3 tools/run_render_trace.py --build build/host-aq` for actual
submission-method command tracing against stub GXM sinks (VitaSDK headers,
macOS clang). It checks program pairings, uniform ownership/order, sampler audit
boundaries, material cutoff, static/blended/body/outfit draws, overlay absence of
character state, row-vector ortho, and translated camera near/far endpoints.
This is not GPU emulation. The regular host CMake build supplies
`amr_scene_diagnose scene.vsc texture-dir` (per-draw layout/material and decoded
alpha audit), and `amr_pose_replay packages [--omit-pubs] [--start checkpoint]`.
Those targets were integrated in 3862e51; `HOOK-AQ.patch` is historical.

For a coordinator-authorized hardware differential capture only, create an empty
`ux0:data/amr/render-audit` marker. Renderer frames 0..179 use normal samplers,
180..239 bind a white lightmap with unit tint, 240..299 additionally bind white
diffuse, 300 onward return to normal. Shaders, alpha policy, culling, depth,
geometry, camera and character are unchanged across these phases. No marker
means normal rendering throughout. Frame IDs appear in the overlay; camera/pose
is logged each 30 frames. A 360-frame checkpoint run with forward:30-150 settles
before these phases; capture f200, f260 and f320 and verify identical pose fields.
Differences isolate lightmap contribution then diffuse/alpha sampling; geometry
still absent with white samplers points to occlusion/layout/culling/projection
rather than missing texture payload. This diagnostic does not implement full
UE3 materials or identify every blended diagonal edge. Preserve/remove the
marker during coordinator restoration. No console was accessed for this change.

## Persistent static-scene audit (CF, host only until coordinator capture)

Game-mode `run.cfg` accepts `render_audit normal|diffuse|light|white` (normal
by default), `scene_cull 0|1` (1), `scene_cull_flip 0|1` (0) and
`scene_mips 0|1` (1). They log at
startup and affect both opaque/masked and blended level draws, including the
bound door. Characters retain their own policy. `scene_mips 0` is the base-level
control for the same slot: scene-only allocations and upload bytes fall back,
the mip filter turns off, and the character/NPC chains keep theirs. Light
substitutes white diffuse
with SRGB decode disabled; diffuse substitutes white irradiance and selects the
existing raw-audit shader path. White substitutes both. Alpha masking therefore
uses the substitute diffuse alpha in light/white, deliberately exposing coverage.
The existing timed render-audit marker still applies; remove it for these arms.
Use `grade_mode off` to keep the post grade from obscuring the white controls.
Default static culling rejects GXM CW, established by att14. Flip selects CCW;
cull0 overrides flip. The converter reverses index order for negative-determinant
instance transforms (including Scale3D and actor DrawScale3D). BSP fans are
reversed to match cooked static face order. Two-sided
materials retain cull NONE and their existing batch keys. Reconvert the VSC
with this runtime; the old VSC has unnormalized mirrored instances. Alice,
outfits and NPCs already use cull NONE and were unaffected by the scene inversion.

`amr_meshes --render-cull none|positive|negative` rejects triangles by signed
projected area in the host's Y-down screen coordinates, respecting two-sided
materials. These names deliberately do not assume the hardware winding
convention. Default none preserves the previous both-winding host preview.
`--render-owners` writes a PPM sidecar: RGB as a 24-bit big-endian integer,
minus one, is the last contributing batched draw (background -1). Blended
ownership is the last contributor, not a claim of exclusive pixel ownership.
The `.indices.ppm` sidecar uses the same encoding for the triangle's batched
first index; the audit CSV maps that index back to its exact source draw/chart.
`amr_scene_draw_audit scene.vsc textures` validates all texture decodes and maps
source draws to real upload batches, chart UV bounds and batch index ranges.
It verifies concatenated position/diffuse bytes and complete vertex consumption;
texture means describe whole base levels, not an assertion of nonblack charts.
The existing pixel probe provides actual filtered chart samples. Its batched
lightmap index names the batch representative; use the index ranges to recover
the source chart, since other merged draws retain their own mapped UVs.

Reproduce the four BK views, matched f799 and every 150th route frame with
`python3 tools/cf_render_audit.py --data /absolute/amr-data --output
/absolute/amr-data/cf-proof-TIMESTAMP --build /absolute/private/build/host`.
The tool writes only to its private output; it regenerates the scene with normalized mirrored and BSP winding and reports every visible batch with max-RGB >=32 becoming <16 under each
winding arm. The batch candidate lists are conservative; `source_draw_pixels` uses the exact
triangle index sidecar to attribute each qualifying pixel to a source draw. This is a
static host model: no character occlusion, live door synchronization, GXM
texture fetch or hardware raster rounding. No complete list of hardware-black
surfaces can be certified without new hardware captures.

### Presentation controls and CS/DC host contract

`run.cfg`: `vsync 0|1` (default 1), `display_buffers 2|3` (default 3), in
both game and scene modes. Invalid values retain the default/current value.
Three 960x544 ABGR buffers rotate 1,2,0 with distinct old/new display sync
objects; maxQueuedSwaps is buffers minus one. Only the scene writing the
physical display target binds its fragment sync (the final upscale/UI scene
when render_scale/post uses two scenes). This makes GXM wait for the target's
scanout ownership before writing it. Offscreen scene targets have no display sync.
The GPU finish remains for existing single-buffer dynamic streams.
`present_sync queue|gpu` selects the wait placement: `queue` (default) restores
the pre-CS DisplayQueueFinish-before-Finish retirement; `gpu` reproduces CS's
asynchronous display queue and Finish-only wait. Both retain the final-scene
fragment sync, distinct old/new objects, and the corrected callback below.
Thus the queue arm restores the earlier CPU wait policy without restoring the
unsafe missing display-target sync. A drained queue leaves the rotated back
buffer distinct from the current scanout. Shutdown always drains before freeing.

The callback requests NEXTFRAME and uses WaitSetFrameBuf, whose wait is relative
to that framebuffer update; NEXTFRAME itself is asynchronous. `vsync 0` requests
IMMEDIATE with no vblank wait. In att18 **all 900** SetFrameBuf calls in each
vsync0 arm return `0x80290006`; those arms are failed presentation controls,
not proof of successful vsync-off scanout or tearing behaviour.
The callback writes a bounded SPSC timing ring, without allocation or file I/O.
`present_log deferred|immediate|summary` controls main-thread consumption:
`deferred` preallocates 4096 records (128 KiB) before the frame loop
and writes them at shutdown, after the game/scene cost and run-duration counters.
It never allocates or flushes during collection. `summary` (default) keeps just counts,
errors and interval bins; `immediate` reproduces CS's per-frame flush cost for
the diagnostic arm. Invalid values retain the current setting in both modes.
`render present` includes frame, buffer,
vcount, delta, valid (first delta is invalid), vsync and set/wait return codes.
The final `render present dropped` must be zero; reject an arm with lost rows or
nonzero display return codes. Delta counts observed vblanks between callbacks,
not GPU duration or sub-vblank hardware latch timestamps. Overflow of either
the callback ring or deferred storage counts in `render present dropped`; the
summary still counts consumed events after deferred storage fills. Uncapped runs
longer than 4096 frames should use summary mode unless truncated rows are wanted.
`display_queue_finish` is timed in queue mode, zero by construction in gpu mode.
Shutdown's `render wait accounting` separates total observer collection and
present collection cost (including synchronous output only in immediate mode).
`tools/present_histogram.py LOG --first 301 --last 900` reports interval and
presents-per-vblank histograms including empty vblanks within that window.
The first/last histogram bins cover partial vblanks. Compare all four arms with
identical route, grade, scale and data. Deferred preserves the old row format
and histogram tool; summary mode deliberately has no individual frame rows.

The `frame` interval is the end hook's wall time plus tick duration; it excludes
pacing sleep and scenario bit/pose logging between tick and end. `gpu wait`
times wait_previous_frame **plus** timing collection, including present output.
`gxm_finish` times only Finish; observer collection and present output follow it.
CS changed the contents of `gpu wait`, not the frame/tick timer boundaries.
Att17/18 fixed have nearly identical observed fragment latency (26.44/26.45 ms),
but wait medians 0.02/7.86 and Finish medians 0.00/2.30 ms. The roughly 5.5 ms
gap within att18 is consistent with present logging (900 extra file/stdout
flushes); percentile differences are not paired per-frame measurements. In the
valid vsync1/two-buffer arm Finish is 0.01 ms, wait 5.83 ms, submit 4.40 ms:
queue pressure relocates a wait into AddEntry, and cannot explain the whole gap.
Tick-phase wall times are 31.7625/32.3066 s (28.34/27.86 actual fps); the
54.32/54.96 s game durations include scenario startup. The logged 55.9/38.8 fps
figures invert the median measured work interval, not sustained throughput.
The <=18 ms work-median target and tear-free hardware acceptance require console
A/B; host tests cannot establish the exact logging/observer/sync cost split.

Host command trace checks direct/scaled display sync, delayed callback ownership,
rotation, both retirement modes, callback ordering, and 900 deferred records with
a simulated slow log sink. It cannot establish hardware tearing removal or rate.
The third colour buffer is 2,088,960 payload bytes, rounded to 2,097,152 CDRAM
bytes by the 256 KiB allocator (2 MiB); no extra depth target is needed.
## BSP surfaces sample the cooked lightmap (CV, host only)

The converter gives every BSP node draw its cooked lightmap. Two cooked
structures supply it, both read from the package, not from a guessed formula:

* `UModelComponent` elements (one per material in a BSP zone) are an inline
  `FLightMap2D` followed by the component/material refs and the node indices it
  lights. The element carries both coefficient page textures, both
  `ScaleVectors` and the `CoordinateScale`/`CoordinateBias` that place the
  element's group inside the packed page. `read_model_component_lightmaps`
  decodes them; this level has 142 node bindings in 5 components.
* The `FVert` vertex pool (16 bytes: `pVertex`, `iSide`, `ShadowTexCoord`) keeps
  the vertex's lightmap group coordinate. Lightmass writes that coordinate in
  place of a shadow map coordinate (this cook ships no shadow-map textures), so
  the page UV is `stored_uv * CoordinateScale + CoordinateBias`, exactly like a
  mesh component's `uv2`. `FVert`'s stride is 8 when the coordinate is absent.

The converter groups one scene lightmap entry per (binding, BSP surface): a
surface is one rectangle inside the element's group, and the page rectangle of
each recovered surface aligns with the chart it occupies in
`NormalizedAverageColor0_2`. The surfaces then run through the ordinary chart ->
bake -> RGB9E5 atlas path, so nothing in the device path changes.

`unlit draws:` now reports no BSP source:

    unlit draws: 4 sources, 462 triangles bind the white irradiance
      unlit mesh Books_Mat_INST                              52 tris
      ...

The four remaining sources are unbound static-mesh components, not BSP. Batching
is unchanged: the 333 scene draw entries still submit 78 batches (the BSP
surfaces' own chart identities are already implied by their lightmap entry).
The checkpoint corridor's near floor drops from 45.8 to 19.7 mean max-RGB (the
original Mac frame is 14.5) and the near/mid floor profile stops stepping.
Reported numbers and the sheets: REPORT-CV.md,
`amr-data/cv-proof-20261115T190149/`.
