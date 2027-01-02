# Skate 2 / Skate 3 (Xbox 360) `.rx2` — mesh geometry

Companion to **`RX2_FORMAT.md`** (container, section table, skeleton). This
document covers the **vertex and index buffers**: how the GPU arena is
addressed, the vertex declaration, the element formats, and the position
de-quantisation.

Reference implementation: **`rx2_skeleton.py`** —
`parse_rx2(path)['meshes']` or `parse_rx2_meshes(path)`.
`python rx2_skeleton.py --all ai_skater_01` parses and validates all 16 files.

**Everything is big-endian.** Model space is Y-up, +Z-forward, right-handed,
metres, origin on the ground between the feet.

---

## 1. Confidence summary

| Item | Status |
|---|---|
| `0x000200E9` == `renderengine::VertexDescriptor` + `::Element` | **Confirmed from executable type info** (byte-exact layout match) |
| Usage byte == `D3DDECLUSAGE` | **Confirmed empirically** (usage 1 sums to 1.0, usage 2 indexes the bone palette) |
| Element `offset` / `size` / stride | **Confirmed** — element offsets tile the stride exactly, `vbSize % stride == 0` in all 16 files |
| Index buffer = big-endian `uint16`, triangle list | **Confirmed** (count % 3 == 0, max index == vertexCount−1, zero degenerate triangles) |
| Position = `SHORT4`, scale 2⁻¹⁴, bias (0, 0.8, 0) | **Confirmed empirically** — all 96 mesh-bbox axis bounds agree to under one quantisation step. The constants are *not in the file* (see §6) |
| Tangent / binormal = signed 11·11·10, low bits first | **Confirmed geometrically** — median \|t\| = 0.9992, median dot(t×b, geometric normal) = **+0.9939** |
| Texcoord = `SHORT2N` (÷32768) | **Confirmed** — every UV in all 16 files lands in [0.0019, 0.9982] |
| Blend weights = `UBYTE4` ÷255 | **Confirmed** — sums to exactly 1.0 for all 14 566 vertices |
| Format code → byte size | **Confirmed** (sizes forced by the element offsets) |
| Format code *internal bit layout* (e.g. why `SHORT4` is `0x001A215A`) | **Not decoded** — treated as an opaque `renderengine::VertexFormat` enum value |
| `0x00EB0023` +0x28…+0x34 = section indices | **Inferred** — correct in all 16 files, but every file has identical section ordering so it is not uniquely proved (parser verifies the type code and falls back) |
| Draw-call fields 1 and 2 (start index / base vertex) | **Guessed** — 0 in every shipped asset |
| `0x00020081`, VB/IB desc fields +0x00…+0x18, position `.w` | **Undecoded** (§7) |

---

## 2. Addressing the GPU arena

The file is two arenas. Sections of type `0x00010031` are the raw GPU buffers
and their section-index `offset` field is **relative to `gpuArenaOffset`**
(file header `+0x44`), not to the file:

```
absoluteFileOffset = gpuArenaOffset + section.offset          # 0x00010031 only
absoluteFileOffset = section.offset                           # every other type
```

`gpuArenaOffset + gpuArenaSize == fileSize` holds in all 16 files.

Each of these assets carries exactly **two** `0x00010031` sections, always in
this order:

| Arena offset | Contents |
|---|---|
| `0x000000` | vertex buffer, `vbDesc.byteSize` bytes |
| `vbSize` | index buffer, `ibDesc.byteSize` bytes |

Match a raw section to its descriptor **by byte size** (the parser does this,
falling back to arena order). Both buffers are padded up: the vertex buffer to
a whole number of vertices (padding is always 0 here), the index buffer to a
16-byte boundary — e.g. Torso has 6906 indices = 13 812 bytes stored in a
13 824-byte (`0x3600`) allocation. **Read `indexCount`, not `byteSize / 2`.**

---

## 3. `0x000200E9` — vertex declaration

A byte-for-byte image of `renderengine::VertexDescriptor` (layout taken
directly from the executable's type info):

```c
struct renderengine::VertexDescriptor {          // sizeof == 0x20
    D3DVertexDeclaration *m_d3dVertexDeclaration;  // +0x00  always 0 on disk
    uint32   m_typesFlags;                         // +0x04  bitmask of used formats
    uint16   m_numElements;                        // +0x08  6, or 7 for hair
    int16    m_refCount;                           // +0x0A  1 on disk
    uint16   m_instanceStreams;                    // +0x0C  0
    uint16   m_pad0;                               // +0x0E
    Element  m_elements[1];                        // +0x10  m_numElements entries
};

struct renderengine::VertexDescriptor::Element {  // sizeof == 0x10
    uint16 stream;        // +0x00   always 0 (single stream)
    uint16 offset;        // +0x02   byte offset within the vertex
    uint32 format;        // +0x04   renderengine::VertexFormat  -> §4
    uint8  method;        // +0x08   always 0
    uint8  usage;         // +0x09   D3DDECLUSAGE
    uint8  usageIndex;    // +0x0A
    uint8  type;          // +0x0B
    uint32 elementClass;  // +0x0C   1 (0 on the POSITION element)
};
```

Immediately after the element array the exporter appends **one `uint8` per
element** holding that element's stream stride. All entries are equal (the
single stream's stride), so `stride = tail[0]`. Section size is therefore
`0x10 + 0x10 * numElements + numElements` — `0x76` for 6 elements, `0x87` for 7.

`usage` is plain `D3DDECLUSAGE`: 0 POSITION, 1 BLENDWEIGHT, 2 BLENDINDICES,
3 NORMAL, 4 PSIZE, 5 TEXCOORD, 6 TANGENT, 7 BINORMAL.

### The two layouts in these assets

**Standard character — stride 28**, 14 of 16 files:

| Offset | Size | Usage | Format code | Format |
|---|---|---|---|---|
| `+0` | 8 | POSITION 0 | `0x001A215A` | `SHORT4` |
| `+8` | 4 | TEXCOORD 0 | `0x002C2159` | `SHORT2N` |
| `+12` | 4 | BINORMAL 0 | `0x002A2190` | `PACKED11_11_10N` |
| `+16` | 4 | TANGENT 0 | `0x002A2190` | `PACKED11_11_10N` |
| `+20` | 4 | BLENDINDICES 0 | `0x001A2286` | `UBYTE4` |
| `+24` | 4 | BLENDWEIGHT 0 | `0x001A2286` | `UBYTE4` |

**Hair — stride 36**, both `Hair/*.rx2`: identical, plus a second texcoord
inserted at `+12` (`0x002C23A5`, `SHORT4N`, 8 bytes, TEXCOORD 1) which pushes
the tangent frame and skin data to `+20/+24/+28/+32`.

**There is no NORMAL element in either layout** — see §5.

---

## 4. `renderengine::VertexFormat` codes

The 32-bit `format` field is an opaque enum value; its internal bit layout was
not decoded. Byte sizes are forced by the element offsets (they tile the stride
exactly with no gaps), and the interpretations below are all validated in §8.

| Code | Bytes | Decode |
|---|---|---|
| `0x001A215A` | 8 | `SHORT4` — raw big-endian `int16[4]` |
| `0x001A2286` | 4 | `UBYTE4` — raw `uint8[4]` |
| `0x002C2159` | 4 | `SHORT2N` — `int16[2] / 32768` |
| `0x002C23A5` | 8 | `SHORT4N` — `int16[4] / 32768` |
| `0x002A2190` | 4 | `PACKED11_11_10N` — signed 11·11·10, see §5 |

The leading byte pair looks like a family tag: `0x1A` on the two *raw integer*
formats and `0x2C` on the two *normalised* ones, with `0x2A` for the packed
vector. That grouping is a plausible pattern, not a proven encoding.

---

## 5. Decoding each attribute

### POSITION — `SHORT4`, scale 2⁻¹⁴, bias (0, 0.8, 0)

```python
x, y, z, w = int16_be[4]          # 8 bytes at the element offset
px = x / 16384.0
py = y / 16384.0 + 0.8
pz = z / 16384.0
```

`w` is read but **not part of the position** (§7).

Derivation: for every file and axis, `(bboxMax − bboxMin) / (int16Max −
int16Min)` comes out at `6.1032e-5 … 6.1053e-5`, i.e. `1/16384 = 6.10352e-5`
to within 0.02%, and `bboxMin − int16Min/16384` comes out at `0.79997 … 0.80009`
on Y and `< 2e-5` on X and Z. One quantisation step is `6.1e-5 m`, so all 96
bounds agree to under a single LSB. The bbox used is the `0x00EB0023` mesh bbox
(computed by the exporter from the *pre-quantisation* floats), which is why the
residuals are one-sided and sub-LSB.

### TEXCOORD — `SHORT2N`

`u = int16 / 32768`, `v = int16 / 32768`. Stored values are all positive and
land in `[0.0019, 0.9982]` across all 16 files. **`v` is top-down** (D3D
convention); flip to `1 − v` for OpenGL/glTF.

The hair's TEXCOORD 1 is `SHORT4N` — the same `/32768` on four components.

### TANGENT and BINORMAL — signed 11·11·10, **low bits first**

```python
u = uint32_be
x = signed(u        & 0x7FF, 11) / 1023.0     # bits  0..10
y = signed(u >> 11  & 0x7FF, 11) / 1023.0     # bits 11..21
z = signed(u >> 22  & 0x3FF, 10) /  511.0     # bits 22..31
```

`signed(v, b)` is two's complement over `b` bits; the divisor is `2^(b−1) − 1`
(symmetric normalisation).

Component order and normalisation were settled geometrically. With this decode
median `|tangent| = 0.9992`; the packing is definitely **not** the more common
high-bits-first / `DEC3N` arrangement, which yields `|t| ≈ 0.83` on the same
data. Note this is *not* the D3D `DEC3N` (10·10·10·2) format.

### NORMAL — not stored, derived

No NORMAL element is exported. The normal is the third axis of the tangent
frame:

```python
n = normalize(cross(tangent, binormal))
```

Validation: against the mesh's own area-weighted geometric vertex normals
(computed from the decoded positions and index buffer), this gives a **median
dot product of +0.9939** on Torso LOD0. The positive sign also confirms the
index buffer's triangle winding is counter-clockwise as stored.

3 vertices out of 14 566 (all in `Feet/0x000007cc`, a low LOD) ship a
**degenerate frame** with `binormal == −tangent` exactly, where the cross
product is undefined. This is authored data, not a decode error — both vectors
are individually unit length. `rx2_skeleton.py` falls back to the geometric
normal for those and reports them in `mesh['degenerate_tangent_frames']`.

### BLENDINDICES — `UBYTE4`

Four `uint8` in memory order. These are **palette-local**: they index the
mesh's `usedBoneIndices` list from `0x00EB0023 +0x4C` (see `RX2_FORMAT.md` §7),
*not* the file's bone array. To get a bone:

```python
bone = usedBoneIndices[blendIndex]      # -> index into parse_rx2()['bones']
```

`rx2_skeleton.py` exposes the raw values as `skin_indices` and the mapped ones
as `skin_bones`. All observed values are `< usedBoneCount` in all 16 files.

### BLENDWEIGHT — `UBYTE4`

Four `uint8`, divide by 255. The four bytes sum to exactly 255 for every one of
the 14 566 vertices, so the de-normalised weights sum to exactly 1.0. Byte *i*
of BLENDWEIGHT pairs with byte *i* of BLENDINDICES.

---

## 6. Where the position scale and bias come from

They are **not stored in the `.rx2`**. Searched and ruled out:

* the `0x00EB000D` InstanceInfo 4×4 is exactly identity;
* no float `0.8f` (`3F 4C CC CD`), `16384.0f`, or `1/16384f` appears anywhere
  in any of the 16 files;
* no `(1/16384, 1/16384, …)`, `(16384, 16384, …)` or `(0.8, 0.8, …)` vector
  constant exists in `sk82_na_f.xex`, and the only `posScale` symbol in the
  executable belongs to `renderengine::postfx::PfxHelper` (unrelated).

They are baked into the character vertex shader. The executable's type info
does confirm the mechanism: it contains
`vertex_quartet_sk8character<vec_converter_normfixed, vec_converter_11_11_10>`
(vertex size 32) and `vertex_quartet_sk8character_hair<…>` (vertex size 40) —
a **normalised-fixed-point** position converter and an **11·11·10** vector
converter, exactly matching what is on disk. `vec_converter_11_11_10` even
carries explicit `pack_shifts / pack_masks / unpack_shifts / unpack_masks /
unpack_scales / unpack_offsets` `__vector4` members.

Practical consequence: `POS_SCALE = 2**-14` and `POS_BIAS = (0, 0.8, 0)` are
properties of the *Skate character compressor*, shared by every character
asset, rather than of any individual file. Other asset classes (world geometry,
props) very likely use different constants — re-derive them against the
`0x00EB0023` bbox before trusting these on non-character `.rx2` files.

---

## 7. `0x000200EA` / `0x000200EB` / `0x00EB0023`

### `0x000200EA` — vertex buffer descriptor (0x28 bytes, 10 u32)

```
+0x00  u32   1
+0x04  u32   1
+0x08  u32[3] 0
+0x14  u32   0xFFFF0000
+0x18  u32   0x0000000F        flags (0x05 on the index buffer)
+0x1C  u32   0x1000_0000 | (byteSize + 2)     undecoded
+0x20  u32   byteSize          <- load-bearing
+0x24  u32   0
```

`vertexCount = byteSize / stride`, exact (remainder 0) in all 16 files.

### `0x000200EB` — index buffer descriptor (0x24 bytes, 9 u32)

```
+0x00  u32   0x20000002        low byte 2 == bytes per index
+0x04  u32   1
+0x08  u32[3] 0
+0x14  u32   0xFFFF0000
+0x18  u32   0x00000005        flags
+0x1C  u32   byteSize          allocated size, 16-byte padded
+0x20  u32   indexCount        <- load-bearing
```

### `0x00EB0023` — additional fields

`RX2_FORMAT.md` §7 documented `+0x00` bbox and `+0x48/+0x4C` used-bone list and
left `+0x20…+0x44` undecoded. Those fields are **section references and a draw
call**:

```
+0x20  u32   0
+0x24  u32   0x00800000        external handle (resolved via 0x00EB000B)
+0x28  u32   section index of the 0x000200E9 vertex declaration
+0x2C  u32   section index of the 0x00020081 declaration summary
+0x30  u32   section index of the 0x000200EB index buffer descriptor
+0x34  u32   section index of the 0x000200EA vertex buffer descriptor
+0x38  u32   1
+0x3C  u32   0x00800001        external handle (vertex buffer)
+0x40  u32   0x00800002        external handle (index buffer)
+0x44  u32   section-relative offset to the draw call
+0x48  u32   usedBoneCount
+0x4C  u32   section-relative offset to the uint16[] bone palette
```

Draw call at `+0x44` (4 u32):

```
+0x00  u32   4                 D3DPT_TRIANGLELIST
+0x04  u32   0                 start index?   (guess -- 0 in every asset)
+0x08  u32   0                 base vertex?   (guess -- 0 in every asset)
+0x0C  u32   indexCount        matches ibDesc.indexCount
```

Caveat on `+0x28…+0x34`: every shipped file uses the same section ordering
(`8, 9, 6, 4`), so these being *indices* rather than constants cannot be
uniquely proved from this sample. The values do resolve to exactly the right
section types in all 16 files. `rx2_skeleton.py` verifies the type code at the
referenced index and falls back to "first section of the wanted type".

### Still undecoded

* The position element's **`.w` component** (`int16`, always ≥ 0, range
  `[0, ~0.65·vertexCount]`). It scales with vertex count, so it looks like an
  index into a parallel per-vertex array — plausibly a morph-target or
  cloth/blend-shape remap — not a coordinate. Ignoring it is correct for
  rendering.
* `0x00020081` (16 bytes, `1, 1, numElements, 4`) — a summary of the
  declaration; redundant with `0x000200E9`.
* `VertexFormat` enum internal bit layout.
* VB/IB descriptor fields `+0x00 … +0x18`.

---

## 8. Validation results — all 16 files

`python rx2_skeleton.py --all ai_skater_01` → **16/16 parsed and validated**.
Checks enforced by `validate_geometry()`:

* every decoded position inside the `0x00EB0023` mesh bbox (1% slack) — **0
  violations out of 14 566 vertices**;
* `indexCount % 3 == 0` and every index `< vertexCount`;
* **0 degenerate triangles** across all 20 932 triangles;
* mean triangle edge length in the mm–cm band;
* blend weights sum to 1.0 — **max error 0.00000** on every file;
* blend indices `< usedBoneCount`;
* tangents, binormals and normals unit length to within 0.05;
* texcoords in range.

| File | Verts | Tris | Mean edge | Weight err | UV range |
|---|---:|---:|---:|---:|---|
| `Arm/0x000007c9` | 1890 | 3104 | 14.36 mm | 0.00000 | 0.0031 – 0.9934 |
| `Arm/0x000007ca` | 578 | 820 | 28.52 mm | 0.00000 | 0.0031 – 0.9911 |
| `Feet/0x000007cb` | 300 | 446 | 32.51 mm | 0.00000 | 0.0024 – 0.9971 |
| `Feet/0x000007cc` | 116 | 148 | 68.55 mm | 0.00000 | 0.0036 – 0.9971 |
| `Hair/0x000007cd` | 984 | 1282 | 33.01 mm | 0.00000 | 0.0019 – 0.9982 |
| `Hair/0x000007ce` | 685 | 656 | 46.98 mm | 0.00000 | 0.0019 – 0.9982 |
| `Organ/0x000007cf` | 218 | 396 | 4.78 mm | 0.00000 | 0.0110 – 0.9735 |
| `Organ/0x000007d0` | 26 | 20 | 16.50 mm | 0.00000 | 0.0888 – 0.9053 |
| `Pants/0x000007d1` | 1291 | 2204 | 37.57 mm | 0.00000 | 0.0060 – 0.9948 |
| `Pants/0x000007d2` | 276 | 438 | 78.47 mm | 0.00000 | 0.0085 – 0.9982 |
| `Rostral/0x000007d3` | 2957 | 5494 | 9.37 mm | 0.00000 | 0.0037 – 0.9980 |
| `Rostral/0x000007d4` | 238 | 277 | 39.81 mm | 0.00000 | 0.0045 – 0.9961 |
| `SkateBoard/0x000007d8` | 2090 | 2508 | 21.13 mm | 0.00000 | 0.0079 – 0.9963 |
| `SkateBoard/0x000007d9` | 699 | 489 | 40.78 mm | 0.00000 | 0.0085 – 0.9963 |
| `Torso/0x000007d5` | 1911 | 2302 | 39.11 mm | 0.00000 | 0.0111 – 0.9974 |
| `Torso/0x000007d6` | 307 | 348 | 84.73 mm | 0.00000 | 0.0111 – 0.9945 |
| **Total** | **14 566** | **20 932** | | | |

The second file in each folder is the low LOD (larger mean edge, ~1/4 the
triangles) — except `Organ`, where the LOD1 is a 20-triangle stub.

### Independent cross-check: vertex ↔ bone proximity

Distance from each vertex to the weight-blended **bind position** of the bones
it is skinned to. This jointly exercises positions, blend indices, blend
weights, the palette remap, and the inverse-bind-pose matrices from
`RX2_FORMAT.md` — a bug in any one of them would blow this up.

| File | Median | p95 | Max |
|---|---:|---:|---:|
| `Arm/0x000007c9` | 0.023 m | 0.173 m | 0.247 m |
| `Feet/0x000007cb` | 0.120 m | 0.203 m | 0.230 m |
| `Hair/0x000007cd` | 0.139 m | 0.192 m | 0.203 m |
| `Organ/0x000007cf` | 0.038 m | 0.048 m | 0.050 m |
| `Pants/0x000007d1` | 0.155 m | 0.286 m | 0.367 m |
| `Rostral/0x000007d3` | 0.076 m | 0.148 m | 0.182 m |
| `SkateBoard/0x000007d8` | 0.042 m | 0.426 m | 0.453 m |
| `Torso/0x000007d5` | 0.156 m | 0.219 m | 0.246 m |

Every figure is anatomically right: the mouth interior (`Organ`) sits within
5 cm of its face bones, the torso within ~16 cm (a torso radius), the pants
reach 0.37 m (hip to knee), and the skateboard tops out at 0.453 m — exactly
half the 0.90 m deck, which is rigid-bound to the single `Skateboard_Root`
bone at its centre.

---

## 9. Minimal decode recipe

```python
from rx2_skeleton import parse_rx2_meshes

for mesh in parse_rx2_meshes("ai_skater_01/Torso/0x000007d503e387df.rx2"):
    mesh["positions"]     # [(x, y, z)] metres, model space
    mesh["indices"]       # flat triangle list, 3 per triangle
    mesh["normals"]       # [(x, y, z)] unit, derived cross(tangent, binormal)
    mesh["tangents"]      # [(x, y, z)] unit
    mesh["binormals"]     # [(x, y, z)] unit
    mesh["uvs"]           # [(u, v)] v is top-down
    mesh["uvs2"]          # hair only
    mesh["skin_indices"]  # [(i, i, i, i)] into mesh['used_bone_indices']
    mesh["skin_bones"]    # [(b, b, b, b)] into parse_rx2()['bones']
    mesh["skin_weights"]  # [(w, w, w, w)] sums to 1.0
```

To write an OBJ, flip V (`1 − v`) and emit 1-based indices. To skin a vertex to
a pose, `sum(w_i * (v * IBP[bone_i] * pose[bone_i]))` using the row-vector
matrix convention from `RX2_FORMAT.md` §5.
