# Textures of the first level, decoded for the Vita

Scope: the `Texture2D` and `LightMapTexture2D` exports of the two packages that make up the
Chapter-1 orphanage hallway, `Chapter1_L1_P` and `Chapter1_L1_Doctor_Ins`, and the four texture
file caches under `mac-run/game/AliceGame/CookedXenon/`. Every number below is measured by
`amr_textures` on the user's unpacked copies; no game data is in git.

## 1. Inventory

`Chapter1_L1_P` has no `Texture2D` exports. `Chapter1_L1_Doctor_Ins` has 194: 188 `Texture2D` and
6 `LightMapTexture2D`.

| Format | Textures | 2048² | 1024² | 1024x512 | 512² | 512x256 | 512x128 | 256² | 128² |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `PF_DXT1` | 176 | 15 | 44 | 9 | 48 | 9 | 2 | 48 | 1 |
| `PF_DXT5` | 17 | 2 | 4 | – | 7 | – | – | 4 | – |
| `PF_G8` | 1 | – | – | – | – | – | – | 1 | – |
| **total** | **194** | 17 | 48 | 9 | 55 | 9 | 2 | 53 | 1 |

The six lightmaps are all DXT1: two `1024x1024` inline (`DirectionalMaxComponent0_2`,
`NormalizedAverageColor0_2`), two `1024x1024` in `Lighting.tfc`, two `512x128` in `Lighting.tfc`.
The six `CubemapFace0..5` are ordinary `Texture2D` exports stored inline; the converter treats
each face as a 2D texture.

Where the mip data lives (texture count): `Textures.tfc` 115, `WorldTextures.tfc` 66,
`Lighting.tfc` 4, `CharTextures.tfc` 1, inline (`TextureFileCacheName=None`) 8.

Per-mip storage, counted over all 194 textures:

| Storage | Mips | Bytes |
| --- | ---: | ---: |
| TFC, LZX compressed (`flags=0x81`) | 353 | 8,802,061 on disk / 16,646,144 untiled |
| Inline, raw (`flags=0x00`) | 574 | 6,434,816 |
| Unused (`flags=0x21`, no payload) | 1,049 | 0 |
| TFC raw, zlib, LZO | 0 | 0 |

The tiled texel payload actually shipped is therefore 23,080,960 B. The theoretical full mip chain
of the declared sizes would be 106,881,221 B, but cooking dropped most large levels: the first
stored level is `128x128` for 76 textures, `256x256` for 54, `512x512` for 35, `256x128` for 10,
`1024x1024` for 9, and smaller for the rest. This is why the converted containers are much smaller
than the nominal chain.

Cache sizes (whole files, only a fraction is used by this level): `Textures.tfc` 269,659,156 B,
`WorldTextures.tfc` 217,194,333 B, `Lighting.tfc` 254,013,948 B, `CharTextures.tfc` 123,433,936 B.
The 353 compressed mips sit at offsets that were all bounds-checked against these files.

## 2. Serialised `Texture2D` layout (package version 690)

The tagged property list (parsed by `src/core/instance.cpp`; `src/core/texture.cpp` also reads the
six values it needs directly so it works for objects the instancer skips) is followed by:

```
SourceArt        FByteBulkData      16 bytes, empty in the cooked packages
mip count        int32
per mip:
  FByteBulkData  flags u32, element count i32, size on disk i32, offset i32
  inline payload present here when the flags do not say TFC/unused/separate
  SizeX, SizeY   int32, int32
TextureFileCacheGuid  16 bytes
CachedPVRTC mips      TArray<FTexture2DMipMap>
```

Bulk flags: `0x01` TFC (separate file), `0x02` zlib, `0x10` LZO, `0x20` unused, `0x40` separate
data in the same package, `0x80` LZX. In these packages the only compressed form is LZX and every
compressed mip is in a TFC. The TFC header is the UE3 `FCompressedChunkHeader`: tag `0x9E2A83C1`,
block size (131072 here), compressed size, uncompressed size, then `(compressed, uncompressed)`
pairs and the compressed bytes. A 524,288-byte mip has four independent LZX blocks.

The layout and flag meanings are the ones UE Viewer reads (MIT; `UnTexture3.cpp`,
`UnCoreSerialize.cpp`). The package's own tagged-property tags are handled by `props.cpp`.

## 3. LZX

LZX is the Microsoft CAB LZX algorithm, window 17 (128 KiB). Two details matter for this data:

* Each `FCompressedChunk` block is a separate LZX stream, so `R0/R1/R2`, the Huffman length
  tables and the window start fresh per block.
* UE3 wraps the compressed stream in 2-byte or `0xFF`+4-byte segment headers. The `0xFF` form is
  `FF, uncompressed_size u16, compressed_size u16`; the short form is `compressed_size u16`.
  `decompress_bulk_chunk` strips these before feeding the LZX decoder. This is the same framing
  UE Viewer's `mspack_read` strips.
* UE3 pads each 32 KiB output frame to a 16-bit word boundary. The reference decoder refills its
  input word at that point; `lzx_decompress` calls `bits.align_word()` when `produced` is a
  multiple of 32768. Without this step a 131072-byte block decodes correctly for the first 32768
  bytes and then diverges.

The decoder is a from-the-format implementation: canonical Huffman tables, pretree length deltas
(17/18/19 runs), verbatim and aligned offset blocks, stored offsets, and the 51-entry position
base/extra-bit tables. It is deliberately small and bit-at-a-time; conversion is a host operation
and textures are predecoded for the Vita.

## 4. Xenos tiling and endian

`xbox360_tiled_offset(x, y, width_in_blocks, log2_bytes_per_block)` is the published Xbox 360
`XGAddress2DTiledOffset()` function as reproduced by UE Viewer's `GetXbox360TiledOffset()`
(`Unreal/UnrealMaterial/UnTexture.cpp`). The alignment per format is DXT1/3/5: 128x128 texels,
8 or 16 bytes per 4x4 block; `A8R8G8B8`: 32x32, 4 bytes; `G8`: 64x64, 1 byte. A 16x16 level is
stored bottom-right in the tile, so the x/y block offsets are shifted by the logical block size
(the same rule as UE Viewer's `UntileCompressedXbox360Texture`). Blocks are copied to raster order
and then each 16-bit word is byte-swapped for DXT, each 32-bit word for `A8R8G8B8`/`B8G8R8A8`
(`swap_texture_words`). `G8` is unchanged.

The scan is verified byte-for-byte against UE Viewer's DDS exports: all 193 DDS files exported for
this package (187 `Texture2D` plus 6 lightmaps) match the corresponding stored mip in the
containers exactly. That covers TFC LZX, inline raw, DXT1, DXT5 and every lightmap. The only
texture without a DDS is the G8 `IntLampFireMask` (UE Viewer wrote a TGA); its preview is a clean
flame gradient. 256x256 DXT1 and 128x128 DXT5 from `WorldTextures.tfc`, 512x128 DXT1 from
`Lighting.tfc` and 1024x1024 inline DXT1 were also compared individually.

## 5. Vita container

One file per texture, little-endian, in `../amr-data/vita-textures/`:

```
0   "VTX1"
4   u16 version = 1
6   u8  format (1 DXT1, 2 DXT3, 3 DXT5, 4 A8R8G8B8, 5 B8G8R8A8, 6 G8,
               7 RGBA16F, 8 RGB9E5)
7   u8  flags (bit 0 sRGB)
8   u16 base width, u16 base height       (mips[0])
12  u16 mip count, u16 name length
16  u16 original width, u16 original height
20  u16 first mip level in the original chain, u16 reserved
24  name bytes
    mip table, 16 bytes per level: u32 offset, u32 size, u16 width, u16 height, u32 reserved
    level data, each 16-byte aligned
```

Formats 7/8 are offline linear HDR textures, not cooked UE3 formats. RGBA16F
stores little-endian IEEE half R,G,B,A (8 bytes/texel). RGB9E5 stores R in the
low 9 bits, G in bits 9..17, B in 18..26 and the biased shared exponent in
27..31 (4 bytes/texel, implicit alpha 1). `decode_texture_mip_float` preserves
HDR values; the RGBA8 preview decoder clips to [0,1]. The irradiance converter
uses RGB9E5 with SRGB=false; GXM samples SE5M9M9M9_BGR with native linear
layout and bilinear filtering. See LIGHTING.md for measured precision and cost.

`index.txt` lists name, format, original/base size, first level, mip count, decoded bytes and file.
The header and table cost 24,272 B over all 194 full-mip files.

`sceGxmTextureInitLinear()` accepts `SCE_GXM_TEXTURE_FORMAT_UBC1` (DXT1) and `UBC3` (DXT5), so a
linear container is directly usable. GXM also has swizzled layout, but `SCE_GXM_TEXTURE_SWIZZLED`
requires power-of-two width and height, which 512x128 and 1024x512 are not; linear is the common
case and needs no extra conversion. A renderer that wants swizzled layout for the power-of-two
textures pays one twiddle pass and the same bytes; it is an optimisation, not a requirement.
Mip levels are stored largest-first, each level contiguous and 16-byte aligned, so one GXM texture
per level or a packed chain can both be created from the table.

## 6. Memory budget

Decoded stored levels (what the container holds), and the sum of the `.vtex` files:

| Cap | Textures | Stored mips | Decoded bytes | Container bytes |
| --- | ---: | ---: | ---: | ---: |
| full stored chain | 194 | 927 | 18,525,696 | 18,549,968 |
| max dimension 512 | 194 | 918 | 12,758,528 | 12,782,656 |
| max dimension 256 | 194 | 868 | 6,008,320 | 6,031,648 |

The theoretical full chain (all levels declared by `SizeX/SizeY`, including levels the cooker did
not store) is 106,881,221 B; capping at 512 is 27,451,589 B and at 256 is 8,773,829 B. Those
figures are not attainable from the shipped packages because the large levels are absent. At the
512 cap the level's textures plus lightmaps fit in 12.8 MB, well inside the Vita's 112 MiB CDRAM;
the full stored chain is 18.5 MB.

What is dropped: `BULKDATA_Unused` mips (the normal case for level 0 of large textures) have no
payload. Mips below 16 texels are packed into the last stored 16x16 tile rather than stored as
separate records; `load_texture` stops at 16x16 and the tail levels are not in the container.
The six lightmap atlases are included like ordinary textures; the renderer decides how to sample
them.

The irradiance level's 57 scene textures are 12,591,104 B of base levels and
13,988,736 B of stored chains (57 files, 13,996,000 B; 282 levels).
`Renderer::build_textures` reserves the chains rounded to 256 KiB memblocks:
14,155,776 B against 12,845,056 B for base levels. The 56 diffuse pages are
4,202,496 B base and 5,600,128 B chain (5,767,168 against 4,456,448 B arena).
The one-level RGB9E5 atlas (8,388,608 B) stays base level; see VITA_RENDER.md
Textures. `amr_vtex_chain <dir>` prints the same per-level and arena figures.

## 7. Reproduction

```
cd amr-vita
cmake -S . -B build/host-l && cmake --build build/host-l
./build/host-l/amr_unit_tests texture_
./build/host-l/amr_textures --list                 # inventory, no files
./build/host-l/amr_textures                        # cap 512, containers + 20 previews
./build/host-l/amr_textures --cap 0 --out ../amr-data/vita-textures-full --sample 0
./build/host-l/amr_textures --cap 256 --out ../amr-data/vita-textures-256 --sample 0
```

Defaults: packages `../amr-data/packages`, caches
`../mac-run/game/AliceGame/CookedXenon`, containers `../amr-data/vita-textures`, previews
`../amr-data/texture-previews`.

Preview checks: `Kids_Drawings_DM` shows the children's drawings plus readable "boy's room" and
"girl's room" signs; `ClothesLine_DM` shows a coherent clothes-on-a-line atlas; `IntLampFireMask`
is a clean G8 flame gradient; `AsylumTableA_Normal_DM` is a coherent wooden table; the 512x128
`DirectionalMaxComponent0_100` lightmap is a packed atlas of lit charts. All five have no block
seams, swapped colours or scrambled rows.

References: UE Viewer (MIT) for the bulk-data/mip layout, TFC fetching and the Xenos address
function; Microsoft's LZX (CAB) format for the bitstream; Sony's `psp2/gxm.h` for the UBC1/UBC3
formats and `sceGxmTextureInitLinear`.
