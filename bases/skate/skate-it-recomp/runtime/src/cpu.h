#pragma once
#include <cstdint>

#include "ppc_context.h"

namespace cpu {

constexpr uint32_t MSR_EE = 0x8000;
constexpr uint32_t MSR_FP = 0x2000;

// OSContext field offsets (Revolution SDK).
namespace ctxofs {
constexpr uint32_t gpr = 0x000, cr = 0x080, lr = 0x084, ctr = 0x088, xer = 0x08C;
constexpr uint32_t fpr = 0x090, fpscr = 0x194, srr0 = 0x198, srr1 = 0x19C;
constexpr uint32_t mode = 0x1A0, state = 0x1A2, gqr = 0x1A4, psf = 0x1C8;
constexpr uint16_t STATE_FPSAVED = 1, STATE_EXC = 2;
}  // namespace ctxofs

void init();
PPCFunc lookup(uint32_t addr);
const char* symbol_for(uint32_t addr, uint32_t* func_start = nullptr);

// Call a guest function at `addr` using the given context.
void call(PPCContext& ctx, uint32_t addr);

// Debug timing (SKATEIT_TIMING=1): host ns spent per category, logged with perf.
enum TimeCat { T_SIM, T_PRES, T_GX, T_PRESENT, T_SHADER, T_TEXTURE, T_DISC, T_RINGWAIT, T_SWAP, T_REPLAY, T_COUNT };
extern uint64_t g_count[T_COUNT];  // calls per category
extern uint64_t g_irq_dec, g_irq_ext, g_irq_checks;
extern uint64_t g_time_ns[T_COUNT];
extern bool g_timing;
uint64_t ticks_ns();
struct ScopedTime {
    TimeCat c; uint64_t t0; bool on;
    explicit ScopedTime(TimeCat cat) : c(cat), t0(g_timing ? ticks_ns() : 0), on(g_timing) { g_count[cat]++; }
    ~ScopedTime() { if (on) g_time_ns[c] += ticks_ns() - t0; }
};

// Time base (60.75 MHz on Wii).
uint64_t timebase();
constexpr uint64_t kTimebaseHz = 60750000ull;

// Guest OSContext <-> PPCContext.
void save_to_guest(const PPCContext& ctx, uint32_t osctx);
void load_from_guest(PPCContext& ctx, uint32_t osctx);

// Decrementer.
void set_decrementer(uint32_t value);
uint32_t get_decrementer();
bool decrementer_due();

// Addresses of SDK routines used by the interrupt path.
struct SdkAddrs {
    uint32_t dispatch_interrupt = 0;
    uint32_t decrementer_callback = 0;
};
extern SdkAddrs sdk;

}  // namespace cpu
