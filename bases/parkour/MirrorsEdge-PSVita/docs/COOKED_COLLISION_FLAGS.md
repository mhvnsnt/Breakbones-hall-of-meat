# Cooked collision source research (EA)

`collision_source legacy|cooked_flags` in run.cfg (host: `--collision-source`)
keeps legacy as default. `cooked_flags` is an experimental ordinary-query source
selection, not an accepted original-game collision implementation. Do not ship
it as a faithful replacement on the basis of its smaller cache.

## Original evidence

The reference is the X360 recompiled program in
`mac-run/alice-mac/generated/default/alice_recomp.*.cpp`:

- `sub_8273FD08` registers the native StaticMesh BOOL properties
  UseSimpleLineCollision, UseSimpleBoxCollision and UseSimpleRigidBodyCollision
  at object offsets 196, 200, 204. The names were independently checked in the
  original executable's UTF-16 strings, not taken from unofficial engine code.
- `sub_82740C68` initializes all three to true. Absence of a tagged override
  therefore means true, not unknown or false.
- `sub_82745730` is StaticMeshComponent's LineCheck: mesh pointer at component
  offset 504, zero-extent test, line/box options at mesh offsets 196/200.
  The simple arm requires an owner, does not accept query masks 0x100/0x20000,
  requires BodySetup (offset 140), and calls `sub_8279B8E0` on aggregate geometry.
  Missing BodySetup in that arm returns clear; it does not retry kDOP.
  The other arm uses the mesh collision tree and its triangle/position data.
- `sub_82746078` is PointCheck: the same extent-dependent options and aggregate
  data, `sub_8279C6B8` for simple overlap, with mask 0x20000 forcing the other arm.
- RBCollideWithChannels does not select either arm in these two functions.
  It is not a justification for deleting ordinary world-trace collision.

For ordinary owner-backed queries, simple_line selects aggregate ray collision,
simple_box selects aggregate swept extent / overlap collision. False selects
kDOP. Simple selected without aggregate primitives means no simple hit. A
complex-forcing query can still require kDOP even on a simple-enabled mesh.
Live actor bCollideActors/component CollideActors and extent flags govern world
eligibility; explicit component queries can bypass world eligibility. Do not
permanently discard disabled components: scripts can enable them after startup.
BlockActors and rigid-body flags are separate policy dimensions, not substitutes
for CollideActors. Current query policy does not implement all of them.

## Implementation and reproducibility

The experimental builder masks kDOP and aggregate groups independently by extent.
It preserves existing live eligibility and leaves BSP/brush handling unchanged.
No hull is invented when cooked AggGeom is empty. Legacy insertion order and
cache identities remain unchanged; experimental cache inputs carry a semantic
marker, preventing either ACC1 or ALC1 reuse across source modes. Mode is fixed
before asynchronous collision work and stays fixed for the scenario lifetime.

On host, `AMR_COLLISION_CENSUS=/absolute/private/file.csv` appends one row per
placed mesh at each build (start with an absent destination; repeated builds
produce repeated rows). Columns:
level,component,mesh,actor_collide,component_collide,block_actors,block_zero,
block_nonzero,simple_box,simple_line,simple_rigid,inserted_kdop_triangles,
inserted_simple_triangles,convex_hulls,boxes,spheres,sphyls.
Triangle counts are actual post-transform/degenerate-filter contributions;
primitive counts describe the referenced parsed asset before transform filtering.
Game content remains outside git. The proof-root analysis deduplicates by stable
component path for final start/stream sets and keeps raw rows for audit.

## Acceptance limits

Original simple aggregate queries operate on convex solids. Our existing
implementation triangulates hull surfaces and uses triangle sweeps/overlaps.
A fully contained box, edge/vertex contacts, transform/nonuniform-scale handling,
original cylinder movement, original contact ordering and complex trace routing
remain unqualified. `TraceComponent` currently consumes and ignores its complex
parameter. The source option alone does not fix any of those differences.
Thus a reduced cache is a measured prototype size, not an exact-original size;
an exact implementation must preserve or lazily load kDOP for complex queries,
add query flags and actual aggregate-solid intersection, then requalify gameplay.
