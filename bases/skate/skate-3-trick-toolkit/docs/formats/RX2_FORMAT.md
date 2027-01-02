# Skate 2 / Skate 3 (Xbox 360) `.rx2` — RW4 container & skeleton format

Reverse-engineered from the 16 files in `ai_skater_01/**/*.rx2`, cross-checked
against the Skate 2 Xbox 360 executable (`sk82_na_f.xex`, which ships full C++
mangled symbols).

Reference implementation: **`rx2_skeleton.py`** (`parse_rx2(path) -> dict`,
stdlib only). `python rx2_skeleton.py --all ai_skater_01` parses and validates
all 16 files.

**Mesh geometry — vertex declaration, element formats, index buffers, GPU
arena addressing — is documented separately in `RX2_MESH.md`.**

**Everything is big-endian.** All floats are IEEE-754 32-bit. All lengths are
in **metres**, in a **Y-up, +Z-forward, right-handed** model space (character
origin on the ground between the feet).

---

## 1. Confidence summary

| Area | Status |
|---|---|
| Container header offsets 0x00–0x54 | **Confirmed** (arena offset + size == file size for all 16 files) |
| Type list location & indexing | **Confirmed** (192/192 section entries cross-validate) |
| Section index entry layout (24 B) | **Confirmed** |
| `0x00EB0001` = `pegasus::tRModelData` | **Confirmed from executable symbols** |
| Bone names, count, IBP matrices | **Confirmed** (rigid matrices, det=1, anatomically correct, bit-identical across files) |
| `0x00EB0023` used-bone list (fields +0x48/+0x4C) | **Confirmed empirically** across all 16 files |
| Parent hierarchy | **Not present in the file** — reconstructed (see §6) |
| Other section type IDs (`0xEB0005/0008/000B/000D`, `0x0002xxxx`) | **Inferred from content**, not from symbols |
| Header bytes 0x58–0xAB, and most of the 0x00010004 metadata block | **Unidentified** (constant across all 16 files) |

---

## 2. File header (offsets are absolute)

```
0x00  byte[12] magic   89 52 57 34 78 62 32 00 0D 0A 1A 0A   "\x89RW4xb2\0\r\n\x1a\n"
0x0C  u32      0x01200400                       constant (format/platform tag)
0x10  char[4]  "454\0"                          version string A
0x14  char[4]  "000\0"                          version string B
0x18  u32      0                                constant
0x1C  u32      content hash                     varies per file
0x20  u32      sectionCount                     12 in every file here
0x24  u32      sectionCount (duplicate)         same value
0x28  u32      0x10                             constant
0x2C  u32      0
0x30  u32      sectionIndexOffset               -> §3
0x34  u32      0xAC                             offset of the metadata block (§4)
0x38  u32[3]   0
0x44  u32      gpuArenaOffset                   file offset of the 0x00010031 arena
0x48  u32      0x10                             (alignment)
0x4C  u32      0
0x50  u32      1
0x54  u32      gpuArenaSize
0x58  u32      4                                (alignment)
0x5C..0xAB     constant filler / unidentified
0xAC  ...      metadata block (§4)
```

**Verified invariant:** `gpuArenaOffset + gpuArenaSize == fileSize` for all 16
files. Also `gpuArenaOffset - sectionIndexOffset == 0x1A0` in all 16.

The file is effectively two arenas:

* **CPU arena** — the file itself; `0x00010031` sections excluded. Section
  `offset` fields are direct file offsets.
* **GPU arena** — begins at `gpuArenaOffset`. Only `0x00010031` sections live
  here, and their `offset` is *relative to `gpuArenaOffset`*. These are the
  vertex and index buffers.

---

## 3. Section index

`sectionCount` entries of **24 bytes** each, starting at `sectionIndexOffset`:

```
+0x00  u32  offset       file offset (CPU arena) or arena-relative (0x00010031)
+0x04  u32  unused       always 0 in shipped files
+0x08  u32  size
+0x0C  u32  alignment    4 or 0x10
+0x10  u32  typeIndex    index into the type list at 0xD4
+0x14  u32  typeCode
```

**Cross-validation (the proof this layout is right):** `typeList[typeIndex] ==
typeCode` holds for every one of the 192 section entries across all 16 files.

### Section type codes observed

| typeCode | Size | Meaning |
|---|---|---|
| `0x00EB0008` | 0x10 | Model header (4 u32s; first is a count) |
| `0x00EB0005` | ~0x150 | Material table: string-offset records + ASCII pool (`Name`, `AttribulatorMaterialName`, `diffuse`, `normal`, …) |
| `0x00EB000D` | ~0x130 | Instance info: identity 4×4 + bbox + a `:`-separated asset path string |
| `0x00010031` | large | Raw GPU buffer (vertex data, then index data) — **GPU arena** |
| `0x000200EA` | 0x28 | Vertex buffer descriptor (stride, byte size) |
| `0x000200EB` | 0x24 | Index buffer descriptor |
| `0x000200E9` | 0x76–0x87 | Vertex format element list (8-byte records) |
| `0x00020081` | 0x10 | Vertex declaration |
| `0x00EB0023` | 0x74–0xCC | **Mesh descriptor** — bbox, buffer section refs, draw call, used-bone list (§7) |
| `0x00EB0001` | 0x1F0–0x1140 | **`pegasus::tRModelData`** — the skeleton (§5) |
| `0x00EB000B` | 0x12C | External reference table: 64-bit GUID + typeCode imports |

Type codes decompose as `(major << 16) | minor`. `0xEB` is the Skate model
plugin; `0x0002` is the renderware graphics plugin; `0x0001` is core.

---

## 4. Metadata block at 0xAC

A small chain of tagged sub-blocks. Only two fields matter for parsing:

```
0xAC  u32  0x00010004        block tag
0xB0  u32[6]  4, 0xC, 0x1C, 0x114, 0x138, 0x154   sub-block offsets relative to 0xAC
0xC8  u32  0x00010005        block tag
0xCC  u32  typeCount         59 in every file here
0xD0  u32  sectionCount      12
0xD4  u32[typeCount+1]  TYPE LIST      <- entry 0 is 0, so index N is directly usable
...   further 0x00010006 / 0x00010007 / 0x00010008 tagged blocks (unidentified)
```

The type list is the deduplicated set of type codes used by the file, in an
arbitrary order; section entries reference it by index.

---

## 5. `0x00EB0001` = `pegasus::tRModelData` — the skeleton

This is a **byte-for-byte image of an engine struct**. Confirmed from the
executable's symbol/type info:

```c
struct pegasus::tRModelData {          // sizeof == 0x40
    tAABB      m_BBox;                 // +0x00  Vector4 min, Vector4 max
    Matrix44  *m_pIBPMatrices;         // +0x20
    tMeshData *m_pMeshTable;           // +0x24
    uint8    **m_pBoneNameTable;       // +0x28
    uint8     *m_pBoneNameList;        // +0x2C
    uint16     m_iNumTotalBones;       // +0x30
    uint16     m_iNumMeshes;           // +0x32
    uint16     m_iNumBones;            // +0x34
    uint16     m_iNumIslands;          // +0x36
    tAABB     *m_pIslandAABBs;         // +0x38
    Vector4   *m_pIslandAreas;         // +0x3C
};
```

**On disk every pointer field is stored as a u32 offset relative to the start of
the section.** In all 16 files `m_pIBPMatrices == 0x40`, i.e. the arrays begin
immediately after the header.

Semantics established empirically:

* `m_iNumBones` (+0x34) — size of both the IBP matrix array and the bone-name
  table. This is the **bone palette** the mesh's vertex bone-indices address.
* `m_iNumTotalBones` (+0x30) — bones actually skinned by the meshes. In all 16
  files this **exactly equals** the used-bone count in the `0x00EB0023` section.
  (Confusingly, it is the *smaller* of the two counts.)

### Layout in practice (Torso LOD0, section at file 0x610, size 0xAF0)

| Section-relative | Bytes | Contents |
|---|---|---|
| `+0x000` | 32 | bbox min `Vector4`, bbox max `Vector4` |
| `+0x020` | 32 | the 8 header fields above |
| `+0x040` | `numBones * 64` | **inverse bind pose matrices** |
| `+0x840` | `numMeshes * 8` | mesh table: `{u32 flags, tRMaterial* (0 on disk)}` |
| `+0x848` | `numBones * 4` | bone-name offset table (section-relative) |
| `+0x8C8` | — | NUL-separated ASCII bone-name pool |
| `+0xA30` | `numIslands * 32` | island AABBs (`w` component holds a radius) |
| `+0xAB0` | `numIslands * 16` | island area `Vector4` |

### Bone names

**Plain NUL-terminated ASCII**, mixed case, e.g. `Hips`, `LeftForeArmTwist1`,
`Skateboard_Root`, `Offset_Jaw`. They are **not** encoded with EA's
FastString36 base-38 packing used by the sibling `.abin` format — the engine
converts them to `Util::FastString<30>` only at load time.

### Inverse bind pose matrices

64 bytes each, **row-major, row-vector convention**:

```
rows 0..2 = orthonormal rotation basis   (column 3 == 0)
row  3    = translation                  (m[3][3] == 1)
```

Verified for all 393 bone records across the 16 files: every row is unit length
to <1e-3, determinant == 1.000, and the last column is exactly `(0,0,0,1)`.
There is **no scale and no shear** — these are pure rigid transforms.

To recover the bind (bone→model) transform, invert:

```
R_bind = R_ibp^T
t_bind = -t_ibp * R_ibp^T        # i.e. component i = -dot(t_ibp, row_i(R_ibp))
```

`t_bind` is the bone's **absolute model-space bind position**. Sanity spot
check (Torso): `Hips` → `(0.0000, 0.9210, 0.0000)`, `Head` → `(0.0000, 1.5848,
-0.0078)`, `LeftHand` → `(0.5126, 1.0417, 0.1001)`. Left/right pairs are exact
mirrors in X. Skateboard bbox spans Z −0.452…0.450 (a 0.90 m deck) with wheels
at X ±0.0975.

### Cross-file consistency

385 of 393 bone records are **bit-identical** across files for the same bone
name. The 8 exceptions are `LeftLowerLip`, `LowerLip`, `RightLowerLip`,
`TongueTip`, which differ by 1.5–4.6 mm between the `Organ` (mouth interior)
and `Rostral` (head) assets — an authoring difference, not a decode error.

---

## 6. Parent hierarchy — **not stored in the `.rx2`**

The container carries no parent array. The engine resolves parenting by name
against the animation skeleton. From `Sk8::RemapBones`:

```c
char *Sk8::RemapBones(const pegasus::tRModelData *modelData, unsigned *uiMaxBones,
                      Andale::HierarchyData *hierarchyHandle, const char *pDefaultBoneName)
{
    v8 = new char[modelData->m_iNumBones * 4];
    for (i = 0; i < modelData->m_iNumBones; ++i) {
        Util::FastString<30> v13 = modelData->m_pBoneNameTable[i];
        int bone = Andale::HierarchyData::GetBone(hierarchyHandle, &v13);
        if (bone == -1) bone = GetBone(hierarchyHandle, pDefaultBoneName);
        ((int*)v8)[i] = bone;
    }
    *uiMaxBones = modelData->m_iNumBones;
    return v8;
}
```

So the `.rx2` bone palette is a *name-keyed view* onto the real skeleton, which
lives in `Andale::HierarchyData` inside the `.abin` animation database (its
parent array is already parsed by `abin_importer.py`).

`rx2_skeleton.py` therefore **reconstructs** parents from a canonical name
table (`CANONICAL_PARENT`), built from the `.abin` hierarchies plus standard
Maya rig naming, then validates the result geometrically. Because a given
`.rx2` only carries the bones its meshes need, a bone's canonical parent is
often absent; the parser walks up the canonical chain to the nearest ancestor
that *is* present, so the emitted tree is always connected and acyclic.
`parent_name` always reports the true canonical direct parent.

**Confidence:** body, hand and skateboard parenting is high confidence (matches
the `.abin` `HierarchyData` parent arrays for bone indices 0–65 and validates
geometrically). Facial-detail parenting (everything hung off `Face`) is
convention-based: the shipped face rigs' `HierarchyData` parent array is
`[-1, 0, 1, -1, -1, …]`, i.e. essentially flat, which is consistent with but
does not uniquely prove the assignment.

---

## 7. `0x00EB0023` — mesh skin descriptor

```
+0x00  Vector4  mesh bbox min
+0x10  Vector4  mesh bbox max
+0x20..+0x44    handle/state fields (0x00800000, 0x00800001, 0x00800002 are
                external-object handles resolved via the 0xEB000B table)
+0x48  u32      usedBoneCount        (== tRModelData.m_iNumTotalBones)
+0x4C  u32      offset to a u16[] of bone-palette indices (section-relative)
```

The u16 list is a strictly **ascending** subset of `[0, m_iNumBones)` — the
palette slots this mesh's vertices actually reference. Validated on all 16
files. Example (Torso LOD0, 17 of 32):
`0,1,2,3,4,5,8,9,10,11,15,16,17,18,19,22,27` = Hips, Spine..Spine3, both
shoulders/arms/forearms and both UpLegs — exactly the set a shirt needs.

Fields between +0x20 and +0x44 are **section references and a draw call** —
see `RX2_MESH.md` §7.

---

## 8. Extracted skeletons

All 16 files parse and pass validation (rigid IBP matrices, unit quaternions,
human-scale positions inside the model bbox, acyclic tree, all bone offsets
< 0.75 m).

| Folder | numBones | numTotalBones | Bones |
|---|---|---|---|
| `Arm` (×2) | 50 | 46 | both shoulders → arms → twists → hands + all 30 finger bones, + Left/RightUpLegTwist |
| `Feet` | 8 | 6 / 4 | Left/Right UpLeg, Leg, Foot, ToeBase |
| `Hair` | 3 | 2 | Neck, Neck1, Head |
| `Organ` | 27 | 2 | mouth/eye/brow detail bones (lips, tongue tip, cheeks, eyelids, eyebrows, nose) |
| `Pants` | 21 | 10 | Hips, Spine..Spine3, arm/forearm twists, both legs + toes + UpLegTwists |
| `Rostral` | 49 / 48 | 37 / 36 | full upper body + Face, Offset_Jaw, Jaw, Offset_Chin, Chin, Tongue, TongueTip + 27 face detail bones |
| `SkateBoard` | 7 | 7 | Skateboard_Root, Truck_Front/Back, 4 wheels |
| `Torso` | 32 | 17 | Hips, Spine..Spine3, Neck, Neck1, Head, both arm chains with twists, both leg chains |

### Union of all 106 distinct bone names

```
Hips  Spine  Spine1  Spine2  Spine3  Neck  Neck1  Head

LeftShoulder   LeftArm   LeftArmTwist   LeftForeArm
LeftForeArmTwist   LeftForeArmTwist1   LeftHand
RightShoulder  RightArm  RightArmTwist  RightForeArm
RightForeArmTwist  RightForeArmTwist1  RightHand

LeftHandThumb1..3   LeftHandIndex1..3   LeftHandMiddle1..3
LeftInHandRing   LeftHandRing1..3
LeftInHandPinky  LeftHandPinky1..3
RightHandThumb1..3  RightHandIndex1..3  RightHandMiddle1..3
RightInHandRing  RightHandRing1..3
RightInHandPinky RightHandPinky1..3

LeftUpLeg   LeftUpLegTwist   LeftLeg   LeftFoot   LeftToeBase
RightUpLeg  RightUpLegTwist  RightLeg  RightFoot  RightToeBase

Skateboard_Root  Truck_Front  Truck_Back
Left_WheelFront  Right_WheelFront  Left_WheelBack  Right_Wheelback

Face  Offset_Jaw  Jaw  Offset_Chin  Chin  Tongue  TongueTip
LeftLowerLip  LowerLip  RightLowerLip  LeftUpperLip  UpperLip  RightUpperLip
LeftCheek   LeftCrease   LeftEye   LeftInnerEyebrow  LeftLowEyelid
LeftMouth   LeftNose     LeftOuterEyebrow  LeftUpCheek  LeftUpEyelid
RightCheek  RightCrease  RightEye  RightInnerEyebrow RightLowEyelid
RightMouth  RightNose    RightOuterEyebrow RightUpCheek RightUpEyelid
```

Note the spelling inconsistency in the shipped data: `Right_Wheelback`
(lowercase b) vs `Left_WheelBack`, `Right_WheelFront`, `Left_WheelFront`.

---

## 9. Known gaps

* Header bytes 0x58–0xAB and the `0x00010006/7/8` metadata sub-blocks are
  undecoded (they are constant across all 16 files, so they carry no
  per-asset information).
* `0x00EB000B` external references (64-bit GUIDs + type codes) are located but
  not resolved to the files they name.
* Parent hierarchy is reconstructed, not read (see §6). For fully
  authoritative parenting, read `Andale::HierarchyData` out of the matching
  `.abin` and match by name.
