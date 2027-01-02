---
title: Measure retained animation reads and compression separately
kind: perf
scope: engine
status: host-proven
commits: [60180a81]
files: [src/core/activation_timing.h, src/core/animtree.cpp, src/core/package.cpp, src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
The startup retention phase includes selecting assets, reading animation bodies, retaining meshes, copying tails and compressing them. Its total gives no estimate of the time a different storage format could save.

## Cause
The same encoder processes both meshes and animation sequences. An elapsed time around the encoder alone would include unrelated work.

## Change
Use a thread-local scope around the existing startup selection, including its second dependency pass. Count only new sequence reads and calls to compress retained tails. A read includes obtaining the complete body and finding its native bytes. Compression includes encoder setup, the zstd call and adopting a smaller result. Tail slicing, insertion in the retention table, decoded cache hits and mesh retention are outside both timers.

## Why it is safe
The scope restores the previous counters on return or exception. It never changes which bodies are retained, the compression level or the bytes supplied to the decoder. Neither time is used for scheduling.

## Proof
The native_retention_compressed_tail_preserves_offset_and_bytes case checks one compression, no reads inside the scope, scope restoration and the existing byte-for-byte round trip. Without the encoder instrumentation, the counter check failed with zero calls instead of one. With instrumentation the test passes. A standalone boot writes retain_anim_read_us, retain_anim_compress_us and the two counts immediately before the prepare_ms line. Both intervals are included in retain_us. Use a fresh launch for each sample.

## Gain
Host measurements from three Apple Silicon Release launches of me_flight_lift_arrival_accounting, FRA, fresh E0 boot and collision cook. The filesystem cache was not flushed. Each launch read 725 sequences and tried compression 725 times.

| Launch | Read microseconds | Compression microseconds | Whole retention microseconds |
|---|---:|---:|---:|
| 1 | 4408 | 29998 | 60934 |
| 2 | 3763 | 32916 | 65646 |
| 3 | 3526 | 32537 | 65771 |

The median compression interval was 32.537 ms. This includes contention from concurrent builds. Vita timing is pending. Read the SP01 retain_anim line and the following prepare_ms line from boot.log after starting Flight. The decision threshold is 1,500,000 microseconds in retain_anim_compress_us on that device. A ratio inferred from the host sample is insufficient.

## Limits and reuse
Use the compression counter when deciding whether to cook packed tails. Keep the existing format unless that work costs at least 1.5 seconds per boot on the target. Cold reads and determining the tail remain separate costs.
