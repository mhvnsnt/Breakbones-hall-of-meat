#pragma once
// The poses of the characters of one picture. The snapshot leaves their plans
// here, and the render job evaluates them just before the skin. The game thread
// never waits for that job to start: where it needs the poses done, it evaluates
// what is left itself.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>

#include "host_checks.h"
#include "pose_plan.h"

namespace amr {

// The game thread evaluates the drawn poses in the snapshot, as before.
// drawn_poses_slow.flag on the console, ME_DRAWN_POSES_SLOW on the host.
extern bool drawn_poses_slow;

// If the camera changes LOD between two captures the new weights still need the old pose.
// Materialize it before an asset departs, or on demand when the LOD actually changes.
class DrawnPoses;
class RetainedPose : PlanReader {
public:
    ~RetainedPose() override;
    void read(std::vector<BoneXform>& out) { settle(); out = complete_; }
private:
    friend class DrawnPoses;
    void settle() override;
    DrawnPoses* pending_ = nullptr;  // game thread only, until the workers finish
    PosePlan plan_;
    std::vector<BoneXform> complete_;
};

class DrawnPoses : PlanReader {
public:
    DrawnPoses() = default;
    ~DrawnPoses() override { settle(); }
    // Between two render jobs. `out` gets its size now and its bones at finish().
    void add(const PosePlan& plan, std::vector<BoneXform>& out);
    void limit(std::vector<BoneXform>& out, const std::vector<uint8_t>& used, RetainedPose& retained);
    // Return when every pose is there. finish() is for the thread that skins,
    // settle() for the game thread.
    void finish() { run(render_work_); }
    void settle() override { run(game_work_); publish(); }
#if ME_HOST_CHECKS
    // ME_CHECK_DRAWN_POSES=1: the pose the game thread would have made, compared bone by bone.
    struct Check {
        ~Check();
        const bool on = std::getenv("ME_CHECK_DRAWN_POSES") != nullptr;
        std::atomic<uint64_t> poses{0}, bones{0}, wrong{0}, settled{0};
    };
    static Check check;
#endif

private:
    struct Work {
        PoseWork pose;
        std::vector<BoneXform> local;
    };
    struct Job {
        BoneSet bones;
        PosePlan plan;
        RetainedPose* retained = nullptr;  // only the game thread transfers a completed plan
        std::vector<BoneXform>* out = nullptr;
        std::atomic<bool> taken{false};
#if ME_HOST_CHECKS
        std::vector<BoneXform> expected;
#endif
    };
    void run(Work& work);
    void publish();
    std::vector<std::unique_ptr<Job>> jobs_;
    size_t count_ = 0;
    std::atomic<size_t> done_{0};
    Work render_work_, game_work_;
};

}  // namespace amr
