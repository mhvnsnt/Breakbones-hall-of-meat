# Activation diagnostics

DU adds owner-only monotonic microsecond samples to the existing async arms.
`activation phases fN PACKAGE` separates package open/readiness/name relocation,
link/import resolution, instantiation excluding default reset/copy, default
reset/deep-copy, collision adoption, and collision readiness waiting.
`owner_body_read_us` is a nested I/O counter across preparation; do not add it
to the owner phases. Instantiation still includes lazy body reads. There is no
PostLoad dispatcher in this runtime: `postload_dispatch_us=0` documents that
absence, rather than implying that PostLoad behaviour is implemented.
`activation commit` separates actor registry work, the complete per-actor
PreBeginPlay/PostBeginPlay/SetInitialState closure, and Kismet registration plus
LevelLoaded callbacks. No callback order or logical commit tick is changed.
Deferred preparation and commit can appear on different ticks.

Collision timeline rows use the same monotonic clock as package timeline rows:
request/start/finish/take, idle since the previous worker finish, actual worker
execution overlapped before owner take, and busy prefetch declines since the
previous take. Declines are queue-wide, not exclusively requests for that level.
Overlap is not CPU utilization: two threads may contend on the same core/card.
Package physical read counters are thread-local and run with profiling disabled;
workers never sample shared owner perf rows.
Read/allocation, integrity, validation and owner bind/commit retain their separate
collision fields. Package read time is separated from the residual open/tag CPU
wall time; parse is not a CPU-only sample under scheduler preemption.
Worker wait/idle and owner readiness are different intervals and must not be
summed into an alleged exclusive total. Absolute clocks are diagnostic only.

The depth-one collision slot could retain another level's completed speculation
through the current demand's owner preparation. `prefetch(level, true)` reclaims
only a completed wrong-level payload at the start of owner preparation, then
starts current demand early. It never waits for an unfinished speculative job.
Ordinary speculative requests retain depth-one admission. The fallback remains
the existing deterministic owner barrier. Enabled only with the existing async
collision loader. Priorities remain 176, user core 2; no scheduling changes.
This fixes an avoidable completed-slot blockage, not proven device starvation or
storage serialization. Fresh device timestamps must decide those alternatives.

The `du-timers-headless` console template pairs modes 1/2 for startup, warm and
overlap. `stream_probe warm` forces an off-volume view, requests 06b at f10,
releases at f70 and requests again at f130. `stream_probe overlap` prefetches
collision at f10 and demands at f70. These are measurement scenarios, not
production scheduling policies; real wall-clock overlap depends on frame pacing.
The offline validator requires two commits and an intervening unload for warm.
No console preparation or dry-run is part of creating this kit.

`AMR_DEFAULTS_CENSUS=1 amr_world ...` opt-in semantic hashes of CDO/archetype
properties before config, after instantiation, before ticks and after each tick
report net changes, including nested arrays/strings and template components.
Frame -3 is the pre-config baseline; -2 includes config/instantiation; -1 includes
startup. This observes net writes, not identical-value stores or writes reverted
within a tick; native-private state and unflagged shared objects require static
review too. It is deliberately unsuitable as an immutable-default certificate.

## Story batch arrivals

For each story tick with a streaming event, the batch path appends one
`arrival owner fN` sample to the activation report. N is the world frame.
Every column is exclusive wall time in integer microseconds. The owner
clock starts in Session::tick. A nested phase suspends its caller, including
when a lazy body read interrupts instantiation. Threads doing concurrent
work have their own inactive timer. No worker CPU time is added.

| Column | Work |
|---|---|
| read | Package seek and read, sibling stamp, collision samples and payload reads on the owner |
| decompress | AMB section decode including block checks and verbatim blocks, retained native Zstd decode |
| link | Package open and table parsing outside timed reads, export registration, imports, fields and relink |
| instantiate | Objects, defaults, actor arrays, navigation, mesh instances, retained animation and actor adoption |
| collision | Source identity, validation, binding, volume bounds and attachment outside timed reads |
| beginplay | Actor startup callback route |
| kismet | Batch registration, level-loaded events and regular sequence tick |
| unload | Preflight, hide/drop teardown including sequence removal, outside collection |
| detach | Walk of the class graph before a level with classes is dropped (Linker field split) |
| gc | VM cleanup and linker collection including partial field-package collection |
| other | Remaining work including simulation, publication and cast binding |

A respawn writes the same columns to `boot.log`, once for the script levels
that leave (`drop`) and once for their return (`load`).

On a zone swap the scene loop writes the whole report again. Run
`python tools/arrival_timing.py session.log` on a complete instrumented run.
It selects the final owner sample per swap and adds the difference from
`arrival_tick_ms` to other. That includes input polling, audio, HUD, logging
and swap detection. The scene frame restarts at each swap. Never add an
earlier unload frame, nested diagnostic or display reload to an arrival.
This assumes a swap driven by a streaming event on that tick. Do not use
the join for a chapter exit, a manual restore or a truncated report.
