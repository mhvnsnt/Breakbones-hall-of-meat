// MMIO dispatch and the simpler hardware blocks.
#include "hw.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <thread>

#include <algorithm>

#include "../audio.h"
#include "../config.h"
#include "../cpu.h"
#include "../gx/gx.h"
#include "../gx/render.h"
#include "../log.h"
#include "../memory.h"
#include "ipc.h"

extern volatile uint32_t g_irq_pending;

namespace hw {

void (*on_vblank)() = nullptr;

// ============================ PI ============================
namespace pi {
static uint32_t g_cause = 0, g_mask = 0;
static uint32_t g_fifo_base = 0, g_fifo_end = 0, g_fifo_wptr = 0;
uint32_t cause() { return g_cause; }
uint32_t mask() { return g_mask; }
uint32_t fifo_base() { return g_fifo_base; }
uint32_t fifo_end() { return g_fifo_end; }
uint32_t fifo_wptr() { return g_fifo_wptr; }
void set_fifo_wptr(uint32_t v) { g_fifo_wptr = v; }

static uint32_t read32(uint32_t ofs) {
    switch (ofs) {
    case 0x00: return g_cause | INT_RSWST;  // RSWST set = reset button released
    case 0x04: return g_mask;
    case 0x0C: return g_fifo_base;
    case 0x10: return g_fifo_end;
    case 0x14: return g_fifo_wptr;
    case 0x24: return 0x00000003;
    case 0x2C: return 0x246500B1;  // Flipper/Hollywood revision
    default: LOG_DBG("PI read32 %02X", ofs); return 0;
    }
}
static void write32(uint32_t ofs, uint32_t v) {
    switch (ofs) {
    case 0x00: g_cause &= ~(v & (INT_RSW | INT_ERROR)); break;
    case 0x04: g_mask = v; if (g_cause & g_mask) g_irq_pending = 1; break;
    case 0x0C: g_fifo_base = v & 0x3FFFFFE0; gx::on_cpu_fifo_changed(); break;
    case 0x10: g_fifo_end = v & 0x3FFFFFE0; gx::on_cpu_fifo_changed(); break;
    case 0x14: g_fifo_wptr = v & 0x3FFFFFE0; gx::on_cpu_fifo_changed(); break;
    case 0x18: break;
    case 0x24: break;
    default: LOG_DBG("PI write32 %02X = %08X", ofs, v); break;
    }
}
}  // namespace pi

void set_cause(uint32_t bits, bool on) {
    if (on) {
        pi::g_cause |= bits;
        if (pi::g_cause & pi::g_mask) g_irq_pending = 1;
    } else {
        pi::g_cause &= ~bits;
    }
}

bool irq_active() { return (pi::g_cause & pi::g_mask) != 0; }

// ============================ VI ============================
namespace vi {
double g_override_hz = 0;
static uint16_t g_regs[0x80] = {};
static uint64_t g_next_retrace_tb = 0;
static uint64_t g_frames = 0;

double refresh_hz() {
    uint16_t dcr = g_regs[0x02 / 2];
    uint32_t fmt = (dcr >> 8) & 3;
    double native = fmt == 1 ? 50.0 : 59.94;
    // Frame rate unlock: during gameplay only (game_hooks.cpp sets the rate),
    // the display refreshes at the simulation rate so every sim step can be
    // shown. Menus, movies and the intro advance per frame and stay native.
    if (g_override_hz > native) return g_override_hz;
    return native;
}
uint64_t frame_count() { return g_frames; }

uint32_t xfb_address() {
    uint32_t tfbl = ((uint32_t)g_regs[0x1C / 2] << 16) | g_regs[0x1E / 2];
    uint32_t addr = tfbl & 0x00FFFFFF;
    if (tfbl & (1u << 28)) addr <<= 5;  // POFF: address in 32-byte units
    return addr;
}

static uint32_t di_reg(int n) { return ((uint32_t)g_regs[(0x30 + n * 4) / 2] << 16) | g_regs[(0x32 + n * 4) / 2]; }

static void raise_retrace() {
    // Fire the first enabled display interrupt.
    for (int n = 0; n < 2; n++) {
        uint32_t di = di_reg(n);
        if (di & (1u << 28)) {
            g_regs[(0x30 + n * 4) / 2] |= 0x8000;
            break;
        }
    }
    bool any = false;
    for (int n = 0; n < 4; n++) any |= (g_regs[(0x30 + n * 4) / 2] & 0x8000) != 0;
    set_cause(INT_VI, any);
}

void update() {
    uint64_t now = cpu::timebase();
    uint64_t period = (uint64_t)(cpu::kTimebaseHz / refresh_hz());
    if (!g_next_retrace_tb) g_next_retrace_tb = now + period;
    if (now >= g_next_retrace_tb) {
        g_next_retrace_tb += period;
        if (g_next_retrace_tb < now) g_next_retrace_tb = now + period;
        g_frames++;
        raise_retrace();
        if (on_vblank) on_vblank();
    }
}

static uint16_t current_line() {
    uint64_t now = cpu::timebase();
    uint64_t period = (uint64_t)(cpu::kTimebaseHz / refresh_hz());
    uint64_t into = period - (g_next_retrace_tb > now ? g_next_retrace_tb - now : 0);
    uint32_t lines = refresh_hz() < 55 ? 625 : 525;
    return (uint16_t)(1 + (into * lines / period) % lines);
}

static uint16_t read16(uint32_t ofs) {
    if (ofs == 0x2C) return current_line();
    if (ofs == 0x2E) return 1;
    if (ofs == 0x6E) return 0;  // VISEL: no component cable detection
    return g_regs[(ofs / 2) & 0x7F];
}
static void write16(uint32_t ofs, uint16_t v) {
    uint32_t idx = (ofs / 2) & 0x7F;
    if (ofs >= 0x30 && ofs < 0x40 && !(ofs & 2)) {
        // DIx high half: writing 0 to bit 15 acknowledges.
        uint16_t old = g_regs[idx];
        g_regs[idx] = (v & 0x7FFF) | (old & v & 0x8000);
        bool any = false;
        for (int n = 0; n < 4; n++) any |= (g_regs[(0x30 + n * 4) / 2] & 0x8000) != 0;
        set_cause(INT_VI, any);
        return;
    }
    g_regs[idx] = v;
}
}  // namespace vi

// ============================ DSP / AI ============================
namespace dsp {
static uint16_t g_csr = 0;
static uint16_t g_regs[0x40] = {};
static uint32_t g_mbox_to_cpu = 0;
static bool g_mbox_to_cpu_valid = false;
// AI DMA
static uint32_t g_aid_start = 0, g_aid_len = 0;   // latched
static uint32_t g_aid_cur = 0, g_aid_remain = 0;  // in progress
static bool g_aid_enabled = false;
static uint64_t g_aid_next_tb = 0;
static uint32_t g_ai_rate = 48000;
static bool g_aid_written = false;       // start address written since the current block began
static bool g_aid_expect_write = false;  // guest refills every block

static void update_irq() {
    bool on = ((g_csr & 0x0008) && (g_csr & 0x0010)) || ((g_csr & 0x0020) && (g_csr & 0x0040)) ||
              ((g_csr & 0x0080) && (g_csr & 0x0100));
    set_cause(INT_DSP, on);
}

void set_ai_rate(uint32_t hz) { g_ai_rate = hz; }

// Starts the latched block. Consecutive blocks are scheduled from the previous
// deadline (not from when the poll noticed it), so polling latency never
// accumulates and the output rate stays exactly real time.
static void aid_start_block(bool continuing) {
    g_aid_expect_write = g_aid_written;  // guest refilled during the block that just ended
    g_aid_written = false;
    g_aid_cur = g_aid_start;
    g_aid_remain = g_aid_len;
    uint64_t samples = g_aid_len / 4;
    uint64_t period = samples * cpu::kTimebaseHz / g_ai_rate;
    uint64_t now = cpu::timebase();
    // After a long stall (> 100 ms behind) resynchronize instead of bursting.
    if (continuing && g_aid_next_tb && now - g_aid_next_tb < cpu::kTimebaseHz / 10) g_aid_next_tb += period;
    else g_aid_next_tb = now + period;
    // Interrupt at block start lets the game queue the next buffer.
    g_csr |= 0x0008;
    update_irq();
}

void update() {
    if (!g_aid_enabled || !g_aid_len) return;
    uint64_t now = cpu::timebase();
    if (now >= g_aid_next_tb) {
        // Real hardware replays the latched buffer if the CPU misses the
        // interrupt; here that only happens after a host stall, and a 3 ms
        // block repeated many times is a loud robotic buzz. Wait for the guest
        // to service the previous block's interrupt (it refills the address
        // in the handler) instead; the host queue covers the gap.
        // The handler acks the interrupt before its callback writes the next
        // address, so when the guest refills every block (AX does), also wait
        // for that write; otherwise a catch-up block would start in between
        // and replay the old buffer.
        bool unserviced = (g_csr & 0x0008) && (g_csr & 0x0010);
        bool waiting = unserviced || (g_aid_expect_write && !g_aid_written);
        if (waiting) {
            if (now - g_aid_next_tb < cpu::kTimebaseHz / 10) return;
            // Guest stuck for > 100 ms (loading with interrupts off): drop the
            // block rather than replay it, and restart the clock.
            g_aid_next_tb = now + (uint64_t)(g_aid_len / 4) * cpu::kTimebaseHz / g_ai_rate;
            g_aid_expect_write = false;
            audio::g_stale_blocks++;
            return;
        }
        uint64_t late_us = (now - g_aid_next_tb) * 1000000 / cpu::kTimebaseHz;
        if (late_us > 8000) audio::g_late_blocks++;
        if (late_us > audio::g_max_late_us) audio::g_max_late_us = late_us;
        audio::submit_ai_dma(g_aid_cur, g_aid_remain, g_ai_rate);
        aid_start_block(true);
    }
}

static uint16_t read16(uint32_t ofs) {
    switch (ofs) {
    case 0x00: return 0;  // CPU->DSP mailbox (DSP has consumed it)
    case 0x02: return 0;
    case 0x04: return (uint16_t)((g_mbox_to_cpu >> 16) | (g_mbox_to_cpu_valid ? 0x8000 : 0));
    case 0x06: g_mbox_to_cpu_valid = false; return (uint16_t)g_mbox_to_cpu;
    case 0x0A: return g_csr & ~0x0004;  // never halted
    case 0x3A: {  // AI DMA bytes remaining (in 32-byte blocks)
        if (!g_aid_enabled) return 0;
        uint64_t now = cpu::timebase();
        uint64_t left_tb = g_aid_next_tb > now ? g_aid_next_tb - now : 0;
        uint64_t left = left_tb * g_ai_rate / cpu::kTimebaseHz * 4 / 32;
        return (uint16_t)left;
    }
    default: return g_regs[(ofs / 2) & 0x3F];
    }
}
static void write16(uint32_t ofs, uint16_t v) {
    switch (ofs) {
    case 0x00: case 0x02: g_regs[ofs / 2] = v; break;
    case 0x0A: {
        uint16_t ack = v & (0x0008 | 0x0020 | 0x0080);
        g_csr = (g_csr & (0x0008 | 0x0020 | 0x0080) & ~ack) | (v & ~(0x0008 | 0x0020 | 0x0080 | 0x0001));
        update_irq();
        break;
    }
    case 0x30: g_aid_start = (g_aid_start & 0xFFFF) | ((uint32_t)(v & 0x1FFF) << 16); break;
    case 0x32:
        g_aid_start = (g_aid_start & 0xFFFF0000u) | (v & 0xFFE0);
        g_aid_written = true;
        break;
    case 0x36: {
        g_aid_len = (uint32_t)(v & 0x7FFF) * 32;
        bool en = v & 0x8000;
        if (en && !g_aid_enabled) {
            g_aid_enabled = true;
            aid_start_block(false);
        }
        g_aid_enabled = en;
        g_regs[ofs / 2] = v;
        break;
    }
    default: g_regs[(ofs / 2) & 0x3F] = v; break;
    }
}
}  // namespace dsp

// AI control (0xCD006C00)
namespace ai {
static uint32_t g_cr = 0, g_vr = 0, g_it = 0;
static uint32_t read32(uint32_t ofs) {
    switch (ofs) {
    case 0x00: return g_cr;
    case 0x04: return g_vr;
    case 0x08: return (uint32_t)(cpu::timebase() * 48000 / cpu::kTimebaseHz);
    case 0x0C: return g_it;
    }
    return 0;
}
static void write32(uint32_t ofs, uint32_t v) {
    switch (ofs) {
    case 0x00:
        g_cr = (v & ~0x28u) | (g_cr & 0x8 & ~(v & 0x8));
        dsp::set_ai_rate((v & 0x40) ? 32000 : 48000);
        break;
    case 0x04: g_vr = v; break;
    case 0x0C: g_it = v; break;
    }
}
}  // namespace ai

// ============================ EXI ============================
namespace exi {
struct Chan { uint32_t csr, mar, len, cr, data; };
static Chan g_ch[3] = {};
static uint8_t g_sram[64] = {};
static uint32_t g_cmd = 0;
static bool g_have_cmd = false;

static void init_sram() {
    memset(g_sram, 0, sizeof(g_sram));
    // checksum fields computed by the OS; flags: bit 2 = progressive allowed
    g_sram[0x13] = 0x24;  // flags: stereo + progressive
}

static uint32_t rtc_seconds() {
    // Seconds since 2000-01-01.
    auto now = std::chrono::system_clock::now();
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    return (uint32_t)(secs - 946684800);
}

static void transfer(int ch) {
    Chan& c = g_ch[ch];
    uint32_t dev = (c.csr >> 7) & 7;  // CS bits
    bool dma = c.cr & 2;
    uint32_t rw = (c.cr >> 2) & 3;  // 0 read, 1 write, 2 rw
    uint32_t imm_len = ((c.cr >> 4) & 3) + 1;
    bool rtc = ch == 0 && dev == 2;  // CS1 -> device 1 (RTC/SRAM)
    if (!rtc) {
        if (!dma && rw != 1) c.data = 0xFFFFFFFF;
        return;
    }
    if (!dma) {
        if (rw == 1 && !g_have_cmd) {
            g_cmd = c.data;
            g_have_cmd = true;
        } else if (rw != 1) {
            uint32_t addr = (g_cmd >> 6) & 0xFFFF;
            if ((g_cmd & 0x7FFFFF00) == 0x20000000 && !(g_cmd & 0x80000000)) {
                c.data = rtc_seconds();
            } else if ((g_cmd & 0x7FFFFF00) == 0x20000100) {
                uint32_t v = 0;
                for (uint32_t i = 0; i < imm_len; i++) v = (v << 8) | g_sram[(addr + i) & 63];
                c.data = v << (8 * (4 - imm_len));
            } else {
                c.data = 0;
            }
        }
    } else {
        uint8_t* p = mem::phys(c.mar);
        if ((g_cmd & 0x7FFFFF00) == 0x20000100 && !(g_cmd & 0x80000000)) {
            for (uint32_t i = 0; i < c.len; i++) p[i] = g_sram[i & 63];
        } else if (g_cmd & 0x80000000) {
            if ((g_cmd & 0x7FFFFF00) == 0x20000100)
                for (uint32_t i = 0; i < c.len && i < 64; i++) g_sram[i] = p[i];
        } else {
            memset(p, 0, c.len);
        }
    }
}

static uint32_t read32(uint32_t ofs) {
    int ch = ofs / 0x14;
    if (ch > 2) return 0;
    Chan& c = g_ch[ch];
    switch (ofs % 0x14) {
    case 0x00: {
        uint32_t v = c.csr;
        if (ch == 0) v |= 0x1000;  // EXT: device present on chan 0
        return v;
    }
    case 0x04: return c.mar;
    case 0x08: return c.len;
    case 0x0C: return c.cr;
    case 0x10: return c.data;
    }
    return 0;
}
static void write32(uint32_t ofs, uint32_t v) {
    int ch = ofs / 0x14;
    if (ch > 2) return;
    Chan& c = g_ch[ch];
    switch (ofs % 0x14) {
    case 0x00: {
        uint32_t prev_cs = (c.csr >> 7) & 7;
        // interrupt status bits (1,3,11) are write-1-to-clear
        uint32_t ack = v & ((1u << 1) | (1u << 3) | (1u << 11));
        c.csr = (v & ~ack & ~((1u << 1) | (1u << 3) | (1u << 11))) | (c.csr & ((1u << 1) | (1u << 3) | (1u << 11)) & ~ack);
        if (((c.csr >> 7) & 7) != prev_cs) g_have_cmd = false;
        break;
    }
    case 0x04: c.mar = v & 0x3FFFFFE0; break;
    case 0x08: c.len = v & 0x3FFFFFE0; break;
    case 0x0C:
        c.cr = v;
        if (v & 1) {
            transfer(ch);
            c.cr &= ~1u;
            c.csr |= (1u << 3);  // TCINT
            bool irq = false;
            for (auto& k : g_ch) irq |= ((k.csr >> 3) & 1) && ((k.csr >> 2) & 1);
            set_cause(INT_EXI, irq);
        }
        break;
    case 0x10: c.data = v; break;
    }
}
}  // namespace exi

// ============================ SI ============================
namespace si {
static uint32_t g_regs[0x40] = {};
static uint32_t read32(uint32_t ofs) {
    switch (ofs) {
    case 0x34: return g_regs[0x34 / 4] & ~1u;  // COMCSR: transfer complete
    case 0x38: return 0x20202020;              // SISR: no response on any channel
    default: return g_regs[(ofs / 4) & 0x3F];
    }
}
static void write32(uint32_t ofs, uint32_t v) {
    if (ofs == 0x34) {
        // Acknowledge TCINT/RDSTINT writes; transfers complete instantly.
        g_regs[0x34 / 4] = v & ~0x80000001u;
        return;
    }
    if (ofs == 0x38) return;
    g_regs[(ofs / 4) & 0x3F] = v;
}
}  // namespace si

// ============================ Hollywood ============================
namespace hollywood {
static uint32_t g_irq_flag = 0, g_irq_mask = 0;
static uint32_t g_regs[0x100] = {};

void set_irq(uint32_t bit, bool on) {
    if (on) g_irq_flag |= bit; else g_irq_flag &= ~bit;
    set_cause(INT_HOLLYWOOD, (g_irq_flag & g_irq_mask) != 0);
}

static uint32_t read32(uint32_t ofs) {
    switch (ofs) {
    case 0x010: return (uint32_t)(cpu::timebase() * 2);   // HW_TIMER ~ 1.9 MHz * 64 approx
    case 0x030: return g_irq_flag;
    case 0x034: return g_irq_mask;
    case 0x0C0: return g_regs[0x0C0 / 4];
    case 0x0C8: return 0;           // GPIO in: no buttons pressed
    case 0x180: return 0;
    case 0x188: return 0;
    case 0x18C: return 0;
    case 0x194: return 0xFFFFFFFF;  // HW_RESETS: nothing held in reset
    case 0x1B0: return 0;
    case 0x214: return 0x00000000;
    default: return g_regs[(ofs / 4) & 0xFF];
    }
}
static void write32(uint32_t ofs, uint32_t v) {
    switch (ofs) {
    case 0x030:
        g_irq_flag &= ~v;
        ipc::refresh_irq();
        set_cause(INT_HOLLYWOOD, (g_irq_flag & g_irq_mask) != 0);
        break;
    case 0x034:
        g_irq_mask = v;
        ipc::refresh_irq();
        set_cause(INT_HOLLYWOOD, (g_irq_flag & g_irq_mask) != 0);
        break;
    default: g_regs[(ofs / 4) & 0xFF] = v; break;
    }
}
}  // namespace hollywood

// ============================ MMIO dispatch ============================
static std::map<uint32_t, int> g_unknown_seen;
static void unknown(const char* kind, uint32_t addr, uint32_t v) {
    int& n = g_unknown_seen[addr];
    if (n++ < 4) LOG_WARN("unhandled MMIO %s %08X (%08X)", kind, addr, v);
}

static uint32_t read32(uint32_t a) {
    uint32_t pa = a & 0x0FFFFFFF;
    if (pa >= 0x0C003000 && pa < 0x0C003100) return pi::read32(pa & 0xFF);
    if (pa >= 0x0D006C00 && pa < 0x0D006C20) return ai::read32(pa & 0x1F);
    if (pa >= 0x0C006C00 && pa < 0x0C006C20) return ai::read32(pa & 0x1F);
    if ((pa >= 0x0D006800 && pa < 0x0D006840) || (pa >= 0x0C006800 && pa < 0x0C006840)) return exi::read32(pa & 0x3F);
    if ((pa >= 0x0D006400 && pa < 0x0D006500) || (pa >= 0x0C006400 && pa < 0x0C006500)) return si::read32(pa & 0xFF);
    if ((pa & ~0x00800000u) < 0x0D000010 && (pa & ~0x00800000u) >= 0x0D000000) return ipc::read32(pa & 0xF);
    if ((pa & ~0x00800000u) >= 0x0D000000 && (pa & ~0x00800000u) < 0x0D000400) return hollywood::read32(pa & 0x3FF);
    if (pa >= 0x0C002000 && pa < 0x0C002100)
        return ((uint32_t)vi::read16(pa & 0xFF) << 16) | vi::read16((pa & 0xFF) + 2);
    if (pa >= 0x0C005000 && pa < 0x0C005200)
        return ((uint32_t)dsp::read16(pa & 0xFF) << 16) | dsp::read16((pa & 0xFF) + 2);
    if (pa >= 0x0C000000 && pa < 0x0C001000) return ((uint32_t)gx::cp_read16(pa & 0xFFF) << 16) | gx::cp_read16((pa & 0xFFF) + 2);
    if (pa >= 0x0C001000 && pa < 0x0C002000) return ((uint32_t)gx::pe_read16(pa & 0xFFF) << 16) | gx::pe_read16((pa & 0xFFF) + 2);
    if (pa >= 0x0C004000 && pa < 0x0C004100) return 0;  // MI
    if (pa >= 0x0D006000 && pa < 0x0D006040) return 0;  // DI (legacy)
    unknown("read32", a, 0);
    return 0;
}

static void write32(uint32_t a, uint32_t v) {
    uint32_t pa = a & 0x0FFFFFFF;
    if (pa >= 0x0C008000 && pa < 0x0C009000) { gx::wgpipe_write(v, 4); return; }
    if (pa >= 0x0C003000 && pa < 0x0C003100) { pi::write32(pa & 0xFF, v); return; }
    if ((pa >= 0x0D006C00 && pa < 0x0D006C20) || (pa >= 0x0C006C00 && pa < 0x0C006C20)) { ai::write32(pa & 0x1F, v); return; }
    if ((pa >= 0x0D006800 && pa < 0x0D006840) || (pa >= 0x0C006800 && pa < 0x0C006840)) { exi::write32(pa & 0x3F, v); return; }
    if ((pa >= 0x0D006400 && pa < 0x0D006500) || (pa >= 0x0C006400 && pa < 0x0C006500)) { si::write32(pa & 0xFF, v); return; }
    if ((pa & ~0x00800000u) >= 0x0D000000 && (pa & ~0x00800000u) < 0x0D000010) { ipc::write32(pa & 0xF, v); return; }
    if ((pa & ~0x00800000u) >= 0x0D000000 && (pa & ~0x00800000u) < 0x0D000400) { hollywood::write32(pa & 0x3FF, v); return; }
    if (pa >= 0x0C002000 && pa < 0x0C002100) {
        vi::write16(pa & 0xFF, (uint16_t)(v >> 16));
        vi::write16((pa & 0xFF) + 2, (uint16_t)v);
        return;
    }
    if (pa >= 0x0C005000 && pa < 0x0C005200) {
        dsp::write16(pa & 0xFF, (uint16_t)(v >> 16));
        dsp::write16((pa & 0xFF) + 2, (uint16_t)v);
        return;
    }
    if (pa >= 0x0C000000 && pa < 0x0C001000) {
        gx::cp_write16(pa & 0xFFF, (uint16_t)(v >> 16));
        gx::cp_write16((pa & 0xFFF) + 2, (uint16_t)v);
        return;
    }
    if (pa >= 0x0C001000 && pa < 0x0C002000) {
        gx::pe_write16(pa & 0xFFF, (uint16_t)(v >> 16));
        gx::pe_write16((pa & 0xFFF) + 2, (uint16_t)v);
        return;
    }
    if (pa >= 0x0C004000 && pa < 0x0C004100) return;
    if (pa >= 0x0D006000 && pa < 0x0D006040) return;
    unknown("write32", a, v);
}

static uint16_t read16(uint32_t a) {
    uint32_t pa = a & 0x0FFFFFFF;
    if (pa >= 0x0C002000 && pa < 0x0C002100) return vi::read16(pa & 0xFF);
    if (pa >= 0x0C005000 && pa < 0x0C005200) return dsp::read16(pa & 0xFF);
    if (pa >= 0x0C000000 && pa < 0x0C001000) return gx::cp_read16(pa & 0xFFF);
    if (pa >= 0x0C001000 && pa < 0x0C002000) return gx::pe_read16(pa & 0xFFF);
    if (pa >= 0x0C004000 && pa < 0x0C004100) return 0;
    uint32_t w = read32(a & ~3u);
    return (a & 2) ? (uint16_t)w : (uint16_t)(w >> 16);
}

static void write16(uint32_t a, uint32_t v) {
    uint32_t pa = a & 0x0FFFFFFF;
    if (pa >= 0x0C008000 && pa < 0x0C009000) { gx::wgpipe_write(v, 2); return; }
    if (pa >= 0x0C002000 && pa < 0x0C002100) { vi::write16(pa & 0xFF, (uint16_t)v); return; }
    if (pa >= 0x0C005000 && pa < 0x0C005200) { dsp::write16(pa & 0xFF, (uint16_t)v); return; }
    if (pa >= 0x0C000000 && pa < 0x0C001000) { gx::cp_write16(pa & 0xFFF, (uint16_t)v); return; }
    if (pa >= 0x0C001000 && pa < 0x0C002000) { gx::pe_write16(pa & 0xFFF, (uint16_t)v); return; }
    if (pa >= 0x0C004000 && pa < 0x0C004100) return;
    unknown("write16", a, v);
}

void init() {
    exi::init_sram();
    ipc::init();
}

void update() {
    gx::poll();
    render::menu_poll();
    vi::update();
    dsp::update();
    ipc::update();
}

}  // namespace hw

// ---- entry points used by generated code ----
uint8_t mmio_r8(uint32_t addr) {
    uint32_t pa = addr & 0x0FFFFFFF;
    uint16_t h = hw::read16(addr & ~1u);
    (void)pa;
    return (addr & 1) ? (uint8_t)h : (uint8_t)(h >> 8);
}
uint16_t mmio_r16(uint32_t addr) { return hw::read16(addr); }
uint32_t mmio_r32(uint32_t addr) { return hw::read32(addr); }
uint64_t mmio_r64(uint32_t addr) { return ((uint64_t)hw::read32(addr) << 32) | hw::read32(addr + 4); }
void mmio_w8(uint32_t addr, uint32_t v) {
    uint32_t pa = addr & 0x0FFFFFFF;
    if (pa >= 0x0C008000 && pa < 0x0C009000) { gx::wgpipe_write(v, 1); return; }
    hw::unknown("write8", addr, v);
}
void mmio_w16(uint32_t addr, uint32_t v) { hw::write16(addr, v); }
void mmio_w32(uint32_t addr, uint32_t v) { hw::write32(addr, v); }
void mmio_w64(uint32_t addr, uint64_t v) {
    uint32_t pa = addr & 0x0FFFFFFF;
    if (pa >= 0x0C008000 && pa < 0x0C009000) {
        gx::wgpipe_write((uint32_t)(v >> 32), 4);
        gx::wgpipe_write((uint32_t)v, 4);
        return;
    }
    hw::write32(addr, (uint32_t)(v >> 32));
    hw::write32(addr + 4, (uint32_t)v);
}
