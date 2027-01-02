// String literals as keys. Their text cannot change and their address is never used again, so
// a table that has seen one needs only the address. Any other text must be compared each time.
#pragma once

#include <cstddef>
#include <cstdint>

#if defined(__APPLE__)
extern const char amr_literals_begin __asm("section$start$__TEXT$__cstring");
extern const char amr_literals_end __asm("section$end$__TEXT$__cstring");
#if defined(__clang__)
#if __has_feature(address_sanitizer)
// Apple Clang puts instrumented literals and their red zones in a separate
// read-only section. Writable globals still live outside both ranges.
extern const char amr_asan_literals_begin __asm("section$start$__TEXT$__asan_cstring");
extern const char amr_asan_literals_end __asm("section$end$__TEXT$__asan_cstring");
#endif
#endif
#elif defined(__ELF__) && defined(__GLIBC__) && !defined(__arm__)
extern "C" const char etext, __data_start;
#elif defined(__arm__)
extern "C" const char etext, __exidx_start;
#endif

namespace amr {

// Off switch for a comparison: no text counts as a literal, so every hit compares the text as
// before. ME_LITERALS_SLOW=1 on the host, literals_slow.flag on the console.
extern bool literals_slow;

// In the read-only data of the program, between its code and the next section. False for a
// literal is allowed: it costs a comparison.
inline bool is_literal(const char* text) {
    if (literals_slow) return false;
    const auto at = [](const char& mark) { return reinterpret_cast<uintptr_t>(&mark); };
    const auto address = reinterpret_cast<uintptr_t>(text);
#if defined(__APPLE__)
#if defined(__clang__)
#if __has_feature(address_sanitizer)
    if (address >= at(amr_asan_literals_begin) && address < at(amr_asan_literals_end)) return true;
#endif
#endif
    return address >= at(amr_literals_begin) && address < at(amr_literals_end);
#elif defined(__ELF__) && defined(__GLIBC__) && !defined(__arm__)
    return address >= at(etext) && address < at(__data_start);
#elif defined(__arm__)
    // The console loads the writable data as a block of its own: stay in the first one.
    return address >= at(etext) && address < at(__exidx_start);
#else
    (void)at;
    (void)address;
    return false;
#endif
}

// Slot of a pair of addresses in a table of 1 << bits.
inline size_t address_slot(const void* a, const void* b, unsigned bits) {
    const uint32_t x = uint32_t(reinterpret_cast<uintptr_t>(a)) * 2654435761u +
                       uint32_t(reinterpret_cast<uintptr_t>(b)) * 2246822519u;
    return x >> (32 - bits);
}

}  // namespace amr
