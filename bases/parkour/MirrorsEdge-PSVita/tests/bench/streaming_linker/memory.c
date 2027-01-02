// The SDK forwards these to console firmware. Use the same portable
// implementations on both sides, compiled with -fno-builtin.
#include <stddef.h>
void* memcpy(void* restrict dst, const void* restrict src, size_t n) {
    for (size_t i = 0; i < n; ++i) ((char*)dst)[i] = ((const char*)src)[i];
    return dst;
}
void* memmove(void* dst, const void* src, size_t n) {
    if (dst > src) {
        while (n) {
            --n;
            ((char*)dst)[n] = ((const char*)src)[n];
        }
    } else {
        for (size_t i = 0; i < n; ++i) ((char*)dst)[i] = ((const char*)src)[i];
    }
    return dst;
}
void* memset(void* dst, int c, size_t n) {
    for (size_t i = 0; i < n; ++i) ((char*)dst)[i] = (char)c;
    return dst;
}
