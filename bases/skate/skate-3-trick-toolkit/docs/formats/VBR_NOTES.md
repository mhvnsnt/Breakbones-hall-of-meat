# VBR codec — Skate 2 reference plus Skate 3 TU3 verification

## Skate 3 TU3 verification and encoder status (2026-08-02)

The community TU3 1.05 map provides these high-value hypotheses, now matched
to generated TU3 functions and runtime behavior:

| TU3 addr | Community name / verified role |
|---|---|
| 0x82E88C58 | `ANIM_CODEC::InitIDctTablesInv` |
| 0x82E88FA8 | `VBRDecompressor::InitPerAnim` |
| 0x82E891D8 | `VBRDecompressor::Init` |
| 0x82E89680 | `VBRDecompressor::DeInit` |
| 0x82E89770 | unnamed in the map; statically verified `DecompressFrameBlock` role |
| 0x82D1DE08 | `Andale::Vector_ExtractPackedNVBR` |

TU3 `sub_82E89770` resolves the prior VMX ambiguity. It computes:

```
scale = max(abs(mDctMin), abs(mDctMax))
quant[k] = mInitialQuantizeTables[qidx][k] * scale * scale
           + scale * (1 / 32768)
```

The generated TU3 implementation loads `v10 = scale*scale`, forms
`v0 = scale*(1/32768)`, then uses multiply-add to build each quant row.

`vbr_encoder.py` now implements:

- exact LSB-first selector and signed-magnitude stream packing;
- big-endian control-nibble generation;
- inverse IDCT/dequantization for one eight-sample scalar block;
- persistent control widths shared across frame blocks.

`verify_vbr_encoder.py` differentially tested the encoder against the native
VBR coefficients in `Codex360FlipBlenderIdentity.vbr-control.abin`: 16 parts,
48 frame blocks, and 6,432 coefficients recovered and repacked with zero
coefficient or decoder mismatches. Aggregate evidence is in
`test_output/vbr_encoder_differential.json`.

`abin_vbr_replacer.py` is the first native edited-clip writer. It preserves the
source part/container allocation, can choose TU3 quant tables under an explicit
error budget, rewrites shared controls and coefficient streams, and can
redistribute the fixed per-part allocation through the existing frame-block
size table. An unchanged Blender ground clip reconstructs with maximum SQT
component error `3.8529345e-7`.

The edited ground phase was encoded into native VBR with maximum component
error `0.016514952` and staged as `Codex360FlipNativeGroundHybrid.abin`
(SHA-256 `58B2F4AFE4C7DED2D0133AA1AF29AD8744059355F8EA362860AE5D690A3AC195`).
Runtime run
`20260802T200926103Z-research-action-graph-custom-kickflip-copy-outer-circle-4ecb3500`
logged ground frames as `native-vbr` and air frames as `pose-bridge`.
The asset loaded and both phases dispatched. The run later entered the known
collision-wipeout recovery path at frame 2237 because of the extreme authored
pose, so this is native decoder/evaluation proof, not a stable trick-lifecycle
pass.

The edited air phase changed enough channels that its compressed streams did
not fit the source parts' total allocations. This identified the requirement
later completed by `abin_vbr_expander.py`.

## Skate 2 reference

The remainder of this document records the original Skate 2 reverse
engineering used as a reference. Symbols are full C++ mangled names in
namespace `ANIM_CODEC`.

## Key addresses

| Addr | Symbol |
|---|---|
| 0x82c1c298 | `VBRDecompressor::InitPerAnim` |
| 0x82c1c3f0 | `VBRDecompressor::Init` (builds IDCT + quant tables) |
| 0x82c1c8e0 | `VBRDecompressor::DecompressFrameBlock` |
| 0x82c1cbe8 | `VBRDecompressor::DecompressFrame` |
| 0x82c1cd08 | `VBRDecompressor::DecompressTwoConsecFrames` |
| 0x82c1d908 | `VBRDecompressor::UnPackHeaderBits` |
| 0x82c1dab8 | `VBRDecompressor::Vector_UnPackFrameBlockAndDecompressOneFrame` |
| 0x82c1bec8 | `VBRChannelTypeBlockInfo::PutData` |
| 0x82b562e0 | `Andale::Vector_ExtractPackedNVBR` |
| 0x824dc5a0 | `RawDiscretize::QuatDecompress` |
| 0x82375ff8 | `RawDiscretize::QuatDecompressAxisAngle` |
| 0x823a0350 | `RawDiscretize::QuatDecompressQuantize3` |

## Struct layouts (from IDB type info — authoritative)

```
VBRDataHeaderValue  (16 bytes)          // the on-disk compression header
  +0x0  u16 mConstChanMapSize
  +0x2  u16 mNumFrames
  +0x4  f32 mDctMin
  +0x8  f32 mDctMax
  +0xc  u8  mNumChannels
  +0xd  u8  mConstantPaletteSize

VBRChannelTypeHdr   (16 bytes)          // one per channel, inline table
  +0x0  u16 NumEntPerFrm
  +0x2  u16 NumConstEntPerFrm
  +0x4  f32 Min
  +0x8  f32 Max
  +0xc  u8  Size                        // floats per entry (quat=4, trans/scale=3)

VBRDataHeader       (20 bytes, runtime)
  +0x0  VBRDataHeaderValue* mData
  +0x4  float*              mConstantPaletteData
  +0x8  VBRChannelTypeHdr*  mChannelTypeInfo
  +0xc  u16*                mFrameBlockSizes
  +0x10 bool                mLoadedFromMemory

DataPerDecompress   (64 bytes, runtime)
  +0x00 VBRDataHeader* mhdr
  +0x04 int*   mUncompressedBlkDataScratch
  +0x08 u32    mMemoryHeaderSize
  +0x0c u32    mUsedTableOffset
  +0x10 u32    mNumBitsOffset
  +0x14 const u8* mCompressedHeaderData
  +0x18 const u8* mCompressedData
  +0x1c float* mNormalizedData
  +0x20 float* mConstData
  +0x24 bool*  mIsConstantChannel
  +0x28 u32    mNumConstantChannels
  +0x2c u32    mFrameOffset
  +0x30 u16    mChannelBlockStarts[4]
  +0x38 u16    mChannelBlockEnds[4]

VBRChannelTypeBlockInfo (12 bytes)
  +0x0 u16 mOffset;  +0x2 u16 mStride;  +0x4 u32* mData;  +0x8 u8 mDataSize

VBRDecompressor     (21968 bytes)
  +0x0000 VBRChannelTypeBlockInfo mChannelBlocks[4]
  +0x0030 float mIdctCoefTables[8][8]
  +0x0130 float mInitialQuantizeTables[256][8]
  +0x2130 float mQuantizeTables[6][4][8]
  +0x2430 DataPerDecompress mWorkBuffers[6]
  +0x25b0 TableInfoArray mQuantTableInfo[6]      // TableInfoArray = {TableInfo[256]; u32 usedTables}
  +0x55c8 bool mCanAddChannel
  +0x55c9 u8   mNumChannelBlocks
  +0x55ca u16  mMaxFrameSize
  +0x55cc u16  mMaxTotalChannels
```

Note `mQuantizeTables` is `[6][4][8]` — 6 thread slots x 4 tables x 8 coefs.
`mInitialQuantizeTables` is `[256][8]` — 256 selectable quant tables, 8 coefs each.
`TableInfo{bool isInited; u32 remap}` — a 256-entry remap so only the tables an
anim actually uses get built.

## Inline layout after VBRDataHeaderValue (confirmed in InitPerAnim)

```
mConstantPaletteData = hdr + 16
mFrameBlockSizes     = hdr + 16 + 4*mConstantPaletteSize
mChannelTypeInfo     = align16( mFrameBlockSizes + 2*ceil(mNumFrames/8) )
```
Frame blocks are 8 frames each -> nBlocks = ceil(mNumFrames/8).

## InitPerAnim (0x82c1c298)

```
for i in range(mNumChannels):
    size  = mChannelTypeInfo[i].Size
    start = 0 if i == 0 else mChannelBlockEnds[i-1]
    mChannelBlockStarts[i] = start
    mChannelBlockEnds[i]   = mChannelTypeInfo[i].NumEntPerFrm * size + start
    mNumConstantChannels  += mChannelTypeInfo[i].NumConstEntPerFrm * size
mFrameOffset = mChannelBlockEnds[mNumChannels-1]
```
(the engine literally indexes `mChannelBlockStarts[i+3]` which overflows into
`mChannelBlockEnds[i-1]` — same thing. It does NOT clamp i to 4; channel counts
observed are <= 4 so it doesn't matter in practice.)

`mMemoryHeaderSize = mNumBitsOffset + ((4*mFrameOffset) & 0x7FFFFFFC)`

## UnPackHeaderBits (0x82c1d908) — VERIFIED, python port was already correct

Reads from `mCompressedData`:
1. Per channel i, for `Size * NumConstEntPerFrm` entries: one u8 palette index.
   `value = palette[idx] * (Max - Min) + Min`
2. Constant-channel map: `mConstChanMapSize` bytes of RLE, alternating
   flag starting at 0: `for n in runs: emit(flag)*n; flag ^= 1`
   If `mConstChanMapSize == 0`, emit `mNumChannels` zeros instead.
3. `mNumBitsOffset` = bytes consumed. Control-word table starts there.

## Vector_UnPackFrameBlockAndDecompressOneFrame (0x82c1dab8)

VMX128 SIMD, but semantics are a plain two-stream LSB-first bit reader.

- ctrl words: big-endian u32 at `mCompressedHeaderData + mNumBitsOffset`,
  one u32 per entry, consumed 4 bits at a time from the LOW nibble upward
  -> 8 sub-values per entry. Loop runs `mFrameOffset` times.
- Output: 8 floats per entry into `mUncompressedBlkDataScratch`
  (stored as two 128-bit stores of 4 floats each).

**Selector stream** (32-bit reg, LSB-first):
```
init  : sel = LE32(pComp[1..4]);  selCount = 32;  selPtr = pComp + 5
refill: after each entry, if selCount <= 8:
            chunk = LE24(selPtr[0..2]); selPtr += 3
            sel  |= chunk << selCount   (truncated to 32 bits)
            selCount += 24
```

**Magnitude stream** (LSB-first over sequential bytes):
```
init: magPtr = pComp + 1 + ((pComp[0] + 7) >> 3)
      (pComp[0] = number of selector bits)
```
Engine keeps a 128-bit window; a lazy 64-bit accumulator is equivalent.

**Per sub-value** (nibble `nb`):
```
if nb == 0:            value = 0            (no selector bit consumed)
else:
    s = sel & 1; sel >>= 1; selCount -= 1
    if s == 0:         value = 0
    else:
        sign = mag & 1;          mag >>= 1
        m    = mag & ((1<<nb)-1); mag >>= nb    # nb+1 bits total
        value = float(m) with the IEEE sign bit set to NOT(sign)
        # i.e. sign==0 -> negative, sign==1 -> positive
```
The engine ORs the inverted sign bit into bit 31 of the converted float, so a
zero magnitude with sign==0 yields -0.0. Numerically irrelevant to the IDCT.

## BUGS FOUND in abin_importer.py `_vbr_decode_block`

1. **Selector refill off-by-one (real, corrupts everything after the first
   24 selector bits).** Python reads `data[sel_ref+1 .. sel_ref+3]`; the engine
   reads `selPtr[0 .. 2]`. Python skips the first byte of every refill chunk
   and over-reads by one.

Everything else in `_vbr_decode_block` (initial selector word, magnitude
pointer init, sign convention, nb+1 bit consumption, big-endian ctrl words,
nibble order) matches the engine.

## DecompressFrameBlock (0x82c1c8e0) — the IDCT / dequantize stage

This is what turns the 8 decoded values per entry into one float per frame.
The 8 values per entry are **DCT coefficients over the 8 frames of the block**.

```
idctRow = mIdctCoefTables[frameinBlk]           # 8 floats
paddedEntries = (mFrameOffset + 3) & ~3

# per-anim quant table selection: first mNumChannels bytes of mCompressedData
# are quant-table indices, one per channel.
for c in range(mNumChannels):
    tableArray[ mCompressedData[c] ].isInited = 0
usedTables = 0

scale = max(abs(mDctMin), abs(mDctMax))

for c in range(mNumChannels):
    start = mChannelBlockStarts[c]
    end   = mChannelBlockEnds[c]
    if start == end: continue
    qidx  = mCompressedData[c]

    if not tableArray[qidx].isInited:                 # build once per anim
        tableArray[qidx].isInited = 1
        tableArray[qidx].remap    = usedTables; usedTables += 1
        quant[k] = mInitialQuantizeTables[qidx][k] * A + B     # k in 0..7
    q = mQuantizeTables[tid][ tableArray[qidx].remap ]

    basis[k] = q[k] * idctRow[k]                      # 8 floats

    cmin = mChannelTypeInfo[c].Min
    cmax = mChannelTypeInfo[c].Max
    for e in range(start, end):                       # 4 at a time in SIMD
        acc = dot(scratch[e][0:8], basis[0:8]) + vhalf
        mNormalizedData[frameinBlk*paddedEntries + e] = acc * (cmax-cmin) + cmin
```

`recip15bits` = 1/32768 = 3.0517578e-5 (same constant `Init` uses).
`vhalf` is a splat constant added to every accumulated dot product.

The original Skate 2 reading left A/B ambiguous. TU3 `sub_82E89770` now pins
the matching equation to candidate (ii):

  (i)  A = scale*recip15bits,  B = scale*scale
  (ii) A = scale*scale,        B = scale*recip15bits   <- TU3 verified

## Init (0x82c1c3f0) — VERIFIED, python port correct

```
base[i] = ln(i+2) / 32768              for i in 0..7
v = 1.0
for t in range(256):
    mInitialQuantizeTables[t][k] = base[k] * v
    v += 0.2                            # float32 accumulation, NOT 1.0+t*0.2
mIdctCoefTables = InitIDctTablesInv(...)    # separate fn, still to verify
```

Nit: the engine accumulates `v += 0.2f` in float32; the python computes
`1.0 + ch*0.2` in float64. Divergence is tiny but nonzero at high indices —
replicate the accumulation for exactness.

## 2026-08-02 full native edited lifecycle

`abin_vbr_replacer.py` successfully encoded a clean retail 360 Flip variant
whose only Blender edits hold LEFTARM and LEFTFOREARM in a raised pose. Ground
and air were encoded sequentially into the lossless custom mini-bank. Decode
verification measured maximum SQT component errors of `0.0159507524` (ground)
and `0.0195370022` (air).

The staged asset hash is
`89B123AE598A59E4F9069B40E14EAC37272FCBD142310205D0DA9DE782FCF265`.
Harness run
`20260802T201632905Z-research-action-graph-custom-kickflip-copy-outer-circle-42f4e737`
passed with lifecycle `G@1362>A@1475>G@1544`. The runtime pose bridge was
disabled; logs contain 9 ground and 26 air `native-vbr` observations and no
`pose-bridge` observations. This establishes an end-to-end edited
Blender→SQT→VBR→ABIN→runtime control for both trick phases.

## Expanded native-VBR writer (user-verified 2026-08-03)

Strong board plus compact foot-target edits can exceed retail per-part
coefficient capacity. `abin_vbr_expander.py` rebuilds the clip while retaining
the VBR codec: it grows frame-block allocations, updates part compressed-data
sizes and table offsets, updates clip compressed/allocation ends, and
relocates the runtime tail.

`abin_vbr_replacer.py` now retries with expanded native-VBR allocations by
default. It may adapt quantization tolerance only up to the configured ceiling
when no table can represent an edited channel. It never falls back to RAW.

`build_vbr_bank_from_frames.py` applies deterministic multi-clip manifests.
`verified-double-board-native-vbr.json` reproduces the exact user-confirmed
bank SHA
`5B22CDB0F14B66B4B23A77014B95E2C5FE79E66E8C0AF19B61BA49C28810D686`.
All four leaves are VBR. The user confirmed the custom board animation works
without despawn/respawn. The prior RAW-over-VBR candidate is rejected.

## Layout summary

- `mCompressedHeaderData` = per-anim blob:
  `[palette indices][const-channel-map RLE][ctrl words: 4 bytes * mFrameOffset]`
- `mCompressedData` = per-frame-block stream; first `mNumChannels` bytes are
  quant-table indices, then the packed selector/magnitude bitstreams.
- `mNormalizedData` = `[8 frames][paddedEntries]` floats, output of the block.
- An "entry" is a single float component (e.g. quat.x), not a whole bone.
  `mFrameOffset = sum over channels of NumEntPerFrm * Size`.
