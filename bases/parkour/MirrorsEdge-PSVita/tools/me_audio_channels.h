#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include "core/audio_data.h"

namespace amr::me_cook {

// Only Vorbis defines the speaker order used below. A plain PCM16 RIFF
// header gives no speaker mask.
inline bool supported_layout(const AudioWaveInfo& wave) {
    return wave.channels >= 1 && wave.channels <= (wave.codec == AudioCodec::OggVorbis ? 8 : 2);
}

// Mono and stereo are decoded directly to PCM16 as before. Wider Vorbis
// streams stay in float until the stereo peak of the entire wave is known.
inline bool prepare_channels(AudioWaveInfo& wave, std::vector<int16_t>& pcm, std::vector<float>& surround) {
    const int channels = wave.channels;
    if (!supported_layout(wave)) return false;
    if (channels <= 2) {
        if (pcm.empty() || pcm.size() % channels || !surround.empty()) return false;
        wave.pcm_frames = uint32_t(pcm.size() / channels);
        audio_cook_channels(wave, pcm);
        return true;
    }
    if (surround.empty() || surround.size() % channels || !pcm.empty()) return false;

    // Vorbis I, section 4.3.9. Keep each side on its own speaker. Split
    // front/rear centre and LFE equally with unit total power per input.
    enum Pan { L, R, Both };
    constexpr Pan layout[][8] = {
        {L, Both, R},
        {L, R, L, R},
        {L, Both, R, L, R},
        {L, Both, R, L, R, Both},
        {L, Both, R, L, R, Both, Both},
        {L, Both, R, L, R, L, R, Both},
    };
    constexpr double split = 0.7071067811865476;
    const auto& pan = layout[channels - 3];
    size_t written = 0;
    float peak = 1.f;
    for (size_t i = 0; i < surround.size(); i += channels) {
        double left = 0, right = 0, both = 0;
        for (int c = 0; c < channels; ++c) {
            const float s = surround[i + c];
            if (pan[c] == L) left += s;
            else if (pan[c] == R) right += s;
            else both += s;
        }
        // The two outputs fit in the frame just consumed.
        for (double sample : {left + both * split, right + both * split}) {
            if (!std::isfinite(sample) || std::abs(sample) > std::numeric_limits<float>::max()) return false;
            surround[written++] = float(sample);
            peak = std::max(peak, std::abs(float(sample)));
        }
    }
    // Reduce only over-range waves. One shared gain preserves the stereo
    // image, including quiet passages and loop boundaries.
    const double scale = 32767.0 / peak;
    pcm.resize(written);
    for (size_t i = 0; i < written; ++i) pcm[i] = int16_t(std::lround(surround[i] * scale));
    wave.pcm_frames = uint32_t(written / 2);
    wave.channels = 2;
    return true;
}

} // namespace amr::me_cook
