// ME_HOST_CHECKS: code of the host that only reads and reports, such as the comparison of a fast way with the full
// one, its counts, or the profile of the scripts. It must leave the state of the game as it was. A host built with
// -DME_HOST_CHECKS=0 plays the same ticks (docs/engine/platform-host-checks.md), and the console never has any of it.
// Code that differs on the console for another reason keeps its own #ifdef __vita__.
#pragma once
#ifdef __vita__
#define ME_HOST_CHECKS 0
#elif !defined(ME_HOST_CHECKS)
#define ME_HOST_CHECKS 1
#endif
