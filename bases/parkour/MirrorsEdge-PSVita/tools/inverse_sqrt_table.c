/* inverse_sqrt_table: what rsqrtss of this processor gives for every float in [1,4), as runs of the same answer.
   The use is in inverse_sqrt_table.py.
   One line for each run: first input, last input, answer, all as bits. The last lines check that other exponents only shift the answer. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <xmmintrin.h>
static uint32_t root(uint32_t u) { float f; memcpy(&f,&u,4); f=_mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(f))); memcpy(&u,&f,4); return u; }
int main(void) {
    uint32_t from=0x3f800000u, end=0x40800000u, last=root(from), runs=0, bad=0;
    for (uint32_t u=from+1; u<=end; ++u) {
        uint32_t r = u<end ? root(u) : ~last;
        if (r!=last) { printf("%08x\t%08x\t%08x\n",from,u-1,last); ++runs; from=u; last=r; }
    }
    for (int k=-60; k<=60; ++k) for (uint32_t u=0x3f800000u; u<0x40800000u; u+=997)
        if (root(u+(uint32_t)(k*2)*0x800000u) != root(u)-(uint32_t)k*0x800000u) ++bad;
    printf("# runs %u, answers that another exponent changes %u\n",runs,bad);
    return 0;
}
