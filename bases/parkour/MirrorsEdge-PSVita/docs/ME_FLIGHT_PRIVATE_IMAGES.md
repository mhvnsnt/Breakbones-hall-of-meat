# Preparing field-bearing levels privately

Design for review only. No worker, cook format, runtime flag or scheduling
change is implemented here. Assume outgoing collection is inexpensive.
The old level still occupies memory until its script-visible departure.

## Recommendation

Start with one common publication contract and prototype a **host-built
image for the Office connector** if approved. It has only one package in
the arrival and the clearest device breakdown. Its graph is also among
the smallest. The host can resolve layouts, parse tags, flatten defaults,
validate scripts and pack retained tails once. The Vita would still need
to read a larger representation, bind it to a live world and start the
level. Measure image size and actual patch count before choosing a file
format. Keep a worker-built variant as a comparison if compact source
bodies plus runtime preparation beat reading the image.

Neither option buys a seamless cut on its own. Even perfect removal of
all read, decode, link and instantiate time would leave **245 ms** in the
reported E3 arrival. That includes 93 ms collision, 62 Kismet, 55 BeginPlay
and 35 other. It exceeds a 33 ms frame. The [PC trace](ME_FLIGHT_PC_ORDER.md)
also shows independent startup and visibility of siblings, followed by
Finished, and a prolonged overlap at 60 Hz. Do not select a new publication
tick, move destruction or infer that every sibling must become visible at
once from this design.

## Scope of the image

The current depth-one loader rejects a Class in Package::prepare_tags.
Removing the guard cannot make the live linker safe. Registration reuses
IDs and mutates paths. Binding updates providers and synthesized imports.
The function tables, script operands, default property buffers, global name
table and VM caches are shared with gameplay. A worker cannot call those
operations on live objects.

One request describes an ordered batch, its generation, content identities,
profile, localization, load versus reattachment, and an immutable provider
snapshot. A package includes its export directory and omitted slots,
classes and fields, bytecode, default values, archetypes, actor order and
native data needed by activation. A batch includes other levels in the
same dependency closure even when they have no fields. An instance-only
sibling can use fields from a later sibling. Keep provider registration
ahead of binding for the **whole** batch. The current scheduler's order
remains the default until a separate scheduling decision.

Use local ordinals for private exports, symbol keys for external objects,
and local strings with UE name numbers. Record every location needing a
live ID, Name or pointer. Include bytecode operands, struct defaults,
nested dynamic arrays, delegates and interfaces. Keep references nullable
where the existing linker allows it. A private layout never contains a
borrowed pointer into mutable gameplay storage. A package being restored
can already have pinned fields even though it has no public path. Its
return must reconnect to those exact objects, including external holds
and its original provider rank.

## Two preparations

| Work | A. Link and instantiate on another Vita core | B. Host-built linked image |
|---|---|---|
| Input | Existing content-checked package bodies, plus an immutable schema and provider snapshot | A target-specific, versioned directory with layout, initial values, local references, typed relocations and dependency records |
| Private work | Extend the existing loader. Use a private name pool, counters, allocator, import map and field graph. Resolve all siblings locally, parse tags and deep-copy defaults without calling world or VM services. Record unresolved external reads. | Run the equivalent link and instance passes in the cooker for the target ABI. A Vita reader validates the directory, decompresses or copies sections directly into their final private allocations and resolves internal offsets. No runtime property tag parser on a hit. |
| Ownership | Allocate objects and value buffers with a transferable owner compatible with current destruction. Transfer allocations and publish references, avoiding a second deep copy. | Keep scalar records and payloads separate from live C++ wrappers. Construct wrappers and owning containers privately. Raw bytes of vectors, hash tables, functions, pointers and allocator state cannot be loaded as live objects. Arena ownership would require compatible mutation and destruction, especially for resize, detach and retained fields. |
| Main risk | Snapshot and worker time, additional transient memory, global lookups hidden in current helpers, and mutable template values changing during preparation | Larger reads, stale layouts, profile variants and hidden allocations at fixup time. Never reuse cooked mutable arrays between two instances. |
| Invalidation | Drop the private result or rebuild only a proven independent portion when its read set changed | Reject an incompatible image before allocation or binding, then use the existing synchronous source path. Never try to repair an unknown format. |
| Cancel | Check the generation between input chunks, field and object groups. Destroy constructed values in reverse ownership order and release the arena and reservations. | Stop the reader between checked sections. Destroy only constructed wrappers, discard the private image and release any mapped pages or staging reservation. |

The cook key needs source and dependency digests, engine schema and opcode
version, target pointer and script operand widths, byte order, alignments,
packing and bool masks, class layout and native binding fingerprints,
omission policy, platform and localization. A host layout is not a Vita
layout. Verify counts, offsets, section sizes, reference kinds, object bounds,
alignment, non-overlap, integer overflow and ownership before relocation.
A package may depend on a mutable archetype. Copy it under owner control,
prove its version at publication, or leave that instance for owner-side
construction. Never serialize the outcome of an earlier play session as
a guaranteed default.

## Publication on the game thread

1. A previous checkpoint or trigger only permits speculative preparation.
   Require a real request and the current world, ticket generation, phase
   and ordered membership at an idle VM safe point. A Continue, cancellation,
   route change or failure retires the generation. Refuse a stale completion
   regardless of whether a new request has the same package name.
2. Validate content, provider identities, layouts, alias priority, missing
   imports, dependencies, native tails and the retained split. A simple
   equality check against the prefetch binding revision would reject the
   normal preceding departure. Validate the specific ordered providers
   read by the plan against the post-departure world. A revision mismatch
   without a complete read set requires a rebuild. No stale ID can stand
   in for a provider that happens to reuse its slot.
3. Reserve all storage and verify capacity before the first live edit.
   Simulate export allocation from the current free-list order, including
   omitted exports. Plan real names in the original insertion order.
   Resolve external ordinals, remap script IDs, reuse held fields and build
   replacement path, import and function-table entries in shadow storage.
   Copying over existing state maps while script executes is unsafe.
4. Patch only private memory until validation succeeds. Publish the binding
   delta on the owner, invalidate caches once at the correct generation and
   transfer ownership. Before the first callback, errors must leave slots,
   path order, names, flags and membership untouched. If an operation can
   still fail after validation, retain a reversible delta or move it before
   publication. Ordinary cancellation ends at the commit boundary. Once
   callbacks run, do not roll back script effects. A later Continue uses
   the normal world transition.
5. The owner still adopts actor and collision state, enforces lifecycle
   ordering, registers Kismet, makes visibility observable and emits events.
   Display readiness must be checked before the chosen visibility boundary.
   On a missed deadline retain a complete visible scene and account for
   the wait. The PC trace is evidence for sequencing research, not a new
   scheduling implementation.

## Memory estimate

These are **host observations and planning estimates**, in MiB. The
instrumented 64-bit Release replay sampled Linker::memory_report rows at
the first visible tick of each incoming batch. N counts objects. G adds
object structs, property buffers, dynamic payloads, bytecode and defaults.
T and B are the package table and retained body columns. B can be zero
after release. Neither B nor the compressed input size is peak decode
storage. The final two columns sum the same model over all newly visible
packages, including instance-only siblings.

| Package | N | G | T | B | A package | B package | A batch | B batch |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Escape_Off_Spt | 14206 | 6.98 | 0.68 | 0.77 | 10.11 | 8.54 | 36.38 | 29.77 |
| Escape_Off-R1_Spt | 6199 | 2.39 | 0.31 | 0.22 | 3.65 | 3.01 | 3.65 | 3.01 |
| Escape_R1_Spt | 14086 | 6.17 | 0.68 | 1.69 | 10.20 | 8.66 | 25.00 | 20.66 |
| Escape_R1-R2_Slc | 7033 | 2.78 | 0.35 | 0.15 | 4.12 | 3.38 | 6.47 | 5.23 |
| Escape_St1_Spt | 19253 | 8.78 | 0.93 | 4.20 | 16.18 | 14.04 | 36.11 | 30.00 |
| Escape_St1-Plaza_Spt | 6721 | 2.64 | 0.33 | 0.00 | 3.77 | 3.07 | 10.78 | 8.67 |
| Escape_Plaza_Spt | 12620 | 5.69 | 0.62 | 1.65 | 9.45 | 8.07 | 25.15 | 20.67 |

The model assumes ten fixups per object at twelve bytes each, with one
four-byte local-to-live slot per object. A retains the fixup list in RAM
during private linking. B streams internal relocations through a 64 KiB
window shared by the batch. Its full relocation table still costs bytes
on disk. Before external binding records, A = G + T + B + 124N bytes
and B = G + T + B + 4N bytes + 64 KiB, converting all terms to bytes.
The B in the formula denotes the retained body column. An extra ten
fixups per object would add about 6.7 MiB to A's full Office batch.

Both options also need the live external relocation list, a name and
provider snapshot, path keys, field and function tables, native structures,
allocator overhead, any separate incoming bytes and a bounded decode
workspace. For example, two additional external fixups per object at
twelve bytes would add 1.33 MiB to the Office batch in **both** variants.
A worker retaining a full expanded St1_Spt source would need another
32.60 MiB for that package alone. Require chunked input and an explicit
peak budget. These estimates are neither Vita peak measurements nor
guaranteed upper bounds. The device uses smaller pointers. Conversely,
transients and allocator costs are absent from the sample. Avoid a second
full image copy at publication. Old world, renderer and display preparation
must all fit simultaneously. If the reservation fails, do not prefetch.
Cheap collection does not recover the outgoing memory before departure.

## Owner time estimate

The reported E3 Office connector sample is the only matching phase-by-phase
device calibration here. It totals 1543 ms. No implementation of either
option exists. The following sensitivity calculation uses the whole E3
arrival, not a per-object benchmark.

* Assume all I/O and decompression finish early, and 25% to 75% of the
  observed 386 ms link cost remains for validation, live names, slot
  assignment, fixups, registration and cache updates. This is roughly
  97 to 290 ms in either A or B. Both need the same live decisions.
* Assume 10% to 40% of the 576 ms instantiate phase stays on the owner
  for mutable defaults, actor lists, navigation and native retention.
  That adds about 58 to 230 ms for A. Together with the 245 ms residual,
  the illustrative A owner tick is **399 to 765 ms**.
* For B, if the cook also precomputes the immutable navigation, actor
  selection and native retention work, assume 5% to 25% remains. That
  adds 29 to 144 ms. With the same live binding cost the illustrative
  B owner tick is **370 to 679 ms**. If A can also move that work, or B
  cannot precompute it, the two ranges coincide. Neither option has a
  demonstrated speed advantage. A mandatory owner copy of a 3 MiB image
  at an assumed 100 MiB/s would add 30 ms, plus any wait for the worker.

These fractions are scenarios for sizing an experiment. They are not
measured transfer rates or forecasts. For context the fresh Mac staged
connector took 17.685 ms, of which 4.921 ms was link and 6.060 ms was
instantiate. A host-to-device multiplier from a different batch would
be misleading. Measure bytes read, temporary and transferred memory,
fixup kinds and counts, matched provider versions, time in each owner
operation and late waits on the connector before extending either design.
Validate every emitted ID, binding, callback and visibility event with
an unchanged replay. Rejection, cancellation and repeated restore must
leave no live references into private storage.
