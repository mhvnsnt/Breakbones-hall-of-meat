# Skate 2 (Xbox 360) — `Andale::AddSQT` exact semantics

Reverse engineered from `sk82_na_f.xex` (imagebase `0x82000000`).
Companion to `SQT_TRANSFORM.md`, which establishes the SQT layout, the quaternion component
order `(x,y,z,w)`, and the row-vector / row-major matrix convention. Everything here uses
those conventions.

**Bottom line:** `AddSQT` is an exact **rigid-transform concatenation**, not a blend.
There is **no weight, no mask, and no normalization**. In row-vector matrix terms it is

```
M_result = M_operandA @ M_operandB     (operand A on the LEFT)
```

and for the bind-pose graph built by `Sk8::Skater::SkaterAnim::AddBindPose`, operand A is the
**animation clip** and operand B is the **reference pose** — i.e. exactly `M_clip @ M_tpose`.
**This confirms the empirical finding.** See §7.

---

## 0. VMX128 decoding note (read this before checking any citation)

All register numbers below were decoded **from raw instruction words**, not from IDA's rendering.
IDA renders `VD` and `VB` correctly but **inflates `VA` by 32** when encoding bit 26 is set, and
prints VA-form instructions (`vmaddfp`, `vnmsubfp`) in raw field order `VD,VA,VB,VC` instead of
mnemonic order `VD,VA,VC,VB`.

```
VD128 = bits[6:10]  | (bits[28:29] << 5)
VA128 = bits[11:15] | (bits[26] << 5) | (bits[21] << 6)
VB128 = bits[16:20] | (bits[30:31] << 5)

vmaddfp   VD,VA,VB,VC (raw)  =>  vD = vA*vC + vB
vnmsubfp  VD,VA,VB,VC (raw)  =>  vD = vB - vA*vC
```

Validation on this function: every `vor128` decodes to `VA == VB` (a register move) —
`0x82383258`, `0x82383260`, `0x82383264`, `0x823833d0`, `0x823833d8`, `0x823833e8`,
`0x82838a30`, `0x82838a34`. Under IDA's numbering none of them do.

Two idioms recur throughout and are worth naming up front:

* `vpermwi128 vD, vB, 0x63` — immediate `0x63 = 0b01|10|00|11` = lanes `(1,2,0,3)`, i.e. the
  **`yzx` shuffle**. Combined as `cross(a,b) = yzx( a*yzx(b) - yzx(a)*b )`.
* The **quaternion-rotate-vector** sequence
  `rotate(q,v) = v + 2*cross(q.xyz, cross(q.xyz,v) + q.w*v)`, which is `q v q⁻¹` for unit `q`
  (Hamilton convention, active rotation).

---

## 1. The node and which child is which

`Andale::AddSQT` (size 24) — names come from the binary's own symbols:

| offset | field | contents (via `AddBindPose`) |
|---|---|---|
| `+0x00` | `Andale::Animation` base (vftable) | |
| `+0x0C` | **`mOperandA`** | the **animation clip** |
| `+0x10` | **`mOperandB`** | the **bind / reference pose** (`Andale::Pose` node) |
| `+0x14` | `mMotionOperand` | used only to pick the child evaluation order |

**CONFIRMED** at `Sk8::Skater::SkaterAnim::AddBindPose` @ `0x82a9b200`:

```c
*(_DWORD *)v5 = &Andale::Pose::`vftable';      // 0x82a9b248   v5 = pose node
*((_DWORD *)v5 + 3) = this->mBindPose;         // 0x82a9b288
*(_DWORD *)v7 = &Andale::AddSQT::`vftable';    // 0x82a9b2a4   v7 = the AddSQT node
*((_DWORD *)v7 + 3) = anim;                    // 0x82a9b2dc   +0x0C mOperandA = clip
*((_DWORD *)v7 + 5) = anim;                    // 0x82a9b2e0   +0x14 mMotionOperand = clip
*((_DWORD *)v7 + 4) = v5;                      // 0x82a9b2e4   +0x10 mOperandB = bind pose
```

The same function stacks two more `AddSQT` nodes for `mBoardBackwards` (`0x82a9b39c`–`0x82a9b3a4`)
and `mBoardBackwardsIk` (`0x82a9b450`–`0x82a9b458`). Those pose names appear verbatim as pose
blocks in the shipped `.abin` files (`RIG_TPOSE`, `BOARD_BACKWARDS`, `BOARD_BACKWARDS_IK`) — an
independent confirmation that this is the graph the data is authored for.

### `Andale::AddSQT::Eval` @ `0x82383610`

```
82383628  lwz r11, 0x14(r31)          ; mMotionOperand
8238362c  lwz r3,  0x0C(r31)          ; mOperandA
82383630  cmplw cr6, r11, r3
82383634  bne cr6, loc_82383678

;--- mMotionOperand == mOperandA ---------------------------------
82383638..82383644   Eval(mOperandA)      ; pushed FIRST
82383654..8238366c   Eval(mOperandB)      ; pushed SECOND (top of stack)
82383670  li r5, 1                     ; LeftToRight = TRUE
82383674  b loc_823836B8

;--- otherwise ---------------------------------------------------
82383678..82383688   Eval(mOperandB)      ; pushed FIRST
82383698..823836b0   Eval(mOperandA)      ; pushed SECOND (top of stack)
823836b4  li r5, 0                     ; LeftToRight = FALSE

823836b8  li r4, 1                     ; ChannelFromFirstOperand = TRUE
823836bc  lwz r3, 0(r30)
823836c0  bl AnimCmdSys::AnimCommandSystem::AddSQT(bool,bool)
```

**The `LeftToRight` flag exists purely to cancel out the differing push order.** §3 proves that
both branches produce the identical formula in terms of `mOperandA` / `mOperandB`. So the flag can
be ignored entirely when reimplementing.

*(Aside: `ChannelFromFirstOperand` — parameter `r4` — is never read in `AnimCommandSystem::AddSQT`;
it is overwritten at `0x82382c9c` / `0x823830d0` before any use. Dead in this build. `Eval` always
passes 1.)*

---

## 2. Where the arithmetic lives

`AnimCmdSys::AnimCommandSystem::AddSQT(bool ChannelFromFirstOperand, bool LeftToRight)`
@ `0x82382c58` branches at `0x82382c98` on `pImpl->[0x60]`:

* `!= 0` → **record a command** (opcode **8**) into the command buffer for the deferred job path.
* `== 0` → **compute immediately** in-line, in one of two SIMD loops selected by `LeftToRight`
  at `0x82383160`.

There are therefore **three independent implementations** of the same operation in the binary.
All three were decoded and **all three agree exactly**:

| # | where | condition |
|---|---|---|
| 1 | loop `0x82383220`–`0x823832ec` | immediate, `LeftToRight == 1` |
| 2 | loop `0x823833a8`–`0x82383474` | immediate, `LeftToRight == 0` |
| 3 | `AnimCmdSys::ACSsqtBlend_job` @ `0x82838050`, **switch case 8** @ `0x828389a8`–`0x82838aec` | deferred / job |

### Operand plumbing, immediate path

Stack unpack @ `0x823830e0`–`0x82383114` (`B[]` = location stack, `n` = count, `B[n-1]` = last
pushed):

```
823830e4  lwz  r11, 8(r9)          ; n
82383104  lwzx r27, r9, r7         ; A[n-2]  (fixed/temp flag)
82383108  lwz  r31, -4(r6)         ; B[n-1]  <- LAST pushed
8238310c  lwzx r30, r7, r10        ; B[n-2]  <- FIRST pushed
82383114  lwz  r25, -4(r5)         ; A[n-1]
```

Combined with `Eval`'s push order:

| `LeftToRight` | `B[n-2]` (first pushed) | `B[n-1]` (top) | loop used |
|---|---|---|---|
| 1 | `mOperandA` (clip) | `mOperandB` (pose) | loop 1 |
| 0 | `mOperandB` (pose) | `mOperandA` (clip) | loop 2 |

Loop 1 uses **`B[n-1]`** as the rotating/outer operand; loop 2 uses **`B[n-2]`**. In both cases
that resolves to **`mOperandB`**. The roles are identical.

### Operand plumbing, job path

`SQTProcessEngine::EnQueueCmd` @ `0x823690a0` writes `SQTOpData.cmdtype = Bcmd >> 27` (`0x823691cc`),
and decodes the two operand indices as
`SQTInput1 = mDataPtr >> 20` (`0x823692c4`) and `SQTInput2 = (mDataPtr >> 8) & 0xFFF` (`0x823692f8`).
`AnimCommandSystem::AddSQT` packs them at `0x82382ecc`–`0x82382ee8` in *canonical* order — the
`LeftToRight` swap already happened at `0x82382d68` / `0x82382d8c` — so

```
SQTInput1 = mOperandA (clip)      SQTInput2 = mOperandB (pose)      SQTOutput = dest
```

Opcode: `lis r9, 0x2000` @ `0x82382eb4` then `insrwi r28, r5, 31, 0` @ `0x82382ed8` (a left-shift
by 1 into the stored word) ⇒ `Bcmd >> 27 == 8`. Cross-checked by the destination field: written to
bits `[6:17]` of `r9` (`0x82382ec4`), read back as `(Bcmd >> 15) & 0xFFF` (`0x823693d8`) — the
one-bit shift is consistent.

---

## 3. The five answers

Throughout: **`A` = `mOperandA` (the clip), `B` = `mOperandB` (the reference pose).**

### Q1 — QUATERNION: `q_out = q_B ⊗ q_A` (Hamilton). No weight. — **CONFIRMED**

Loop 1, quaternion block. `v0 = A.mQuat` (loaded `0x823832a4` at `P0+0x10`),
`v13 = B.mQuat` (loaded `0x823832ac` at `P1+0x10`):

```
823832a8  vpermwi128 v50, v0,  0x63     ; yzx(A.q)
823832b0  vspltw     v11, v0,  3        ; splat(A.q.w)
823832bc  vspltw     v12, v13, 3        ; splat(B.q.w)
823832b4  vmulfp128  v28, v13, v50      ; B.q * yzx(A.q)
823832b8  vpermwi128 v26, v13, 0x63     ; yzx(B.q)
823832c0  vmsum3fp128 v49, v13, v0      ; dot3(B.q.xyz, A.q.xyz)
823832c8  vmulfp128  v48, v12, v11      ; B.w * A.w
823832cc  vnmsubfp   v25, v26, v28, v0  ; v25 = v28 - v26*v0
823832d0  vsubfp128  v47, v48, v49      ; SCALAR = B.w*A.w - dot3(B.xyz, A.xyz)
823832d4  vpermwi128 v24, v25, 0x63     ; = cross(B.xyz, A.xyz)
823832d8  vmaddfp    v23, v0,  v24, v12 ; v23 = A.xyz*B.w + cross(B.xyz, A.xyz)
823832dc  vmaddfp    v22, v13, v23, v11 ; v22 = B.xyz*A.w + v23
823832e0  vrlimi128  v22, v47, 1, 1     ; scalar -> lane 3
823832e4  stvx128    v22, r4, r10       ; -> dest[i].mQuat  (dest+0x10)
```

So

```
out.xyz = B.w*A.xyz + A.w*B.xyz + cross(B.xyz, A.xyz)
out.w   = B.w*A.w   - dot(B.xyz, A.xyz)
```

which is exactly the Hamilton product **`B ⊗ A`** (left factor `B`).

Loop 2 (`0x82383430`–`0x8238346c`) and job case 8 (`0x82838aa8`–`0x82838ae4`) compute the same
thing with the operand registers swapped to match their operand plumbing; e.g. job case 8:
`0x82838ab8 vmsum3fp128 v51, v0(In2), v13(In1)`, `0x82838ad0 vsubfp128 v49, v50, v51`,
`0x82838ad8 vmaddfp v1, v13, v2, v12` ⇒ `In2 ⊗ In1` = `B ⊗ A`. **All three agree.**

**No weight/blend factor anywhere.** The only constant materialised in the loop is `2.0f`
(`vspltisw128 v63, 2` @ `0x823831dc` + `vcsxwfp128 v10, v63, 0` @ `0x823831f0`), which is the `2*`
of the rotate-vector formula. `SQTOpData.alpha` (offset `+0x2C`) is **never read** by case 8 —
contrast job case 0 @ `0x8283812c` (`lfs f0, 0x28(r23)`) and case 9 @ `0x82838af4`, which do read it.
There is no "full weight" value because there is no weight.

**As a row-vector matrix product: `M_result = M_A @ M_B`** — i.e. **operand A (the clip) on the
LEFT**. Derivation and numerical proof in §5/§6.

### Q2 — NORMALIZATION: **No.** — **CONFIRMED**

The result quaternion goes from `vrlimi128` straight to `stvx128`
(`0x823832e0` → `0x823832e4`; `0x82383468` → `0x8238346c`; `0x82838ae0` → `0x82838ae4`).
There is no `vrsqrtefp` / `vmsum4fp` / Newton refinement anywhere in any of the three loops.

The binary *does* normalize elsewhere, which makes the absence here meaningful: job case 0 (the
weighted blend) normalizes at `0x828381d0`–`0x828381e0`
(`vmsum4fp128 v55, v1, v1` → `vrsqrtefp128 v0, v55` → refinement). Case 8 has no such sequence.

Practical consequence: the product of two unit quaternions is analytically unit, so this is
harmless *in principle*. But the shipped data is not exactly unit — decoded `.abin` quaternion
norms in `OnBoard.abin` range **0.994 – 1.007** — and the engine propagates that error rather than
scrubbing it. See §6.

### Q3 — TRANSLATION: `t_out = rotate(q_B, t_A) + t_B`. **A proper rigid compose, NOT a plain add.** — **CONFIRMED**

This is the highest-impact answer. Loop 1, translation block. `v0 = Vector3(A.mTrans)`
(loaded `0x8238323c` at `P0+0x20`), `v59 = B.mQuat`, `v13 = splat(B.mQuat.w)`,
`v58 = v11 = v9 = yzx(B.mQuat)`, `v10 = 2.0f`, `v57 = Vector3(B.mTrans)` (loaded `0x82383250` at
`P1+0x20`):

```
8238326c  vmulfp128  v8,  v59, v55      ; v55 = yzx(t_A);  v8 = q_B * yzx(t_A)
82383270  vnmsubfp   v4,  v11, v8,  v0  ; v4 = v8 - yzx(q_B)*t_A
82383274  vpermwi128 v3,  v4,  0x63     ; v3 = cross(q_B.xyz, t_A)
82383278  vmaddfp    v2,  v13, v3,  v0  ; v2 = q_B.w*t_A + cross(q_B.xyz, t_A)
8238327c  vpermwi128 v54, v2,  0x63
82383280  vmulfp128  v1,  v59, v54
82383284  vnmsubfp   v31, v9,  v1,  v2
82383288  vpermwi128 v30, v31, 0x63     ; v30 = cross(q_B.xyz, v2)
8238328c  vmaddfp    v29, v10, v30, v0  ; v29 = t_A + 2*cross(q_B.xyz, v2)  == rotate(q_B, t_A)
82383290  vaddfp128  v63, v29, v57      ; v63 = rotate(q_B, t_A) + t_B
...
823832a0  stvx128    v51, r5, r11       ; -> dest[i].mTrans  (dest+0x20)
```

Loop 2 (`0x823833f4`–`0x8238341c`) and job case 8 (`0x82838a40`–`0x82838a64`) are the same
instruction sequence with the operand registers permuted to match their plumbing; in every case
the quaternion doing the rotating is **`mOperandB`'s** and the vector being rotated is
**`mOperandA`'s**.

`t_A` is **not** simply added. Measured on real data (60 random clips from `OnBoard.abin`,
frame 0, composed with `RIG_TPOSE`, full FK): treating it as `t_A + t_B` moves joints by up to
**1.56 m** (mean 0.79 m), and *every single clip tested* was off by more than 1 mm. On average
**8.8 of 36 bones per clip carry a nonzero clip-space translation**, so the premise that
`.abin` files carry zero `mTrans` everywhere is **false** for this data set.

*(Dead-lane note: the stored `mTrans.w` is spliced from one of the operands via
`vperm128`/`vsldoi128` at `0x82383294`–`0x8238329c` (loop 1), `0x82383420`–`0x82383428` (loop 2),
`0x82838a8c`–`0x82838aa0` (job, selected by `SQTOpData.ArbitraryInt`). Which operand it comes from
differs between the paths. It is irrelevant: `SQTtoLocal` overwrites `mTrans.w` with `1.0f`.)*

### Q4 — SCALE: **componentwise multiply**, all four lanes. — **CONFIRMED**

```
loop 1   82383220  lvx128    v62, r11, r3     ; A.mScale   (P0 + 0x00)
         82383228  lvx128    v61, r10, r7     ; B.mScale   (P1 + 0x00)
         8238322c  vmulfp128 v60, v61, v62    ; B.mScale * A.mScale
         82383230  stvx128   v60, r0, r8      ; -> dest[i].mScale

loop 2   823833b0/823833a8/823833b8/823833bc   (same, operands swapped)
job  8   828389ec/828389f4/828389fc/82838a0c   (same)
```

Neither operand is passed through or ignored, and there is no add. Note this is a *plain* scale
multiply — the engine does **not** rotate or cross-mix scale, and does not scale the translation.
See the caveat in §5.

### Q5 — MASK / PER-BONE WEIGHT: **none. Uniform over the whole array.** — **CONFIRMED**

* Immediate path: the trip count is `numBones`, read at `0x823831c4`–`0x823831cc`
  (`lwz r10, 0(r26)` / `lwz r9, 4(r10)`), decremented by `addic. r9, r9, -1` @ `0x82383224`.
  All three pointers advance by exactly `0x30` per iteration (`0x82383234`, `0x823832c4`,
  `0x823832e8`). No index list is dereferenced.
* Job path: trip count is `SQTJobData.numBones` (`lhz r8, 4(r21)` @ `0x828389ac`), decremented at
  `0x82838a90`, stride `0x30` (`0x82838a94`, `0x82838ae8`). **`SQTJobData.BoneMirrorList`
  (`+0x08`) is never read by case 8** — it belongs to the mirror op. `SQTOpData.NBlendSQTPtrs[6]`
  (`+0x10`) and `NBlendCoefList` (`+0x28`) are likewise untouched by case 8; they serve
  `cmdtype 2` (N-way blend), whose separate plumbing is at `0x82369224`–`0x823692b4` in
  `EnQueueCmd`.

Partial-body behaviour in this engine comes from a **different** mechanism —
`AnimCmdSys::AnimCommandSystemImpl::ReplaceSQT` @ `0x82831f18`, which splices `numSQTs` bones
starting at `BoneOffset` into an SQT buffer with `XMemCpy` (`0x8283257c`–`0x8283262c`), emitting
command opcodes 12 and 9. It is not part of `AddSQT`.

---

## 4. Exact Python pseudocode

**Convention (stated explicitly): row-major storage, ROW-VECTOR math (`v' = v · M`), translation
in row 3, quaternions stored `(x, y, z, w)` with `w` last, Hamilton product convention, floats
big-endian (`>f4`) in the Xbox 360 data.**

```python
import numpy as np

def q_mul(a, b):
    """Hamilton product a (x) b. Quaternions are (x, y, z, w)."""
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return np.array([
        aw*bx + bw*ax + (ay*bz - az*by),
        aw*by + bw*ay + (az*bx - ax*bz),
        aw*bz + bw*az + (ax*by - ay*bx),
        aw*bw - (ax*bx + ay*by + az*bz),
    ])

def q_rot(q, v):
    """Rotate 3-vector v by quaternion q -- the engine's exact idiom
       (0x8238326c..0x8238328c).  Equals q*v*q^-1 for unit q."""
    u, w = q[:3], q[3]
    return v + 2.0 * np.cross(u, np.cross(u, v) + w * v)


def add_sqt(A, B):
    """Andale::AddSQT.

    A = the node's mOperandA (+0x0C).  Under AddBindPose this is the ANIMATION CLIP.
    B = the node's mOperandB (+0x10).  Under AddBindPose this is the REFERENCE POSE.

    Each operand is (scale[3or4], quat[4] as (x,y,z,w), trans[3]).
    Returns the combined SQT.

    Equivalent to the rigid-transform composition  T_B o T_A  ("apply A, then B"),
    i.e. to the row-vector matrix product  M_A @ M_B.

    NOT a blend: there is no weight, no per-bone mask, and NO renormalisation
    of the output quaternion.  Applied uniformly to every bone in the array.
    """
    sA, qA, tA = A
    sB, qB, tB = B
    return (
        sA * sB,                        # scale: componentwise product      (0x8238322c)
        q_mul(qB, qA),                  # quat:  B (x) A, Hamilton          (0x823832dc)
        q_rot(qB, tA) + tB,             # trans: rotate A's t by B's q      (0x82383290)
    )


# ---- and the whole array, exactly as the engine loops it -------------------
def add_sqt_array(A_list, B_list):
    """No mask, no weights -- every bone, unconditionally."""
    return [add_sqt(a, b) for a, b in zip(A_list, B_list)]
```

Equivalently, straight in matrices (this is what the engine's result is *identical to*, for unit
quaternions and unit scale):

```python
# sqt_to_local() is the function from SQT_TRANSFORM.md (row-vector, translation in row 3)
M_result = sqt_to_local(*A) @ sqt_to_local(*B)      # operand A on the LEFT
```

**If your viewer uses column vectors (`v' = M @ v`)** — the usual Python/glTF/Blender case —
transpose and reverse:

```python
Mc_result = sqt_to_local_col(*B) @ sqt_to_local_col(*A)   # operand B on the LEFT
```

---

## 5. Why this equals `M_A @ M_B`, and the one place it does not

A row-vector matrix built by `SQTtoLocal` from `(q, t)` implements the map
`p ↦ rotate(q, p) + t` — the stored 3×3 is `Rᵀ` of the textbook column-vector rotation matrix, so
`p·M = R p + t`. Composing two such maps:

```
(T_B ∘ T_A)(p) = rotate(q_B, rotate(q_A, p) + t_A) + t_B
               = rotate(q_B ⊗ q_A, p) + [ rotate(q_B, t_A) + t_B ]
```

which is *term for term* what the disassembly computes. And `p·M_A·M_B = T_B(T_A(p))`, hence
`M_result = M_A @ M_B`.

### Caveat: `AddSQT` is a rigid compose with a bolted-on scale multiply

The engine's scale handling is **not** a true affine matrix product. Measured over 3000 random
cases:

| case | `max abs(AddSQT_result − M_A @ M_B)` |
|---|---|
| both scales `= 1` (the real data) | `1.8e-15` — **exact** |
| uniform non-unit scales, 3×3 block only | `8.0e-15` — exact |
| uniform non-unit scales, full matrix | `7.0e+00` — **wrong** |
| non-uniform scales | `5.8e+00` — **wrong** |

The single missing term is in the translation: the true product's row 3 is
`rotate(q_B, t_A * s_B) + t_B`; the engine computes `rotate(q_B, t_A) + t_B`, omitting the
`* s_B`. (Verified to `3.6e-15` by substituting the corrected expression.) The 3×3 block is also
only exact for *uniform* scale.

**This does not matter for Skate 2 skater data**: every bone of both the clips and `RIG_TPOSE` in
`OnBoard.abin` has `mScale == (1,1,1)` exactly. Implement the scale as a plain componentwise
product to match the engine bit-for-bit; do **not** "fix" it to the true matrix product.

---

## 6. Empirical verification against the shipped data

60 random clips from `anim/OnBoard.abin`, frame 0, composed against the `RIG_TPOSE` pose block,
36 bones, full FK with `parents` from the file's `HierarchyData`:

```
max |add_sqt(clip, tpose)  -  M_clip @ M_tpose|,  raw decoded quats   = 2.877e-02
max |add_sqt(clip, tpose)  -  M_clip @ M_tpose|,  quats normalised    = 7.152e-07
```

The residual in the first row is **entirely** the non-unit quaternions (norms 0.994–1.007 out of
the VBR/RAW decoder): `SQTtoLocal`'s matrix formula assumes `|q| = 1`, so
`M(q_B ⊗ q_A) ≠ M(q_A)·M(q_B)` when the inputs are only approximately unit. With unit quaternions
the identity is exact to float32 round-off.

Because the engine does **not** normalize (Q2), it carries this same error. Whether your decoder
should normalize is a judgement call:
* **normalize** if you want geometrically clean matrices;
* **don't** if you want to reproduce the console output bit-for-bit.
The difference is ~0.7 % on individual matrix elements.

---

## 7. Does this confirm or contradict the `M_clip @ M_tpose` finding?

**It CONFIRMS it, exactly and unambiguously.**

The empirical result was that composing an idle clip's rotations with the `RIG_TPOSE` pose-block
rotations as `M_clip @ M_tpose` (row-vector) yields an anatomically correct standing skater on
100 % of sampled idle frames, versus 55 % for the reverse order and 0 % for treating the clip as
absolute.

The disassembly says:

* `AddBindPose` puts the **clip** in `mOperandA` and the **bind pose** in `mOperandB`
  (`0x82a9b2dc` / `0x82a9b2e4`);
* `AddSQT` computes `q_out = q_B ⊗ q_A`, which in row-vector matrix form is `M_A @ M_B`;
* therefore the engine computes **`M_clip @ M_tpose`**.

Same order, arrived at independently. No discrepancy to flag.

### One thing the empirical test got right for free, and one to watch

The empirical test multiplied **full 4×4 matrices**, which performs the rotation of the clip's
translation by the pose's rotation *automatically*. So it was already implementing Q3 correctly.

**The risk is only if the decoder composes SQTs directly.** If it does
`t = t_clip + t_tpose` instead of `t = rotate(q_tpose, t_clip) + t_tpose`, joints move by up to
**1.56 m** on this data (mean 0.79 m across 60 clips; 8.8 of 36 bones per clip carry a nonzero
clip translation). Either compose full matrices, or use `add_sqt()` from §4 — not a naive add.

---

## 8. Confidence summary

| Question | Answer | Status |
|---|---|---|
| Q1 quaternion order | `q_B ⊗ q_A` (Hamilton) = `M_A @ M_B` row-vector = `M_clip @ M_tpose` | **CONFIRMED** — 3 independent code paths |
| Q1 weight | none exists | **CONFIRMED** — no constant but `2.0f`; `alpha` never read by cmdtype 8 |
| Q2 normalization | no | **CONFIRMED** — direct `vrlimi128`→`stvx128`; contrast case 0 @ `0x828381d4` |
| Q3 translation | `rotate(q_B, t_A) + t_B` (rigid) | **CONFIRMED** — 3 paths |
| Q4 scale | componentwise multiply, 4 lanes | **CONFIRMED** — 3 paths |
| Q5 mask / per-bone list | none; uniform over `numBones` | **CONFIRMED** |
| Scale is not a true affine product | translation missing a `* s_B` | **CONFIRMED** analytically + numerically; moot for this data (`s == 1`) |
| Clip translations are nonzero in real data | ~8.8 of 36 bones per clip | **CONFIRMED** empirically (`OnBoard.abin`) |
| `ChannelFromFirstOperand` is dead | parameter never read | **CONFIRMED** — overwritten at `0x82382c9c` / `0x823830d0` |

**Residual uncertainty.** I traced the composition itself exhaustively; I do not consider it open.
What I did *not* determine is whether every `.abin` clip is actually routed through `AddBindPose`
at runtime — that is a per-clip graph-construction question (`SkaterAnim` state flags at
`this+6219*4`, e.g. the `0x40000000` / `0x400000` mirror bits at `0x82a9b470` / `0x82a9b4f4`), not
a property of `AddSQT`. The empirical evidence (100 % of idle frames correct under
`M_clip @ M_tpose`) strongly implies the answer is yes for the skater clips, but that inference is
**INFERRED**, not traced.

---

## Appendix — addresses

| Address | Symbol / meaning |
|---|---|
| `0x82383610` | `Andale::AddSQT::Eval` |
| `0x82382c58` | `AnimCmdSys::AnimCommandSystem::AddSQT(bool,bool)` |
| `0x82383220`–`0x823832ec` | immediate SIMD loop, `LeftToRight == 1` |
| `0x823833a8`–`0x82383474` | immediate SIMD loop, `LeftToRight == 0` |
| `0x82838050` | `AnimCmdSys::ACSsqtBlend_job` (dispatch on `SQTOpData.cmdtype`) |
| `0x828380fc` | job jump table (11 entries, cases 0–10) |
| `0x828389a8`–`0x82838aec` | job **case 8** = AddSQT |
| `0x82838128` | job case 0 = weighted blend (nlerp, reads `alpha`, normalizes) |
| `0x823690a0` | `AnimCmdSys::SQTProcessEngine::EnQueueCmd` (command → `SQTOpData`) |
| `0x82831f18` | `AnimCmdSys::AnimCommandSystemImpl::ReplaceSQT` (memcpy splice; unrelated to AddSQT) |
| `0x82a9b200` | `Sk8::Skater::SkaterAnim::AddBindPose` |
| `0x82b4d2f8` | `Andale::Animatable::AddBindPose` |
| `0x82835f40` | `AnimCore::Anim_Tools::SQTtoLocal` (see `SQT_TRANSFORM.md`) |
| `0x828362a8` | `AnimCore::Anim_Tools::LocaltoGlobal` (see `SQT_TRANSFORM.md`) |
