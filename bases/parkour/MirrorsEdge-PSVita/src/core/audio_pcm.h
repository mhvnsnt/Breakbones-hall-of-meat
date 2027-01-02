// Shared final PCM conversion used by the mixer and Vita diagnostic tone.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
namespace amr {
inline int16_t audio_float_to_s16(float value) {
    const float clipped = value < -1.0f ? -1.0f : (value > 1.0f ? 1.0f : value);
    return int16_t(std::lround(double(clipped) * 32767.0));
}
// Continuous 1 kHz, -12 dBFS stereo tone at 48 kHz; cursor survives grain edges.
inline void audio_test_tone(int16_t* out, size_t frames, uint64_t first) {
    for (size_t i = 0; i < frames; ++i) {
        const float value = float(0.25 * std::sin(6.2831853071795864769 * double((first + i) % 48) / 48.0));
        out[2*i] = out[2*i+1] = audio_float_to_s16(value);
    }
}
} // namespace amr
