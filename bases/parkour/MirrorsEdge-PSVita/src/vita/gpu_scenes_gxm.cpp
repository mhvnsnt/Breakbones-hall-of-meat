#include "vita/gpu_scenes_gxm.h"

#include <psp2/kernel/processmgr.h>

#include "core/native_thread.h"
#include "core/thread_layout.h"
namespace amr { namespace vita {
bool GpuScenes::init(GpuFrames* frames) {
    auto* region = sceGxmGetNotificationRegion();
    if (!region || !frames || !frames->on()) return false;
    frames_ = frames;
    // GpuTiming, which is not there together with this, has the first two.
    for (int i = 0; i < GpuFrame::kMost; ++i) {
        notes_[i] = {{region + 2 + 2 * i, 0}, {region + 3 + 2 * i, 0}};
        *notes_[i].vertex.address = *notes_[i].fragment.address = 0;
    }
    wake_ = sceKernelCreateSema("amr_scenes_wake", 0, 0, GpuFrame::kMost + 1, nullptr);
    done_ = sceKernelCreateSema("amr_scenes_done", 0, 0, 1, nullptr);
    if (wake_ >= 0 && done_ >= 0) thread_ = create_thread(ThreadRole::GpuTime, entry, 16 * 1024);
    auto* self = this;
    if (thread_ >= 0 && sceKernelStartThread(thread_, sizeof self, &self) >= 0) return true;
    if (thread_ >= 0) sceKernelDeleteThread(thread_);
    thread_ = -1;
    shutdown();
    return false;
}

int GpuScenes::entry(unsigned int, void* arg) {
    NativeThreadScope cleanup;
    auto& self = **static_cast<GpuScenes**>(arg);
    // Above the game, the drawing, the skin and the mixer: it sleeps but for a few microseconds in a scene.
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 0x48);
    const auto see = [&](const SceGxmNotification& note, uint32_t& time, uint32_t bit) {
        if (*note.address != note.value) self.now_.waited |= bit;
        sceGxmNotificationWait(&note);
        time = uint32_t(sceKernelGetProcessTimeWide() - self.now_.begin);
    };
    for (int k = 0;;) {
        sceKernelWaitSema(self.wake_, 1, nullptr);
        if (self.stop_) return 0;
        see(self.notes_[k].vertex, self.now_.vertex[k], 1u << k);
        see(self.notes_[k].fragment, self.now_.fragment[k], 1u << (16 + k));
        if (self.last_[k]) {
            k = 0;
            sceKernelSignalSema(self.done_, 1);
        } else {
            ++k;
        }
    }
}

void GpuScenes::begin(uint32_t frame) {
    if (!on()) return;
    collect();
    if (const auto wait = pace_.wait(sceKernelGetProcessTimeWide())) sceKernelDelayThread(SceUInt(wait));
    ++serial_;
    now_ = {};
    now_.frame = frame;
    now_.begin = sceKernelGetProcessTimeWide();
}

const GpuScenes::Notes* GpuScenes::next() {
    if (now_.full()) return nullptr;
    auto& notes = notes_[now_.scenes];
    notes.vertex.value = notes.fragment.value = serial_;
    return &notes;
}

void GpuScenes::ended(GpuScene::Id id, bool last) {
    const bool full = now_.full();
    const int k = now_.scenes;
    const bool end = now_.add(id, uint32_t(sceKernelGetProcessTimeWide() - now_.begin), last);
    if (full) return;  // the watcher ended with the last scene that had room
    last_[k] = pending_ = end;
    sceKernelSignalSema(wake_, 1);
}

void GpuScenes::collect() {
    if (!pending_) return;
    sceKernelWaitSema(done_, 1, nullptr);
    pending_ = false;
    if (now_.frame) frames_->add(now_);
}

void GpuScenes::shutdown() {
    collect();
    if (thread_ >= 0) {
        stop_ = true;
        sceKernelSignalSema(wake_, 1);
        sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
        sceKernelDeleteThread(thread_);
        thread_ = -1;
    }
    for (auto* sema : {&wake_, &done_}) {
        if (*sema >= 0) sceKernelDeleteSema(*sema);
        *sema = -1;
    }
}
} }
