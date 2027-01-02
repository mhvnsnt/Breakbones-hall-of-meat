#include "lz_block.h"

#include <cstring>

namespace amr {
namespace {

constexpr size_t kHashBits = 17;
constexpr size_t kHashSize = size_t(1) << kHashBits;
constexpr uint32_t kNoEntry = 0xFFFFFFFFu;
constexpr size_t kMinMatch = 4;
constexpr size_t kMaxOffset = 65535;
constexpr size_t kLengthLimit = 0x00FFFFFF;  // run-length extension guard

inline uint32_t load32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline uint32_t hash4(uint32_t v) { return (v * 2654435761u) >> (32 - kHashBits); }

// Keep short copies inline on the A9. The first and last words may cover
// some of the same bytes, but neither extends beyond the validated run.
inline void copy_run(uint8_t* to, const uint8_t* from, size_t n) {
    if (n < 4) {
        if (n >= 2) std::memcpy(to, from, 2);
        if (n & 1) to[n - 1] = from[n - 1];
    } else if (n <= 8) {
        std::memcpy(to, from, 4);
        std::memcpy(to + n - 4, from + n - 4, 4);
    } else if (n <= 16) {
        std::memcpy(to, from, 8);
        std::memcpy(to + n - 8, from + n - 8, 8);
    } else {
        std::memcpy(to, from, n);
    }
}

// One token plus its literal and match runs.
void emit_sequence(std::vector<uint8_t>* out, const uint8_t* literals, size_t literal_len,
                   size_t match_offset, size_t match_len) {
    const size_t match_code = match_len - kMinMatch;
    const uint8_t token_literals = uint8_t(literal_len < 15 ? literal_len : 15);
    const uint8_t token_match = uint8_t(match_code < 15 ? match_code : 15);
    out->push_back(uint8_t((token_literals << 4) | token_match));
    if (literal_len >= 15) {
        size_t left = literal_len - 15;
        while (left >= 255) {
            out->push_back(255);
            left -= 255;
        }
        out->push_back(uint8_t(left));
    }
    out->insert(out->end(), literals, literals + literal_len);
    out->push_back(uint8_t(match_offset & 0xFF));
    out->push_back(uint8_t((match_offset >> 8) & 0xFF));
    if (match_code >= 15) {
        size_t left = match_code - 15;
        while (left >= 255) {
            out->push_back(255);
            left -= 255;
        }
        out->push_back(uint8_t(left));
    }
}

void emit_last_literals(std::vector<uint8_t>* out, const uint8_t* literals, size_t literal_len) {
    const uint8_t token = uint8_t((literal_len < 15 ? literal_len : 15) << 4);
    out->push_back(token);
    if (literal_len >= 15) {
        size_t left = literal_len - 15;
        while (left >= 255) {
            out->push_back(255);
            left -= 255;
        }
        out->push_back(uint8_t(left));
    }
    out->insert(out->end(), literals, literals + literal_len);
}

}  // namespace

bool lz4_block_encode(const uint8_t* src, size_t n, std::vector<uint8_t>* out) {
    if (!out) return false;
    out->clear();
    if (n == 0) return true;
    // The encoder never emits a run longer than kLengthLimit, and the block
    // size defines the caller's buffer, so a huge input is out of scope.
    if (n > (size_t(1) << 31)) return false;
    out->reserve(n + n / 255 + 16);
#ifdef __vita__
    std::vector<uint32_t> table;
#else
    static thread_local std::vector<uint32_t> table;
#endif
    table.assign(kHashSize, kNoEntry);
    size_t anchor = 0, at = 0;
    while (at + kMinMatch + 8 <= n) {
        const uint32_t seq = load32(src + at);
        const uint32_t h = hash4(seq);
        const uint32_t ref = table[h];
        table[h] = uint32_t(at);
        // A match must be close enough for a 16-bit offset and must repeat the
        // four bytes the hash was built from (the table is not exact).
        if (ref == kNoEntry || ref >= at || at - ref > kMaxOffset || load32(src + ref) != seq) {
            ++at;
            continue;
        }
        size_t match_len = kMinMatch;
        while (at + match_len < n && src[ref + match_len] == src[at + match_len] &&
               match_len < kLengthLimit)
            ++match_len;
        emit_sequence(out, src + anchor, at - anchor, at - ref, match_len);
        const size_t next = at + match_len;
        // Index the position just before the match end, so a repeated record
        // pattern is found again immediately. It is behind `at`, so the next
        // probe can never match itself.
        if (next >= kMinMatch && next + kMinMatch <= n)
            table[hash4(load32(src + next - 2))] = uint32_t(next - 2);
        at = next;
        anchor = at;
    }
    // A block always ends with a literal-only sequence, which also makes a
    // zero-length tail explicit for the decoder.
    emit_last_literals(out, src + anchor, n - anchor);
    return true;
}

bool lz4_block_decode(const uint8_t* src, size_t n, uint8_t* dst, size_t dst_size) {
    if (n == 0) return dst_size == 0;
    if (!src || !dst) return false;
    size_t at = 0, op = 0;
    while (at < n) {
        const uint8_t token = src[at++];
        size_t literal_len = size_t(token >> 4);
        if (literal_len == 15) {
            for (;;) {
                if (at >= n) return false;
                const uint8_t extra = src[at++];
                literal_len += extra;
                if (literal_len > dst_size) return false;
                if (extra != 255) break;
            }
        }
        if (literal_len > n - at || literal_len > dst_size - op) return false;
        copy_run(dst + op, src + at, literal_len);
        at += literal_len;
        op += literal_len;
        if (at == n) return op == dst_size;  // trailing literal run
        if (n - at < 2) return false;
        const size_t offset = size_t(src[at]) | (size_t(src[at + 1]) << 8);
        at += 2;
        if (offset == 0 || offset > op) return false;
        size_t match_len = size_t(token & 15);
        if (match_len == 15) {
            for (;;) {
                if (at >= n) return false;
                const uint8_t extra = src[at++];
                match_len += extra;
                if (match_len > dst_size) return false;
                if (extra != 255) break;
            }
        }
        match_len += kMinMatch;
        if (match_len > dst_size - op) return false;
        const uint8_t* from = dst + op - offset;
        uint8_t* to = dst + op;
        if (offset >= match_len) {
            copy_run(to, from, match_len);
            op += match_len;
        } else {
            // Overlapping run: repeat the pattern byte by byte.
            for (size_t i = 0; i < match_len; ++i) to[i] = from[i];
            op += match_len;
        }
    }
    return op == dst_size;
}

}  // namespace amr
