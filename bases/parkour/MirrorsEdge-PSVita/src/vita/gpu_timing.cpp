#include "core/native_thread.h"
#include "core/thread_layout.h"
#include "vita/gpu_timing.h"
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
namespace amr { namespace vita {
bool GpuTiming::init() {
    auto region = sceGxmGetNotificationRegion();
    if (!region) return false;
    // Dedicated slots: this app has no other notification users.
    vertex_.address = region; fragment_.address = region + 1;
    *vertex_.address = 0; *fragment_.address = 0;
    wake_ = sceKernelCreateSema("amr_gpu_wake", 0, 0, 1, nullptr);
    done_ = sceKernelCreateSema("amr_gpu_done", 0, 0, 1, nullptr);
    if (wake_ < 0 || done_ < 0) { shutdown(); return false; }
    thread_ = create_thread(ThreadRole::GpuTime, entry, 16 * 1024);
    if (thread_ < 0) { shutdown(); return false; }
    auto self = this;
    if (sceKernelStartThread(thread_, sizeof self, &self) < 0) {
        sceKernelDeleteThread(thread_); thread_ = -1; shutdown(); return false;
    }
    return true;
}
int GpuTiming::entry(unsigned int, void* arg) {
    NativeThreadScope cleanup;
    auto& self = **static_cast<GpuTiming**>(arg);
    for (;;) {
        sceKernelWaitSema(self.wake_, 1, nullptr);
        if (self.stop_) break;
        const int v = sceGxmNotificationWait(&self.vertex_);
        self.vertex_us_ = sceKernelGetProcessTimeWide();
        const int f = sceGxmNotificationWait(&self.fragment_);
        self.fragment_us_ = sceKernelGetProcessTimeWide();
        self.valid_ = v >= 0 && f >= 0;
        sceKernelSignalSema(self.done_, 1);
    }
    return 0;
}
void GpuTiming::begin() {
    if (thread_ < 0) return;
    collect(); valid_ = false;
    ++serial_; vertex_.value = serial_; fragment_.value = serial_;
    start_us_ = sceKernelGetProcessTimeWide();
    pending_ = true; sceKernelSignalSema(wake_, 1);
}
void GpuTiming::submitted() {
    // The observer is armed before BeginScene so it can see early vertex completion.
}
void GpuTiming::collect() {
    if (!pending_) return;
    sceKernelWaitSema(done_, 1, nullptr); pending_ = false;
}
void GpuTiming::shutdown() {
    collect();
    if (thread_ >= 0) {
        stop_ = true; sceKernelSignalSema(wake_, 1);
        sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
        sceKernelDeleteThread(thread_); thread_ = -1;
    }
    if (wake_ >= 0) { sceKernelDeleteSema(wake_); wake_ = -1; }
    if (done_ >= 0) { sceKernelDeleteSema(done_); done_ = -1; }
}
}}
