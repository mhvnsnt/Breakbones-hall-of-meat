#include <stdint.h>
void step(void *uc, uint64_t pc, unsigned size, uint64_t *totals) {
    (void)uc; (void)pc; (void)size;
    totals[0]++;
}
void access_mem(void *uc, int kind, uint64_t address, int size, int64_t value, uint64_t *totals) {
    (void)uc; (void)address; (void)size; (void)value;
    totals[kind == 16 ? 1 : 2]++;
}
