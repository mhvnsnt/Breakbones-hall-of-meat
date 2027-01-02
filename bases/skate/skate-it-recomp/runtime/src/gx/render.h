#pragma once
#include <cstdint>
#include <string>

// Native renderer fed by the GX command processor.
namespace render {

void init();
void cp_written(uint8_t reg, uint32_t v);
void xf_written(uint32_t addr, uint32_t v);
void bp_written(uint8_t reg, uint32_t old, uint32_t v);
void draw(uint32_t prim, int vat, uint32_t count, const uint8_t* data, uint32_t stride);
void invalidate_vertex_cache();
void flush();

// Host side.
extern int g_scale;        // internal resolution multiplier
extern bool g_widescreen;  // 16:9 presentation
extern std::string g_dump_dir;  // debug: write presented frames here
extern std::string g_shader_cache;  // list of the shaders used so far
extern int g_dump_every;
bool create_window(int width, int height, bool fullscreen);
void present(uint32_t xfb_phys);
bool poll_events();
void wait_screenshots();
void apply_settings();  // re-read config::s (window, vsync, scale, MSAA...)  // false when the user closed the window
void shutdown();
void stop();
void menu_poll();                 // game thread: keeps the menu cursor moving between game frames
void set_blend_rate(double hz);  // gameplay: blend game frames up to this rate (0 = off); any thread
double display_hz();  // refresh rate of the window's display (60 if unknown)  // finish and stop the render thread (before exiting)
// Render thread (gx::start_gpu_thread): takes / releases the GL context.
void gpu_thread_begin();
void gpu_thread_end();

}  // namespace render
