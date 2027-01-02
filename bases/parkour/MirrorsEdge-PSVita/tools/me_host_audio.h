#pragma once
#include <mutex>
#include "vita/me_audio_bridge.h"

namespace amr::vita {
static std::mutex port;
static AudioOutStats output;
bool audio_out_open(int rate, void (*)(const char*), bool, bool) {
    std::lock_guard<std::mutex> lock(port);
    output = {};
    output.opened = true;
    output.port = 1;
    output.rate = rate;
    return true;
}
void audio_out_push(const int16_t*, size_t n) {
    std::lock_guard<std::mutex> lock(port);
    output.frames_pushed += n;
    output.frames_submitted += n;
    output.frames_played += n;
}
AudioOutStats audio_out_stats() {
    std::lock_guard<std::mutex> lock(port);
    return output;
}
void audio_out_close(AudioOutStats* out) {
    std::lock_guard<std::mutex> lock(port);
    if (out) *out = output;
    output.opened = false;
}
void audio_out_rest(AudioOutStats* out) { audio_out_close(out); }
}
