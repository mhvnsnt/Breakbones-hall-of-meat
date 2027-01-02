# PsgInspect

Standalone visual + CLI inspector for **Skate 3 RW4 arena files** — PS3 `.psg` and
Xbox 360 `.rx2`. Replacement for `psg_structure_dumper.py`: correct on `.rx2`, maps
every object's bytes back to its named pegasus struct, and draws the object flow
(dictionary, type registry, subreferences, encoded/atom pointers) as a node graph.

Not a container tool — it reads loose `.psg` / `.rx2` only (no `.psf` / `.xsf`).

## Install

```pwsh
pip install -r requirements.txt      # PySide6, only needed for the visual view
```

The CLI modes (`--dump`, `--json`) have **no dependencies** beyond the standard library.

## Use

```pwsh
# Visual node-graph (default). Omit the file to get a picker.
python -m psginspect path\to\object.rx2
python -m psginspect                       # open, then File > Open

# CLI: every object's fields mapped to its struct, plus the flow edges
python -m psginspect object.rx2 --dump
python -m psginspect object.rx2 --dump --no-fields   # header/registry/flow only

# Machine-readable graph (nodes + edges + decoded fields)
python -m psginspect object.rx2 --json > object.json
```

### Visual view
- **Nodes** = objects, colored by category (pegasus / graphics / collision / physics /
  core / base-resource / subref). Dashed grey/steel nodes on the left are the container
  machinery: `ArenaHeader`, `TypeRegistry`, `SubrefTable` (toggle with *System nodes*).
- **Edges** = pointer flow. Solid blue = direct dictionary reference (e.g.
  RenderOptiMesh→VertexDescriptor/MeshHelper/IndexBuffer/VertexBuffer, MeshHelper→buffers,
  InstanceData→model/collision/embedded); orange = an EmbeddedData/Assembly/mesh atom
  resolved through the subref table (material, islands, hotpoints, splines, grabs);
  green dashed = **inferred** BaseResource pooling (VB/IB/Texture → its data pool — the
  engine wires this positionally at load, there is no on-disk pointer); grey dashed =
  structural (dictionary membership / type-registry slot).
- Click a node → the **Inspector** lists its decoded struct fields (offset, name, kind,
  value) with cross-object links highlighted. Drag nodes, wheel to zoom, drag empty
  space to pan, *Relayout* / *Fit* on the toolbar.

## How it decodes

- `reader.py` is a faithful port of `ChallengeEditor/Psg/PsgReader.cs` — the
  authoritative reader. Header, section-type remap, 24-byte dictionary, subreference
  table (registry-derived offset, **not** a fixed 0x14C, which is why the old tool broke
  on `.rx2`), and encoded-pointer resolution. All big-endian, both platforms.
- `structmap.py` maps object bytes to named fields using the on-disk layouts from the
  ArenaBuilder writers (`ArenaBuilder Modular/.../Platforms/Common/Pegasus/**` and
  `GeneralArenaBuilder`). ~22 types decode to real field names: DmoData, InstanceData,
  RenderModelData, RenderMaterialData, RenderOptiMeshData, MeshHelper, Vertex/IndexBuffer,
  VertexDescriptor, CollisionModelData, ClusteredMesh, SimpleMappedArray, Volume,
  EmbeddedData, HotPoint/Grab/Spline, TriggerInstanceData, BitTable, Assembly,
  AssemblyDefinition, TableOfContents, VersionData, plus WorldPainter/AIPath/Irradiance
  (grounded but not yet round-trip-verified — those files weren't in the sample set).
  Unknown types (Texture, LocationDescData, BaseResource pools) fall back to a word/hex
  view that **never invents links** (float data often looks like a pointer).
- `graph.py` turns decoded fields into edges: only schema-grounded references become
  edges, so the flow you see is real, not sniffed. A subref record on disk encodes only
  the *target* `(section<<22|index, offset)`; the *source* is the atom field inside an
  object, which is why the per-type schemas are what produce atom edges.

## Extending the struct maps

Add a decoder in `structmap.py` (`_dec_<type>(reader, entry, body) -> [DecodedField]`)
and register it in the `DECODERS` dict by type id. Ground new layouts in the matching
ArenaBuilder writer or an AttribCLI/IDA dump — never guess offsets.
```
