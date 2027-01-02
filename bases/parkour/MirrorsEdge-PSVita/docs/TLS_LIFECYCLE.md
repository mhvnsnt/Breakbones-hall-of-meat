# Native loader TLS lifetime and the EE measurement kit

The Vita port of pthread-embedded keeps two distinct records. The implicit
`pthread_self()` handle tracks pthread key associations. GCC's emulated TLS
and libsupc++'s `__cxa_thread_atexit` use `pthread_setspecific` to register
storage and destructor queues, which creates that implicit handle on a raw
kernel thread. The second record holds the OS adapter's cancellation event
and lives in newlib's `pthread_data_ext` slot. It starts empty for a raw
`sceKernelCreateThread` entry. Detach can therefore find an implicit handle,
run its destructors and then fault when `pte_osThreadDelete` dereferences the
empty OS slot.

`NativeThreadScope` initializes the OS slot with the Vita port's
`pte_osInit` and establishes the implicit handle before the worker body.
Initialization failure aborts before the worker can leave the owner waiting
for queue progress. At scope exit, after automatic C++ objects have died,
`pte_thread_detach_np` dispatches the key destructors, retires the implicit
handle, frees the event and TLS key list, and releases newlib's reent record.
The Vita OS adapter then attempts to delete the still-running kernel thread.
The owner waits for normal return and deletes the dormant handle. Both
records are required to reclaim TLS, even when a worker has no user TLS
destructors. Keeping the kernel entries preserves their stack sizes, priority,
affinity, and lifecycle. The scope covers the package and collision loaders,
probe, render pipeline, skin lanes, audio drain and mixer, Vorbis decoder,
and GPU completion observer. On host, std::thread owns TLS teardown. A host
shim checks the attach ordering, record reuse and failure handling.

The final ELF audit must retain pthread_setup and all twelve previously weak
pthread symbols; forcing only pthread_cancel is insufficient.

The startup probe logs each create/start/wait/delete result and FAIL for any
negative result. On a wait failure it retains heap-backed argument storage
and the handle until process exit, then fails closed before production
workers. It never deletes a possibly running thread or returns stack storage
to a worker. A failed create/start and an isolation mismatch also fail closed.

## Loader state and profiling

The game name table is owner-only. Each package job has a private name table
and reader context for I/O geometry, counters, body blobs and bundle decoding.
Taking a result relocates its names and rebinds its readers to the owner before
linking. The collision worker receives its own bundle configuration and I/O
accounting. CRC lookup tables are immutable and shared.

Worker reads take no game profiling scopes. Game profiling stays available
during package and collision prefetch and after either worker exits. The Vita
TLS probe deliberately exercises emulated TLS and destructor delivery.

`loader_cycles 50` is an opt-in Vita diagnostic, default zero. It primes once,
then creates, runs and destroys BOTH loaders 50 times using the staged
Chapter1_W1_VoT_02 package/collision bundle. Each cycle logs payload success,
newlib arena/used/free and kernel user/CDRAM/phycont free bytes before and after.
Diagnostic notes are drained before the after sample. The headless driver
requires all 102 heap and 102 kernel rows, successful TLS/payload results,
<=4096 B growth above the post-priming heap sample at every iteration and no
kernel free-memory decline. This is a bounded qualification threshold, not
proof of unlimited leak freedom. Hardware execution remains outstanding.

The L1 A/B uses two sessions because the driver binds one executable per
session: arm main is the owner's exact 1bb7aab eboot; arm tls is EE. Both pin
one identical att22 pack, four explicitly declared trees and the exact fixed
run.cfg. Compare frame distribution AND paced wall-cycle distribution from
matching 900-tick runs; startup and TLS probe time are separate. The old ELF's
profiling was accidentally affected by process-global private_loader, so do
not treat changed profiling counters as timing acceptance.

Core cache revisions hash all core sources, even TLS/diagnostic changes.
`AMR_ATT22_CACHE_AB=ON` accepts only the additional exact att22 revision
c6d31bf8836166a9bf850845424756f7beaa8be6523ee7b65ffe8a759c636e29;
normal builds leave it OFF. All source/pack/integrity checks remain active.
Use this measurement build only with the retained byte-comparison evidence:
recooked ACC1 and every AMB1 must match att22 after normalizing only revision,
pack identity and their checksums. This avoids comparing cooked vs fallback
paths or changing the baseline eboot/pack. Unknown revisions still fail.
Do not enable the option following any semantic cache change without new
compatibility proof. READY means offline preparation, not device acceptance.
