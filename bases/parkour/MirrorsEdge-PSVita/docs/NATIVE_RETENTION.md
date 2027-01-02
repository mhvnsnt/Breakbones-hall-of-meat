# Cooked native retention (NRM1)

With package release enabled, native animation and collision data can no longer
be reopened from a released UPK. Do not select only the packages visible at
startup: a streamed Kismet sequence or a spawned pawn may first need a clip,
mesh, or breakable stage in a shared package after that package has closed.

## Cook and run

Use the full decompressed console Chapter 1 input, not a reduced device profile.
Reconfigure CMake before cooking so the embedded core hash matches the runtime.

```sh
cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/host --target amr_native_retention_cook
build/host/amr_native_retention_cook FULL_PACKAGES COALESCED TARGET_PACK_ID OUTPUT_DIR > retention.tsv
```

With no trailing map arguments the cook selects `Chapter1_L1_P`,
`Chapter1_W1_P`, and `Chapter1_W2_P`. An explicit list cooks only those maps.
`TARGET_PACK_ID` is the pack stamp file in the intended deployment root.
Cook separately for profiles with different stamps. The source directory can
contain all Chapter 1 retail packages even when the target profile deploys
only a subset. Each loaded package is still checked against its identity.
Each map's cooked `WorldInfo.StreamingLevels` supplies the exact package list.
Missing PC-only `*_PhysX` entries and numbered variants are listed as `OMIT`. An ordinary missing
stream package is an error.

Place the manifest for the active map at
`data/amr/native-retention/<persistent-map>.nrm`, next to `packages/`. On the
host, `--release-packages --native-retention FILE` selects an explicit image
for A/B tests. Without an image at the default path the runtime uses the
previous selection. Normal package mode does not read the image. An invalid
image is an error, not a request to silently use the old selection.

## Closure and audit

The cook links the persistent package and its entire stream list with the
startup script packages. It resolves authored property references, CDOs,
archetypes, class inheritance and component templates. The roots include
actors, factories, pawns, controllers, prefabs, animation and Matinee objects,
Kismet actions, and the native-selected player/weapon defaults. Breakable
collision rows come from the component mesh and the authored stage array.
Terrain rows name placed native alpha-map exports.

The script walker uses the same token grammar as the VM's bytecode transcoder.
It visits reachable classes' functions and states, follows final call targets,
and follows object constants, default-variable declaring classes, and exact
object path literals. An exact animation name from a reflected property or
script literal is joined against the reached AnimSets, not the global sequence
table. The traversal also records literals lexically inside animation play /
mesh-set calls. Literals outside those calls can still reach them through a
variable, assignment, or wrapper. The name-to-AnimSet join runs per authored map rather than across the chapter.
Final, virtual and delegate edges reach executable class bodies separately
from instantiated defaults. The old full-stream selector is used for audit
annotations only. Unplayed Matinee AnimControl tracks are excluded through the
runtime's shared track policy. The London checkpoint seeds its London costume
and retains Wonderland movement for literal PlayerStart. The game-info
archetype cache does not seed unsupported costume transitions. Dynamic dress
packages (`CH_Alice_*_SF`) are outside the level manifest and remain resident.

The TSV lists every selected export with its 1-based package index, class,
logical cooked size, evidence mask, object path, and sequence name where applicable. Bits 1, 2, 4, 8, 16, and 32 mean
legacy selector, reflected graph, script literal, targeted call argument,
breakable step, and terrain respectively. `STREAM_SHARED` rows identify shared
dependencies the legacy selector only sees once it is given the later map.
The closure is conservative for authored and literal references. It does not
prove arbitrary runtime name construction, custom script inputs, or packages
loaded outside these cooked streaming tables.

## Runtime format

NRM1 revision 2 uses little-endian integers and a SHA-256 trailer over the whole preceding
image. Its header contains the magic, version, 64-byte revision derived from the core and host cooker, persistent
map name, Coalesced config SHA-256, and 64-byte target pack ID. A name is a one-byte length followed by
its package-name bytes. A package count precedes lexically ordered package
records (name, 64-bit source size, 16-byte UE3 GUID, 32-bit total export count,
32-bit selection count). Each record holds its selected zero-based 32-bit
export ordinals with a one-byte class tag, in ascending ordinal order.

The scenario validates the image before release. It verifies source identity
and the type of every selected export against the package tables before
linking a package. Startup/shared groups stage before startup release. Streamed
groups stage on the owner thread before actor adoption and package release,
including preloaded and reloaded levels. After startup release, those packages
close before actor adoption callbacks, so an uncovered native read fails
consistently both with and without a preload queue. The cooked alpha and breakable rows
use the existing decoded caches. Animation tails and skeletal exports use
the existing one-shot retention, with zstd applied losslessly when it saves
resident bytes. Core Alice clips still use the existing
startup decode/bind. The streaming state does not keep object pointers into the
manifest. Per-package staging re-resolves ordinals on each load.

Manifest-managed startup and streamed actor adoption capture model-local
brush bounds before closing the package. Dynamic actor transforms still
apply at query time. This keeps brush-backed trigger touches available
after release. The cook also selects the static collision meshes owned by
cooked item pickup components, including tooth drops first spawned after
an encounter death.
