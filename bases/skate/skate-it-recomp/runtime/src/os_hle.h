#pragma once
#include <cstdint>

#include "ppc_context.h"

namespace os_hle {

// Starts the boot fiber that runs __start. Returns when the guest exits.
void run_guest(uint32_t entry);

// Exception delivery (4 = external interrupt, 8 = decrementer).
void deliver_exception(PPCContext& ctx, int kind);

void dump_backtrace(PPCContext& ctx);

}  // namespace os_hle

// Returns the host jump buffer for the guest buffer in r3 (setjmp-like
// call sites; see tools/recomp.py).
void** rt_setjmp_buf(PPCContext& ctx, uint8_t* base);
