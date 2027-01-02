// LZ4 block codec for the cooked collision container.
//
// The device reads ux0 at about 4 MB/s and its 444 MHz A9 decodes deflate at a
// small fraction of a desktop core's rate, so the container needs a codec whose
// decode is a memcpy-speed loop. The format is the standard LZ4 block format
// (token, literal run, 16-bit offset, match run), which also keeps the file
// readable by ordinary LZ4 tooling.
//
// Encoder: greedy single-probe hash chain, cook-time only (host). Decoder:
// bounded by the caller's output size; every offset, run and the trailing
// literal rule are checked, so a corrupt block fails instead of overrunning.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace amr {

// Compresses `n` bytes of `src` into `out`. Always produces a decodable block.
// Returns false only when the input is too large for the 32-bit block budget.
bool lz4_block_encode(const uint8_t* src, size_t n, std::vector<uint8_t>* out);

// Decompresses `n` compressed bytes into exactly `dst_size` bytes at `dst`.
// Returns false for any malformed input.
bool lz4_block_decode(const uint8_t* src, size_t n, uint8_t* dst, size_t dst_size);

}  // namespace amr
