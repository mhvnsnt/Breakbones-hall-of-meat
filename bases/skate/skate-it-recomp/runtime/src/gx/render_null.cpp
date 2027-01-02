// Headless renderer: consumes GX state but draws nothing. Used for bring-up
// and automated boot tests (--headless).
#include "render.h"

namespace render {
int g_scale = 1;
bool g_widescreen = true;
std::string g_dump_dir;
int g_dump_every = 60;
void init() {}
void cp_written(uint8_t, uint32_t) {}
void xf_written(uint32_t, uint32_t) {}
void bp_written(uint8_t, uint32_t, uint32_t) {}
void draw(uint32_t, int, uint32_t, const uint8_t*, uint32_t) {}
void invalidate_vertex_cache() {}
void flush() {}
bool create_window(int, int, bool) { return true; }
void present(uint32_t) {}
bool poll_events() { return true; }
void wait_screenshots() {}
void shutdown() {}
void stop() {}
void menu_poll() {}
void set_blend_rate(double) {}
double display_hz() { return 60.0; }
void gpu_thread_begin() {}
void gpu_thread_end() {}
void apply_settings() {}
}  // namespace render
