#pragma once
#include <cstdint>

#include <string>

namespace audio {
extern std::string g_dump_path;  // debug: write output to a WAV file
// Diagnostics (perf log): AI blocks started > 8 ms late, worst lateness,
// blocks identical to the previous block at the same address (guest did not refill).
extern uint64_t g_late_blocks, g_max_late_us, g_stale_blocks;
bool init();
// Big-endian 16-bit stereo PCM block from the AI DMA engine.
void submit_ai_dma(uint32_t phys, uint32_t len, uint32_t rate);
void shutdown();
void apply_settings();  // volume / mute settings
}  // namespace audio
