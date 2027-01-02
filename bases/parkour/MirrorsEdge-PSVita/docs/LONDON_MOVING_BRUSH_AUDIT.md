# London ALC3 moving-brush audit

The integ3 kit correctly removed 124 baked triangles and no fixed geometry
from the four changed London images. The comparison is against the sealed
qual-integ2 kit. Triangle IDs below are the **old image's zero-based logical
triangle IDs**, not positions in the BVH or in the shared mesh triangle array.

| London image suffix | Triangles before → after | Removed | Actor | Brush model / Polys | Old triangle IDs |
| --- | ---: | ---: | --- | --- | --- |
| `LSP_Market` | 1182 → 1122 | 20 | `DynamicBlockingVolume_0` | `Model_43.Polys_398` | 300–319 |
| `LSP_Market` | | 20 | `DynamicBlockingVolume_3` | `Model_43.Polys_291` | 320–339 |
| `LSP_Market` | | 20 | `DynamicBlockingVolume_4` | `Model_43.Polys_362` | 340–359 |
| `LSP_Pubs` | 2036 → 2012 | 12 | `DynamicBlockingVolume_0` | `Model_3.Polys_6` | 308–319 |
| `LSP_Pubs` | | 12 | `DynamicBlockingVolume_2` | `Model_5.Polys_10` | 320–331 |
| `LSP_Road` | 816 → 796 | 20 | `DynamicBlockingVolume_3` | `Model_43.Polys_349` | 140–159 |
| `Minge_World` | 57412 → 57392 | 20 | `DynamicBlockingVolume_1` | `Model_37.Polys_315` | 0–19 |

Each actor lives at `Chapter1_L1_<suffix>.TheWorld.PersistentLevel.<actor>`.
The old and new triangle multisets were compared by owner export, source,
placement and exact stored corner bytes. Brush comparison ignores the
component relocation because retained fixed brushes gained a component
reference in integ3 where qual-integ2 stored none. No triangle was added.
All losses had source `Brush` and came from the seven owners above.

The staged package exports resolve to `Engine.DynamicBlockingVolume` actors
with effective `bStatic=false`. Both versions of each ALC3 image were loaded
with the current relocator and passed through `bind_moving_brushes`. A
component-filtered normal ray through the center of **each** removed
triangle hit the named live brush in both images (`triangle=-1`, the live
brush sentinel), not a stored static triangle. For each of the seven actors,
the probe then translated the actor and checked that a ray at the new pose
hit the live brush and a ray at the old pose missed, in both images. The old
image's duplicate is already suppressed at bind time. The current cook
omits the duplicate entirely. No collision code change is needed.
