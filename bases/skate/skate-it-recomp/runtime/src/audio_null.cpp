#include "audio.h"

namespace audio {
std::string g_dump_path;
uint64_t g_late_blocks = 0, g_max_late_us = 0, g_stale_blocks = 0;
bool init() { return true; }
void submit_ai_dma(uint32_t, uint32_t, uint32_t) {}
void shutdown() {}
void apply_settings() {}
}  // namespace audio
