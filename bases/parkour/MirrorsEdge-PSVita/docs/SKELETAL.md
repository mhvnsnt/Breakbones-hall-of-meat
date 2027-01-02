# Alice's skeleton, mesh and animation

Status: host implementation (`src/core/skelmesh.{h,cpp}`, `src/core/anim.{h,cpp}`,
`src/host/amr_skel.cpp`, tests in `tests/unit/test_anim.cpp`). Data: the Xbox 360
cook of *Alice: Madness Returns* (package version 690, engine 6759, licensee 0).
The Vita renderer consumes the `VSK1`/`VAN1` files described below; it does not
link the UE3 readers. The level's own skeletal actors use the same files and
the same CPU skinning (`docs/NPC.md`).

## Inventory

The first level's `AliceGameInfo` spawns `AliceGame.AlicePawn` at `PlayerStart_0`
(`amr_world` reports one `AlicePawn`). The mesh is the CDO's
`AlicePawnSkeletalMeshComponent`; no placed actor or archetype overrides it.

| Object | Value |
|---|---|
| Mesh | `CH_Alice_Graphic.AliceW.SK_AliceW` (169,625 B export) |
| AnimTree | `CH_Alice.Alice_AnimTree` |
| AnimSets (component order) | `CH_Alice.AS_AliceL_Movement_MB`, `CH_Alice.AS_AliceW_Movement_MB`, `CH_Alice.AS_AliceW_Combat_MB` |
| Materials | `AliceW_Skin_ATX_Mat_INST_TV`, `AliceW_Eye_XXX_Mat_INST_TV`, `AliceW_Cloth_ALX_Mat_INST_TV`, `AliceW_FakeEyeShadow` |
| Diffuse textures | `AliceW_Skin_DM`, `AliceW_Eye_DM`, `AliceW_Cloth_DM` (parameters named `DiffuseMap`) |
| Physics asset | `CH_Alice_Graphic.PhysicsAsset.Alice_Physics` (not decoded) |

The `MaterialInstanceTimeVarying` class is not one of the engine's material
classes, but each of the three instances names a `MaterialInstanceConstant`
parent and the existing `resolve_material()` follows it. Skin, eyes and cloth
are masked; `AliceW_FakeEyeShadow` is translucent and has no texture expression
(it draws untextured). `BlendMode` is 1 on the first three and 2 on the shadow.

The mesh has 104 bones, 4,757 vertices, 23,727 indices (7,909 triangles), four
sections and four materials. Bounds origin `(0, 1.80, 117.96)`, sphere radius
147.61, box extent `(24.17, 126.32, 195.78)`; skeletal depth 13. Every vertex
has at most four influences (1, 2 or 4 in this mesh); positions are the Xbox 360
packed format and UVs are half floats. The four sections are
`(material, first index, triangles)`: `(1, 0, 334)`, `(0, 1002, 4311)`,
`(2, 13935, 3238)`, `(3, 23649, 26)`.

The skeleton, mesh vertex streams and animation keys are all in the game's own
units and axes (X forward, Y right, Z up, left-handed); the preview files keep
UE units and note the axis order. Alice's bind pose faces +Y, so the preview's
"front" camera looks from +Y.

### AnimSet inventory

All three sets carry the same 104 bone names as the mesh. The small-Alice set
orders them exactly like the mesh (104/104 positional); the adult movement and
combat sets order the 34 face bones differently (70/104 positional, 104/104 by
name), so the converter and the Vita writer map tracks by name. Sequence counts
and sizes:

| AnimSet | Sequences | Additive | Compressed stream | Decoded keys |
|---|---:|---:|---:|---:|
| `AS_AliceL_Movement_MB` | 20 | 0 | 1,557,228 B | 1,527,588 B |
| `AS_AliceW_Movement_MB` | 55 | 0 | 3,129,036 B | 3,054,708 B |
| `AS_AliceW_Combat_MB` | 210 | 24 | 3,985,944 B | 3,785,928 B |
| total | 285 | 24 | 8,672,208 B | 8,368,224 B |

The movement set supplies the ground states: `AliceW_Idle` (151 frames,
5.033 s, 142,632 B), `AliceW_Walk` (33 frames, 1.100 s, 31,032 B) and
`AliceW_Run` (23 frames, 0.767 s, 25,680 B), plus six `AliceW_Idle_Random_*`
sequences (141–338 frames). The small-Alice set has `AliceL_Idle`,
`AliceL_Walk`, `AliceL_Run` and the jump/slide/turn variants. The combat set has
weapon and attack sequences (24 are additive). All 285 decode with 0 failures.

## Formats

### Skeletal mesh

After the tagged property list (`Sockets`, `LODInfo`, `FaceFXAsset`,
`ClothTearFactor`, `bUseRefBoxBone`; 517 B in `SK_AliceW`):

| Field | Bytes |
|---|---:|
| `FBoxSphereBounds` (origin, radius, extent) | 28 |
| `Materials` count + object refs | 4 + 4n |
| `MeshOrigin` (3 float), `RotOrigin` (3 rotator ints) | 24 |
| `RefSkeleton` count + `FMeshBone[count]` | 4 + 52n |
| `SkeletalDepth` | 4 |
| LOD count | 4 |
| Sections: count + `FSkelMeshSection[count]` | 4 + 11n |
| Index buffer: element size 2, count, uint16 data | 8 + 2n |
| Used bones: count + int16 | 4 + 2n |
| Chunks: count + `FSkelMeshChunk[count]` | 4 + variable |
| `f80`, `NumVertices` | 8 |
| Required bones (`f24`): count + bytes | 4 + n |
| `FWordBulkData` header (empty here) | 16 |
| GPU skin header + vertex bulk | 32 + 8 + stride·n |
| `ExtraVertexInfluences` count (0) | 4 |

`FMeshBone` is `FName` (8), flags (4), ref rotation `FQuat` (16), ref position
(12), child count (4), parent index (4), and one unread int (4). A chunk is
`FirstVertex`, rigid vertices, soft vertices, a bone list, `NumRigidVerts`,
`NumSoftVerts` and `MaxInfluences`. In `SK_AliceW` the rigid/soft CPU arrays are
empty (the console cook kept only the GPU skin): the chunk counts are
200+0, 693+1,790, 975+1,069, 2+28 = 4,757. `FSkelMeshSection` is
`MaterialIndex` (int16), `ChunkIndex` (int16), `FirstIndex` (int32),
`NumTriangles` (uint16), one byte.

The GPU skin header is `bUseFullPrecisionUVs` (0), `bUsePackedPosition` (1),
`MeshExtension` `(74, 13, 82)`, `MeshOrigin` `(-3.8e-6, 1.80, 81.29)`, then the
bulk's element size 24 and vertex count. A vertex is:

| Offset | Field |
|---:|---|
| 0 | `FPackedNormal` tangent (console bytes: x b3, y b2, z b1, `b/127.5-1`) |
| 4 | `FPackedNormal` normal (same encoding; the binormal is not stored) |
| 8 | four byte bone indices, local to the chunk's bone list |
| 12 | four byte weights (0..255) |
| 16 | position, `FVectorIntervalFixed32GPU` (signed X:11, Y:11, Z:10) |
| 20 | half2 UV |

The packed position is `X/1023*extent.x + origin.x`, `Y/1023*extent.y + origin.y`,
`Z/511*extent.z + origin.z`, with the fields **sign extended** (X and Y are
−1024..1023, Z −512..511). The full-precision and non-packed variants
(32/36/28/24-byte strides) are decoded by the same reader; this mesh uses the
24-byte packed/half variant. Influences index the chunk's `Bones` array, which
maps to the 104-bone skeleton; the decoder drops zero weights and keeps up to
four.

The export is 169,625 B; the native tail is 169,108 B. The decoded streams the
converter keeps are 19,028 B of positions (4 B/vertex), 19,028 B of UVs,
38,056 B of bone indices/weights, 5,408 B of 52-byte bone records, 47,454 B of
indices and 44 B of sections; the on-disk GPU vertex buffer is
4,757 × 24 = 114,168 B plus its 8-byte bulk header.

`SK_AliceW` decodes 4,757/4,757 vertices and 23,727/23,727 indices; the
positions are bit-for-bit within 4.2e-5 units of UE Viewer's glTF export
(4,757 nearest-neighbour matches), and the bind pose skins with identity
matrices.

### AnimSequence

The tagged properties carry `SequenceName`, `NumFrames`, `SequenceLength`,
`RateScale`, `bIsAdditive`, the three format bytes and
`CompressedTrackOffsets` (4 ints per track: translation offset, translation key
count, rotation offset, rotation key count). The native tail is the deprecated
`RawAnimData` array count (0 in all 285) followed by `CompressedByteStream`:
`int32 count` and that many bytes. Track offsets are absolute in that stream.

Formats found, all 285 sequences:

| Field | Value | Encoding |
|---|---|---|
| `TranslationCompressionFormat` | 0 `ACF_None` | `FVector` (3 × float32) |
| `RotationCompressionFormat` | 1 `ACF_Float96NoW` | 3 × float32, W = +sqrt(1−x²−y²−z²) |
| `KeyEncodingFormat` | 0 `AKF_None` | keys evenly spaced over `SequenceLength` |

The decoder also implements `ACF_Fixed48NoW`, `ACF_IntervalFixed32NoW`,
`ACF_Fixed32NoW`, `ACF_Float32NoW` and `ACF_Identity`, plus the 48-bit vector
form. Package version 690 is below 761, so every rotation track with more than
one key starts with a 24-byte min/range pair even when the format is
`Float96NoW`; missing that pair shifts a track by two keys. Translation tracks
place keys at `i/NumKeys` of the sequence; the last interval wraps to the first
key only when looping (the same convention as UE Viewer).

The cooked animation rotations are the inverse of the local bone rotations used
by `RefSkeleton`. The decoder stores the stream quats; `sample_track()` conjugates
them into local rotations (the root track is identity either way). Using the
stored sign directly folds the body through the pelvis; the conjugated pose
puts the head at z≈143 in bind-pose units (bind 143.5).

Animation keys and positions match UE Viewer's md5 export: for `AliceW_Run`
frame 0 all 104 bones match (positions exactly, quaternion xyz within 5e-7).

## Vita files

`amr_skel` writes `../amr-data/vita-skel/` (game data, not in git). All values
are little-endian.

### `alice.vsk` (191,404 B)

Header 112 B: `"VSK1"`, u16 version 1, u16 header size 112, u32 flags (1 =
16-bit indices), then u32 bone/vertex/index/section/material/texture counts,
f32 bounds min[3] and max[3], eight u32 offsets (bones, vertices, indices,
sections, materials, textures, strings, string bytes), then the level of detail:
u16 level, u16 levels, f32 bounds radius, f32 display factor, f32 hysteresis,
padded to 112. These four are zero in a mesh with a single level. A lighter
level is a file of its own beside the detailed one: `body.vsk`, `body.l1.vsk`.

- Bone, 84 B: name string offset u32, parent i16 (0xFFFF root), flags u16,
  local ref position 3 × f32, local ref rotation 4 × f32, inverse bind as three
  rows of four f32 (`r00 r01 r02 tx / r10 r11 r12 ty / r20 r21 r22 tz`).
- Vertex, 28 B: position 3 × f32, packed normal 4 B (same `b/127.5-1`), UV
  half2, four bone indices u8 (skeleton indices), four weights u8 (sum 255 or
  all zero).
- Index, u16. Section, 16 B: material i32, first index u32, index count u32,
  flags u32. Material, 12 B: texture index i32, flags u32 (1 two-sided,
  2 masked, 4 translucent), name string offset u32. Texture table: one u32
  string offset per entry. Strings hold bone names, material names and texture
  base names (`AliceW_Skin_DM`, ...).

Sizes: 8,736 B bones, 133,196 B vertices, 47,454 B indices, 64 B sections,
48 B materials, 16 B texture names, 1,778 B strings. A checker re-reads the file:
104 bones, 4,757 vertices, 23,727 indices with max 4,756, every parent before
its child, every bone index < 104, every weight sum 255, zero bad ranges.

### `alice_idle.van`, `alice_walk.van`, `alice_run.van`

Header 48 B: `"VAN1"`, u16 version 1, u16 header size 48, u32 track count, u32
frame count, f32 duration, f32 rate, u32 flags (1 = int16 keys), u32 name
offset, u32 name bytes, reserved to 48. The name follows the tracks.

Each track, 40 B: bone index u16, flags u16 (1 = has positions, 2 = has
rotations), frame count u32, position key count u32, rotation key count u32,
position min 3 × f32, position range 3 × f32; then positions `pos_keys × 3 ×
int16` and rotations `rot_keys × 4 × int16`. The rotations are local bone
rotations (the conjugate of the stored `.upk` keys, as `sample_track()`
produces). Decode positions as
`min + (v + 32768)/65535 * range`; decode rotations as `int16/32767` and
normalise. Keys are evenly spaced over the duration (last interval wraps when
the player loops). No per-key time array is stored because the source uses
`AKF_None`.

Sizes: idle 94,176 B (151 frames, 11,758 keys), walk 22,700 B (33 frames,
2,480 keys), run 19,315 B (23 frames, 2,012 keys). The same checker walks every
track record to the name string exactly. Cloth/skirt/hair meshes are not part
of `alice.vsk` (see Limits).

## Visual check

`amr_skel` skins the mesh on the CPU and renders with its own z-buffer
rasteriser (the same projection/shading approach as `amr_meshes`): front from
+Y, side from +X, 620 × 820. Images are game data under
`../amr-data/skel-preview/`:

- `bind_front.png`: Alice in her T-pose facing the camera: pale face with green
  eyes and red lips, black bob hair, blue puffed sleeves, a white apron over a
  grey-blue bodice with three small blood marks, black-and-white horizontally
  striped stockings and black buckled boots. Both arms and legs are present.
- `bind_side.png`: the profile: the near arm points at the camera, the far arm
  and leg coincide with the near ones; the silhouette is coherent but the
  gap between waist and thighs is where the separate skirt mesh belongs.
- `idle_f27_front.png` and `idle_f90_front.png`: arms down at the sides, hands
  slightly open, weight settled on both legs, head level. The two frames differ
  by a small sway of the shoulders and hands; this is the decoded `AliceW_Idle`
  at 18% and 60% of its 5.033 s. No skinning artefacts (no stretched triangles
  at the shoulders, hips or knees).
- `idle_f27_side.png`, `idle_f90_side.png`: the same pose in profile; the body
  is upright, the chest and head are in front of the spine, the feet are flat.
- `run_f5_front.png` and `run_f14_front.png`: mid-stride frames of
  `AliceW_Run` at 22% and 61%. The arms are bent and swing in opposition, one
  knee is lifted with the foot behind, the other leg carries the body; frame 14
  is airborne. The Bip01 root translation carries the character forward
  (0 → 261 units over 23 frames, ≈340 units/s), which is the animation's baked
  root motion; the camera reframes each pose.
- `run_f5_side.png` and `run_f14_side.png`: the same frames in profile, showing
  the forward lean and the stride arc.

The OBJ/MTL files (`alice_bind.obj`, `alice_idle_f27.obj`, `alice_idle_f90.obj`,
`alice_run_f5.obj`, `alice_run_f14.obj`) carry every pose with normals, UVs
(V flipped for OBJ), per-section materials and the three PNG textures under
`../amr-data/skel-preview/textures/`. UE units are kept; viewers should treat
the files as Z-up.

## AnimTree: what the renderer needs next

`CH_Alice.Alice_AnimTree` holds 111 nodes in our property-graph walk:

| Class | Count |
|---|---:|
| `AliceGameAnimNode_Sequence` | 42 |
| `AliceGameAnimNode_Sequence_Slot_Alice` | 16 |
| `AliceGameAnimNode_BlendByAliceWeaponType` | 7 |
| `AliceGameAnimNode_BlendByMovement` | 6 |
| `AliceGameAnimNode_BlendAnimsByDir` | 5 |
| `AliceGameAnimNode_BlendBySlot_Alice` | 5 |
| `AliceGameAnimNode_IsShrunk` | 4 |
| `AnimNodeScaleRateBySpeed` | 4 |
| `AliceGameAnimNode_IsInLondon` | 3 |
| `AnimNodeAdditiveBlending` | 3 |
| `AliceGameAnimNode_IsClockBombCountingDown` | 2 |
| `AliceGameAnimNode_IsTeapotCharging` | 2 |
| `SkelControlFootPlacement` | 2 |
| `SkelControlSingleBone` | 2 |
| `SkelCtrl_AliceHand_Placement` | 2 |
| `AliceGameAnimNode_BlendByFloat` | 1 |
| `AliceGameAnimNode_BlendBySlide` | 1 |
| `AliceGameAnimNode_BlendByStance` | 1 |
| `AliceGameAnimNode_BlendPerBone` | 1 |
| `AliceGameAnimNode_IsShieldBlocking` | 1 |
| `SkelControlLookAt` | 1 |

The 42 `Sequence` nodes are editor-configured to specific sequences
(`AliceW_Float_Idle`, `AliceW_Float_Forward/BackWard/Left/Right`,
`AliceL_Slide*`, `AliceW_WP1_Idle_Mele`, `AliceW_beFreezen`,
`ADD_AliceW_Watch_Hand`, the attached idle/walk, ...). The 16 `Sequence_Slot_Alice`
nodes have `SeqName = None`: their sequence is chosen at runtime by script
through `SkeletalMeshComponent.PlayAnim`/`AnimNodeSequence.SetAnim` (the native
inventory lists 33 `PlayAnim` and 21 `SetAnim` virtual-name calls, from 25 and
20 distinct callers). The five
`BlendBySlot_Alice`, `BlendByMovement`, `BlendByAliceWeaponType`,
`BlendAnimsByDir`, `BlendByStance`, `BlendByFloat` and `BlendBySlide` nodes are
the layers that select those slots, and the seven skeleton controls are the
procedural pass (foot placement, look-at, spine/neck single-bone, hand
placement).

`AliceW_Idle`, `AliceW_Walk` and `AliceW_Run` are not baked into the tree as
`SeqName` selectors: `AliceW_Run`/`AliceW_Walk` are sequence children of
`IsShrunk`, while the idle comes from `AliceAnimNodeRandom`. The next section
describes the runtime evaluator that now ticks this graph in `amr_world`; the
list below is kept as the design note that led to it.


## AnimTree runtime in the world

`src/core/animtree.{h,cpp}` instantiates `CH_Alice.Alice_AnimTree` on the pawn's
`AlicePawnSkeletalMeshComponent`, ticks it with the world and evaluates the pose;
`src/core/natives_anim.cpp` registers the AnimNode/AnimTree/SkeletalMeshComponent
natives after the engine natives, replacing the logged stubs. The scenario calls
`animtree_preload()` before the Vita run releases package bodies and
`register_anim_natives()` after the streaming natives; `World::tick` calls
`animtree_world_tick()` once per frame. The tree follows UE3's
`USkeletalMeshComponent::UpdateAnimations` / `AnimNode::TickAnim` order as seen in
the recompiled game.

### Graph and selectors

The root `AnimTree` has one child, `BlendBySlot_Alice_1`
(`NodeName=Slot_FullBody_Main`): child 0 is the static tree, children 1-3 are the
empty `Sequence_Slot_Alice` nodes used for full-body custom anims. The static path
is `BlendPerBone_0` (`PerBone_BlendUpperLower_Main`) -> child 0 `BlendByStance_1`
(`Stances`, 8 children) -> `Stand` -> `IsClockBombCountingDown_1` -> false ->
`BlendByMovement_0` (`Movement`, 4 children). Its Idle child is
`BlendByAliceWeaponType_14` -> `None` (no weapon) -> `IsInLondon_0` ->
`Wonderland` -> `AliceAnimNodeRandom_0` -> `AliceW_Idle_Random_1`. Its Running
child is `BlendByAliceWeaponType_12` -> `None` -> `IsInLondon_2` ->
`Wonderland` -> `IsShrunk_1` -> false -> `Sequence_5` (`AliceW_Run`). The
BlendPerBone child 1 is the upper-body slot tree (`BlendBySlot_Alice_0`) with
`Child2Weight=0.5095` and `BranchStartBoneName[0]=Bip01-Spine`; with no upper
slot active it evaluates the same stance tree, so the per-bone merge is a no-op.

The selectors read the owning Pawn each tick:

| Node class | Input |
|---|---|
| `AliceGameAnimNode_BlendByMovement` | `BasicMovementState` (`EMovementState`: Idle 0, Walk 1, Run 2, Sprint 3); the velocity/flags fallback picks Run when a full move has no state yet, and Idle below 5 uu/s |
| `AliceGameAnimNode_BlendByStance` | `PawnStance` (`EBasePawnStance`: Stand, Combat, Attached, Climb, Swim, Slide, Float, Frozen) |
| `AliceGameAnimNode_BlendByAliceWeaponType` | current `Weapon` class -> `EAWT_None`/`VorpalBlade`/`HobbyHorse`/`EyeStaff`/`TeapotCannon` |
| `IsInLondon`, `IsShrunk`, `IsClockBombCountingDown`, `IsShieldBlocking`, `IsTeapotCharging` | `bInLondon`, `bShrinkingModeActive`, `bClockBombCountingDown`, block flag, `bDoingTeapotCannonFireSpecialMove` |
| `BlendBySlide`, `BlendByFloat` | `bSlidingToTarget`/`bSlideJump`; float stays on `F_Idle` |

`AliceAnimNodeRandom` uses the cooked `ActiveChildIndex` (1,
`AliceW_Idle_Random_1`) and marks it looping/playing: the child's cooked
`bLooping`/`bPlaying` are false, but the random node starts it. The game
re-randomises the idle variant; a world run stays on the first choice.

### Tick, blend and sequence math

- `TickAnimNodes` starts at the component's `Animations` object. Every blend node
  (`AnimNodeBlendBase`/`AnimNodeBlendList` and the game subclasses) picks a target
  child, starts a linear cross-fade from its current child weights to one-hot over
  its `BlendTimes`/`BlendTime` (0.4 s on the movement, stance and weapon nodes),
  then calls each child with `weight * child weight`; only children with non-zero
  weight are visited. The target switch happens before the fade advance, so a
  rapid Idle/Run/Idle change never restarts a completed fade.
- `AnimNodeSequence` advances `CurrentTime += DeltaSeconds * Rate * AnimSequence.RateScale *
  GlobalAnimRateScale`. The cooked London set carries `RateScale` 1.1 on
  `AliceL_Run` and 1.2 on `AliceL_Walk`, while the tree nodes hold `Rate` 1.0
  (the Wonderland tree bakes 1.1/1.2 into `Rate` instead); both spellings now
  give the same effective rate. Looping wraps into `[0, SequenceLength)`; a
  non-looping sequence clamps at the length, sets `bPlaying=false` and, when
  `bCauseActorAnimEnd` is set, calls `Owner.OnAnimEnd(SeqNode, PlayedTime,
  ExcessTime)`. Alice's `AliceW_Run` has two notifies (`RightSole` at 0.34 s,
  `LeftSole` at 0.75 s); a crossed `AnimNotifyEvent` calls
  `Notify(Owner, AnimNodeSequence)` on the notify object.
- Ground locomotion is kept in step with the pawn. A sequence under
  `BlendByMovement` (outside an `AnimNodeSlot`) whose clip has a real baked
  Bip01 translation is played at `ground speed * length / root travel`, so the
  clip covers the distance the pawn actually moves. Idles and in-place clips
  (travel <= 20 uu per cycle) stay at their authored rate, and the rate is
  clamped to 0.05..4x. `AnimNodeScaleRateBySpeed` (the four combat-strafe
  nodes, BaseSpeed 230/290/300 and ScaleByValue 1.0) keeps its own rule,
  `Velocity/BaseSpeed * ScaleByValue`; those subtrees are not double-scaled.
  This is presentation only: the tree does not move the pawn.

- `AnimNodeSlot.PlayCustomAnim` starts the slot's sequence child at `Rate`,
  blends it in over `BlendInTime` and returns the playback length;
  `StopCustomAnim` blends back to the base child; `GetCustomAnimNodeSeq` and
  `GetPlayedAnimation` report the child. `AnimNodeBlendList.SetActiveChild` uses
  the same cross-fade; `Sequence_Slot_Alice` nodes are `AnimNodeSequence`
  subclasses, so script `SetAnim`/`PlayAnim` drives them directly.
- Relevance: `World::tick` runs the tree after every actor tick and the local
  player's `PlayerTick`, before Kismet. Nodes tick regardless of render
  relevance; `bRelevant`/`bJustBecameRelevant`, `OnBecomeRelevant`/
  `OnCeaseRelevant` and `bSkipBlendWhenNotRendered` are not simulated because
  there is no renderer. `RootBoneOption` is kept as data; the baked root
  translation is not extracted.
- `AnimNodeAdditiveBlending` adds its second child with `Child2Weight`;
  `AnimNodeScaleRateBySpeed` scales the child rate by `speed/BaseSpeed`;
  `AliceGameAnimNode_BlendAnimsByDir` is a directional `AnimNodeSequenceBlendBase`
  and is sampled as its `AnimSeqName`. The combat-only additive and strafe paths
  are implemented as weighted blends; they are not exercised by the orphanage run.

### Pose, controls and queries

The pose pass starts from the mesh's ref local transforms, samples every active
sequence per bone (tracks map to bones by the AnimSet's `TrackBoneNames`), and
blends positions and quaternions by the effective node weights; the
`BlendPerBone` node applies its per-bone `Child2PerBoneWeight` between its two
children. `GetBoneLocation`/`GetBoneQuaternion`/`GetBoneMatrix` and
`GetSocketWorldLocationAndRotation` read the current pose (the mesh has 46
sockets); component-space and world-space are both available.

The seven skeleton controls found in the tree (`SkelControlFootPlacement` x2,
`SkelControlSingleBone` x2, `SkelCtrl_AliceHand_Placement` x2,
`SkelControlLookAt`) need the engine's IK/procedural pass. Their
`SetSkelControlActive`/`SetSkelControlStrength`/`SetLookAtAlpha` calls are
stored, but the controls do not rotate bones; the runtime logs one divergence.
The baked Bip01 root translation stays in the pose and the pawn's physics moves
the actor; `SetFakeRootMotionPara`/`ActiveFakeRootMotion` are stored, not applied.

Morph nodes live in a second graph the tree carries beside its animation nodes,
and `SkeletalMeshComponent.FindMorphNode`/`AnimTree.FindMorphNode` read it from
the tree's own properties: `RootMorphNodes` in array order, each node's
`NodeName`, and a weight node's `NodeConns[].ChildNodes`, collected depth first
with every node once. The component side resolves its live animation root
(`Animations`, else the `AnimTreeTemplate` the runtime binds in its place) and
answers None for a missing root or a root that is not an `AnimTree`; both sides
compare the whole name, so `MorphNodeWeight` and `MorphNodeWeight_1` are
different requests. Neither changes the tree or a node's weight. The nodes drive
the mesh's morph targets, which this renderer does not apply, so the collection
is a query result and never part of the pose.

`MorphNodeWeight.SetNodeWeight` stores its argument in `NodeWeight`; the retail
body writes the property and nothing else, leaving `OldNodeWeight` at its cooked
value. Nothing consumes the weight -- no morph target vertex delta reaches the
pose or the drawn meshes -- so the native is partial and logs one note. With the
lookup and this write in place the W1 host run reports no script error groups.

### Outfit: why the preview shows no skirt or apron

The body mesh is only `SK_AliceW`. The pawn's other components are separate:

| Component | Mesh | Bones / vertices | AnimTree |
|---|---|---:|---|
| `AliceSkirt` | `AliceW_Skirt` | 37 / 449 | `AliceW_Skirt_AnimTree` |
| `AliceBow` | `AliceW_Bow` | 16 / 248 | `AliceW_Bow_AnimTree` |
| `AliceRibbon` | `AliceW_Ribbon` | 19 / 342 | `AliceW_Ribbon_AnimTree` |
| `AliceEar` | none | - | `AliceW_Ribbon_AnimTree` |
| `AliceHairComponent` (`Engine.HairComponent`) | `Template=None` at cook | physics asset `SK_AliceW_HairPhysics` | hair system |

`amr_skel` now also writes `alice_skirt.vsk`, `alice_bow.vsk` and
`alice_ribbon.vsk` (plus their material textures) and the Vita game loop draws
them. The three meshes are authored in the body's bind space (skirt z
44.5..108.5, bow 101.4..115.7, ribbon 70.0..114.7), so their own bones are bound
to the nearest body bone in the bind pose and skinned with the body's live
`component_bones()` pose: `palette = actor * body_anim * inverse(body_bind)`.
The skirt, bow and ribbon are the same geometry UE Viewer exports; the apron
remains the `AliceW_Cloth_DM` section of `SK_AliceW`. `AliceEar` has no mesh and
the hair `Template` is None in this cook, so those two stay absent. The cloth
AnimTrees are not ticked; the rigid bone binding is the substitution, recorded
in `docs/KNOWN_DIVERGENCES.md`.

### Measured world run

`amr_world ../amr-data/packages --ticks 900 --input forward:30-150 --every 30`
on host and Vita3K `20261114T090909` produce identical 31 `anim` lines:

```
anim f1   move Idle  leaves AliceW_Idle_Random_1 w=1000pm t=1635/7367ms loop
anim f60  move Run   leaves AliceW_Run w=1000pm t=514/767ms loop
anim f90  move Idle  leaves AliceW_Idle_Random_1 w=1000pm t=3701/7367ms loop
...
```

(frame 30 is still Idle, 60 Run, 90 Idle; the wall at frame ~70 stops the pawn
and the 0.4 s cross-fade returns to Idle). Both: 3808 steps/tick, 0 script error
groups, final pawn `(36470.95, 1512.07, 116782.99)`. Host tick 0.195 ms (900
ticks, no pose export) and 0.466 ms when every frame is skinned for the preview;
Vita3K 3.596 ms mean (min 3.101, median 3.427, p99 4.466, max 72.849), about
0.4 ms above the 3.009 ms median before animation. Vita heap after startup
105,376,240 B, at end 106,830,632 B (before this work: 98,212,248 / 68,082,824
B), still under the 120 MB target.

`../amr-data/anim-world-preview/` holds `pose_f020/050/070/120.obj` (component
space, 4,757 vertices), the matching `*_front.png`/`*_side.png` rendered by
`amr_skel --obj`, and `trace.txt`: f20 is the idle stance (hands clasped, level
head), f50 is the run (forward lean, opposed bent arms, one knee lifted), f70 is
the 92%/8% Run/Idle transition (no stretched joints), f120 is idle again. The
mesh's 104-bone pose and all four sections are intact; the skirt gap is the
separate `AliceW_Skirt` mentioned above.

## Limits

- The skirt, bow and ribbon are converted and drawn (`alice_skirt.vsk`,
  `alice_bow.vsk`, `alice_ribbon.vsk`) but are rigidly bound to the nearest body
  bone rather than simulated/ticked with their own cloth AnimTrees. `AliceEar`
  has no mesh and `AliceHairComponent.Template` is None in this cook.
- Only LOD0 is read; the export has one LOD.
- `RawAnimData` sequences and `AKF_UseExplicitTime` keys are not implemented;
  neither occurs in the three sets (all 285 use `AKF_None` and an empty raw
  array).
- Additive sequences are decoded and marked, but the converter does not add
  them onto a base pose; the 24 additive combat sequences need the additive
  node when the tree is evaluated.
- The baked Bip01 root translation is kept in the poses and in the `.van`
  files; the pawn's fake-root-motion settings are not applied. A renderer that
  drives movement must consume or discard the root track explicitly.
- `AliceW_FakeEyeShadow` has no diffuse texture and is drawn untextured
  (translucent) in the preview.
- The preview decodes the three character textures at 512/256; the `.vsk` only
  names them. Converting them to `.vtex` and staging them with the character is
  the next asset step.
- Animation sampling places keys at `i/N` of the duration (UE Viewer's
  convention) and wraps the last interval for looping playback; the world
  runtime additionally advances `CurrentTime` with `Rate`, `RateScale` and
  `GlobalAnimRateScale`.
- The world runtime does not rotate bones for the seven skeleton controls (foot
  placement, look-at, hand placement, spine/neck); their native/IK pass is a
  logged divergence. `AliceAnimNodeRandom` stays on its cooked
  `ActiveChildIndex` (the idle does not re-randomise), and the combat-only
  additive/strafe nodes are evaluated as weighted blends.

## Reproduction

```
cmake -S . -B build/host-s && cmake --build build/host-s
./build/host-s/amr_skel                    # inventory, previews, Vita files
./build/host-s/amr_skel --no-export        # inventory only
./build/host-s/amr_unit_tests anim         # the 13 animation/mesh cases
./build/host-s/amr_unit_tests animtree     # the 10 AnimTree cases
./build/host-x/amr_world ../amr-data/packages --ticks 180 --input forward:30-150 \
    --anim-trace ../amr-data/anim-world-preview --anim-poses 20,50,70,120
./build/host-x/amr_skel --obj ../amr-data/anim-world-preview/pose_f050.obj \
    --render-dir ../amr-data/anim-world-preview --render-name world_f050
```

`amr_skel` links and instantiates the seven base packages (AliceGame is read
whole so the cooked native tails are resident), decodes the mesh and all 285
sequences in about 0.1 s after the 0.85 s link, then writes the preview and Vita
files. `amr_world` uses the same decoded mesh and sequences through
`animtree.{h,cpp}`; `amr_run` leaves the tree untouched.

## London costume (Chapter1_L1)

The wonderland pawn CDO is not the London outfit. The cooked
`CHAR_ArcheTypes.Archetype_AliceLondon` actor (an `AlicePawn` archetype in
`AliceGame.upk`) overrides the component templates:

| Component | London mesh | Materials |
|---|---|---|
| `AlicePawnSkeletalMeshComponent` | `CH_Alice_Graphic.AliceL.SK_AliceL` (104 bones, 4,449 vertices, 22,521 indices, 4 sections) | `AliceL_Skin_ATX_Mat_INST`, `AliceL_FakeEyeShadow`, `AliceW_Eye_XXX_Mat_INST_TV`, `AliceL_Cloth_ALX_Mat_INST` |
| `AliceSkirt` | `CH_Alice_Graphic.AliceL.AliceL_Skirt` (37 bones, 371 vertices, 602 triangles) | `AliceL_Skirt_ALX_Mat_INST` |
| `AliceBow` | `CH_Alice_Graphic.AliceL.AliceL_Bow` (7 bones, 295 vertices, 444 triangles) | `AliceL_Cloth_ALX_Mat_INST` |
| `AliceRibbon` | `CH_Alice_Graphic.AliceL.AliceL_Ribbon` (17 bones, 60 vertices, 56 triangles) | `AliceL_Cloth_ALX_Mat_INST` |
| `AliceHairComponent` + `Hair` actor | `CH_Alice_Graphic.AliceL.AliceLHair` (397-bone strand skeleton; 118 scalp vertices, 100 scalp triangles) | generated `AliceLHair_DM` with the cooked translucent two-sided `CH_AliceHair.AliceL.AliceLHair_Mat_INST` (DiffuseColor 0.011; the cooked `AliceLHair_MultiChannel` is a grey strand mask, not a colour map) |

`AliceEar` has no mesh in the London archetype either.

### Which set the game selects

`AliceGameInfo.EAliceArcheType` is `0 AType_London`, `1 AType_Wonderland`,
`2 AType_Transition`, `3 AType_ShadowMode`, `4 AType_GiantMode`,
`5 AType_RollingMode`, `6 AType_SwimMode`, `7 AType_WaterWalkMode`,
`8 AType_Asylum`. `AliceGameInfo.SpawnDefaultPawnFor` sets the literal
PlayerStart spawn to `AType_Wonderland` (the CDO's pawn mesh is `SK_AliceW`).
The checkpoint path applies the saved id instead:
`AlicePlayerController.ApplyCheckpointRecord` calls
`PostLoadCheckPointChangeArcheType(Record.AliceArchetypeID)` ->
`SwitchToArchetype`, which writes `AliceGameInfo.AliceArchetypeID`, sets the
pawn's `bInLondon` when the id is 0 or 8, calls
`AlicePawn.PrepareForSwitchArchetype` and then the native
`SwitchAliceArchetypePointer`. The Chapter1_L1 save records AType_London (0),
so the orphanage shows the striped London dress. `GetUserWonderlandDress` is
only the profile/dress choice for the *wonderland* dress; it does not choose
London and the log line about the missing profile is expected.

`src/core/alice_outfit.{h,cpp}` carries this rule
(`alice_select_outfit(bInLondon, AliceArchetypeID)`; London for id 0 or 8, or a
true flag). `checkpoint_place_pawn` applies the same state the switch writes:
it stores the saved id in the game info, sets the pawn's `bInLondon` and
`ArcheTypeID`, and points the pawn's `Mesh` at
`CHAR_ArcheTypes.Archetype_AliceLondon.AlicePawnSkeletalMeshComponent`. That
component carries `SK_AliceL` and `AS_AliceL_Movement_MB`, so the AnimTree ticks
and poses the London mesh; its `IsInLondon` nodes play `AliceL_Idle`,
`AliceL_Walk` and `AliceL_Run`. The Vita game loop builds the drawn body from
that tree mesh (vertices, indices, sections and resolved materials), and uses
`vita-skel-london/alice.vsk` only as the `.van` fallback when no tree runs.
The VM entry point of `SwitchAliceArchetypePointer` is still not registered;
the restore path reproduces its post-state, which is recorded in
`docs/KNOWN_DIVERGENCES.md`.

### Conversion and proof

`amr_skel --mesh CH_Alice_Graphic.AliceL.SK_AliceL` derives the `AliceL`
family, writes `../amr-data/vita-skel-london/` (body, skirt, bow, ribbon and
hair VSK1 files plus `alice_idle/walk/run.van` from `AS_AliceL_Movement_MB`)
and composes the previews from body + all four pieces using the same
nearest-body-bone binding as the Vita outfit pass. The hair mesh is the cooked
guide skeleton with ribbons baked at the cooked `TessellationStep`/`StrandWidth`
stride; its generated 32x32 A8R8G8B8 strand texture is
`textures/AliceLHair_DM.vtex`. `amr_alice_assets --skel
../amr-data/vita-skel-london` writes the `AliceL_*` diffuse `.vtex` files.
Previews: `../amr-data/bo-proof-20261115T000519/london-preview/*_{front,side,back,three}.png`
and the labelled comparison `london-contact-sheet.png`.

### CR cadence qualification

Supersedes CN's velocity/root-travel synchronization: original GetGlobalPlayRate
(sub_82470458; exec wrapper sub_824E4C80) multiplies node Rate, sequence RateScale
and component GlobalAnimRateScale. London run/walk clocks measured about 1.06/1.18
seconds of clip time per wall second in debugger-sampled moving windows, consistent
with authored 1.1/1.2 within sampling noise. Their periods are 0.667/1.028 seconds
(3.00/1.95 alternating footfalls per second, inferred from two contacts per loop).
The ordinary ground branch now keeps these rates regardless of ground velocity;
explicit cooked ScaleRateBySpeed nodes retain their own existing rules. Live London
also restores the archetype pointer that supplies its 400/150 uu/s caps. Remaining
root-motion/foot-plant/IK differences must not be hidden by accelerating the clips.
The face comparison uses the original SK_AliceL geometry and skin/eye materials;
FakeEyeShadow names an authored eye overlay, not a replacement face. The Mac
reference has turquoise rendering artifacts; the host proof uses diffuse preview
lighting, not the production light-probe/shader path. No colour parity is asserted.
