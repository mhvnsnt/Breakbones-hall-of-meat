#include "drawn_poses.h"
#include "host_checks.h"
#include "native_thread.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace amr {

bool drawn_poses_slow = std::getenv("ME_DRAWN_POSES_SLOW") != nullptr;
#if ME_HOST_CHECKS
DrawnPoses::Check DrawnPoses::check;
DrawnPoses::Check::~Check() {
    if (on) std::printf("ME_CHECK_DRAWN_POSES poses=%llu bones=%llu wrong=%llu on_game_thread=%llu\n",
                        (unsigned long long)poses, (unsigned long long)bones, (unsigned long long)wrong,
                        (unsigned long long)settled);
}
#endif

void DrawnPoses::add(const PosePlan& plan, std::vector<BoneXform>& out) {
    if (done_.load(std::memory_order_acquire) == count_) {
        publish();
        count_ = 0;
        done_.store(0, std::memory_order_relaxed);
    }
    if (count_ == jobs_.size()) jobs_.push_back(std::make_unique<Job>());
    auto& job = *jobs_[count_++];
    job.plan = plan;
    job.bones = BoneSet::first(plan.mesh->bones.size());
    job.out = &out;
    out.resize(plan.mesh->bones.size());
    job.taken.store(false, std::memory_order_release);
#if ME_HOST_CHECKS
    if (check.on) {
        game_work_.local.resize(out.size());
        evaluate_pose(plan, BoneSet::first(out.size()), game_work_.pose, game_work_.local.data());
        compose_pose(*plan.mesh, game_work_.local, job.expected);
    }
#endif
}

// Both readers can be settled first on unload. Only swap after acquiring the
// completion of every job, so a render worker never sees its plan change.
void DrawnPoses::publish() {
    for (size_t i = 0; i < count_; ++i) {
        auto& job = *jobs_[i];
        if (!job.retained) continue;
        std::swap(job.plan, job.retained->plan_);
        job.retained->pending_ = nullptr;
        job.retained = nullptr;
    }
}

RetainedPose::~RetainedPose() {
    if (pending_) pending_->settle();
}

void RetainedPose::settle() {
    if (pending_) pending_->settle();
    if (!plan_.mesh) return;
    PoseWork work;
    std::vector<BoneXform> local(plan_.mesh->bones.size());
    evaluate_pose(plan_, BoneSet::first(local.size()), work, local.data());
    compose_pose(*plan_.mesh, local, complete_);
    plan_.mesh = nullptr;
}

void DrawnPoses::limit(std::vector<BoneXform>& out, const std::vector<uint8_t>& used, RetainedPose& retained) {
    for (size_t i = 0; i < count_; ++i) {
        auto& job = *jobs_[i];
        if (job.out != &out) continue;
        if (retained.pending_) retained.pending_->settle();
        job.retained = &retained;
        retained.pending_ = this;
        // A game-thread settle may already have evaluated this job in full.
        if (job.taken.load(std::memory_order_acquire)) return;
        job.bones = {};
        const auto& plan = job.plan;
        const auto& skeleton = plan.mesh->bones;
        bool changed = false;
        const auto include = [&](int b) {
            while (b >= 0 && size_t(b) < skeleton.size() && !job.bones.has(b)) {
                changed = true;
                job.bones.set(b);
                b = skeleton[b].parent;
            }
        };
        for (int b : used) include(b);
        // An ancestor may itself be driven by a control. Its target can depend on
        // another limb, so close the set independently of the order of the controls.
        const auto limb = [&](const LimbPull& pull) {
            if (!job.bones.has(pull.arm) && !job.bones.has(pull.forearm) && !job.bones.has(pull.hand)) return;
            include(int(pull.arm));
            include(int(pull.forearm));
            include(int(pull.hand));
            include(pull.from);
        };
        const auto& look = plan.look;
        do {
            changed = false;
            for (const auto& pull : plan.limbs) limb(pull);
            for (const auto& foot : plan.feet) limb(foot);
            for (const auto& lid : look.lid_moves) {
                if (!job.bones.has(lid.bone)) continue;
                include(int(look.eye_joint));
                include(int(look.head.head));
                break;
            }
            if (look.head.head && job.bones.has(look.head.head)) include(int(look.head.chest));
        } while (changed);
        return;
    }
}

void DrawnPoses::run(Work& work) {
    if (done_.load(std::memory_order_acquire) == count_) return;
    for (size_t i = 0; i < count_; ++i) {
        auto& job = *jobs_[i];
        if (job.taken.exchange(true, std::memory_order_acq_rel)) continue;
        const auto& mesh = *job.plan.mesh;
        work.local.resize(mesh.bones.size());
        evaluate_pose(job.plan, job.bones, work.pose, work.local.data());
        auto& out = *job.out;
        const auto compose = [&](size_t b) {
            const int parent = mesh.bones[b].parent;
            out[b] = parent >= 0 && size_t(parent) < b ? xform_mul(out[size_t(parent)], work.local[b]) : work.local[b];
        };
        if (job.bones.count() == mesh.bones.size()) {
            for (size_t b = 0; b < mesh.bones.size(); ++b) compose(b);
        } else job.bones.each(compose);
#if ME_HOST_CHECKS
        if (check.on) {
            ++check.poses;
            check.bones += job.bones.count();
            job.bones.each([&](size_t b) {
                check.wrong += std::memcmp(&out[b], &job.expected[b], sizeof(BoneXform)) != 0;
            });
            check.settled += &work == &game_work_;
        }
#endif
        done_.fetch_add(1, std::memory_order_release);
    }
    // The other thread is inside its last pose, a fraction of a millisecond.
    while (done_.load(std::memory_order_acquire) != count_) {
        short_wait();
    }
}

}  // namespace amr
