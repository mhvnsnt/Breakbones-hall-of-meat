# Pawn movement

## Blocking contacts

Test every candidate triangle before updating the earliest blocking hit in either
collision format. This follows the per-hit filtering in retail MoveActor.
The pawn uses an axis-aligned box. For each outward plane normal n, triangle
anchor a and box extent e, clearance in Unreal units (uu) is
`c = dot(n, start - a) - dot(abs(n), e)`. Positive clearance is outside.
The change over one sweep is `s = dot(n, delta)`. Use the requested delta for
both the time of impact and the hit position. Subtracting two rounded world
positions can change the direction of a slide.

Clip the segment against the grown triangle's face, edge and axis planes.
A horizontal projection of the face normal adds a side bound for a tilted
wall that ends partway up the box. A candidate blocks only if all its planes
are inside their limits during a common interval in the move.

* At a start contact allow up to 1/256 uu of additional inward displacement,
  capped at 1/16 uu total depth. A floor the pawn rides leaves later walls
  eligible. A step-up clearance query uses the full 1/16 uu allowance.
* For an entry, report first touch of the limiting plane, before the allowance
  is consumed. Prefer the actual triangle face when entering it near its
  surface so a shared triangulation edge does not become an internal wall.
* For existing overlap beyond 1/16 uu, allow escape along the nearest normal.
  Beyond 1/8 uu, an exactly tangential move may slide. Any inward component
  blocks at time zero with the nearest boundary normal. The slide includes
  up to 1/8 uu of outward recovery in its next swept displacement. A downward
  floor probe only snaps out of shallow contact (1/32 to 1/8 uu).

## Slide and step

A move has four sweep iterations. Advance to contact, scale the displacement
by the unused fraction of the move, project it, then sweep it again. A hit
within the first 0.0001 of the move counts as touching. Its iteration number
does not determine whether it is a corner.

A single plane removes the inward component of the remainder. Walking uses
the latest walkable support plane, initially horizontal. Against a wall, keep
the component along the cross product of support and wall normals. A second
slope can constrain the move along the crease with the previous slope. Falling
uses a single plane in 3D, then a crease for two independent planes. Preserve
the vertical component of the crease. A previous plane rejects a candidate
pointing inward by more than 0.0001 times its length.

A corner stop requires a projected slide that enters another independent
constraint, or a remainder with no positive component along the request.
A flat corner can retry at MaxStepHeight. Sweep the raise, the raised move
and the drop. Accept the raised slide only if it lands on a higher, nearly
flat walkable surface. The live pawn measures blocked speed from swept
displacement. The paced route integrator uses its stored position difference.

## Host checks

Build and run `amr_movement_fuzz`. Set `AMR_FUZZ_SEED` to replay a seed and
`AMR_FUZZ_ONLY=kind:index` to print its ticks. Each of 12 scene types runs at
four origins up to 150,000 uu with a 1/64 uu vertex grid. The tests allow
1/8 uu overlap or ground error, a per-tick rise of MaxStepHeight + 5/8 uu,
and at most 0.05 uu backward motion on a free slide. Three consecutive ticks
below half the initial free slide step count as a pin.

The deep-overlap generator starts the pawn 0.15 to 0.75 uu inside a thin
sheet and drives it inward at a grazing angle. Its depth may exceed its
starting value by at most one vertex grid step, accounting for the rounding
of the stored position. The free-slide progress and height checks still apply.

The strict translation diagnostic compares every tick's local position from
identical starts. Its distance budget is 0.5 uu + 1/32 uu per tick in the run.
Every comparison outside that budget is reported. Set
`AMR_FUZZ_STRICT_TRANSLATION=1` to make the strict diagnostic fail the run.

For the CTest gate, the position budget is the same. Float positions can
change the tick of a contact at a wall end, corner or riser. One tick of wall
friction can then change later speed and position. For a strict mismatch, the
gate replays the origin geometry, rounding its stored position after each
tick to the translated position's float grid. It starts at the same point or
at one of eight neighbors within 1/64 uu per horizontal axis. One replay
must reproduce the entire displacement history within the ordinary distance
budget at corresponding ticks, after subtracting its initial offset. Every translated copy counts. ALC1 and ALC3 must agree bit-for-bit on
position and velocity and exactly on physics and floor state at the actual start.

### Host retail extent profile

`amr_world --retail-extent` opts into live cylinder width multiplied by
1.001 for pawn MoveActor sweeps. Walking floor probes use the uninflated cylinder
dimensions and script trace extents are unchanged. The profile also enables
Alice's remaining-delta step retry, which uses MaxStepHeight + 2, the reflected
accumulation limit, and wall adjustment. Use it with
`--collision-source cooked_flags --stock-streaming-kismet` for the
REQ-0054 PlayerStart investigations. The default profile and collision cache
format are unchanged. The 960 geometry fixture tests a frozen approach, not a
guarantee that a live player reaches that contact or can reproduce the full
route.

The same profile enables RES-0059 Actor.Trace hit-info publication. Script
extents still pass through unchanged. A winning mesh hit can publish its
component's physical override even at time zero. Compact mesh section and
BodySetup references are retained before releasing package bodies. The
physical material is resolved separately from the concrete render material.
The host supplies the geometry result it has, not a reconstruction of masked
texture samples or skeletal per-bone contacts.

The cooked PlayerSlide state controls steering, braking input, facing and
admission. Physics 15 applies a separate native velocity and support loop.
Its direct floor probe follows the pawn's local up axis. It does not apply
the walking move's horizontal velocity reconstruction to a live slide, or
synthesize a jump for the pressed-jump flag. The launch/landing and material
fixtures cover static semantics, not an Xbox motion oracle. Collision still
uses the host MoveActor and component representations, so a supported
contact does not guarantee a completed route.
