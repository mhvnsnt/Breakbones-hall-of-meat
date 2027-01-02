#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../hw/hw.h"
#include "../log.h"
#include "../memory.h"
#include "gx.h"
#include "../cpu.h"
#include "render.h"

extern volatile uint32_t g_irq_pending;

namespace gx {

State state;  // render thread (the GP); see "GPU thread" below
Stats stats;

// ---------------- write-gather pipe / FIFO ----------------
static uint8_t g_gather[32];
static uint32_t g_gather_len = 0;

// CP FIFO registers (physical addresses).
static uint32_t cp_base = 0, cp_end = 0, cp_hiwm = 0, cp_lowm = 0, cp_wptr = 0, cp_rptr = 0, cp_bp = 0;
static uint16_t cp_ctrl = 0, cp_status = 0x0C;
static uint16_t cp_regs16[0x40] = {};

// PE
static uint16_t pe_isr = 0;  // bit0 token en, bit1 finish en, bit2 token st, bit3 finish st
static uint16_t pe_token = 0;
static uint16_t pe_regs16[0x40] = {};

// ---------------------------------------------------------------------------
// GPU thread.
//
// The command stream is executed on a separate render thread that owns the GL
// context, like a real GP running alongside the CPU: vertex conversion, GL
// calls and EFB copies no longer take time from the game thread.
//
// The game thread keeps an instant "virtual GP" for everything the CPU can
// observe: FIFO read pointer, breakpoint and watermarks, and a state-only
// parse of the stream (CP vertex layout, needed to find command boundaries,
// and the PE draw-done / token commands). The bytes it consumes are passed to
// the render thread through a ring buffer, where a second parser executes
// them on its own copy of the state (gx::state).
//
// Draw-done and token interrupts (and the token register) are delivered to the
// game only once the render thread has executed up to that point. The game
// uses them to know when the GP is finished with memory (vertex arrays,
// display lists, textures, its per-frame FIFO ring), exactly as on hardware,
// so it never runs more than its own pipelining ahead.
//
// SKATEIT_GX_SYNC=1 (and the headless renderer) execute on the game thread.
// ---------------------------------------------------------------------------
struct Parser {
    State* st;
    bool exec;  // drive the renderer (draws, register side effects)
    int pe;     // PE commands: 0 ignore, 1 raise now, 2 deliver when executed
    uint32_t bp_mask = 0xFFFFFF;
    int dl_depth = 0;
    std::vector<uint8_t> pending;  // bytes received but not yet parsed
};

static State g_cpu_state;
static Parser g_sync{&state, true, 1};          // single-threaded mode
static Parser g_cpu{&g_cpu_state, false, 2};    // game thread (threaded mode)
static Parser g_gpu{&state, true, 0};           // render thread (threaded mode)
static bool g_threaded = false;

static void update_pe_irq() {
    hw::set_cause(hw::INT_PE_TOKEN, (pe_isr & 4) && (pe_isr & 1));
    hw::set_cause(hw::INT_PE_FINISH, (pe_isr & 8) && (pe_isr & 2));
}

// PE finish (8) and token (4) interrupts. Their handlers acknowledge with a
// read-modify-write of PE_ISR, which also clears the other status bit if it
// is set at that moment. Hardware never raises both at once, so a second
// event waits until the first one has been acknowledged.
static uint16_t g_pe_deferred = 0;

static void raise_pe(uint16_t bit) {
    uint16_t other = bit == 8 ? 4 : 8;
    if (pe_isr & other) {
        g_pe_deferred |= bit;
        return;
    }
    pe_isr |= bit;
    update_pe_irq();
}

static void release_deferred_pe() {
    for (uint16_t bit : {(uint16_t)4, (uint16_t)8}) {
        if ((g_pe_deferred & bit) && !(pe_isr & (bit == 8 ? 4 : 8))) {
            g_pe_deferred &= ~bit;
            pe_isr |= bit;
        }
    }
    update_pe_irq();
}

// ---- ring buffer: game thread -> render thread ----
namespace {

constexpr size_t kRingSize = 64u << 20;
constexpr uint32_t PK_FIFO = 1, PK_PRESENT = 2, PK_STOP = 3;

std::vector<uint8_t> g_ring;
std::atomic<uint64_t> g_ring_head{0}, g_ring_tail{0};  // absolute write / read positions
std::mutex g_wake_mutex;
std::condition_variable g_wake_cv;
std::atomic<bool> g_gpu_sleeping{false};
std::atomic<uint64_t> g_gpu_idle_ns{0};  // render thread time spent waiting for work
std::thread g_gpu_thread;

// FIFO bytes handed over / executed (absolute counts).
uint64_t g_cpu_bytes = 0;
std::atomic<uint64_t> g_gpu_bytes{0};

// PE events waiting for the render thread (game thread only).
struct PeEvent {
    uint64_t at;     // executed once g_gpu_bytes >= at
    uint16_t bit;    // 8 draw done, 4 token interrupt, 0 token register only
    uint16_t token;
};
std::deque<PeEvent> g_events;
std::atomic<uint64_t> g_next_event_at{UINT64_MAX};
std::atomic<int> g_presents_queued{0};

// Staging buffer for FIFO bytes (one ring packet).
uint8_t g_stage[8192];
size_t g_stage_len = 4;  // header space

void ring_write(const uint8_t* p, size_t n) {
    uint64_t h = g_ring_head.load(std::memory_order_relaxed);
    int spins = 0;
    cpu::ScopedTime st(cpu::T_RINGWAIT);
    while (kRingSize - (h - g_ring_tail.load(std::memory_order_acquire)) < n) {
        if (++spins > 64) std::this_thread::sleep_for(std::chrono::microseconds(50));
        else std::this_thread::yield();
    }
    size_t at = (size_t)(h & (kRingSize - 1));
    size_t first = std::min(n, kRingSize - at);
    memcpy(&g_ring[at], p, first);
    if (first < n) memcpy(&g_ring[0], p + first, n - first);
    g_ring_head.store(h + n, std::memory_order_release);
    if (g_gpu_sleeping.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(g_wake_mutex);
        g_wake_cv.notify_one();
    }
}

void ring_packet(uint32_t type, const void* payload, uint32_t len) {
    uint8_t buf[64];
    uint32_t hdr = type << 28 | len;
    memcpy(buf, &hdr, 4);
    memcpy(buf + 4, payload, len);
    ring_write(buf, 4 + len);
}

void flush_stage() {
    if (g_stage_len <= 4) return;
    uint32_t len = (uint32_t)(g_stage_len - 4);
    uint32_t hdr = PK_FIFO << 28 | len;
    memcpy(g_stage, &hdr, 4);
    ring_write(g_stage, g_stage_len);
    g_stage_len = 4;
}

void stage_bytes(const uint8_t* p, size_t n) {
    if (g_stage_len + n > sizeof(g_stage)) flush_stage();
    memcpy(g_stage + g_stage_len, p, n);
    g_stage_len += n;
    g_cpu_bytes += n;
}

}  // namespace

// ---------------- vertex layout ----------------
static VtxDesc vtx_desc_of(const State& st) {
    VtxDesc d{};
    uint32_t lo = st.cp[0x50], hi = st.cp[0x60];
    d.pnmtx = lo & 1;
    for (int i = 0; i < 8; i++) d.texmtx[i] = (lo >> (1 + i)) & 1;
    d.pos = (lo >> 9) & 3;
    d.nrm = (lo >> 11) & 3;
    d.col[0] = (lo >> 13) & 3;
    d.col[1] = (lo >> 15) & 3;
    for (int i = 0; i < 8; i++) d.tex[i] = (hi >> (i * 2)) & 3;
    return d;
}

static VtxFmt vtx_fmt_of(const State& st, int v) {
    VtxFmt f{};
    uint32_t a = st.cp[0x70 + v], b = st.cp[0x80 + v], c = st.cp[0x90 + v];
    f.pos_cnt = a & 1; f.pos_fmt = (a >> 1) & 7; f.pos_shift = (a >> 4) & 31;
    f.nrm_cnt = (a >> 9) & 1; f.nrm_fmt = (a >> 10) & 7;
    f.col_cnt[0] = (a >> 13) & 1; f.col_fmt[0] = (a >> 14) & 7;
    f.col_cnt[1] = (a >> 17) & 1; f.col_fmt[1] = (a >> 18) & 7;
    f.tex_cnt[0] = (a >> 21) & 1; f.tex_fmt[0] = (a >> 22) & 7; f.tex_shift[0] = (a >> 25) & 31;
    f.byte_dequant = (a >> 30) & 1;
    f.nrm_idx3 = (a >> 31) & 1;
    f.tex_cnt[1] = b & 1; f.tex_fmt[1] = (b >> 1) & 7; f.tex_shift[1] = (b >> 4) & 31;
    f.tex_cnt[2] = (b >> 9) & 1; f.tex_fmt[2] = (b >> 10) & 7; f.tex_shift[2] = (b >> 13) & 31;
    f.tex_cnt[3] = (b >> 18) & 1; f.tex_fmt[3] = (b >> 19) & 7; f.tex_shift[3] = (b >> 22) & 31;
    f.tex_cnt[4] = (b >> 27) & 1; f.tex_fmt[4] = (b >> 28) & 7; f.tex_shift[4] = c & 31;
    f.tex_cnt[5] = (c >> 5) & 1; f.tex_fmt[5] = (c >> 6) & 7; f.tex_shift[5] = (c >> 9) & 31;
    f.tex_cnt[6] = (c >> 14) & 1; f.tex_fmt[6] = (c >> 15) & 7; f.tex_shift[6] = (c >> 18) & 31;
    f.tex_cnt[7] = (c >> 23) & 1; f.tex_fmt[7] = (c >> 24) & 7; f.tex_shift[7] = (c >> 27) & 31;
    return f;
}

VtxDesc vtx_desc() { return vtx_desc_of(state); }
VtxFmt vtx_fmt(int v) { return vtx_fmt_of(state, v); }

static uint32_t comp_size(uint32_t fmt) {
    switch (fmt) { case 0: case 1: return 1; case 2: case 3: return 2; default: return 4; }
}
static uint32_t color_size(uint32_t fmt) {
    switch (fmt) { case 0: return 2; case 1: return 3; case 2: return 4; case 3: return 2; case 4: return 3; default: return 4; }
}
static uint32_t idx_size(uint32_t mode) { return mode == 2 ? 1 : 2; }

uint32_t vertex_size(const VtxDesc& d, const VtxFmt& f) {
    uint32_t s = d.pnmtx;
    for (int i = 0; i < 8; i++) s += d.texmtx[i];
    if (d.pos == 1) s += comp_size(f.pos_fmt) * (f.pos_cnt ? 3 : 2);
    else if (d.pos) s += idx_size(d.pos);
    if (d.nrm == 1) s += comp_size(f.nrm_fmt) * (f.nrm_cnt ? 9 : 3);
    else if (d.nrm) s += idx_size(d.nrm) * ((f.nrm_cnt && f.nrm_idx3) ? 3 : 1);
    for (int c = 0; c < 2; c++) {
        if (d.col[c] == 1) s += color_size(f.col_fmt[c]);
        else if (d.col[c]) s += idx_size(d.col[c]);
    }
    for (int t = 0; t < 8; t++) {
        if (d.tex[t] == 1) s += comp_size(f.tex_fmt[t]) * (f.tex_cnt[t] ? 2 : 1);
        else if (d.tex[t]) s += idx_size(d.tex[t]);
    }
    return s;
}

// ---------------- register writes ----------------
static void load_cp(Parser& ps, uint8_t reg, uint32_t v) {
    ps.st->cp[reg] = v;
    if (ps.exec) render::cp_written(reg, v);
}

static void load_xf(Parser& ps, uint32_t addr, uint32_t v) {
    if (!ps.exec) return;  // transform state only matters to the renderer
    if (addr < 0x0800 || (addr >= 0x1000 && addr < 0x1058)) {
        ps.st->xf[addr] = v;
        render::xf_written(addr, v);
    }
}


static void pe_event(Parser& ps, uint16_t bit, uint16_t token) {
    if (ps.pe == 1) {
        if (bit != 8) pe_token = token;
        if (bit) raise_pe(bit);
    } else if (ps.pe == 2) {
        g_events.push_back({g_cpu_bytes, bit, token});
        if (g_events.size() == 1) g_next_event_at.store(g_cpu_bytes, std::memory_order_release);
    }
}

static void load_bp(Parser& ps, uint32_t cmd) {
    uint8_t reg = cmd >> 24;
    uint32_t v = cmd & 0xFFFFFF;
    if (reg == 0xFE) {
        ps.bp_mask = v;
        return;
    }
    uint32_t old = ps.st->bp[reg];
    if (ps.bp_mask != 0xFFFFFF) {
        v = (old & ~ps.bp_mask) | (v & ps.bp_mask);
        ps.bp_mask = 0xFFFFFF;
    }
    ps.st->bp[reg] = v;
    switch (reg) {
    case 0x45:  // PE_DONE (SetDrawDone)
        LOG_TRACE("gx: draw done (isr %04X)", pe_isr);
        if (ps.exec) render::flush();
        pe_event(ps, 8, 0);
        break;
    case 0x47:  // PE_TOKEN_INT
        LOG_TRACE("gx: token int %04X (rptr %08X)", v & 0xFFFF, cp_rptr);
        pe_event(ps, 4, (uint16_t)v);
        break;
    case 0x48:  // PE_TOKEN
        LOG_TRACE("gx: token %04X (rptr %08X)", v & 0xFFFF, cp_rptr);
        pe_event(ps, 0, (uint16_t)v);
        break;
    default:
        break;
    }
    if (ps.exec) render::bp_written(reg, old, v);
}

static void load_indexed_xf(Parser& ps, int which, uint32_t cmd) {
    if (!ps.exec) return;
    uint32_t index = cmd >> 16;
    uint32_t size = ((cmd >> 12) & 0xF) + 1;
    uint32_t addr = cmd & 0xFFF;
    uint32_t arr = 12 + which;
    uint32_t base_pa = ps.st->cp[0xA0 + arr];
    uint32_t stride = ps.st->cp[0xB0 + arr];
    uint32_t src = base_pa + index * stride;
    for (uint32_t i = 0; i < size; i++) load_xf(ps, addr + i, mem::pr32(src + i * 4));
}

static inline uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// Last FIFO commands parsed, for diagnosing a desynchronized stream.
struct RecentCmd {
    uint8_t op;
    uint32_t size, count, vs, vcd_lo, vcd_hi, vat0;
};
static RecentCmd g_recent[16];
static unsigned g_recent_n = 0;
static void note_cmd(const State& st, uint8_t op, uint32_t size, uint32_t count = 0, uint32_t vs = 0, int vat = 0) {
    g_recent[g_recent_n++ % 16] = {op, size, count, vs, st.cp[0x50], st.cp[0x60], st.cp[0x70 + vat]};
}

static void run_display_list(Parser& ps, uint32_t phys, uint32_t size);

// Returns bytes consumed (only whole commands).
static size_t parse(Parser& ps, const uint8_t* p, size_t n, bool from_dl) {
    size_t i = 0;
    // Diagnostics are kept by the parser that sees the stream first.
    bool diag = !from_dl && ps.pe != 0;
    while (i < n) {
        uint8_t op = p[i];
        size_t need;
        switch (op) {
        case 0x00: i += 1; continue;  // NOP
        case 0x08: need = 6; if (i + need > n) return i;
            load_cp(ps, p[i + 1], rd32(p + i + 2)); i += need; continue;
        case 0x10: {
            if (i + 5 > n) return i;
            uint32_t hdr = rd32(p + i + 1);
            uint32_t count = (hdr >> 16) + 1, addr = hdr & 0xFFFF;
            need = 5 + count * 4;
            if (i + need > n) return i;
            if (ps.exec)
                for (uint32_t k = 0; k < count; k++) load_xf(ps, addr + k, rd32(p + i + 5 + k * 4));
            i += need;
            continue;
        }
        case 0x20: case 0x28: case 0x30: case 0x38:
            need = 5; if (i + need > n) return i;
            load_indexed_xf(ps, (op - 0x20) / 8, rd32(p + i + 1)); i += need; continue;
        case 0x40: {
            need = 9; if (i + need > n) return i;
            uint32_t addr = rd32(p + i + 1), size = rd32(p + i + 5);
            if (ps.exec) stats.dl_calls++;
            run_display_list(ps, addr, size);
            i += need;
            continue;
        }
        case 0x44: i += 1; continue;  // perf metric / unknown 1-byte
        case 0x48: i += 1; if (ps.exec) render::invalidate_vertex_cache(); continue;
        case 0x61: need = 5; if (i + need > n) return i;
            if (diag) note_cmd(*ps.st, op, 5);
            load_bp(ps, rd32(p + i + 1)); i += need; continue;
        default:
            if (op >= 0x80 && op < 0xC0) {
                if (i + 3 > n) return i;
                uint32_t count = rd16(p + i + 1);
                int vat = op & 7;
                VtxDesc d = vtx_desc_of(*ps.st);
                VtxFmt f = vtx_fmt_of(*ps.st, vat);
                uint32_t vs = vertex_size(d, f);
                need = 3 + (size_t)count * vs;
                if (i + need > n) return i;
                if (diag) note_cmd(*ps.st, op, (uint32_t)need, count, vs, vat);
                if (ps.exec) {
                    stats.draws++;
                    stats.vertices += count;
                    render::draw((op >> 3) & 7, vat, count, p + i + 3, vs);
                }
                i += need;
                continue;
            }
            if (diag || ps.exec) {
                static int warned = 0;
                if (warned++ < 16) {
                    LOG_WARN("gx: unknown opcode %02X at +%zu (%s), skipping rest", op, i, from_dl ? "dl" : "fifo");
                    if (diag && warned == 1) {
                        for (unsigned k = 0; k < 16 && k < g_recent_n; k++) {
                            const RecentCmd& c = g_recent[(g_recent_n - 1 - k) % 16];
                            LOG_WARN("  prev[-%u] op %02X size %u count %u vs %u vcd %06X/%04X vat %08X", k + 1, c.op,
                                     c.size, c.count, c.vs, c.vcd_lo, c.vcd_hi, c.vat0);
                        }
                        char hex[200];
                        int m = 0;
                        size_t from = i >= 40 ? i - 40 : 0;
                        for (size_t q = from; q < i + 24 && q < n; q++)
                            m += snprintf(hex + m, sizeof(hex) - m, q == i ? "|%02X" : "%02X", p[q]);
                        LOG_WARN("  bytes: %s", hex);
                    }
                }
            }
            return n;
        }
    }
    return i;
}

static void run_display_list(Parser& ps, uint32_t phys, uint32_t size) {
    if (ps.dl_depth > 4 || !mem::valid_phys(phys, size)) {
        static int warned = 0;
        if (ps.exec && warned++ < 16) LOG_WARN("gx: display list %08X size %X rejected (depth %d)", phys, size, ps.dl_depth);
        return;
    }
    ps.dl_depth++;
    const uint8_t* p = mem::phys(phys);
    size_t used = parse(ps, p, size, true);
    if (used < size && ps.exec) {
        // Display lists are padded with NOPs; anything else left over means a
        // command was cut short (usually a wrong vertex size).
        bool all_nop = true;
        for (size_t i = used; i < size; i++) all_nop &= p[i] == 0;
        static int warned = 0;
        if (!all_nop && warned++ < 32) {
            uint8_t op = p[used];
            const State& st = *ps.st;
            LOG_WARN("gx: display list %08X: %zu of %u bytes unparsed at opcode %02X (vcd %06X/%04X vat%d %08X %08X %08X)",
                     phys, size - used, size, op, st.cp[0x50], st.cp[0x60], op & 7, st.cp[0x70 + (op & 7)],
                     st.cp[0x80 + (op & 7)], st.cp[0x90 + (op & 7)]);
        }
    }
    ps.dl_depth--;
}

void run_display_list(uint32_t phys, uint32_t size) { run_display_list(g_threaded ? g_gpu : g_sync, phys, size); }

static void feed(Parser& ps, const uint8_t* p, size_t n) {
    if (ps.pending.empty()) {
        size_t used = parse(ps, p, n, false);
        if (used < n) ps.pending.assign(p + used, p + n);
        return;
    }
    ps.pending.insert(ps.pending.end(), p, p + n);
    size_t used = parse(ps, ps.pending.data(), ps.pending.size(), false);
    if (used) ps.pending.erase(ps.pending.begin(), ps.pending.begin() + (long)used);
}

// ---- render thread ----
static void gpu_main() {
    render::gpu_thread_begin();
    std::vector<uint8_t> pkt;
    for (;;) {
        uint64_t t = g_ring_tail.load(std::memory_order_relaxed);
        uint64_t h = g_ring_head.load(std::memory_order_acquire);
        if (h - t < 4) {
            // Idle: sleep until the game thread hands over more work.
            auto w0 = std::chrono::steady_clock::now();
            g_gpu_sleeping.store(true, std::memory_order_seq_cst);
            {
                std::unique_lock<std::mutex> lk(g_wake_mutex);
                g_wake_cv.wait_for(lk, std::chrono::milliseconds(5), [] {
                    return g_ring_head.load(std::memory_order_acquire) - g_ring_tail.load(std::memory_order_relaxed) >= 4;
                });
            }
            g_gpu_sleeping.store(false, std::memory_order_relaxed);
            g_gpu_idle_ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now() - w0).count();
            continue;
        }
        auto read = [&](uint64_t pos, uint8_t* dst, size_t n) {
            size_t at = (size_t)(pos & (kRingSize - 1));
            size_t first = std::min(n, kRingSize - at);
            memcpy(dst, &g_ring[at], first);
            if (first < n) memcpy(dst + first, &g_ring[0], n - first);
        };
        uint32_t hdr;
        read(t, (uint8_t*)&hdr, 4);
        uint32_t type = hdr >> 28, len = hdr & 0x0FFFFFFF;
        pkt.resize(len);
        read(t + 4, pkt.data(), len);
        g_ring_tail.store(t + 4 + len, std::memory_order_release);
        if (type == PK_FIFO) {
            {
                cpu::ScopedTime st(cpu::T_GX);
                feed(g_gpu, pkt.data(), len);
            }
            uint64_t done = g_gpu_bytes.load(std::memory_order_relaxed) + len;
            g_gpu_bytes.store(done, std::memory_order_release);
            if (done >= g_next_event_at.load(std::memory_order_acquire)) g_irq_pending = 1;
        } else if (type == PK_PRESENT) {
            uint32_t xfb;
            memcpy(&xfb, pkt.data(), 4);
            // Behind the game: skip straight to the newest presentation.
            bool newer = g_presents_queued.fetch_sub(1) > 1;
            if (!newer) render::present(xfb);
        } else if (type == PK_STOP) {
            break;
        }
    }
    render::gpu_thread_end();
}

void start_gpu_thread() {
    if (getenv("SKATEIT_GX_SYNC")) {
        LOG_INFO("gx: single-threaded (SKATEIT_GX_SYNC)");
        return;
    }
    g_ring.resize(kRingSize);
    g_threaded = true;
    g_gpu_thread = std::thread(gpu_main);
    LOG_INFO("gx: render thread started");
}

void stop_gpu_thread() {
    if (!g_threaded || !g_gpu_thread.joinable()) return;
    flush_stage();
    ring_packet(PK_STOP, nullptr, 0);
    g_gpu_thread.join();
}

bool threaded() { return g_threaded; }
uint64_t gpu_idle_ns() { return g_gpu_idle_ns.load(std::memory_order_relaxed); }

// Game thread, each interrupt poll: hand over buffered commands and deliver
// the PE events the render thread has reached.
void poll() {
    if (!g_threaded) return;
    flush_stage();
    if (g_events.empty()) return;
    uint64_t done = g_gpu_bytes.load(std::memory_order_acquire);
    while (!g_events.empty() && g_events.front().at <= done) {
        PeEvent e = g_events.front();
        g_events.pop_front();
        if (e.bit != 8) pe_token = e.token;
        if (e.bit) raise_pe(e.bit);
    }
    g_next_event_at.store(g_events.empty() ? UINT64_MAX : g_events.front().at, std::memory_order_release);
}

void submit_present(uint32_t xfb) {
    if (!g_threaded) {
        render::present(xfb);
        return;
    }
    flush_stage();
    g_presents_queued.fetch_add(1);
    ring_packet(PK_PRESENT, &xfb, 4);
}

// Consumed FIFO bytes: executed here (single-threaded) or parsed for state
// and handed to the render thread.
static void gp_consume(const uint8_t* src) {
    if (!g_threaded) {
        cpu::ScopedTime st(cpu::T_GX);
        feed(g_sync, src, 32);
        return;
    }
    stage_bytes(src, 32);
    size_t before = g_events.size();
    feed(g_cpu, src, 32);
    if (g_events.size() != before) flush_stage();  // the game will wait for it
}

static bool linked() { return (cp_ctrl & 0x10) && cp_base == hw::pi::fifo_base(); }

static uint32_t fifo_next(uint32_t p, uint32_t base, uint32_t end) {
    uint32_t next = p + 32;
    if (end && next > end) next = base;
    return next;
}

// CP control bits.
constexpr uint16_t CTRL_READ = 0x01, CTRL_BP_ENABLE = 0x02, CTRL_OVERFLOW_INT = 0x04, CTRL_UNDERFLOW_INT = 0x08;
constexpr uint16_t CTRL_LINK = 0x10, CTRL_BP_INT = 0x20;
constexpr uint16_t STATUS_OVERFLOW = 0x01, STATUS_UNDERFLOW = 0x02, STATUS_BREAKPOINT = 0x10;

static bool g_bp_hit = false;  // GP halted at the breakpoint

static bool at_breakpoint() {
    return (cp_ctrl & CTRL_BP_ENABLE) && (cp_rptr & 0x1FFFFFE0) == (cp_bp & 0x1FFFFFE0);
}

static uint32_t fifo_distance() {
    uint32_t size = cp_end > cp_base ? cp_end - cp_base + 32 : 0;
    return cp_wptr >= cp_rptr ? cp_wptr - cp_rptr : cp_wptr + size - cp_rptr;
}

// FIFO watermarks. While the GP waits at a breakpoint (the game releases one
// frame per retrace that way) the CPU keeps writing; at the high watermark
// the CP raises an overflow interrupt and the GX library suspends the
// writing thread until the GP has drained the FIFO to the low watermark
// (underflow interrupt). Without this the CPU lapped the halted GP and
// overwrote unread commands: corrupted frames, lost draw-sync tokens, and a
// hang (e.g. the main menu's Options screen, which draws large frames).
static void update_cp_irq() {
    if (!(cp_ctrl & CTRL_BP_ENABLE)) g_bp_hit = false;
    bool fifo = linked() && cp_end > cp_base;
    uint32_t d = fifo ? fifo_distance() : 0;
    bool over = fifo && cp_hiwm && d > cp_hiwm;
    bool under = fifo && d < cp_lowm;
    cp_status = (uint16_t)((cp_status & ~(STATUS_BREAKPOINT | STATUS_OVERFLOW | STATUS_UNDERFLOW)) |
                           (g_bp_hit ? STATUS_BREAKPOINT : 0) | (over ? STATUS_OVERFLOW : 0) |
                           (under ? STATUS_UNDERFLOW : 0));
    hw::set_cause(hw::INT_CP, (g_bp_hit && (cp_ctrl & CTRL_BP_INT)) || (over && (cp_ctrl & CTRL_OVERFLOW_INT)) ||
                                  (under && (cp_ctrl & CTRL_UNDERFLOW_INT)));
}

// Consume the GP FIFO from the read pointer up to the write pointer.
// As on hardware, an enabled breakpoint halts the GP only when it is about to
// read data at the breakpoint address, never merely because the breakpoint
// was set to the (idle) read pointer.
static void run_gp() {
    if (!(cp_ctrl & CTRL_READ)) return;
    int guard = 0;
    while ((cp_rptr & 0x1FFFFFE0) != (cp_wptr & 0x1FFFFFE0) && guard++ < (1 << 22)) {
        if (at_breakpoint()) {
            if (!g_bp_hit) LOG_TRACE("gx: breakpoint hit at %08X", cp_bp);
            g_bp_hit = true;
            break;
        }
        uint32_t rp = cp_rptr & 0x1FFFFFE0;
        if (!mem::valid_phys(rp, 32)) {
            LOG_WARN("gx: GP read pointer %08X outside memory", cp_rptr);
            cp_rptr = cp_wptr;
            break;
        }
        const uint8_t* src = mem::phys(rp);
        cp_rptr = fifo_next(rp, cp_base, cp_end);
        gp_consume(src);
    }
    update_cp_irq();
}

static void burst() {
    uint32_t wp = hw::pi::fifo_wptr() & 0x1FFFFFE0;
    if (mem::valid_phys(wp, 32)) memcpy(mem::phys(wp), g_gather, 32);
    uint32_t next = wp + 32;
    uint32_t end = hw::pi::fifo_end();
    if (end && next >= end + 32) next = hw::pi::fifo_base();
    else if (end && next > end) next = hw::pi::fifo_base();
    hw::pi::set_fifo_wptr(next);
    stats.bytes += 32;
    if (linked()) {
        cp_wptr = next;
        run_gp();
        if (!(cp_ctrl & CTRL_READ)) update_cp_irq();  // (run_gp updates it otherwise)
        if ((cp_wptr & 0x1FFFFFE0) == (cp_rptr & 0x1FFFFFE0) && g_bp_hit) {
            static int warned = 0;
            if (warned++ < 8) LOG_WARN("gx: FIFO overrun: CPU write pointer caught up with the halted GP at %08X", cp_rptr);
        }
    }
    g_gather_len = 0;
}

void wgpipe_write(uint32_t v, int size) {
    for (int i = size - 1; i >= 0; i--) {
        g_gather[g_gather_len++] = (uint8_t)(v >> (i * 8));
        if (g_gather_len == 32) burst();
    }
}

void on_cpu_fifo_changed() {}

// ---------------- CP registers ----------------
static uint32_t* cp_reg32(uint32_t ofs) {
    switch (ofs & ~3u) {
    case 0x20: return &cp_base;
    case 0x24: return &cp_end;
    case 0x28: return &cp_hiwm;
    case 0x2C: return &cp_lowm;
    case 0x34: return &cp_wptr;
    case 0x38: return &cp_rptr;
    case 0x3C: return &cp_bp;
    }
    return nullptr;
}

uint16_t cp_read16(uint32_t ofs) {
    switch (ofs) {
    case 0x00:  // GP idle + breakpoint / watermark state
        return (uint16_t)(0x000C | (cp_status & (STATUS_BREAKPOINT | STATUS_OVERFLOW | STATUS_UNDERFLOW)));
    case 0x02: return cp_ctrl;
    case 0x30: case 0x32: {  // read/write distance
        uint32_t d = fifo_distance();
        return (ofs & 2) ? (uint16_t)(d >> 16) : (uint16_t)d;
    }
    }
    if (uint32_t* r = cp_reg32(ofs)) {
        // FIFO pointer registers are split as low half at +0, high at +2.
        return (ofs & 2) ? (uint16_t)(*r >> 16) : (uint16_t)*r;
    }
    return cp_regs16[(ofs / 2) & 0x3F];
}

void cp_write16(uint32_t ofs, uint16_t v) {
    switch (ofs) {
    case 0x00: return;  // status is read-only
    case 0x02:
        LOG_TRACE("gx: CP ctrl %04X rptr %08X wptr %08X bp %08X base %08X end %08X linked %d", v, cp_rptr, cp_wptr,
                cp_bp, cp_base, cp_end, (v & CTRL_LINK) && cp_base == hw::pi::fifo_base());
        cp_ctrl = v;
        update_cp_irq();
        if (linked()) run_gp();
        return;
    case 0x04: update_cp_irq(); return;  // clear overflow/underflow (re-evaluated: level triggered)
    }
    if (uint32_t* r = cp_reg32(ofs)) {
        if (ofs & 2) *r = (*r & 0xFFFF) | ((uint32_t)(v & 0x3FFF) << 16);
        else *r = (*r & 0xFFFF0000u) | (v & 0xFFE0);
        if (r == &cp_bp) g_bp_hit = false;  // moved: re-evaluated when the GP runs
        if (r == &cp_bp || r == &cp_wptr) {
            update_cp_irq();
            if (linked()) run_gp();
        }
        return;
    }
    cp_regs16[(ofs / 2) & 0x3F] = v;
}

// ---------------- PE registers ----------------
uint16_t pe_read16(uint32_t ofs) {
    switch (ofs) {
    case 0x0A: return pe_isr;
    case 0x0E: return pe_token;
    }
    return pe_regs16[(ofs / 2) & 0x3F];
}

void pe_write16(uint32_t ofs, uint16_t v) {
    switch (ofs) {
    case 0x0A:
        LOG_TRACE("gx: PE isr write %04X (was %04X)", v, pe_isr);
        pe_isr = (uint16_t)((pe_isr & 0xC & ~(v & 0xC)) | (v & 3));
        release_deferred_pe();
        return;
    case 0x0E: pe_token = v; return;
    }
    pe_regs16[(ofs / 2) & 0x3F] = v;
}

void debug_dump() {
    LOG_ERR("gx: CP ctrl %04X rptr %08X wptr %08X bp %08X base %08X end %08X bp_hit %d | PE isr %04X token %04X"
            " | PI fifo %08X-%08X wptr %08X | threaded %d handed %llu executed %llu events %zu",
            cp_ctrl, cp_rptr, cp_wptr, cp_bp, cp_base, cp_end, g_bp_hit, pe_isr, pe_token, hw::pi::fifo_base(),
            hw::pi::fifo_end(), hw::pi::fifo_wptr(), g_threaded, (unsigned long long)g_cpu_bytes,
            (unsigned long long)g_gpu_bytes.load(), g_events.size());
}

void init() {
    memset(&state, 0, sizeof(state));
    memset(&g_cpu_state, 0, sizeof(g_cpu_state));
    render::init();
}

}  // namespace gx
