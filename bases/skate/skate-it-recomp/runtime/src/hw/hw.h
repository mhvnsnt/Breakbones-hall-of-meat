#pragma once
#include <cstdint>

// Flipper/Hollywood hardware as seen through MMIO.
namespace hw {

// PI interrupt cause bits.
enum : uint32_t {
    INT_ERROR = 0x1, INT_RSW = 0x2, INT_DI = 0x4, INT_SI = 0x8, INT_EXI = 0x10,
    INT_AI = 0x20, INT_DSP = 0x40, INT_MEM = 0x80, INT_VI = 0x100, INT_PE_TOKEN = 0x200,
    INT_PE_FINISH = 0x400, INT_CP = 0x800, INT_DEBUG = 0x1000, INT_HSP = 0x2000,
    INT_HOLLYWOOD = 0x4000, INT_RSWST = 0x10000,
};

void init();
// Advance timed events (VI retrace, audio DMA, IPC replies). Cheap; called
// from interrupt poll points and the host loop.
void update();
bool irq_active();
void set_cause(uint32_t bits, bool on);

// Sub-blocks.
namespace pi {
uint32_t cause();
uint32_t mask();
uint32_t fifo_base();
uint32_t fifo_end();
uint32_t fifo_wptr();
void set_fifo_wptr(uint32_t v);
}  // namespace pi

namespace vi {
void update();
uint32_t xfb_address();  // physical address of the frame being scanned out
double refresh_hz();
uint64_t frame_count();
extern double g_override_hz;  // > native: display refresh during unlocked gameplay
}  // namespace vi

namespace dsp {
void update();
}

namespace hollywood {
void set_irq(uint32_t bit, bool on);
}

// Host hooks.
extern void (*on_vblank)();

}  // namespace hw
