# Skate 2 (Xbox 360) — Exact SQT → Local → World transform

Reverse engineered from `sk82_na_f.xex` (imagebase `0x82000000`).

All VMX128 register numbers below were decoded **from raw instruction words**, not from IDA's
pseudocode. This matters: IDA's VMX128 disassembly renders the `VD` and `VB` fields correctly but
**inflates the `VA` field by 32** whenever encoding bit 26 (`VA128h`) is set, and it prints VA-form
instructions (`vmaddfp`, `vnmsubfp`) in raw field order `VD, VA, VB, VC` rather than PowerPC
mnemonic order `VD, VA, VC, VB`.

Decoder used (PowerPC bit numbering, bit 0 = MSB):

```
VD128 = bits[6:10]  | (bits[28:29] << 5)
VA128 = bits[11:15] | (bits[26] << 5) | (bits[21] << 6)
VB128 = bits[16:20] | (bits[30:31] << 5)
```

Validation: with this decoder **every** `vor128 vD, vA, vB` in `SQTtoLocal` satisfies `VA == VB`
(i.e. is a well-formed register move). Under IDA's numbering none of them do. The decoder also
reproduces IDA's `lvx128`/`stvx128` vector and GPR operands exactly.

---

## Answers

### Q1 — Quaternion component order: **(x, y, z, w)** — w is the LAST float (offset +0x0C)

**CONFIRMED.**

After the 4×4 SoA transpose in `SQTtoLocal`, the four transposed quaternion component vectors are:

| reg | contents | source |
|---|---|---|
| `v43` | component 0 of all 4 quats | `vmrghw128 v43, v36, v34` @ `0x828360a4` |
| `v47` | component 1 | `vmrglw128 v47, v36, v34` @ `0x82836094` |
| `v45` | component 2 | `vmrghw128 v45, v35, v33` @ `0x8283609c` |
| `v41` | component 3 | `vmrglw128 v41, v35, v33` @ `0x828360ac` |

The three diagonal terms are built at `0x828360fc`–`0x82836168`:

```
0x828360b4  vmulfp128 v36, v47, v47     ; C1*C1
0x828360bc  vmulfp128 v34, v45, v45     ; C2*C2
0x828360e4  vmulfp128 v37, v43, v43     ; C0*C0
0x828360fc  vaddfp128 v10, v36, v34     ; C1² + C2²
0x82836108  vaddfp128 v9,  v37, v34     ; C0² + C2²
0x8283610c  vaddfp128 v8,  v37, v36     ; C0² + C1²
0x82836120  vnmsubfp  v7, v10, v0, v13  ; v7 = v0 - v10*v13 = 1 - 2(C1²+C2²)
0x82836140  vnmsubfp  v6, v9,  v0, v12  ; v6 = 1 - 2(C0²+C2²)
0x82836168  vnmsubfp  v5, v8,  v0, v11  ; v5 = 1 - 2(C0²+C1²)
```

`C3` is **never squared** and never appears in a diagonal term — it is the scalar part.
Matching against `m00 = 1-2(y²+z²)`, `m11 = 1-2(x²+z²)`, `m22 = 1-2(x²+y²)` gives
**C0 = x, C1 = y, C2 = z, C3 = w**.

Constants (all CONFIRMED): `v0 = 1.0f`, `v63 = v13 = v12 = v11 = 2.0f`, `v62 = 0.0f`.
Built at `0x82835fcc`–`0x82835fe8` via `vspltisw128` + `vcuxwfp128` (int→float, shift 0).

**Two independent cross-confirmations elsewhere in the engine:**

- `AnimCommandSystem::AddSQT` @ `0x823832a8`: `vspltw v12, v13, 3` splats **lane 3** of a
  `mQuat` as the scalar for the quaternion-product term
  `w = A.w*B.w - dot3(A.xyz, B.xyz)` (`vmsum3fp128 v49, v13, v0` then `vsubfp128 v47, ..., v49`).
- `vmsum3fp128` sums lanes 0,1,2 only → the vector part is lanes 0–2.

### Q2 — Matrix convention: **row-vector, row-major. Translation in row 3 (`m[12..14]`)**

**CONFIRMED**, three ways:

1. **The type itself.** `rw::math::vpu::Matrix44` (size 64) = `{ xAxis@0x00, yAxis@0x10, zAxis@0x20, wAxis@0x30 }`,
   each a `Vector4`. Rows are the transformed basis vectors; `wAxis` is the translation.
2. **`SQTtoLocal` stores `mTrans` into offset `0x30`** and forces its `w` lane to `1.0f`
   (stack round-trip: `stvx128` to scratch, `stfs f0` at scratch+0x0C where
   `f0 = *(float*)0x82000A10 = 0x3F800000 = 1.0f`, reload, store to matrix+0x30).
   Rows 0–2 get `w = 0` (merged in from the zero register `v62`).
   Evidence: `0x82836260`/`0x82836264` (bone 0), `0x82836268`/`0x8283626c`, `0x82836270`/`0x82836280`,
   `0x82836298`/`0x8283629c`.
3. **`LocaltoGlobal` splats lanes 0,1,2 of the child's row 3** as the coefficients of the parent's
   rows 0,1,2 and seeds the accumulator with the parent's row 3 — which is only meaningful if row 3
   is the translation and `m33 == 1`.

Row 0 of the output matrix is assembled at `0x828361ac` as `(m00, m01, m02, 0)`:

```
0x82836198  vmrghw128 v40, v49, v37   ; [m00(b0), m02(b0), m00(b1), m02(b1)]
0x82836194  vmrghw128 v43, v38, v62   ; [m01(b0), 0,       m01(b1), 0      ]
0x828361ac  vmrghw128 v35, v40, v43   ; [m00(b0), m01(b0), m02(b0), 0      ]
0x828361c8  stvx128   v35, r0, r9     ; -> M[i+0] + 0x00
```

So the stored 3×3 is

```
row0 = ( 1-2(y²+z²),  2(xy+wz),    2(xz-wy)  )
row1 = ( 2(xy-wz),    1-2(x²+z²),  2(yz+wx)  )
row2 = ( 2(xz+wy),    2(yz-wx),    1-2(x²+y²))
row3 = ( tx, ty, tz, 1 )
```

Sanity check: for `q = (0,0,sin(θ/2),cos(θ/2))` this gives `row0 = (cosθ, sinθ, 0)`, i.e. under
`v' = v·M` the x-axis rotates toward +y — a positive right-handed rotation about +z. Standard.

> **This is the most likely cause of the "gross posture right, individual bones wrong" symptom.**
> The stored 3×3 is the **transpose** of the textbook column-vector quaternion matrix. If your
> viewer uses `v' = M·v`, you must transpose (or equivalently negate all the `w`-cross terms).

### Q3 — Scale: applied, and it is **S · R** in row-vector order (scale rows of R)

**CONFIRMED.** After the scale transpose, `Sx = v39`, `Sy = v32`, `Sz = v35`
(`0x828360c4`, `0x828360cc`, `0x828360dc`). Then:

```
0x8283612c  vmulfp128 v49, v7,  v39   ; Sx * (1-2(yy+zz))   -> m00
0x82836150  vmulfp128 v38, v33, v39   ; Sx * 2(xy+wz)       -> m01
0x82836158  vmulfp128 v37, v47, v39   ; Sx * 2(xz-wy)       -> m02
0x82836184  vmulfp128 v36, v45, v32   ; Sy * 2(xy-wz)       -> m10
0x8283618c  vmulfp128 v34, v6,  v32   ; Sy * (1-2(xx+zz))   -> m11
0x82836188  vmulfp128 v33, v43, v32   ; Sy * 2(yz+wx)       -> m12
0x8283619c  vmulfp128 v32, v41, v35   ; Sz * 2(xz+wy)       -> m20
0x82836190  vmulfp128 v47, v40, v35   ; Sz * 2(yz-wx)       -> m21
0x828361a4  vmulfp128 v45, v5,  v35   ; Sz * (1-2(xx+yy))   -> m22
```

Each scale component multiplies **one entire row**. In row-vector algebra that is
`M = S · R · T` (`S` = `diag(sx,sy,sz,1)`). Translation is **not** scaled and **not** rotated —
it is written verbatim into row 3.

Equivalent column-vector statement: `M_col = T · R · S`, i.e. scale is applied first in object space.

`mScale.w` (lane 3) is never read.

### Q4 — `LocaltoGlobal`: **`global_child = local_child × global_parent`** (row-vector)

**CONFIRMED.** `LocaltoGlobal(int numBones, int *ParentBones, int TrajNode, const Matrix44 *Min, Matrix44 *Mout)`
@ `0x828362a8`.

Per bone `i` the parent's rows are loaded from **`Mout`** (already-computed globals), at
`Mout + parent*64` (`slwi r6, r6, 6` @ `0x82836324`; `add r10, r6, r7` @ `0x82836334`, `r7 = Mout`).
The child's rows come from `Min`.

The accumulation (registers verified from bytes; `vmaddfp vD = VA*VC + VB`):

```
P0 = Parent.row0, P1 = Parent.row1, P2 = Parent.row2, P3 = Parent.row3

v9  = P0 * splat(L.row0.x)                      0x8283635c  vmulfp128 v9, v0, v57
v6  = P0 * splat(L.row1.x)                      0x82836368
v4  = P0 * splat(L.row2.x)                      0x82836370
v8  = P0 * splat(L.row3.x) + P3                 0x82836360  vmaddfp v8, v0, v10, v13
                                                            -> word 0x1100536E:
                                                               VD=8 VA=0 VB=10 VC=13
                                                               => v8 = v0*v13 + v10
v30 = P1 * splat(L.row0.y) + v9                 0x8283638c  (word 0x13C04AEE: VD=30 VA=0 VB=9 VC=11)
v28 = P1 * splat(L.row1.y) + v6                 0x82836394
v27 = P1 * splat(L.row2.y) + v4                 0x82836398
v29 = P1 * splat(L.row3.y) + v8                 0x82836390

v26 = P2 * splat(L.row0.z) + v30   -> Mout[i].row0   store 0x828363ac
v24 = P2 * splat(L.row1.z) + v28   -> Mout[i].row1   store 0x828363b4
v23 = P2 * splat(L.row2.z) + v27   -> Mout[i].row2   store 0x828363b8
v25 = P2 * splat(L.row3.z) + v29   -> Mout[i].row3   store 0x828363b0
```

That is exactly `G[i].row_r = Σ_c L[i][r][c] · P.row_c`, with `L[i][r][3]` treated as
`(0,0,0,1)` — i.e. **`G[i] = L[i] · G[parent[i]]`** with row vectors.

In column-vector form that is `G_col[i] = G_col[parent] · L_col[i]` (parent on the left).

**Root handling (important):** a bone is treated as a root — `Mout[i] = Min[i]` verbatim — when
```
ParentBones[i] == -1     (0x82836314  cmpwi cr6, r6, -1)
  OR
ParentBones[i] == TrajNode  (0x8283631c  cmpw cr6, r6, r5)
```
The second condition detaches bones parented to the trajectory node. Copy branch at `0x828363c0`.

**Ordering requirement:** parents are read from the *output* array, so `parent[i] < i` must hold.
`Pose` runs the whole thing **in place** (`Min == Mout`), which only works under that invariant.

### Q5 — Is the SQT rotation the complete local rotation? **Yes for this code path** — but read the caveat

**CONFIRMED for the transform pipeline; INFERRED (with a caveat) for the data pipeline.**

`AnimCore::Anim_Tools::Pose(numBones, ParentBones, {matrixArray, trajNode}, sqt)` @ `0x828363f8`
is byte-identical to `SQTtoLocal` followed by `LocaltoGlobal`, inlined and run in place. Its
**only** inputs are the SQT array and the parent-index array. Confirmed at the call site
`AnimCmdSys::AnimCommandSystem::Pose` @ `0x82834548`:

```c
Anim_Tools::Pose(pImpl->mSkel.pImpl->mNbBones,
                 pImpl->mSkel.pImpl->mParents.mVector,
                 {mDataBuff->mGlobalMatrices->mMatrices[NextLoc].mVector,
                  pImpl->mSkel.pImpl->mTrajNode},
                 mVector /* the top SQT buffer */);
```

Neither `SQTtoLocal`, `LocaltoGlobal`, nor `Pose` reads any bind/reference pose. The SQT it is
handed **is** the complete local transform.

**Caveat — where the SQT array comes from.** The SQT handed to `Pose` is the top of an SQT stack
produced by an animation evaluation graph, and that graph *can* contain a bind-pose base layer:

- `Andale::Animatable::AddBindPose` @ `0x82b4d2f8` builds a two-node tree:
  an `Andale::Pose` node holding `this->mBindPose`, wrapped in an **`Andale::AddSQT`** node whose
  children are the animation and that bind-pose node.
- `AnimCommandSystem::AddSQT` @ `0x82382c58` (IMMEDIATE branch, loop `0x82383220`–`0x823832ec`)
  composes two SQT buffers as **transform concatenation**:
  - `dst.mScale = A.mScale * B.mScale` (componentwise, `0x82383228`–`0x82383230`)
  - `dst.mQuat  = A.mQuat ⊗ B.mQuat` (Hamilton product; scalar term
    `A.w*B.w - dot3(A.xyz,B.xyz)` at `0x823832d0`, inserted into lane 3 by `vrlimi128 v22, v47, 1, 1`)
  - `dst.mTrans = rotate(quat, other.mTrans) + own.mTrans` (`vaddfp128 v63, v29, v57` @ `0x82383290`)

So: **an animation routed through `AddBindPose` is a delta composed onto the bind pose; an
animation not routed through it is absolute.** The `Pose` math is the same either way. Which of the
two applies to a given `.abin` is a property of how that clip is wired into the graph, and I did
**not** trace that to a definitive per-clip answer. Flagged as uncertain — see the experiment below.

I also did not fully disambiguate which `AddSQT` operand is the parent vs. child in the composition
(the node stores the animation pointer in two slots, `+0x0C` and `+0x14`, with the bind-pose node at
`+0x10`), nor the left/right operand mapping of the `LeftToRight` flag. If you need additive support,
that is the remaining piece to nail down.

### Q6 — Does `mTrans` fully define the local translation? **Yes — nothing else is added or substituted**

**CONFIRMED for the transform.** `mTrans` is copied verbatim into row 3 with `w := 1.0`. No rest
translation, no bone-offset table, no length scaling is applied anywhere in `SQTtoLocal` / `Pose`.

**`Andale::HierarchyData` contains no pose data at all** (size 12):

```c
struct Andale::HierarchyData {
  uint16_t mNbBones;        // +0x00
  uint16_t mHasTrajectory;  // +0x02
  uint32_t mNbParts;        // +0x04
  int      mParents[1];     // +0x08  (variable length)
};
```

Just topology. There is nowhere in the skeleton for rest translations to live.

**But — and this is the part that matters for your ~6-of-36 observation — the SQT array is
pre-seeded and only partially overwritten.** `Sk8::SkaterPresentation::ReadSkater` @ `0x823857a0`
decompresses quaternions into `qPtr` and translations into `tPtr`, then scatters them into a
**stride-48 SQT array** (`a28`) per body part:

- **Torso, Head, Arms, Legs, Skateboard, LeftHand, RightHand** — writes **only** `+0x10` (`mQuat`).
  e.g. `0x823859c8`: `r10 = &a28[48*firstBone + 16]`, loop stores `*qPtr++` at stride 48.
  `mScale` (+0x00) and `mTrans` (+0x20) are **left untouched**.
- **Skateboard_Trucks** — writes both `mQuat` (+0x10) and `mTrans` (+0x20) (`0x82385c38`–`0x82385c60`).
- **Face0/1/2** — writes a blended quat and trans computed against `srcSQT`.

The array is then handed to the command system via
`AnimCommandSystemImpl::SetData(pImpl, SQTID, a28, 0)` @ `0x82386474`.

**Conclusion for your viewer:** the engine expects a *fully populated* 48-byte-per-bone SQT array.
For bones whose animation frame carries no translation channel, the translation comes from whatever
seeded that array — a fixed/reference SQT buffer (`mDataBuff->mFixedSQTs->mSqts[...]`, see
`AnimCommandSystem::RegisterFixedSQT` @ `0x82834620`) or a bind-pose layer — **not** from zero and
**not** from the hierarchy. If your `.abin` reader leaves those `mTrans` at zero you will collapse
every unanimated bone onto its parent's origin, which is precisely the "individual bones wrong"
failure mode.

---

## Exact pseudocode

**Stated convention for everything below: row-major storage, row-vector math (`v' = v · M`),
translation in row 3. All floats are big-endian (`>f4`) in the Xbox 360 data.**

### `SQTtoLocal(numBones, M, sqt)` @ `0x82835f40`

The real function processes 4 bones at a time in structure-of-arrays form and actually iterates
`ceil(numBones/4)*4` bones (reading past the end of the array — harmless in-engine). Scalar
equivalent:

```
for i in range(numBones):
    sx, sy, sz, _  = sqt[i].mScale     # floats at +0x00, +0x04, +0x08  (+0x0C unused)
    x,  y,  z,  w  = sqt[i].mQuat      # floats at +0x10, +0x14, +0x18, +0x1C   <-- w LAST
    tx, ty, tz, _  = sqt[i].mTrans     # floats at +0x20, +0x24, +0x28  (+0x2C overwritten with 1.0)

    # NOTE: no normalization of the quaternion is performed by the engine.

    M[i][0][0] = sx * (1.0 - 2.0*(y*y + z*z))
    M[i][0][1] = sx * (2.0 * (x*y + w*z))
    M[i][0][2] = sx * (2.0 * (x*z - w*y))
    M[i][0][3] = 0.0

    M[i][1][0] = sy * (2.0 * (x*y - w*z))
    M[i][1][1] = sy * (1.0 - 2.0*(x*x + z*z))
    M[i][1][2] = sy * (2.0 * (y*z + w*x))
    M[i][1][3] = 0.0

    M[i][2][0] = sz * (2.0 * (x*z + w*y))
    M[i][2][1] = sz * (2.0 * (y*z - w*x))
    M[i][2][2] = sz * (1.0 - 2.0*(x*x + y*y))
    M[i][2][3] = 0.0

    M[i][3][0] = tx
    M[i][3][1] = ty
    M[i][3][2] = tz
    M[i][3][3] = 1.0
```

### `LocaltoGlobal(numBones, ParentBones, TrajNode, Min, Mout)` @ `0x828362a8`

```
# Requires parent[i] < i for all i (the engine reads parents out of Mout).
# Safe to call with Mout is Min (that is what Pose does).

for i in range(numBones):
    p = ParentBones[i]
    if p == -1 or p == TrajNode:
        Mout[i] = Min[i]                      # root: local == global
        continue

    L = Min[i]
    P = Mout[p]                               # parent's ALREADY-GLOBAL matrix

    for r in range(3):                        # rows 0..2: pure linear part
        Mout[i][r] = ( L[r][0] * P[0]
                     + L[r][1] * P[1]
                     + L[r][2] * P[2] )       # vector ops over all 4 lanes

    Mout[i][3] = ( L[3][0] * P[0]
                 + L[3][1] * P[1]
                 + L[3][2] * P[2]
                 + P[3] )                     # implicit L[3][3] == 1
```

This is plain `Mout[i] = Min[i] @ Mout[p]` for 4×4 row-vector matrices whose 4th column is
`(0,0,0,1)`.

### `Pose(numBones, ParentBones, {M, TrajNode}, sqt)` @ `0x828363f8`

```
SQTtoLocal(numBones, M, sqt)
LocaltoGlobal(numBones, ParentBones, TrajNode, M, M)   # in place
```
Verified instruction-for-instruction against the two standalone functions.

---

## How to implement in Python

```python
import numpy as np

def sqt_to_local(scale, quat, trans):
    """scale (N,3or4), quat (N,4) as (x,y,z,w), trans (N,3or4) -> (N,4,4) row-vector matrices."""
    n = len(quat)
    x, y, z, w = quat[:, 0], quat[:, 1], quat[:, 2], quat[:, 3]
    sx, sy, sz = scale[:, 0], scale[:, 1], scale[:, 2]

    M = np.zeros((n, 4, 4), dtype=np.float64)

    M[:, 0, 0] = sx * (1.0 - 2.0 * (y*y + z*z))
    M[:, 0, 1] = sx * (2.0 * (x*y + w*z))
    M[:, 0, 2] = sx * (2.0 * (x*z - w*y))

    M[:, 1, 0] = sy * (2.0 * (x*y - w*z))
    M[:, 1, 1] = sy * (1.0 - 2.0 * (x*x + z*z))
    M[:, 1, 2] = sy * (2.0 * (y*z + w*x))

    M[:, 2, 0] = sz * (2.0 * (x*z + w*y))
    M[:, 2, 1] = sz * (2.0 * (y*z - w*x))
    M[:, 2, 2] = sz * (1.0 - 2.0 * (x*x + y*y))

    M[:, 3, :3] = trans[:, :3]
    M[:, 3, 3]  = 1.0
    return M


def local_to_global(local, parents, traj_node=-1):
    """local (N,4,4) row-vector; parents (N,) ints. Requires parents[i] < i."""
    g = np.empty_like(local)
    for i in range(len(local)):
        p = parents[i]
        if p == -1 or p == traj_node:
            g[i] = local[i]
        else:
            g[i] = local[i] @ g[p]      # CHILD on the LEFT
    return g
```

**Composition order, written out.** In row-vector terms the local matrix is

```
L = S · R · T          (S = diag(sx,sy,sz,1), T = translation in row 3)
```

and the world matrix is

```
W[i] = L[i] · L[parent] · L[grandparent] · … · L[root]
```

i.e. the child is always on the **left**.

**If your viewer uses column vectors (`v' = M @ v`)** — the common case in Python/glTF/Blender —
transpose everything and reverse the products:

```python
Lc = np.transpose(L, (0, 2, 1))       # translation now in column 3
Wc[i] = Wc[parent] @ Lc[i]            # parent on the LEFT
```

Both formulations give identical world-space bone positions; do not mix them.

**Reading the data:** Xbox 360 is big-endian. Use `np.frombuffer(buf, dtype='>f4')`. A `Matrix44`
is 64 bytes, an `SQTDataInternal` is 48 bytes laid out
`mScale@0x00 (16B) | mQuat@0x10 (16B) | mTrans@0x20 (16B)`.

**Transform a skinned vertex:** `v_world = v_bind @ inv_bind[i] @ W[i]` (row vectors). The engine
keeps inverse bind matrices separately —
`cPresVehicle::GetInvBindPoseMatrixBuffer` @ `0x8267a298`,
`cLivingWorldPresEntityManager::InitPresPedestrianInvBindPose` @ `0x8267cfb0` — they are **not**
part of the `Pose` path.

---

## Remaining uncertainty, and how to settle it

Everything in Q1–Q4 is traced instruction-by-instruction and I consider it settled. The open
question is Q5/Q6's *data* half: **for a given `.abin`, is the per-frame SQT absolute or a delta on
a reference pose, and where do the missing `mTrans` values come from?**

Three discriminating experiments, cheapest first:

1. **Identity test.** Take a bone that has a non-identity `mQuat` but *no* translation channel, and
   a frame where that `mQuat` is (numerically) identity. If the clip is absolute, the bone's local
   matrix should then be pure translation — and if the file's `mTrans` for it is `(0,0,0)`, the bone
   will sit exactly on its parent's origin. Render it: if limbs collapse to joints, the translations
   must be sourced externally and the clip is being fed an incomplete SQT.

2. **Bind-pose substitution.** Populate `mTrans` for every unanimated bone from the character's bind
   pose (decompose the inverse-bind matrices you already have: `bind = inv(inv_bind)`, then
   `local_bind[i] = bind[i] @ inv(bind[parent])` in row-vector order, and take its row 3). Re-render.
   If the posture becomes correct, Q6's practical answer is "seed from bind pose" and the clip is
   absolute — no `AddSQT` composition needed.

3. **Additive test (only if 2 fails).** Compose the frame SQT onto the bind SQT using the `AddSQT`
   semantics from `0x82383220`:
   `S = S_a*S_b`, `Q = Q_a ⊗ Q_b`, `T = rotate(Q_a, T_b) + T_a`, trying both operand orders.
   If one order snaps the pose into place, that clip is routed through `AddBindPose`.

My prior, from `ReadSkater` writing quaternions only into a pre-seeded stride-48 array, is that
**experiment 2 is the one that will work** — the SQT buffer is seeded with a reference pose
(scale = 1, quat = identity or bind rotation, trans = bind offsets) and each animation overwrites
only the channels it actually carries.

---

## Appendix — key addresses

| Address | Symbol |
|---|---|
| `0x82835f40` | `AnimCore::Anim_Tools::SQTtoLocal` |
| `0x828362a8` | `AnimCore::Anim_Tools::LocaltoGlobal` |
| `0x828363f8` | `AnimCore::Anim_Tools::Pose` (SQTtoLocal + LocaltoGlobal inlined, in place) |
| `0x828368b8` | `AnimCore::Anim_Tools::PoseWithMatMult` |
| `0x82834178` | `AnimCmdSys::AnimCommandSystem::Pose` (call site, `0x82834548`) |
| `0x82382c58` | `AnimCmdSys::AnimCommandSystem::AddSQT` (SQT composition, loop @ `0x82383220`) |
| `0x82834620` | `AnimCmdSys::AnimCommandSystem::RegisterFixedSQT` |
| `0x823857a0` | `Sk8::SkaterPresentation::ReadSkater` |
| `0x82b4d2f8` | `Andale::Animatable::AddBindPose` |
| `0x82b4d1f0` | `Andale::Animatable::GetBindpose` |
| `0x82000A10` | `float 1.0f` (the `w` constant used by `SQTtoLocal`) |
