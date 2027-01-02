# AUI1 Chapter 1 UI cook

Build the host adapter with CMake and run the cook as an offline asset build or
install step. The adapter uses the engine's UE3 package, Texture2D, localization,
and GXM texture layout readers. The cook requires Python 3.9 or newer and Pillow
with DDS block compression support (verified with Pillow 11.3.0). The game inputs
are the owner's unpacked console packages, cooked Texture File Caches, and Western
coalesced containers. Keep all generated images and previews outside Git.

```sh
nice -n 10 cmake --build build/host --target amr_ui_source
nice -n 10 python3 tools/amr_uicook.py --adapter build/host/amr_ui_source \
  --packages /owner/unpacked --textures /owner/CookedXenon \
  --coalesced /owner/CookedXenon --output /install/amr/ui/chapter1.aui
```

For PS3, pass `--ps3`, use the expanded PS3 UPKs and point both
`--textures` and `--coalesced` at the matching CookedPS3 directory.
The adapter needs a zlib-enabled host build. The cooker accepts the disc's
uppercase localization filenames on a case-sensitive filesystem.

The image includes HUD, inGameMenu, weapons, the title path for new game and
continue, every Chapter 1 chalkboard, and weaponFound for INT, DEU, FRA, ESN,
and ITA. uiShare supplies imported symbols. The title image keeps start,
profile, main menu, and new-game layout assets. Optional imported movies remain
symbolic. The cooker retains the first value for duplicate localization keys,
matching the coalesced reader's first-match lookup. Japanese is deferred.

## Container

The file starts with a 48-byte little-endian header. It contains four-byte magic
`AUI1`, uint16 version 1, uint16 header size, uint32 metadata byte count, uint32
atlas payload byte count, and the 32-byte SHA-256 of metadata followed by payload.
The metadata is UTF-8 JSON with sorted object keys. All atlas offsets are
relative to the start of the payload. Every page states its extent, byte count,
pixel dimensions and format. The cook replaces the output file atomically after
all extraction and packing succeeds.

- Each movie has its original stage rectangle in twips, frame rate, source
  SHA-256, dictionary of character IDs, symbol exports, and named preview states.
  Timeline character 0 is the root. Frames are one-based in selections and
  stored as depth-ordered placement snapshots. A placement may include the
  affine transform in `a,b,c,d,tx,ty` order, an RGBA multiply/256 and add pair,
  a clip depth, instance name, and authored filter or blending parameters.
  Symbol data records filled/stroked outlines, bitmap mappings, text,
  imports, and native button state records.
- Image shapes refer to symbols with a logical size and atlas rectangle.
  Bitmap pages use GXM-swizzled BC1 or BC3 with replicated edges and a
  maximum page dimension of 1024 pixels. Page order and availability are scoped
  to each movie. uiShare's imports use its page table.
- Editable fields carry twip dimensions, font ID, color, alignment,
  placement, and optional localization keys. Literal text assignments and
  computed localization prefixes that can be identified statically have
  source timeline and frame records. Chalkboard page records also bind their
  indexed string keys to the on-screen text field. The string table retains
  style and key tokens for a future controller.
- Font pages are GXM-swizzled A8. The atlas contains required codepoints from
  AliceFonts.gfxfontlib DefineFont3 outlines and any additional embedded
  glyphs used by the selected movies. Glyphs carry their atlas rectangle,
  baseline bearing at the atlas resolution, layout advance, outline bounds,
  and font-unit scale. Faces carry ascent, descent, leading, and available
  kerning pairs.
- Input metadata includes authored button states and clip event flags, and
  statically identifiable keyboard comparisons and button handler names.
  The source timeline and frame locate the handler definition. Named
  functions and FSCommands are recorded as names. The image contains no
  executable movie scripts.

The authored timelines preserve visual state before runtime initialization.
Preview presets set the few placements, visibility flags, sprite frames, and
text values needed to demonstrate particular states. They do not run the game's
callbacks or animate between states.

## Host preview

```sh
nice -n 10 python3 tools/amr_uipreview.py /install/amr/ui/chapter1.aui \
  VorpalBlade /tmp/vorpal-page1.png --adapter build/host/amr_ui_source --state page1
```

Use `--frame` for a numbered root frame or `--state` for a named preset.
The required witnesses use `HUD --state combat`, `weaponFound --state 1`,
`VorpalBlade --state page1`, and `inGameMenu --state pause`. The preview
verifies the AUI1 hash and rasterizes at 960×544 from the cooked pages and
outlines. It handles placement transforms, color transforms, authored clip
masks, text wrapping, and glyph advances/kerning. It approximates SWF text
styling and gradients. Filters and specialized blend modes are recorded for
the future runtime. No host cook or preview code is linked into the Vita app.

SWF record definitions follow [Adobe SWF File Format Specification, Version 19](https://open-flash.github.io/mirrors/swf-spec-19.pdf).
