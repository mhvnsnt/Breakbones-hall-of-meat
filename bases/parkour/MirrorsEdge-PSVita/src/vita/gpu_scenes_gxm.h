// The watcher of gpu_measure.flag on the console: it fills the GpuFrames of vita/gpu_scenes.h.
#pragma once
#include <psp2/gxm.h>
#include <psp2/kernel/threadmgr.h>

#include "vita/gpu_scenes.h"
namespace amr { namespace vita {
class GpuScenes {
public:
    bool init(GpuFrames* frames);
    bool on() const { return thread_ >= 0; }
    void begin(uint32_t frame);  // waits for its turn
    struct Notes { SceGxmNotification vertex, fragment; };
    const Notes* next();         // for sceGxmEndScene, null when the frame has no room for the scene
    void ended(GpuScene::Id id, bool last);
    void collect();              // the watcher has seen the whole frame
    void shutdown();
private:
    static int entry(unsigned int, void*);
    GpuFrames* frames_ = nullptr;
    GpuFrame now_{};
    GpuPace pace_;
    Notes notes_[GpuFrame::kMost]{};
    SceUID thread_ = -1, wake_ = -1, done_ = -1;
    uint32_t serial_ = 0;
    bool pending_ = false, stop_ = false, last_[GpuFrame::kMost]{};
};
} }
