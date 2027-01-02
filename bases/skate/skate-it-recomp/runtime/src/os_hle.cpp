// Guest threading on host fibers.
//
// The SDK scheduler is recompiled as-is. Only the context primitives are
// replaced:
//   OSSaveContext(c)  - records (fiber, host jmpbuf in caller frame), returns 0
//   OSLoadContext(c)  - resumes whoever saved c (longjmp on its fiber), or
//                       starts a new fiber for a freshly OSInitContext'd c
// Interrupt entry also records the interrupted context, so a thread switch
// from inside an interrupt handler resumes exactly at the interrupted point.
#include "os_hle.h"

#if defined(__SSE2__) || defined(_M_X64)
#include <immintrin.h>
#endif

#include <cstdarg>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "cpu.h"
#include "fiber.h"
#include "log.h"
#include "memory.h"
#include "ppc_funcs.h"
#include "ppc_inline.h"

namespace os_hle {

struct FiberState {
    fiber::Fiber* fiber = nullptr;
    PPCContext* ctx = nullptr;
    uint32_t resume_target = 0;  // OSContext/jmp_buf to resume when switched to
    uint32_t start_ctx = 0;      // fresh-thread OSContext
};

struct Record {
    FiberState* owner = nullptr;
    void* jb[5] = {};
    bool has_jb = false;
    bool is_setjmp = false;      // guest setjmp buffer (regs from snapshot)
    PPCContext snapshot;         // setjmp only
};

static std::unordered_map<uint32_t, Record> g_records;
static FiberState* g_cur = nullptr;
static FiberState g_boot;

static constexpr size_t kFiberStack = 8 * 1024 * 1024;

static void resume_self();

// The game runs the FPU in "non-IEEE" mode (OSInit calls PPCSetFpNonIEEEMode):
// results too small for a normal float become zero. Its math relies on it, e.g.
// the vector library's Sqrt returns NaN for 1e-39 but handles 0. Without this,
// a skater landing almost motionless could turn the whole physics state invalid.
static void set_fpu_mode() {
#if defined(__SSE2__) || defined(_M_X64)
    _mm_setcsr(_mm_getcsr() | 0x8000u);  // flush to zero
#elif defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("mrs %0, fpcr" : "=r"(v));
    __asm__ volatile("msr fpcr, %0" : : "r"(v | (1ull << 24)));
#endif
}

static void fresh_entry(void* arg) {
    set_fpu_mode();
    FiberState* fs = (FiberState*)arg;
    PPCContext* ctx = new PPCContext();
    memset(ctx, 0, sizeof(*ctx));
    fs->ctx = ctx;
    uint32_t c = fs->start_ctx;
    cpu::load_from_guest(*ctx, c);
    mem::w16(c + cpu::ctxofs::state, mem::r16(c + cpu::ctxofs::state) & ~cpu::ctxofs::STATE_EXC);
    uint32_t pc = mem::r32(c + cpu::ctxofs::srr0);
    LOG_DBG("thread fiber start ctx=%08X pc=%08X sp=%08X", c, pc, ctx->r[1]);
    cpu::call(*ctx, pc);
    // Thread function returned: continue at LR (OSExitThread).
    uint32_t lr = mem::r32(c + cpu::ctxofs::lr);
    (void)lr;
    cpu::call(*ctx, ctx->lr ? ctx->lr : lr);
    fatal("guest thread for context %08X returned from exit path", c);
}

static void switch_to_record(PPCContext& ctx, uint32_t c) {
    auto it = g_records.find(c);
    FiberState* target;
    if (it == g_records.end() || !it->second.owner) {
        // Fresh context: spin up a fiber for it.
        target = new FiberState();
        target->start_ctx = c;
        target->fiber = fiber::create(fresh_entry, target, kFiberStack);
        Record& rec = g_records[c];
        rec.owner = target;
        rec.has_jb = false;
        rec.is_setjmp = false;
        LOG_DBG("OSLoadContext(%08X): new fiber", c);
        g_cur = target;
        fiber::switch_to(target->fiber);
        resume_self();
        return;
    }
    Record& rec = it->second;
    if (rec.owner == g_cur) {
        if (!rec.has_jb) fatal("OSLoadContext(%08X) on running fresh context", c);
        cpu::load_from_guest(ctx, c);
        mem::w16(c + cpu::ctxofs::state, mem::r16(c + cpu::ctxofs::state) & ~cpu::ctxofs::STATE_EXC);
        __builtin_longjmp(rec.jb, 1);
    }
    target = rec.owner;
    target->resume_target = c;
    g_cur = target;
    fiber::switch_to(target->fiber);
    resume_self();
}

// Called on a fiber right after it was switched back to.
static void resume_self() {
    FiberState* me = g_cur;
    uint32_t c = me->resume_target;
    me->resume_target = 0;
    if (!c) return;
    auto it = g_records.find(c);
    if (it == g_records.end() || !it->second.has_jb) fatal("resume of %08X without jump buffer", c);
    PPCContext& ctx = *me->ctx;
    cpu::load_from_guest(ctx, c);
    mem::w16(c + cpu::ctxofs::state, mem::r16(c + cpu::ctxofs::state) & ~cpu::ctxofs::STATE_EXC);
    __builtin_longjmp(it->second.jb, 1);
}

void deliver_exception(PPCContext& ctx, int kind) {
    uint32_t c = mem::r32(0x800000D4);
    if (!c) return;
    uint32_t handler = kind == 4 ? cpu::sdk.dispatch_interrupt : cpu::sdk.decrementer_callback;
    if (!handler) return;
    uint32_t saved_msr = ctx.msr;
    cpu::save_to_guest(ctx, c);
    mem::w32(c + cpu::ctxofs::srr1, saved_msr);
    mem::w16(c + cpu::ctxofs::state, mem::r16(c + cpu::ctxofs::state) | cpu::ctxofs::STATE_EXC);
    Record& rec = g_records[c];
    rec.owner = g_cur;
    rec.is_setjmp = false;
    rec.has_jb = true;
    if (PPC_SETJMP(rec.jb) == 0) {
        ctx.msr &= ~cpu::MSR_EE;
        ctx.r[1] = (ctx.r[1] - 0x100) & ~0xFu;
        ctx.r[3] = (uint32_t)kind;
        ctx.r[4] = c;
        cpu::call(ctx, handler);
        // Handler returned without OSLoadContext: return from exception.
        cpu::load_from_guest(ctx, c);
        mem::w16(c + cpu::ctxofs::state, mem::r16(c + cpu::ctxofs::state) & ~cpu::ctxofs::STATE_EXC);
    }
    ctx.msr = saved_msr;
}

void dump_backtrace(PPCContext& ctx) {
    uint32_t sp = ctx.r[1];
    uint32_t fs;
    LOG_ERR("backtrace (lr %08X %s):", ctx.lr, cpu::symbol_for(ctx.lr, &fs));
    for (int i = 0; i < 24 && sp >= 0x80000000u && sp < 0x94000000u; i++) {
        uint32_t next = mem::r32(sp);
        if (next <= sp || next >= 0x94000000u) break;
        uint32_t lr = mem::r32(next + 4);
        LOG_ERR("  #%d %08X %s", i, lr, cpu::symbol_for(lr, &fs));
        sp = next;
    }
}

void run_guest(uint32_t entry) {
    set_fpu_mode();
    g_boot.fiber = fiber::init_thread();
    PPCContext* ctx = new PPCContext();
    memset(ctx, 0, sizeof(*ctx));
    ctx->msr = 0x00002032;  // FP | IR | DR | RI
    g_boot.ctx = ctx;
    g_cur = &g_boot;
    // Run __start on its own big-stack fiber so deep guest recursion is safe.
    struct Boot { uint32_t entry; PPCContext* ctx; };
    static Boot boot{entry, ctx};
    static FiberState main_fs;
    main_fs.ctx = ctx;
    main_fs.fiber = fiber::create([](void*) {
        set_fpu_mode();
        cpu::call(*boot.ctx, boot.entry);
        LOG_INFO("guest __start returned");
        exit(0);
    }, nullptr, 64 * 1024 * 1024);
    g_cur = &main_fs;
    fiber::switch_to(main_fs.fiber);
}

}  // namespace os_hle

using namespace os_hle;

void** rt_setjmp_buf(PPCContext& ctx, uint8_t*) {
    Record& rec = g_records[ctx.r[3]];
    rec.owner = g_cur;
    rec.has_jb = true;
    return rec.jb;
}

// ---------------- HLE entry points ----------------

PPC_FUNC(hle_OSSaveContext) {
    (void)base;
    uint32_t c = ctx.r[3];
    Record& rec = g_records[c];
    rec.is_setjmp = false;
    cpu::save_to_guest(ctx, c);
    mem::w32(c + cpu::ctxofs::gpr + 3 * 4, 1);  // resumed callers see r3 = 1
    mem::w32(c + cpu::ctxofs::srr0, ctx.lr);
    ctx.r[3] = 0;
}

PPC_FUNC(hle_OSLoadContext) {
    (void)base;
    switch_to_record(ctx, ctx.r[3]);
}

PPC_FUNC(hle_OSInitContext) {
    uint32_t c = ctx.r[3];
    auto it = g_records.find(c);
    if (it != g_records.end()) {
        FiberState* owner = it->second.owner;
        if (owner && owner != g_cur && owner != &g_boot) {
            // Thread being re-created; its old fiber is parked forever.
            fiber::destroy(owner->fiber);
            delete owner->ctx;
            delete owner;
        }
        g_records.erase(it);
    }
    orig_OSInitContext(ctx, base);
}

// OSSwitchFiber(Ex): run a guest function on another guest stack. These are
// fixed, shared stacks (WPAD's 1 ms alarm handler has one). If the function
// enables interrupts and its alarm is already due again, it would re-enter on
// the same stack and overwrite its own frames; saved registers then come back
// as garbage and the alarm handler crashes. The nested call is skipped: the
// outer one is still doing the same work and the alarm is periodic.
struct ActiveStack { uint32_t sp, pc; };
static std::vector<ActiveStack> g_active_stacks;

static void switch_guest_stack(PPCContext& ctx, uint32_t pc, uint32_t sp) {
    uint32_t old_sp = ctx.r[1], old_lr = ctx.lr;
    bool busy = false;
    for (const ActiveStack& a : g_active_stacks) {
        if (a.sp != sp) continue;
        if (a.pc == pc) {
            LOG_DBG("nested call of %08X on its own stack skipped", pc);
            return;
        }
        busy = true;
    }
    if (busy) {  // another function owns that stack: stay on the current one
        cpu::call(ctx, pc);
        ctx.r[1] = old_sp;
        ctx.lr = old_lr;
        return;
    }
    g_active_stacks.push_back({sp, pc});
    mem::w32(sp - 8, old_sp);  // back chain, as the original does
    mem::w32(old_sp + 4, old_lr);
    ctx.r[1] = sp - 8;
    cpu::call(ctx, pc);
    ctx.r[1] = old_sp;
    ctx.lr = old_lr;
    for (size_t i = g_active_stacks.size(); i-- > 0;) {
        if (g_active_stacks[i].sp == sp) {
            g_active_stacks.erase(g_active_stacks.begin() + (long)i);
            break;
        }
    }
}

PPC_FUNC(hle_OSSwitchFiber) {
    (void)base;
    switch_guest_stack(ctx, ctx.r[3], ctx.r[4]);
}

PPC_FUNC(hle_OSSwitchFiberEx) {
    (void)base;
    switch_guest_stack(ctx, ctx.r[7], ctx.r[8]);
}

PPC_FUNC(hle___setjmp) {
    (void)base;
    Record& rec = g_records[ctx.r[3]];
    rec.is_setjmp = true;
    rec.snapshot = ctx;
    ctx.r[3] = 0;
}

PPC_FUNC(hle_longjmp) {
    (void)base;
    uint32_t buf = ctx.r[3];
    uint32_t val = ctx.r[4] ? ctx.r[4] : 1;
    auto it = g_records.find(buf);
    if (it == g_records.end() || !it->second.is_setjmp) fatal("longjmp to unknown buffer %08X", buf);
    Record& rec = it->second;
    if (rec.owner != g_cur) fatal("longjmp across threads (%08X)", buf);
    // Restore callee-visible state from the setjmp snapshot.
    PPCContext& s = rec.snapshot;
    memcpy(ctx.r, s.r, sizeof(ctx.r));
    memcpy(ctx.f, s.f, sizeof(ctx.f));
    memcpy(ctx.cr, s.cr, sizeof(ctx.cr));
    ctx.lr = s.lr;
    ctx.ctr = s.ctr;
    ctx.fpscr = s.fpscr;
    ctx.r[3] = val;
    __builtin_longjmp(rec.jb, 1);
}

// ---------------- debug output ----------------

static std::string guest_format(PPCContext& ctx, uint32_t fmt, int first_gpr) {
    std::string out;
    int gpr = first_gpr, fpr = 1;
    auto next_int = [&]() -> uint32_t {
        if (gpr <= 10) return ctx.r[gpr++];
        return 0;
    };
    for (uint32_t p = fmt;; p++) {
        char ch = (char)mem::r8(p);
        if (!ch) break;
        if (ch != '%') { out += ch; continue; }
        std::string spec = "%";
        for (;;) {
            ch = (char)mem::r8(++p);
            if (!ch) return out;
            spec += ch;
            if (strchr("diouxXcspfFeEgGn%", ch)) break;
        }
        char buf[512];
        switch (ch) {
        case '%': out += '%'; break;
        case 's': {
            uint32_t s = next_int();
            std::string str;
            for (int i = 0; s && i < 1024; i++) { char c = (char)mem::r8(s + i); if (!c) break; str += c; }
            snprintf(buf, sizeof(buf), spec.c_str(), str.c_str());
            out += buf;
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            snprintf(buf, sizeof(buf), spec.c_str(), fpr <= 8 ? ctx.f[fpr++].ps0 : 0.0);
            out += buf;
            break;
        case 'n': break;
        default: {
            std::string s2;
            for (char c : spec) if (c != 'l' && c != 'h') s2 += c;
            snprintf(buf, sizeof(buf), s2.c_str(), next_int());
            out += buf;
        }
        }
    }
    return out;
}

PPC_FUNC(hle_OSReport) {
    (void)base;
    std::string s = guest_format(ctx, ctx.r[3], 4);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    LOG_INFO("[guest] %s", s.c_str());
}

PPC_FUNC(hle_OSPanic) {
    (void)base;
    std::string file, s = guest_format(ctx, ctx.r[5], 6);
    for (uint32_t p = ctx.r[3]; p && mem::r8(p); p++) file += (char)mem::r8(p);
    LOG_ERR("[guest] OSPanic %s:%u: %s", file.c_str(), ctx.r[4], s.c_str());
    dump_backtrace(ctx);
    fatal("guest panic");
}

PPC_FUNC(hle_PPCHalt) {
    (void)base;
    dump_backtrace(ctx);
    fatal("PPCHalt");
}

PPC_FUNC(hle_nop) {
    (void)base;
    (void)ctx;
}

PPC_FUNC(hle_return0) {
    (void)base;
    ctx.r[3] = 0;
}

PPC_FUNC(hle_return1) {
    (void)base;
    ctx.r[3] = 1;
}

