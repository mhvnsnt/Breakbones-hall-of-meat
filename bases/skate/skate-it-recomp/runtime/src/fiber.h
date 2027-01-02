#pragma once
#include <cstddef>

// Minimal cooperative fibers. Every guest OSThread runs on its own fiber; all
// fibers share the single emulation host thread.
namespace fiber {

struct Fiber;
using Entry = void (*)(void* arg);

// Converts the calling host thread into the root fiber.
Fiber* init_thread();
Fiber* create(Entry entry, void* arg, size_t stack_size);
void destroy(Fiber* f);
void switch_to(Fiber* f);
Fiber* current();

}  // namespace fiber
