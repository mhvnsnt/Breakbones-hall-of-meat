# ALC3 source identity and local verification receipts

The cache format and filename are unchanged. The owner still builds the original
key from the collision algorithm, ordered source names and full SHA-256 digests,
configuration, collision source policy, and live placed inputs. Old ALC3 files
do not need a recook. The reader still checks version, sizes, payload integrity,
array structure, and relocations before adoption. The optional corner audit also
runs before adoption. ALC3 uses its algorithm identifier as its cooker ABI, not
the general core revision. Receipts require the exact general core revision and
pack ID in addition to the ALC3 checks.

The standard path hashes each distinct source file version once per scenario.
It does not treat an AMB1/NRM1 pack stamp, matching length, or UPK GUID as proof
of a complete source file hash. Configuration hashing is also memoized. A
successful unchanged-file cache hit does not reopen a package body.

For a verified installation, the deployment can opt into a local receipt. After
verifying/reading back the deployed pack, create `identity.receipt` alongside the
ALC3 files with the single line `AMR-ALC-SOURCE-SEED-1` and a final newline.
The first successful replay hashes all the sources actually used and atomically
replaces the seed at the end of the run. Future runs reuse those hashes while
the file version matches. A new or changed file version always needs a full
hash. The seed can be used without `async.idx`. Not supplying a seed or receipt
does not modify the installation or change cache validation.

The receipt binds full SHA-256 values to the local path hash and filesystem file
version. On POSIX hosts this is device, inode, size, and nanosecond mtime and
status-change time. Vita provides mode, attributes, size, and creation and
modification times instead. Only use receipts on Vita with a verified deployment
kept unchanged between launches. These timestamps cannot prove that media
corruption or an out-of-band edit preserving the filesystem metadata did not
occur. Remove the receipt before auditing any suspect or mutable installation,
or replace it with a seed after deploying and verifying replacement files. Do not
transfer a receipt between machines, mounts, or pack directories. It is not a
portable manifest or a signature.

A valid `async.idx` can start the existing depth-one worker to read and validate
the immutable ALC payload before an adoption boundary. A valid receipt enables
this for catalogued ALC3 levels automatically. The explicit `async_load` modes
retain their catalog requirement. Neither mode trusts the catalog to decide
what geometry may be used. The owner compares the complete prepared key against
its independent runtime key before binding relocations. Package instantiation
and geometry adoption remain owner-synchronous and the owner can still wait for
an unready payload. Visibility and activation frame ordering are unchanged.

## Testing concurrent reads and hashing

With `level_collision 2`, set `collision_hash_pipeline 1` on Vita or pass
`--level-collision 2 --collision-hash-pipeline` to `amr_world`. The default
is serial hashing. On an uncached UPK of at least 1 MiB, the owner reads the
next 64 KiB while a worker updates the same SHA-256 digest in file order.
On Vita the worker uses user core 2, a 64 KiB stack and one extra 64 KiB
buffer. If setup fails, hashing continues synchronously. Configuration files
and smaller packages stay on the serial path. Receipt hits need no worker.

For an A/B measurement, replay the same route on the same build with the
option off and on. Use no receipt for either run, or restore a fresh seed
before each run on a verified installation. Compare `wall_us` in the
`collision identity detail` lines for matching `package_bytes` totals.
`pipeline_bytes` counts bytes handled by the worker. `pipeline_overlap_us`
counts positive overlap after setup and shutdown costs, floored at zero per
file. It cannot show slowdowns. I/O and SHA times can overlap, so adding them
overstates elapsed time. Measure warm receipt reuse separately.
