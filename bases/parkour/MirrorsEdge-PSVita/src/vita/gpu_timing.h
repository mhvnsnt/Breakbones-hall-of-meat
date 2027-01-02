#pragma once
#include <cstdint>
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
namespace amr { namespace vita {
// CPU observations of GPU notification completion, NOT hardware timestamps.
// One frame in flight, joined before reuse; no scene split or mid-scene flush.
class GpuTiming {
public:
    bool init();
    void begin();
    const SceGxmNotification* vertex() const { return thread_ >= 0 ? &vertex_ : nullptr; }
    const SceGxmNotification* fragment() const { return thread_ >= 0 ? &fragment_ : nullptr; }
    void submitted();
    void collect();
    void shutdown();
    uint32_t serial() const { return serial_; }
    bool valid() const { return valid_; }
    double vertex_ms() const { return double(vertex_us_ - start_us_) / 1000.0; }
    double fragment_ms() const { return double(fragment_us_ - start_us_) / 1000.0; }
private:
    static int entry(unsigned int, void*);
    SceUID thread_ = -1, wake_ = -1, done_ = -1;
    SceGxmNotification vertex_{}, fragment_{};
    uint32_t serial_ = 0;
    uint64_t start_us_ = 0, vertex_us_ = 0, fragment_us_ = 0;
    bool pending_ = false, stop_ = false, valid_ = false;
};
}}
