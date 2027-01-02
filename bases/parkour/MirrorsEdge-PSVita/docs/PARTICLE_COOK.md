# APT1 particle cook

`amr_particle_cook PACKAGE_DIR OUTPUT_DIR [--fight CSV] [--tfc DIRECTORY] [--ps3] [PACKAGE ...]`
links the selected retail packages and cooks one `<package>.apt` for each owner
with ParticleSystem templates. Include the always-loaded packages and the
levels needed by the route so imported materials, textures and meshes can
resolve. Use the same `AliceGame.apt` for levels cooked with the same package
set. The optional fight CSV verifies coverage by owner, export number and
object path, and prints one row per template and distinct material. A
package without templates has no sidecar.

With `--tfc`, the tool also writes particle-only
`textures/<package>/<export>.vtex` files. Use the default decoder for
Xenon or pass `--ps3` with PS3 UPKs, matching TFCs and a zlib-enabled host.
It keeps resident retail mips at or below 128 pixels for sources up to 256
pixels and at or below 256 pixels for larger sources. Export numbers are
one-based. The image records the same cap for each texture dependency.
The first texture in a material record is a candidate for the simplified
renderer. The entire list preserves the known dependencies of the stripped
shader, including MIC overrides, SubUV expressions and the counted v690
FMaterialResource texture references.

## Spawn rates

The loader applies tagged `ParticleModuleSpawn.Rate` and `RateScale` fields
over the class or archetype defaults. An omitted nested lookup table
inherits the default table and metadata. An authored zero table keeps the
rate at zero and the local burst list still applies. AnimTrail uses notify
samples for births. Recook images made before this inheritance fix.

For the W1 fight coverage check, use the route manifest derived from the
lab's candidate CSV and breakable inventory. Placed breakables reach both
package-local copies of `BR_Tears.BR_TearsA.BR_TearsA_Break_P`. The two
templates referenced solely by removed prefab archetypes are excluded
from the fight coverage check. The package images still cover all
`ParticleSystem` exports in the selected packages.

## Loader

The default path loads the original object graph. Use
`amr_world ... --particle-cook OUTPUT_DIR` on the host or `particle_cook 1`
in run.cfg with the images in `particles/` under the data root. A missing
or invalid image for a package containing templates fails that package's
load. Both startup and streaming validate the image before creating export
shells. The sidecar stays resident until its package unloads. The loader
leaves holes in the VM operand table for the omitted exports, preserving IDs
for surviving exports. The ParticleSystem still reads its tagged properties,
including WarmupTime and LODDistances. Its original emitter array shape is
retained and references to omitted exports resolve to null.

The omission list covers particle emitter, LOD, module and distribution
exports owned by cooked templates. Class defaults and external archetypes
keep their existing loader paths. The lifecycle that reads these
images is described in [PARTICLE_LIFE.md](PARTICLE_LIFE.md). Nothing draws yet.

## Image version 2

All offsets, indices and float32 bits are little-endian. The header has
`APT1`, version 2, length, reserved zero, a package key and a content hash
(the two-lane CacheHash used by the other offline caches). The package key
combines name, retail package GUID, source length, export count and format
version. The content hash covers the section directory and all section data.

The directory has one offset and record count per section in the order
below. Each section starts with count-plus-one absolute offsets. Record
IDs are one-based within their section. Zero is an absent reference. A
counted list stores a u32 count and that many u32 IDs.

| Section | Record |
| --- | --- |
| Omitted | Package export number in increasing order |
| Strings | Name or path bytes, with length supplied by the index |
| Assets | Owner string, export number, path string |
| Tables | Count and original float32 lookup bits |
| Parameters | Default block ID followed by a typed field list |
| Operations | Module class string and parameter block ID |
| Materials | Material asset, base material asset, packed flags, resolution string, texture list |
| Textures | Texture asset and maximum mip dimension |
| LODs | Packed LOD number/enable/detail, required op, spawn op, type-data op, material ID, mesh asset, ordered module list, completion draw mask, optional Trail2 block, optional visual mesh tail |
| Slots | Emitter asset, cooked-out flag, name, class, ordered LOD list |
| Templates | Export number, path string, warm-up, completion code, deadline seconds, parameter block, count and float32 LOD distances, ordered slot list, template completion draw mask and diagnostic string ID |

The material flag word stores the retail blend and lighting enum bytes,
followed by two-sided, distortion, SubUV and native-resource-read bits
starting at bit 16. The LOD word uses bits 0–15 for the LOD number, bit 16
for enabled and bits 24–31 for the detail enum (255 when absent). Null
and cooked-out slots retain their ordinal.

The optional Trail2 block starts with a u32 presence flag. A present block
stores one u32 with the blade, distance selector and loop-spawn bits, two
float32 XYZ points, float32 minimum particle and tessellation distances, and
two u32 counts for trails and particles per trail. Effective tessellation
uses the selector and the original distances. Version 1 images must be
recooked for the version 2 loader.

Parameter field lists store a count, then field-name ID, static array
dimension and typed values for each field. The type byte is the engine
PropKind value. Integers and floats use 32 bits. Names and strings use
string IDs. Object references use an asset ID and a diagnostic path ID.
Structs carry a type-name ID, a raw-distribution flag and nested fields.
Raw distributions store a table ID, retail Type/Op/element-count/chunk-size
bytes, two float32 time fields and the referenced distribution
class and fields, if present. Array values carry a length and typed
elements. The cook pools identical tables by bits and property blocks by
content. Each override block contains only fields that differ from its
fully resolved class default block, after applying source archetypes.

## Completion classes

- `TIME_BOUND` is the exact end of a proven fixed emitter clock for an
  uninterrupted activation under the qualified 30 Hz update contract.
  The clock must dominate every burst death across frame boundaries.
- `LIFETIME_SCALAR` uses spawn/control times and age/lifetime draws. LOD,
  warm-up, explicit deactivation and authored parameter inputs can change
  the schedule. A clock may be fixed while the drain still needs this class.
- `FULL_SCALAR` has an identified particle-state dependency such as
  KillHeight, sibling reads, collision or Trail2 blade edge displacement.
  This class takes priority over an infinite loop because the drain still
  needs position-dependent births or deaths after the deactivate gate opens.
- `NEVER_UNLESS_DEACTIVATED` requires one emitter with zero loops across its
  selectable LODs and a proven nonspatial drain. An AnimTrail receives
  ordered notify sample times and the component deactivation signal.
- `UNCLASSIFIED` names the unknown source in the diagnostic, including the
  emitter slot and LOD. A known FULL_SCALAR template can also carry a
  diagnostic about an additional unresolved field.

The draw mask uses bits 0–5 for duration range, delay range, rate, rate
scale, burst count (CountLow present), and lifetime (per birth and enabled
module), respectively. A template's mask is the union across its LODs.
Step 2 must keep authoritative draws on a deterministic tape-side RNG stream
independent of visual RNG. Preserve the actual sampling cadence and branch
conditions, module order and any seeded module stream. The template delay range consumes one component-level draw at initialization.
The per-LOD mask covers required-module delay draws. A fixed component delay
adds to the emitter delay before calculating the clock. A first-loop-only
delay shortens the completion gate after the first rollover. Burst drains
and per-loop clock recalculation with that shortened gate use scalar timing.
The mask identifies possible consumers. It does not prescribe a draw on every tick.

Mesh LODs can append a visual-only triangle count followed by three
records per triangle. Each vertex contains five float32 values for XYZ
and UV. The cooker uses the existing StaticMesh LOD0 decoder, simplifies
dense meshes to at most 64 triangles, and retains the required material
override or the first populated mesh section binding. An absent tail
preserves the older image's lifecycle and sprite/ribbon support. Recook
the images to enable mesh draws. The cook log reports source and retained
triangle counts per named mesh.
