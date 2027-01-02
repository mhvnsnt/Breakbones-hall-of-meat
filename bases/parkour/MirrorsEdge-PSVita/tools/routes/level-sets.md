# Vita level sets for Ropeburn, Kate and Shard

On g21 the sweep lists in `tools/routes` keep every observed set, including jumps. The scenes used
128 as the diffuse limit, shared textures, and movie frames from `--screens` for Kate and Shard.
Ropeburn had no screen movies. The host split the zones
with every adjacent pair and every sweep row (`me_stream_cook --verify`). The packer took each restore zone
in order, then all the sweep rows. Its stage check used `--free 83886080 27262976 52848230 --cap 83886080`.
A separate read of the pack checked all five pools for overlapping allocations in each restore and sweep set.

| Chapter | Restores | Sweep rows | Video bytes | Contiguous bytes | Main bytes | VLP3 bytes |
|---|---:|---:|---:|---:|---:|---:|
| Ropeburn | 14 | 16 | 43515904 | 8388608 | 21561344 | 253992639 |
| Kate | 7 | 10 | 56885248 | 7340032 | 25276416 | 214028419 |
| Shard | 8 | 9 | 52166656 | 6291456 | 27525120 | 300401436 |

The bank checks also allow 655,360 bytes for worker stacks outside the main reservation.
These are pack reservations in the specified banks. They do not measure peak heap use or prove that a detour
outside the sweep will fit on the console.
