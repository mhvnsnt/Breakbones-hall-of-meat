#include "fiber.h"

#include <cstdint>
#include <cstdlib>

#include "log.h"

#ifdef _WIN32
#include <windows.h>

namespace fiber {

struct Fiber {
    LPVOID handle;
    Entry entry;
    void* arg;
    bool owned;
};

static thread_local Fiber* g_current = nullptr;

static VOID CALLBACK trampoline(LPVOID p) {
    Fiber* f = (Fiber*)p;
    f->entry(f->arg);
    fatal("fiber entry returned");
}

Fiber* init_thread() {
    Fiber* f = new Fiber{ConvertThreadToFiber(nullptr), nullptr, nullptr, false};
    g_current = f;
    return f;
}

Fiber* create(Entry entry, void* arg, size_t stack_size) {
    Fiber* f = new Fiber{nullptr, entry, arg, true};
    f->handle = CreateFiber(stack_size, trampoline, f);
    if (!f->handle) fatal("CreateFiber failed");
    return f;
}

void destroy(Fiber* f) {
    if (f->owned) DeleteFiber(f->handle);
    delete f;
}

void switch_to(Fiber* f) {
    if (f == g_current) return;
    g_current = f;
    SwitchToFiber(f->handle);
}

Fiber* current() { return g_current; }

}  // namespace fiber

#else
#include <sys/mman.h>
#include <ucontext.h>

namespace fiber {

struct Fiber {
    ucontext_t uc;
    Entry entry;
    void* arg;
    void* stack;
    size_t stack_size;
};

static thread_local Fiber* g_current = nullptr;

static void trampoline(unsigned lo, unsigned hi) {
    Fiber* f = (Fiber*)(((uintptr_t)hi << 32) | (uintptr_t)lo);
    f->entry(f->arg);
    fatal("fiber entry returned");
}

Fiber* init_thread() {
    Fiber* f = new Fiber{};
    getcontext(&f->uc);
    g_current = f;
    return f;
}

Fiber* create(Entry entry, void* arg, size_t stack_size) {
    Fiber* f = new Fiber{};
    f->entry = entry;
    f->arg = arg;
    f->stack_size = stack_size;
    f->stack = mmap(nullptr, stack_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (f->stack == MAP_FAILED) fatal("fiber stack allocation failed");
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp = f->stack;
    f->uc.uc_stack.ss_size = stack_size;
    f->uc.uc_link = nullptr;
    uintptr_t p = (uintptr_t)f;
    makecontext(&f->uc, (void (*)())trampoline, 2, (unsigned)(p & 0xFFFFFFFFu), (unsigned)(p >> 32));
    return f;
}

void destroy(Fiber* f) {
    if (f->stack) munmap(f->stack, f->stack_size);
    delete f;
}

void switch_to(Fiber* f) {
    Fiber* prev = g_current;
    if (f == prev) return;
    g_current = f;
    swapcontext(&prev->uc, &f->uc);
}

Fiber* current() { return g_current; }

}  // namespace fiber
#endif
