// AI DMA output -> SDL3 audio stream.
//
// The guest produces audio in real time (paced by the emulated AI DMA), but
// in small 3 ms blocks with scheduling jitter. A latency cushion keeps the
// device from running dry: the stream is primed with silence up to the target
// level, and re-primed whenever it drains (e.g. after a long guest stall).
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "audio.h"
#include "config.h"
#include "log.h"
#include "memory.h"

namespace audio {

std::string g_dump_path;
std::atomic<uint64_t> g_underruns{0}, g_blocks{0};
uint64_t g_late_blocks = 0, g_max_late_us = 0, g_stale_blocks = 0;

static SDL_AudioStream* g_stream = nullptr;
static uint32_t g_rate = 0;
static float g_gain = -1;
static FILE* g_wav = nullptr;
static uint32_t g_wav_bytes = 0;

constexpr int kTargetMs = 50;   // cushion kept in the device queue
constexpr int kLowMs = 8;       // below this the queue is re-primed
constexpr int kMaxMs = 160;     // above this blocks are dropped (host too slow to drain)

static int queued_ms() {
    if (!g_stream || !g_rate) return 0;
    return (int)((int64_t)SDL_GetAudioStreamQueued(g_stream) * 1000 / (g_rate * 4));
}

static void write_wav_header() {
    if (!g_wav) return;
    auto u32 = [](uint32_t v) { fwrite(&v, 4, 1, g_wav); };
    auto u16 = [](uint16_t v) { fwrite(&v, 2, 1, g_wav); };
    fseek(g_wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, g_wav); u32(36 + g_wav_bytes);
    fwrite("WAVEfmt ", 1, 8, g_wav); u32(16); u16(1); u16(2); u32(g_rate ? g_rate : 32000);
    u32((g_rate ? g_rate : 32000) * 4); u16(4); u16(16);
    fwrite("data", 1, 4, g_wav); u32(g_wav_bytes);
    fseek(g_wav, 0, SEEK_END);
}

}  // namespace audio
namespace app_icon {
void set_metadata();
}
namespace audio {

bool init() {
    app_icon::set_metadata();  // before the first SDL subsystem init
    if (!g_dump_path.empty()) {
        g_wav = fopen(g_dump_path.c_str(), "wb");
        write_wav_header();
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        LOG_WARN("audio: SDL audio init failed: %s (continuing without sound)", SDL_GetError());
        return false;
    }
    SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 32000};
    g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!g_stream) {
        LOG_WARN("audio: no output device: %s", SDL_GetError());
        return false;
    }
    g_rate = 32000;
    SDL_ResumeAudioStreamDevice(g_stream);
    LOG_INFO("audio: output on '%s'", SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(g_stream)));
    return true;
}

void apply_settings() {
    if (!g_stream) return;
    float gain = config::s.master_volume / 100.0f;
    if (config::s.mute_unfocused && !SDL_GetKeyboardFocus()) gain = 0;
    if (gain != g_gain) {
        SDL_SetAudioStreamGain(g_stream, gain);
        g_gain = gain;
    }
}

int queue_ms() { return queued_ms(); }

void submit_ai_dma(uint32_t phys, uint32_t len, uint32_t rate) {
    if (!mem::valid_phys(phys, len) || !len) return;
    g_blocks++;
    const uint8_t* src = mem::phys(phys);
    uint32_t frames = len / 4;
    {
        // Stale detection: the same buffer replayed without the guest refilling it.
        static uint32_t last_addr[4];
        static uint64_t last_hash[4];
        uint64_t h = 1469598103934665603ull;
        bool silent = true;
        for (uint32_t i = 0; i < len; i++) {
            h = (h ^ src[i]) * 1099511628211ull;
            silent &= src[i] == 0;
        }
        for (int k = 0; k < 4; k++)
            if (last_addr[k] == phys && last_hash[k] == h && !silent) g_stale_blocks++;
        static int slot = 0;
        bool found = false;
        for (int k = 0; k < 4; k++)
            if (last_addr[k] == phys) { last_hash[k] = h; found = true; }
        if (!found) { last_addr[slot] = phys; last_hash[slot] = h; slot = (slot + 1) & 3; }
    }
    static std::vector<int16_t> out;
    out.resize(frames * 2);
    for (uint32_t i = 0; i < frames; i++) {
        // Guest order is right, left (big-endian).
        out[i * 2] = (int16_t)(src[i * 4 + 2] << 8 | src[i * 4 + 3]);
        out[i * 2 + 1] = (int16_t)(src[i * 4] << 8 | src[i * 4 + 1]);
    }
    if (g_wav) {
        fwrite(out.data(), 2, out.size(), g_wav);
        g_wav_bytes += (uint32_t)(out.size() * 2);
        if ((g_blocks & 255) == 0) write_wav_header();
    }
    if (!g_stream) return;
    apply_settings();
    if (rate != g_rate) {
        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, (int)rate};
        SDL_SetAudioStreamFormat(g_stream, &spec, nullptr);
        g_rate = rate;
    }
    int q = queued_ms();
    if (q > kMaxMs) return;
    // Latency control: after a stall the guest catches up in a burst and the
    // queue (= output delay) grows. Play slightly faster/slower until it is
    // back at the target, so sound never stays behind the picture. The
    // correction is smoothed and capped at 0.5% (below audible pitch change;
    // larger swings are handled by dropping / re-priming instead).
    {
        static float ratio = 1.0f;
        float want = 1.0f + std::clamp((q - kTargetMs) * 0.0002f, -0.005f, 0.005f);
        ratio += (want - ratio) * 0.01f;
        static float applied = 1.0f;
        if (std::fabs(ratio - applied) > 0.001f) {
            SDL_SetAudioStreamFrequencyRatio(g_stream, ratio);
            applied = ratio;
        }
    }
    if (q < kLowMs) {
        if (g_blocks > 50) g_underruns++;
        static std::vector<int16_t> silence;
        silence.assign((size_t)rate * (kTargetMs - q) / 1000 * 2, 0);
        SDL_PutAudioStreamData(g_stream, silence.data(), (int)(silence.size() * 2));
    }
    SDL_PutAudioStreamData(g_stream, out.data(), (int)(out.size() * 2));
}

void shutdown() {
    if (g_wav) {
        write_wav_header();
        fclose(g_wav);
        g_wav = nullptr;
    }
    if (g_stream) SDL_DestroyAudioStream(g_stream);
    g_stream = nullptr;
}

}  // namespace audio
