#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace amr {

// BC3 eight-alpha mode. Each 4x4 block stores its own coverage range and
// sixteen little-endian 3-bit selectors. Uniform blocks only use index 0.
inline void encode_bc3_alpha(const uint8_t alpha[16], uint8_t* dst) {
    const auto range = std::minmax_element(alpha, alpha + 16);
    dst[0] = *range.second;
    dst[1] = *range.first;
    int palette[8] = {dst[0], dst[1]};
    for (int i = 1; i <= 6; ++i) palette[i + 1] = ((7 - i) * dst[0] + i * dst[1]) / 7;
    uint64_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        int best = 0;
        for (int j = 1; j < 8; ++j)
            if (std::abs(palette[j] - alpha[i]) < std::abs(palette[best] - alpha[i])) best = j;
        bits |= uint64_t(best) << (3 * i);
    }
    for (int i = 0; i < 6; ++i) dst[2 + i] = uint8_t(bits >> (8 * i));
}

}  // namespace amr
