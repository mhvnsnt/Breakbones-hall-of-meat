// Guest CPU state shared by recompiled code and the runtime.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(SKATEIT_GUEST_MODULE) && !defined(_WIN32)
#pragma GCC visibility push(hidden)  // direct calls inside the module
#endif

struct PPCFPR {
    union { double ps0; uint64_t u0; };
    union { double ps1; uint64_t u1; };
};

struct PPCContext {
    uint32_t r[32];
    PPCFPR f[32];
    uint8_t cr[32];  // one byte per CR bit; bit n = field n/4, {lt,gt,eq,so}
    uint32_t lr;
    uint32_t ctr;
    uint32_t xer_ca, xer_ov, xer_so, xer_bc;
    uint32_t msr;
    uint32_t fpscr;
    uint32_t gqr[8];
    uint32_t reserve;
    uint32_t spr[1024];
    void* fiber;       // host fiber that owns this context
    uint32_t thread;   // guest OSThread* (0 for the boot thread before OS init)
};

#if defined(_MSC_VER) && !defined(__clang__)
#define PPC_RESTRICT __restrict
#else
#define PPC_RESTRICT __restrict__
#endif

#define PPC_FUNC(name) void name(PPCContext& PPC_RESTRICT ctx, uint8_t* PPC_RESTRICT base)
typedef void (*PPCFunc)(PPCContext& PPC_RESTRICT ctx, uint8_t* PPC_RESTRICT base);

#if defined(__clang__)
#define PPC_TAILCALL(call) do { [[clang::musttail]] return call; } while (0)
#elif defined(__GNUC__) && __GNUC__ >= 15
#define PPC_TAILCALL(call) do { __attribute__((musttail)) return call; } while (0)
#else
#define PPC_TAILCALL(call) do { call; return; } while (0)
#endif

struct PPCFuncEntry {
    uint32_t addr;
    PPCFunc func;
};
struct PPCSymbol {
    uint32_t addr;
    const char* name;
};

#ifdef SKATEIT_GAME_MODULE  // filled in when the game module is loaded
extern const PPCFuncEntry* g_ppc_func_table;
extern size_t g_ppc_func_count;
extern const PPCSymbol* g_ppc_symbols;
extern size_t g_ppc_symbol_count;
#else
extern const PPCFuncEntry g_ppc_func_table[];
extern const size_t g_ppc_func_count;
extern const PPCSymbol g_ppc_symbols[];
extern const size_t g_ppc_symbol_count;
#endif

// Runtime services used by generated code.
extern "C++" {
void rt_call_indirect(PPCContext& ctx, uint8_t* base, uint32_t target);
void rt_bad_jump(PPCContext& ctx, uint8_t* base, uint32_t pc, uint32_t target);
void rt_fallthrough(PPCContext& ctx, uint8_t* base, uint32_t pc);
void rt_invalid(PPCContext& ctx, uint8_t* base, uint32_t pc, uint32_t word);
void rt_unimplemented(PPCContext& ctx, uint8_t* base, uint32_t pc, const char* what);
void rt_syscall(PPCContext& ctx, uint8_t* base, uint32_t pc);
void rt_rfi(PPCContext& ctx, uint8_t* base, uint32_t pc);
void rt_trap(PPCContext& ctx, uint8_t* base, uint32_t pc);
void rt_dcbi(PPCContext& ctx, uint8_t* base, uint32_t ea);
uint32_t rt_mfspr(PPCContext& ctx, uint8_t* base, uint32_t spr);
void rt_mtspr(PPCContext& ctx, uint8_t* base, uint32_t spr, uint32_t value);
uint32_t rt_mftb(PPCContext& ctx, uint32_t tbr);
void rt_mtmsr(PPCContext& ctx, uint8_t* base, uint32_t value);
// Busy-wait loop back-edge (see "@idle" in config/hle.txt): may sleep the host.
void rt_idle(PPCContext& ctx, uint8_t* base);
void rt_check_irq(PPCContext& ctx, uint8_t* base);
// Clang on Windows x64 stores the frame address as the frame pointer to
// restore, but RBP is offset from it there: store the real one.
#if defined(_WIN32) && defined(__clang__)
#define PPC_SETJMP(buf)                                                                  \
    ({                                                                                   \
        void** ppc_jb = (void**)(buf);                                                   \
        int ppc_jr = __builtin_setjmp(ppc_jb);                                           \
        if (!ppc_jr) __asm__ volatile("movq %%rbp, (%0)" : : "r"(ppc_jb) : "memory");    \
        ppc_jr;                                                                          \
    })
#else
#define PPC_SETJMP(buf) __builtin_setjmp(buf)
#endif
void** rt_setjmp_buf(PPCContext& ctx, uint8_t* base);

uint8_t mmio_r8(uint32_t addr);
uint16_t mmio_r16(uint32_t addr);
uint32_t mmio_r32(uint32_t addr);
uint64_t mmio_r64(uint32_t addr);
void mmio_w8(uint32_t addr, uint32_t v);
void mmio_w16(uint32_t addr, uint32_t v);
void mmio_w32(uint32_t addr, uint32_t v);
void mmio_w64(uint32_t addr, uint64_t v);
}

#ifdef SKATEIT_GUEST_MODULE
extern volatile uint32_t* g_irq_pending_ptr;
#define g_irq_pending (*g_irq_pending_ptr)
#else
extern volatile uint32_t g_irq_pending;
#endif
