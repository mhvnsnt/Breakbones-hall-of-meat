#include "cpu.h"
#include "gx/gx.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstring>
#include <vector>

#include "hw/hw.h"
#include "log.h"
#include "memory.h"
#include "os_hle.h"
#include "ppc_inline.h"

volatile uint32_t g_irq_pending = 0;
volatile int g_dump_request = 0;

namespace cpu {

SdkAddrs sdk;

static uint32_t g_text_lo = 0, g_text_hi = 0;
static std::vector<PPCFunc> g_lookup;
static std::chrono::steady_clock::time_point g_t0;

void init() {
    g_text_lo = 0xFFFFFFFFu;
    g_text_hi = 0;
    for (size_t i = 0; i < g_ppc_func_count; i++) {
        g_text_lo = std::min(g_text_lo, g_ppc_func_table[i].addr);
        g_text_hi = std::max(g_text_hi, g_ppc_func_table[i].addr);
    }
    g_lookup.assign((g_text_hi - g_text_lo) / 4 + 1, nullptr);
    for (size_t i = 0; i < g_ppc_func_count; i++)
        g_lookup[(g_ppc_func_table[i].addr - g_text_lo) / 4] = g_ppc_func_table[i].func;
    g_t0 = std::chrono::steady_clock::now();
    sdk.dispatch_interrupt = 0x804ED4AC;    // __OSDispatchInterrupt
    sdk.decrementer_callback = 0x804E8154;  // DecrementerExceptionCallback
    LOG_INFO("cpu: %zu functions, text %08X-%08X", g_ppc_func_count, g_text_lo, g_text_hi);
}

PPCFunc lookup(uint32_t addr) {
    if (addr < g_text_lo || addr > g_text_hi || (addr & 3)) return nullptr;
    return g_lookup[(addr - g_text_lo) / 4];
}

const char* symbol_for(uint32_t addr, uint32_t* func_start) {
    // g_ppc_func_table is sorted by address.
    size_t lo = 0, hi = g_ppc_func_count;
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) / 2;
        if (g_ppc_func_table[mid].addr <= addr) lo = mid; else hi = mid;
    }
    uint32_t start = g_ppc_func_count ? g_ppc_func_table[lo].addr : 0;
    if (func_start) *func_start = start;
    size_t a = 0, b = g_ppc_symbol_count;
    while (a < b) {
        size_t mid = (a + b) / 2;
        if (g_ppc_symbols[mid].addr < start) a = mid + 1; else b = mid;
    }
    if (a < g_ppc_symbol_count && g_ppc_symbols[a].addr == start) return g_ppc_symbols[a].name;
    return "?";
}

void call(PPCContext& ctx, uint32_t addr) {
    PPCFunc f = lookup(addr);
    if (!f) fatal("call to unknown guest function %08X", addr);
    f(ctx, mem::base);
}

uint64_t timebase() {
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - g_t0).count();
    // 60.75 MHz = 243/4 ticks per ns * 1e-3
    return (uint64_t)((__int128)ns * 243 / 4000);
}

// ---------------- decrementer ----------------
static uint64_t g_dec_base_tb = 0;
static uint32_t g_dec_value = 0x7FFFFFFF;
static bool g_dec_armed = false;

void set_decrementer(uint32_t value) {
    g_dec_base_tb = timebase();
    g_dec_value = value;
    g_dec_armed = (int32_t)value >= 0;
    if (g_dec_armed) g_irq_pending = 1;
}

uint32_t get_decrementer() {
    return g_dec_value - (uint32_t)(timebase() - g_dec_base_tb);
}

bool decrementer_due() {
    if (!g_dec_armed) return false;
    if ((int32_t)get_decrementer() < 0) return true;
    return false;
}

static void consume_decrementer() { g_dec_armed = false; }

// ---------------- OSContext marshaling ----------------
void save_to_guest(const PPCContext& ctx, uint32_t c) {
    using namespace ctxofs;
    for (int i = 0; i < 32; i++) mem::w32(c + gpr + i * 4, ctx.r[i]);
    mem::w32(c + cr, ppc_mfcr(const_cast<PPCContext&>(ctx)));
    mem::w32(c + lr, ctx.lr);
    mem::w32(c + ctr, ctx.ctr);
    mem::w32(c + xer, ppc_get_xer(const_cast<PPCContext&>(ctx)));
    for (int i = 0; i < 32; i++) {
        mem_w64u(mem::base, c + fpr + i * 8, ctx.f[i].u0);
        mem_w64u(mem::base, c + psf + i * 8, ctx.f[i].u1);
    }
    mem::w32(c + fpscr, ctx.fpscr);
    mem::w32(c + srr1, ctx.msr);
    for (int i = 0; i < 8; i++) mem::w32(c + gqr + i * 4, ctx.gqr[i]);
    mem::w16(c + state, mem::r16(c + state) | STATE_FPSAVED);
}

void load_from_guest(PPCContext& ctx, uint32_t c) {
    using namespace ctxofs;
    for (int i = 0; i < 32; i++) ctx.r[i] = mem::r32(c + gpr + i * 4);
    ppc_mtcrf(ctx, 0xFF, mem::r32(c + cr));
    ctx.lr = mem::r32(c + lr);
    ctx.ctr = mem::r32(c + ctr);
    ppc_set_xer(ctx, mem::r32(c + xer));
    if (mem::r16(c + state) & STATE_FPSAVED) {
        for (int i = 0; i < 32; i++) {
            ctx.f[i].u0 = mem_r64u(mem::base, c + fpr + i * 8);
            ctx.f[i].u1 = mem_r64u(mem::base, c + psf + i * 8);
        }
        ctx.fpscr = mem::r32(c + fpscr);
    }
    for (int i = 0; i < 8; i++) ctx.gqr[i] = mem::r32(c + gqr + i * 4);
    uint32_t msr = mem::r32(c + srr1);
    ctx.msr = msr ? msr : (ctx.msr | MSR_EE);
}

}  // namespace cpu

// ---------------- services for generated code ----------------
using namespace cpu;

static void dump_and_die(PPCContext& ctx, const char* what, uint32_t pc) {
    uint32_t fs = 0;
    const char* name = symbol_for(pc, &fs);
    LOG_ERR("%s at %08X (%s+0x%X)", what, pc, name, pc - fs);
    for (int i = 0; i < 32; i += 4)
        LOG_ERR("r%-2d %08X %08X %08X %08X", i, ctx.r[i], ctx.r[i + 1], ctx.r[i + 2], ctx.r[i + 3]);
    LOG_ERR("lr %08X ctr %08X", ctx.lr, ctx.ctr);
    os_hle::dump_backtrace(ctx);
    fatal("%s", what);
}

void rt_call_indirect(PPCContext& ctx, uint8_t* base, uint32_t target) {
    PPCFunc f = lookup(target);
    if (PPC_UNLIKELY(!f)) {
        LOG_ERR("indirect call to %08X has no recompiled function", target);
        dump_and_die(ctx, "bad indirect call", ctx.lr - 4);
    }
    f(ctx, base);
}

void rt_bad_jump(PPCContext& ctx, uint8_t*, uint32_t pc, uint32_t target) {
    LOG_ERR("jump table at %08X: unknown target %08X", pc, target);
    dump_and_die(ctx, "bad jump", pc);
}

void rt_fallthrough(PPCContext& ctx, uint8_t*, uint32_t pc) { dump_and_die(ctx, "fell off end of function", pc); }

void rt_invalid(PPCContext& ctx, uint8_t*, uint32_t pc, uint32_t word) {
    LOG_ERR("invalid instruction %08X", word);
    dump_and_die(ctx, "invalid instruction", pc);
}

void rt_unimplemented(PPCContext& ctx, uint8_t*, uint32_t pc, const char* what) {
    LOG_ERR("unimplemented: %s", what);
    dump_and_die(ctx, "unimplemented instruction", pc);
}

void rt_syscall(PPCContext& ctx, uint8_t*, uint32_t pc) {
    uint32_t fs;
    LOG_TRACE("sc at %08X (%s) ignored", pc, symbol_for(pc, &fs));
    (void)ctx;
}

void rt_rfi(PPCContext& ctx, uint8_t*, uint32_t pc) { dump_and_die(ctx, "rfi reached in recompiled code", pc); }

void rt_trap(PPCContext& ctx, uint8_t*, uint32_t pc) { dump_and_die(ctx, "trap", pc); }

void rt_dcbi(PPCContext&, uint8_t*, uint32_t) {}

uint32_t rt_mftb(PPCContext&, uint32_t tbr) {
    uint64_t tb = timebase();
    return tbr == 269 ? (uint32_t)(tb >> 32) : (uint32_t)tb;
}

uint32_t rt_mfspr(PPCContext& ctx, uint8_t*, uint32_t spr) {
    switch (spr) {
    case 22: return get_decrementer();
    case 268: return (uint32_t)timebase();
    case 269: return (uint32_t)(timebase() >> 32);
    case 287: return 0x00087102;  // PVR: Broadway
    case 920: return ctx.spr[920] & ~0x00F00000u;  // HID2: LC DMA queue empty
    case 923: return ctx.spr[923] & ~0x2u;         // DMAL: transfer done
    default: return ctx.spr[spr & 1023];
    }
}

static void locked_cache_dma(PPCContext& ctx) {
    uint32_t dmau = ctx.spr[922], dmal = ctx.spr[923];
    uint32_t mem_addr = dmau & ~0x1Fu;
    uint32_t lc_addr = dmal & ~0x1Fu;
    uint32_t blocks = ((dmau & 0x1F) << 2) | ((dmal >> 2) & 3);
    if (blocks == 0) blocks = 128;
    uint32_t len = blocks * 32;
    bool load = dmal & 0x10;
    uint8_t* lc = mem::virt(lc_addr);
    uint8_t* m = mem::virt(mem_addr);
    if (load) memcpy(lc, m, len); else memcpy(m, lc, len);
}

void rt_mtspr(PPCContext& ctx, uint8_t*, uint32_t spr, uint32_t v) {
    switch (spr) {
    case 22: set_decrementer(v); break;
    case 284: case 285: break;  // TBL/TBU writes ignored
    case 923:
        ctx.spr[923] = v;
        if (v & 2) locked_cache_dma(ctx);
        ctx.spr[923] &= ~2u;
        break;
    default: ctx.spr[spr & 1023] = v; break;
    }
}

void rt_mtmsr(PPCContext& ctx, uint8_t* base, uint32_t v) {
    uint32_t old = ctx.msr;
    ctx.msr = v;
    if (!(old & MSR_EE) && (v & MSR_EE)) {
        if (g_irq_pending || hw::irq_active() || decrementer_due()) rt_check_irq(ctx, base);
    }
}

namespace cpu {
std::atomic<uint64_t> g_idle_ns{0};
uint64_t g_time_ns[T_COUNT] = {};
uint64_t g_count[T_COUNT] = {};
uint64_t g_irq_dec = 0, g_irq_ext = 0, g_irq_checks = 0;
bool g_timing = getenv("SKATEIT_TIMING") != nullptr;
uint64_t ticks_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

// The OS idle loop (no runnable thread): sleep until the interrupt ticker
// fires instead of spinning, and account the time as idle.
void rt_idle(PPCContext& ctx, uint8_t* base) {
    (void)ctx;
    (void)base;
    if (g_irq_pending) return;
    gx::poll();  // let the render thread run with everything written so far
    auto t0 = std::chrono::steady_clock::now();
    while (!g_irq_pending) std::this_thread::sleep_for(std::chrono::microseconds(100));
    cpu::g_idle_ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
}

void rt_check_irq(PPCContext& ctx, uint8_t* base) {
    (void)base;
    g_irq_pending = 0;
    if (g_dump_request) {
        g_dump_request = 0;
        LOG_ERR("--- guest state dump (thread %08X) ---", mem::r32(0x800000E4));
        for (int i = 0; i < 32; i += 8)
            LOG_ERR("r%-2d %08X %08X %08X %08X %08X %08X %08X %08X", i, ctx.r[i], ctx.r[i + 1], ctx.r[i + 2],
                    ctx.r[i + 3], ctx.r[i + 4], ctx.r[i + 5], ctx.r[i + 6], ctx.r[i + 7]);
        os_hle::dump_backtrace(ctx);
        gx::debug_dump();
        // OSAlarm queue (head at r13-0x1CF0): handler 0, fire 8, prev 16, next 20.
        uint32_t a = mem::r32(ctx.r[13] - 7408);
        for (int n = 0; a && n < 12; n++, a = mem::r32(a + 20))
            LOG_ERR("  alarm %08X handler %08X (%s) fire %08X%08X prev %08X next %08X period %08X%08X start %08X%08X", a,
                    mem::r32(a), symbol_for(mem::r32(a)), mem::r32(a + 8), mem::r32(a + 12), mem::r32(a + 16),
                    mem::r32(a + 20), mem::r32(a + 24), mem::r32(a + 28), mem::r32(a + 32), mem::r32(a + 36));
        LOG_ERR("  tb %016llX bias(30D8) %08X%08X", (unsigned long long)timebase(), mem::r32(0x800030D8),
                mem::r32(0x800030DC));
        // SKATEIT_DUMP_MEM=addr:len[,addr:len...] (hex) adds guest memory ranges.
        for (const char* spec = getenv("SKATEIT_DUMP_MEM"); spec && *spec;) {
            char* end = nullptr;
            uint32_t addr = (uint32_t)strtoul(spec, &end, 16), len = 64;
            if (*end == ':') len = (uint32_t)strtoul(end + 1, &end, 16);
            for (uint32_t o = 0; o < len && o < 4096; o += 16)
                LOG_ERR("  mem %08X: %08X %08X %08X %08X", addr + o, mem::r32(addr + o), mem::r32(addr + o + 4),
                        mem::r32(addr + o + 8), mem::r32(addr + o + 12));
            spec = *end == ',' ? end + 1 : end;
            if (*end && *end != ',') break;
        }
        // All threads (__OSActiveThreadQueue at 0x800000DC; OSThread.linkActive
        // at +0x2FC, state +0x2C8, priority +0x2D0, queue +0x2DC).
        uint32_t t = mem::r32(0x800000DC);
        for (int n = 0; t && n < 64; n++, t = mem::r32(t + 0x2FC)) {
            LOG_ERR("thread %08X state %u prio %d waiting on %08X", t, mem::r16(t + 0x2C8),
                    (int32_t)mem::r32(t + 0x2D0), mem::r32(t + 0x2DC));
            if (t == mem::r32(0x800000E4)) continue;
            PPCContext tc{};
            load_from_guest(tc, t);
            tc.lr = mem::r32(t + ctxofs::lr);
            os_hle::dump_backtrace(tc);
        }
    }
    hw::update();
    cpu::g_irq_checks++;
    if (!(ctx.msr & MSR_EE)) return;
    if (decrementer_due()) {
        cpu::g_irq_dec++;
        consume_decrementer();
        os_hle::deliver_exception(ctx, 8);
        if (!(ctx.msr & MSR_EE)) return;
    }
    if (hw::irq_active()) { cpu::g_irq_ext++; os_hle::deliver_exception(ctx, 4); }
}
