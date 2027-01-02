#pragma once
#include "objects.h"

namespace amr {
// UAudioComponent::AdjustVolume 00B65E40 and its value 00B65C20. `now` is the time that the sound has played.
struct VolumeRamp {
    float start = 0.f, stop = 0.f, target = 1.f, from = 1.f;
    void adjust(float now, float seconds, float level);
    float at(float now);
};

// The same for the high tones, UAudioComponent::AdjustLowPassFiltering 00B65F00 and 00B65D20. It starts again from where it
// is at every tick, so it slows down before it arrives.
struct HighRamp {
    float start = 0.f, stop = 0.f, target = 1.f, level = 1.f;
    void adjust(float now, float seconds, float to);
    float at(float now);
};

// A scripted sound behind a wall is lower. The test runs at an interval, UAudioComponent 00B65860.
struct SoundOcclusion {
    float interval = 0.f;  // 0: never tested
    float level = 1.f, fade = 0.f;
    float checked = 0.f;
    bool occluded = false;
    VolumeRamp volume;
    float high_level = 1.f;
    HighRamp high;
    // True when the line to the listener must be tested now.
    bool due(float now, float max_audible_distance);
    // Answers whether that changes the sound.
    bool saw(bool blocked);
};

// The longest wave of a cue, 0125BE60: how long a sound action waits. Delays and pieces in a row do not count.
float longest_wave(const Object* cue);
}  // namespace amr
