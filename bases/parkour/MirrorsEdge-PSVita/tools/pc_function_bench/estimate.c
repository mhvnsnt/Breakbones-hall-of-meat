/* RCPSS and RSQRTSS are estimates that differ between processors, and an emulator does not give either of them.
   The bench asks the real processor. The reference is the Ryzen 7 5800X that made the PC recordings. */
#include <xmmintrin.h>
#include <string.h>
__declspec(dllexport) unsigned estimate(unsigned bits, int root) {
    float v;
    memcpy(&v, &bits, 4);
    __m128 x = _mm_set_ss(v);
    v = _mm_cvtss_f32(root ? _mm_rsqrt_ss(x) : _mm_rcp_ss(x));
    memcpy(&bits, &v, 4);
    return bits;
}
