#pragma once
#include <cstdint>
#include <string>

// GX command processor front end: write-gather pipe, CP/PE registers and the
// command stream parser. Decoded state lives in gx::state; drawing goes to the
// native renderer (render.h).
namespace gx {

void init();
void debug_dump();
void wgpipe_write(uint32_t v, int size);
void on_cpu_fifo_changed();
uint16_t cp_read16(uint32_t ofs);
void cp_write16(uint32_t ofs, uint16_t v);
uint16_t pe_read16(uint32_t ofs);
void pe_write16(uint32_t ofs, uint16_t v);

// Executes a command list held in guest memory (display list).
void run_display_list(uint32_t phys, uint32_t size);

// Render thread (cp.cpp): executes the command stream off the game thread.
void start_gpu_thread();  // after the GL context exists
void stop_gpu_thread();
bool threaded();
uint64_t gpu_idle_ns();   // render thread: total time spent waiting for commands
void poll();              // game thread: hand over commands, deliver PE events
void submit_present(uint32_t xfb);  // game thread, per retrace

struct State {
    uint32_t bp[256];
    uint32_t cp[256];
    uint32_t xf[0x1058];  // 0x0000-0x07FF memory, 0x1000-0x1057 registers
};
extern State state;

// Vertex attribute layout derived from VCD/VAT.
struct VtxDesc {
    uint8_t pnmtx, texmtx[8];   // 0/1 present
    uint8_t pos, nrm, col[2], tex[8];  // 0 none, 1 direct, 2 idx8, 3 idx16
};
struct VtxFmt {
    uint8_t pos_cnt, pos_fmt, pos_shift;
    uint8_t nrm_cnt, nrm_fmt, nrm_idx3;
    uint8_t col_cnt[2], col_fmt[2];
    uint8_t tex_cnt[8], tex_fmt[8], tex_shift[8];
    uint8_t byte_dequant;
};
VtxDesc vtx_desc();
VtxFmt vtx_fmt(int vat);
uint32_t vertex_size(const VtxDesc& d, const VtxFmt& f);

struct Stats {
    uint64_t draws = 0, vertices = 0, dl_calls = 0, efb_copies = 0, bytes = 0;
};
extern Stats stats;

}  // namespace gx
