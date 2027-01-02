// Exercise the production notification observer with blocking host SDK sinks.
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include "vita/gpu_timing.h"
using amr::vita::GpuTiming;
namespace {
std::mutex mutex;
std::condition_variable changed;
std::array<int, 8> semas{};
unsigned int region[2]{};
int next_sema = 1;
SceKernelThreadEntry worker;
std::thread thread;
bool fail_thread = false;
void check(bool ok) { if (!ok) std::abort(); }
void complete(const SceGxmNotification* notification) {
    std::lock_guard<std::mutex> lock(mutex);
    *notification->address = notification->value;
    changed.notify_all();
}
}
extern "C" {
volatile unsigned int* sceGxmGetNotificationRegion() { return region; }
int sceGxmNotificationWait(const SceGxmNotification* notification) {
    std::unique_lock<std::mutex> lock(mutex);
    changed.wait(lock, [&] { return *notification->address == notification->value; });
    return 0;
}
SceUInt64 sceKernelGetProcessTimeWide() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
SceUID sceKernelCreateSema(const char*, SceUInt, int initial, int, SceKernelSemaOptParam*) {
    const int id=next_sema++; semas[id]=initial; return id;
}
int sceKernelDeleteSema(SceUID) { return 0; }
int sceKernelSignalSema(SceUID id, int n) {
    std::lock_guard<std::mutex> lock(mutex); semas[id]+=n; changed.notify_all(); return 0;
}
int sceKernelWaitSema(SceUID id, int n, SceUInt*) {
    std::unique_lock<std::mutex> lock(mutex);
    changed.wait(lock, [&] { return semas[id]>=n; }); semas[id]-=n; return 0;
}
SceUID sceKernelCreateThread(const char*, SceKernelThreadEntry entry, int, SceSize,
                             SceUInt, int, const SceKernelThreadOptParam*) {
    worker=entry; return fail_thread ? -1 : 42;
}
int sceKernelStartThread(SceUID, SceSize, void* arg) {
    auto self=*static_cast<GpuTiming**>(arg);
    thread=std::thread([self]() mutable { worker(sizeof self, &self); }); return 0;
}
int sceKernelWaitThreadEnd(SceUID, int*, SceUInt*) { thread.join(); return 0; }
int sceKernelDeleteThread(SceUID) { return 0; }
}
int main() {
    GpuTiming timing;
    check(timing.init());
    check(!timing.valid()); timing.collect();
    for (unsigned frame=1; frame<=3; ++frame) {
        timing.begin();
        check(!timing.valid() && timing.serial()==frame);
        check(timing.vertex()->value==frame && timing.fragment()->value==frame);
        // GPU completion can precede the main thread's submitted() call.
        complete(timing.vertex()); complete(timing.fragment());
        timing.submitted(); timing.collect();
        check(timing.valid() && timing.fragment_ms()>=timing.vertex_ms());
        check(timing.vertex_ms()>=0); timing.collect();
    }
    timing.shutdown(); timing.shutdown();
    fail_thread=true;
    GpuTiming unavailable;
    check(!unavailable.init());
    check(!unavailable.vertex() && !unavailable.fragment());
    unavailable.begin(); unavailable.submitted(); unavailable.collect(); unavailable.shutdown();
    std::puts("PASS GPU observer: early completion, serial reuse, drain, shutdown, unavailable fallback");
}
