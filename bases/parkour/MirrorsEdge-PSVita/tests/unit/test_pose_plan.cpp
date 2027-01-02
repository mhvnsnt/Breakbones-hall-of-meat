// The plan of a pose gives the same bytes for a few bones as for all of them.
#include <cstring>
#include <thread>

#include "core/animtree.h"
#include "core/detmath.h"
#include "core/drawn_poses.h"
#include "core/pose_plan.h"
#include "core/object_set.h"
#include "core/world.h"
#include "core/vm.h"
#include "test.h"

using namespace amr;

namespace {
constexpr int kBones = 70;  // more than one word of a BoneSet

struct Rig {
    SkelMesh mesh;
    AnimSequence sequences[3];
    std::vector<SeqBinding> clips;
    std::vector<float> aim_poses;
    BoneMask mask;
    PosePlan plan;
    uint32_t seed = 7;

    float number() {
        seed = seed * 1664525u + 1013904223u;
        return float(int(seed >> 16) - 32768) / 32768.f;
    }
    Quat turn() { return quat_normalize({number(), number(), number(), number() + 2.f}); }

    int clip(int which, float time) {
        ClipPose pose;
        pose.clip = &clips[size_t(which)];
        pose.mesh = pose.reference = &mesh;
        pose.time = time;
        pose.length = 1.f;
        pose.looping = true;
        if (which == 1) pose.options[0] = pose.options[1] = 1;
        plan.clips.push_back(pose);
        return int(plan.clips.size()) - 1;
    }
    PosePlan::Step& step(PosePlan::Do what, int into, float weight, int index = 0) {
        plan.steps.push_back({what, int16_t(into)});
        plan.steps.back().weight = weight;
        plan.steps.back().index = int16_t(index);
        return plan.steps.back();
    }

    Rig() {
        for (int b = 0; b < kBones; ++b) {
            SkelBone bone;
            bone.name = "b" + std::to_string(b);
            bone.parent = b ? (b - 1) / 2 : -1;
            bone.ref = {turn(), {number(), number(), number()}};
            mesh.bones.push_back(bone);
        }
        for (auto& sequence : sequences) {
            sequence.pc_keys = true;
            sequence.tracks.resize(kBones);
            for (auto& track : sequence.tracks)
                for (int key = 0; key < 4; ++key) {
                    track.pos.push_back({number(), number(), number()});
                    track.rot.push_back(turn());
                }
            auto& entry = clips.emplace_back(sequence);
            for (int b = 0; b <= kBones; ++b) entry.bone_track_offsets.push_back(b);
            for (int b = 0; b < kBones; ++b) entry.bone_tracks.push_back(b);
        }
        for (int b = 0; b < kBones; ++b) {
            mask.weight.push_back(b % 3 == 0 ? 0.f : b % 3 == 1 ? 1.f : .4f);
            if (b % 3 == 0) mask.none.set(size_t(b));
            if (b % 3 == 1) mask.all.set(size_t(b));
        }
        plan.mesh = plan.reference = &mesh;
        plan.poses = 4;
        plan.legs.push_back({0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1});
        // The base, turned by an aim, under a mask that keeps bone 4 at rest.
        step(PosePlan::Do::Clip, 2, .25f, clip(0, .3f)).link = 0;
        step(PosePlan::Do::Clip, 2, .75f, clip(1, .6f));
        for (int i = 0; i < 9 * 7; ++i) aim_poses.push_back(i % 7 == 3 ? .9f : number() * .2f);
        for (int x = 0; x < 3; ++x)
            for (int y = 0; y < 3; ++y) plan.aim_layout.pose[x][y] = (x * 3 + y) * 7 * int(sizeof(float));
        plan.aim_layout.move = 4 * int(sizeof(float));
        auto bones = std::make_shared<std::vector<AimBone>>();
        const auto* poses = reinterpret_cast<const uint8_t*>(aim_poses.data());
        *bones = {{0, -1, nullptr}, {1, 0, poses}, {4, 1, poses}, {9, 2, poses}};
        AimPose aim;
        aim.at[0] = -.3f;
        aim.at[1] = .6f;
        aim.bones = bones;
        plan.aims.push_back(aim);
        step(PosePlan::Do::Aim, 1, 1.f).a = 2;
        const size_t hide = plan.steps.size();
        step(PosePlan::Do::Hide, 3, 0.f, 4);
        step(PosePlan::Do::Clip, 3, 1.f, clip(2, .9f));
        plan.steps[hide].link = int16_t(plan.steps.size());
        step(PosePlan::Do::Bind, 3, 1.f, 4);
        auto& both = step(PosePlan::Do::Mask, 0, .5f);
        both.a = 1;
        both.b = 3;
        both.child2 = 1.f;
        both.mask = &mask;
        step(PosePlan::Do::Clip, 0, .5f, clip(0, .8f));
    }
};
}  // namespace

TEST(pose_plan_gives_a_bone_alone_the_bytes_of_the_whole_pose) {
    Rig rig;
    PoseWork whole_work, work;
    std::vector<BoneXform> whole(kBones), alone(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), whole_work, whole.data());
    for (size_t b = 0; b < kBones; ++b) {
        BoneSet one;
        one.set(b);
        evaluate_pose(rig.plan, one, work, alone.data());
        CHECK(!std::memcmp(&whole[b], &alone[b], sizeof alone[b]));
    }
    // Two halves, the second after the first has used the same memory.
    BoneSet half;
    for (size_t b = 0; b < kBones; b += 2) half.set(b);
    std::fill(alone.begin(), alone.end(), BoneXform{});
    evaluate_pose(rig.plan, half, work, alone.data());
    evaluate_pose(rig.plan, BoneSet::first(kBones).without(half), work, alone.data());
    CHECK(!std::memcmp(whole.data(), alone.data(), kBones * sizeof(BoneXform)));
}

// 00CF8D40: the bones at the edge of a mask turn in the space of the body, so
// the chest of an aiming guard does not swing with the hips of his run.
TEST(pose_plan_mask_mixes_rotations_in_the_space_of_the_body) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> local(kBones), run, aim, both;
    const auto body = [&](std::vector<BoneXform>& out) {
        evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
        compose_pose(rig.mesh, local, out);
    };
    const auto same = [](const Quat& a, const Quat& b) {
        return std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) > 1.f - 1e-5f;
    };
    const auto only = [&](int which) {
        rig.plan.clear();
        rig.plan.poses = 1;
        rig.step(PosePlan::Do::Clip, 0, 1.f, rig.clip(which, .3f));
    };
    only(0);
    body(run);
    only(2);
    body(aim);
    // Bone 5 is the spine: everything below it, from the second clip.
    BoneMask mask;
    std::vector<bool> chest(kBones);
    for (int b = 0; b < kBones; ++b) {
        chest[size_t(b)] = b == 5 || (b && chest[size_t(rig.mesh.bones[size_t(b)].parent)]);
        mask.weight.push_back(chest[size_t(b)] ? 1.f : 0.f);
        (chest[size_t(b)] ? mask.all : mask.none).set(size_t(b));
    }
    rig.plan.clear();
    rig.plan.poses = 3;
    rig.step(PosePlan::Do::Clip, 1, 1.f, rig.clip(0, .3f));
    rig.step(PosePlan::Do::Clip, 2, 1.f, rig.clip(2, .3f));
    auto& mix = rig.step(PosePlan::Do::Mask, 0, 1.f);
    mix.a = 1;
    mix.b = 2;
    mix.mask = &mask;
    for (const float child2 : {1.f, .4f}) {
        mix.child2 = child2;
        mask.body.clear();
        body(both);
        CHECK(!same(both[5].rot, anim_rotation(run[5].rot, aim[5].rot, child2, true)));  // bForceLocalSpaceBlend
        CHECK(mask.set_body({0, 2, 5}, rig.mesh));
        CHECK(!mask.turned.has(0) && !mask.turned.has(2) && mask.turned.has(5));
        body(both);
        for (size_t b = 0; b < kBones; ++b) {
            if (!chest[b]) CHECK(same(both[b].rot, run[b].rot));
            else if (child2 == 1.f) CHECK(same(both[b].rot, aim[b].rot));
        }
        CHECK(same(both[5].rot, anim_rotation(run[5].rot, aim[5].rot, child2, true)));
    }
    // The place of the bone is still mixed against its parent.
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
    PoseSampler sampler{.3f, 1.f, true, true};
    BoneXform from, to;
    sampler.sample(rig.sequences[0].tracks[5], 5, from);
    sampler.sample(rig.sequences[2].tracks[5], 5, to);
    CHECK_NEAR(local[5].pos.x, from.pos.x + (to.pos.x - from.pos.x) * .4f, 1e-5);
    // A list that lacks a parent, or a bone of another skeleton, is refused whole.
    CHECK(!mask.set_body({0, 5}, rig.mesh) && mask.body.empty() && !mask.turned.any());
    CHECK(!mask.set_body({0, 200}, rig.mesh) && mask.body.empty());
}

// 00CF56F0: root 0, hips 1, legs 2 and 3, spine 4, head 5, arm 6. The list of the edge compares each bone with the one
// before it, and holds every parent.
TEST(pose_plan_makes_a_mask_from_its_first_bones) {
    SkelMesh mesh;
    for (const int parent : {-1, 0, 1, 1, 1, 4, 4}) {
        mesh.bones.emplace_back();
        mesh.bones.back().parent = parent;
    }
    BoneMask mask;
    mask.weight.assign(108, 1.f);  // of another body
    CHECK(mask.set_branches({4}, false, mesh) == (std::vector<uint8_t>{0, 1, 4}));
    CHECK(mask.weight == (std::vector<float>{0, 0, 0, 0, 1, 1, 1}));
    CHECK(mask.none.has(3) && !mask.all.has(3) && mask.all.has(4) && !mask.none.has(4));
    CHECK(mask.set_branches({4}, true, mesh) == (std::vector<uint8_t>{0, 1, 4, 5}));  // only what hangs from it
    CHECK(mask.weight == (std::vector<float>{0, 0, 0, 0, 0, 1, 1}));
    CHECK(mask.set_branches({2, 5}, false, mesh) == (std::vector<uint8_t>{0, 1, 2, 3, 4, 5, 6}));
    CHECK(mask.set_branches({0}, false, mesh).empty());
    CHECK(mask.set_branches({}, false, mesh).empty() && mask.none.has(6));
}

TEST(pose_plan_gives_a_bone_alone_the_same_bytes_in_the_space_of_the_body) {
    Rig rig;
    CHECK(rig.mask.set_body({0, 1, 2, 4, 9}, rig.mesh));
    PoseWork whole_work, work;
    std::vector<BoneXform> whole(kBones), alone(kBones);
    for (auto& step : rig.plan.steps) {
        if (step.what != PosePlan::Do::Mask) continue;
        for (const float child2 : {1.f, .7f, 1e-6f, 0.f}) {
            step.child2 = child2;
            evaluate_pose(rig.plan, BoneSet::first(kBones), whole_work, whole.data());
            for (size_t b = 0; b < kBones; ++b) {
                BoneSet one;
                one.set(b);
                evaluate_pose(rig.plan, one, work, alone.data());
                CHECK(!std::memcmp(&whole[b], &alone[b], sizeof alone[b]));
            }
        }
    }
}

// pose_steps_slow.flag: the steps with their old code. Each set of bones in the memory that the set before has used.
TEST(pose_steps_give_the_bytes_of_the_old_steps) {
    Rig rig;
    const bool before = pose_steps_slow;
    PoseWork old_work, work;
    size_t moved = 0;
    const auto compare = [&] {
        for (int round = 0; round < 40; ++round) {
            BoneSet some;
            for (size_t b = 0; b < kBones; ++b)
                if (round == 0 || (b * 7 + size_t(round) * 13 + b * size_t(round)) % 5 < 2) some.set(b);
            std::vector<BoneXform> old(kBones), now(kBones);
            pose_steps_slow = true;
            evaluate_pose(rig.plan, some, old_work, old.data());
            pose_steps_slow = false;
            evaluate_pose(rig.plan, some, work, now.data());
            CHECK(!std::memcmp(old.data(), now.data(), kBones * sizeof(BoneXform)));
            for (size_t b = 0; b < kBones; ++b) {
                const auto& rest = rig.plan.reference->bones[b].ref;
                moved += some.has(b) && std::memcmp(&now[b], &rest, sizeof rest) != 0;
            }
        }
    };
    compare();
    CHECK(rig.mask.set_body({0, 1, 2, 4, 9}, rig.mesh));
    for (const float child2 : {1.f, .7f, 1e-6f, 0.f}) {
        for (auto& step : rig.plan.steps)
            if (step.what == PosePlan::Do::Mask) step.child2 = child2;
        compare();
    }
    for (auto& aim : rig.plan.aims) {
        const float at[] = {aim.at[0], aim.at[1]};
        for (const float x : {-1.f, 0.f, .3f})
            for (const float y : {-.6f, 0.f, .999f}) {
                aim.at[0] = x, aim.at[1] = y;
                compare();
            }
        aim.at[0] = at[0], aim.at[1] = at[1];
    }
    pose_steps_slow = before;
    CHECK(moved > 1000);
}

// The same worker can go from a full body to a smaller mesh and back.
// A Bind still writes its bone when the clip behind it was asked for none.
TEST(pose_plan_reuses_weights_across_skeleton_sizes_and_a_bind) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> out(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, out.data());
    const auto full = rig.mesh.bones;
    rig.mesh.bones.resize(3);
    rig.plan.steps.clear();
    rig.plan.poses = 1;
    rig.step(PosePlan::Do::Clip, 0, 1.f, rig.clip(1, .2f));
    evaluate_pose(rig.plan, BoneSet::first(3), work, out.data());

    rig.mesh.bones = full;
    rig.plan.steps.clear();
    rig.step(PosePlan::Do::Hide, 0, 0.f, 67).link = 2;
    rig.step(PosePlan::Do::Clip, 0, 1.f, rig.clip(0, .4f));
    rig.step(PosePlan::Do::Bind, 0, 1.f, 67);
    BoneSet asked;
    asked.set(67);
    const auto before = out;
    PoseWork fresh;
    auto expected = before;
    evaluate_pose(rig.plan, asked, fresh, expected.data());
    evaluate_pose(rig.plan, asked, work, out.data());
    CHECK(std::memcmp(&before[67], &expected[67], sizeof(BoneXform)) != 0);
    CHECK(!std::memcmp(expected.data(), out.data(), kBones * sizeof(BoneXform)));
}

TEST(pose_plan_hides_only_the_branch_behind_the_node) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> before(kBones), after(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, before.data());
    for (auto& key : rig.sequences[2].tracks[4].pos) key = {9, 9, 9};  // hidden, bone 4 of clip 2
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, after.data());
    CHECK(!std::memcmp(before.data(), after.data(), kBones * sizeof(BoneXform)));
    for (auto& key : rig.sequences[2].tracks[7].pos) key = {9, 9, 9};  // seen through the mask
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, after.data());
    for (size_t b = 0; b < kBones; ++b)
        CHECK_EQ(std::memcmp(&before[b], &after[b], sizeof(BoneXform)) != 0, b == 7);
}

TEST(pose_plan_discards_the_root_and_swings_the_first_bone) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> plain(kBones), out(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, plain.data());
    rig.plan.discard_root = true;
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, out.data());
    CHECK(!std::memcmp(&out[0], &rig.mesh.bones[0].ref, sizeof out[0]));
    CHECK(!std::memcmp(&out[1], &plain[1], sizeof out[1] * (kBones - 1)));
    rig.plan.swings = true;
    rig.plan.swing.grip = 1.f;
    rig.plan.swing.grip_shift = {0, 0, 3};
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, out.data());
    const auto& ref = rig.mesh.bones[0].ref;
    const auto shift = quat_rotate(ref.rot, {0, 0, 3});
    CHECK_EQ(out[0].pos.z, ref.pos.z + shift.z);
    CHECK(!std::memcmp(&out[1], &plain[1], sizeof out[1] * (kBones - 1)));
}

TEST(pose_plan_turns_one_bone_in_the_order_of_the_controls) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> plain(kBones), out(kBones), alone(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, plain.data());
    const Quat first = quat_from_rot({0, 4000, 0}), second = quat_from_rot({0, 0, 9000});
    rig.plan.turns = {{2, first, 1.f}, {2, second, 1.f}};
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, out.data());
    const auto want = quat_mul(quat_mul(plain[2].rot, first), second);
    CHECK(!std::memcmp(&out[2].rot, &want, sizeof want));
    CHECK(!std::memcmp(&out[2].pos, &plain[2].pos, sizeof out[2].pos));
    for (size_t b = 0; b < kBones; ++b) CHECK(b == 2 || !std::memcmp(&out[b], &plain[b], sizeof out[b]));
    // Asked alone it is the same bone, and a question about another bone leaves it.
    BoneSet one;
    one.set(2);
    evaluate_pose(rig.plan, one, work, alone.data());
    CHECK(!std::memcmp(&alone[2], &out[2], sizeof out[2]));
    BoneSet other;
    other.set(1);
    evaluate_pose(rig.plan, other, work, alone.data());
    CHECK(!std::memcmp(&alone[2], &out[2], sizeof out[2]));
    rig.plan.clear();
    CHECK(rig.plan.turns.empty());
}

// The poses of a picture, taken by the render job and by a game thread that needs them done.
TEST(drawn_poses_are_the_same_on_whichever_thread) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> local(kBones), pose;
    const auto now = [&] {
        evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
        compose_pose(rig.mesh, local, pose);
        return pose;
    };
    DrawnPoses drawn;
    constexpr size_t kCast = 5;
    for (int picture = 0; picture < 200; ++picture) {
        std::vector<BoneXform> out[kCast], want[kCast];
        const size_t cast = size_t(picture) % (kCast + 1);
        for (size_t i = 0; i < cast; ++i) {
            rig.plan.clips[0].time = float(picture * 7 + int(i)) * .003f;
            want[i] = now();
            drawn.add(rig.plan, out[i]);
            CHECK_EQ(out[i].size(), size_t(kBones));
        }
        std::thread render([&] {
            detmath::configure_fp();
            drawn.finish();
        });
        rig.plan.clips[0].time = 0.f;  // the tree goes on
        if (picture % 3) PlanReader::settle_all();
        if (picture % 3 == 1)
            for (size_t i = 0; i < cast; ++i) CHECK(!std::memcmp(out[i].data(), want[i].data(), kBones * sizeof(BoneXform)));
        render.join();
        for (size_t i = 0; i < cast; ++i) CHECK(!std::memcmp(out[i].data(), want[i].data(), kBones * sizeof(BoneXform)));
    }
}

TEST(drawn_poses_never_wait_for_a_render_job) {
    Rig rig;
    std::vector<BoneXform> out;
    {
        DrawnPoses drawn;
        drawn.add(rig.plan, out);
        const PosePlan before = rig.plan;
        rig.plan.clear();
        drawn.settle();
        rig.plan = before;
    }
    PoseWork work;
    std::vector<BoneXform> local(kBones), want;
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
    compose_pose(rig.mesh, local, want);
    CHECK(!std::memcmp(out.data(), want.data(), kBones * sizeof(BoneXform)));
    PlanReader::settle_all();  // the reader is gone
}

TEST(drawn_poses_sparse_controls_match_the_whole_pose) {
    Rig rig;
    auto& plan = rig.plan;
    // The wrist target is on a different branch. The other pull depends on
    // this arm, so it must also work when the controls are visited in reverse.
    plan.limbs.push_back({3, 7, 15, 62, {.2f, .4f, .6f}, {0, 0, 1}, false, .8f});
    plan.limbs.push_back({4, 9, 19, 7, {1, 0, 0}, {0, 0, 1}, true, .7f});
    plan.feet.push_back({5, 11, 23, 55, {0, 1, 0}, {1, 0, 0}, false, 1.f});
    auto& look = plan.look;
    look.head.head = 13;
    look.head.chest = 12;
    look.head.yaw_strength = .5f;
    look.head.least = -5000;
    look.head.most = 5000;
    look.lid_moves.push_back({27, false, 1.f, 1.f});
    look.eye_joint = 28;
    look.target = {1, 2, 3};
    look.lids.rise[0] = 1.f;
    look.lids.fall[0] = -1.f;

    DrawnPoses drawn;
    RetainedPose retained;
    std::vector<BoneXform> sparse, whole;
#if ME_HOST_CHECKS
    const auto wrong = DrawnPoses::check.wrong.load();
#endif
    for (uint8_t bone : {3, 7, 15, 9, 5, 11, 23, 27, 13, 39}) {
        plan.clips[0].time += .03f;
        drawn.add(plan, sparse);
        drawn.limit(sparse, {bone}, retained);
        drawn.finish();
        retained.read(whole);
        CHECK(!std::memcmp(&sparse[bone], &whole[bone], sizeof(BoneXform)));
    }
#if ME_HOST_CHECKS
    CHECK_EQ(DrawnPoses::check.wrong.load(), wrong);
#endif
}

TEST(drawn_poses_settle_before_tree_removal_even_when_assets_stay) {
    Linker linker;
    Vm vm(linker);
    World world(linker, vm);
    Object component{};
    struct Observe : PlanReader {
        World* world = nullptr;
        bool pending = false, before = false;
        void settle() override {
            if (pending) before = animtree_runtime_count(*world) == 1;
            pending = false;
        }
    } reader;
    reader.world = &world;
    for (int path = 0; path < 3; ++path) {
        CHECK(animtree_runtime(world, &component));
        reader.pending = true;
        reader.before = false;
        if (path == 0) animtree_reset_component(world, &component);
        if (path == 1) animtree_release_world(world);
        if (path == 2) animtree_remove_level(world, ObjectSet{&component});
        CHECK(reader.before);
        CHECK_EQ(animtree_runtime_count(world), size_t(0));
    }
}

// UTdSkelControlRecoil of AT_C1P. Made-up arms, and what the machine code of the PC (GOG 012229D0) makes of them.
TEST(arm_recoil_bends_the_arm_like_the_pc) {
    struct Row {
        BoneXform arm, forearm, hand;
        float back;
        Vec3 elbow;
        bool bone_from_hand, joint_flipped;
        Vec3 arm_x, arm_y, forearm_x, forearm_y, forearm_at, hand_at;
    };
    const Row rows[] = {
        {{{-0.40630f, -0.39572f, 0.23073f, -0.79062f}, {-0.82305f, -12.95032f, 6.31978f}}, {{0.08738f, -0.54913f,
         -0.74567f, 0.36712f}, {-2.61172f, 6.02778f, 28.41393f}}, {{0.50331f, 0.01848f, 0.85815f, -0.09952f},
         {2.49236f, -25.14272f, 6.83648f}}, -2.436f, {-9.29679f, 0.74145f, 0.75746f}, false, false, {0.71809f,
         -0.48862f, 0.49556f}, {0.02098f, 0.72694f, 0.68637f}, {-0.79065f, 0.50529f, 0.34575f}, {0.54772f, 0.83609f,
         0.03062f}, {20.1199f, -27.19933f, 20.77197f}, {-0.57510f, -13.97355f, 29.82191f}},
        {{{0.08182f, 0.31423f, 0.94004f, -0.10425f}, {-1.49556f, 5.93223f, -3.49904f}}, {{-0.14112f, 0.54870f,
         -0.21336f, 0.79591f}, {12.93148f, 20.72596f, 8.99053f}}, {{-0.40802f, -0.26398f, 0.83400f, 0.26128f},
         {26.98887f, 0.57378f, -8.10408f}}, 3.f, {0.f, 0.f, 10.f}, true, false, {0.45348f, 0.32751f, -0.82890f},
         {-0.07814f, 0.94106f, 0.32907f}, {-0.04524f, 0.40089f, 0.91500f}, {-0.82940f, 0.49545f, -0.25808f},
         {-13.30269f, -2.59452f, 18.0765f}, {-12.02751f, -13.89394f, -7.71306f}},
        {{{0.38112f, -0.44946f, 0.05464f, -0.80606f}, {0.35297f, 4.88571f, 1.82867f}}, {{-0.00095f, -0.73887f,
         0.66950f, 0.07633f}, {12.0273f, 25.94738f, 6.35340f}}, {{-0.64914f, 0.72535f, 0.22871f, 0.01306f},
         {20.37231f, 11.0355f, -4.20615f}}, 8.f, {0.f, 0.f, 10.f}, false, true, {0.2834f, 0.52151f, -0.80480f},
         {-0.71648f, -0.44267f, -0.53915f}, {-0.71007f, 0.64775f, 0.27604f}, {0.66773f, 0.49507f, 0.55589f},
         {8.65214f, 20.1665f, -21.74906f}, {-8.06869f, 35.41987f, -15.2488f}},
        {{{-0.71237f, -0.11146f, 0.53924f, 0.43509f}, {1.11417f, -3.64392f, 4.51993f}}, {{0.32799f, -0.44154f,
         0.68865f, 0.47245f}, {19.21751f, 4.23127f, 8.63405f}}, {{-0.32653f, 0.81178f, -0.41879f, -0.24290f},
         {-11.12518f, -27.67873f, 1.4681f}}, 0.f, {1.57146f, -5.85146f, -1.25135f}, true, true, {0.04895f, -0.61540f,
         0.78669f}, {0.00880f, -0.78734f, -0.61645f}, {-0.42058f, -0.65175f, 0.63112f}, {0.25921f, -0.75297f,
         -0.60484f}, {0.05858f, 9.57503f, -12.38889f}, {12.62019f, 29.04097f, -31.23882f}},
        {{{-0.72500f, -0.48581f, -0.46938f, 0.13424f}, {11.18676f, 4.08372f, 6.10891f}}, {{0.11242f, 0.52219f,
         0.56009f, 0.63322f}, {6.43652f, 13.27294f, -19.60095f}}, {{-0.52741f, 0.13536f, -0.55598f, -0.62800f},
         {21.7482f, -0.09566f, 12.0872f}}, -20.f, {0.f, 0.f, 10.f}, false, false, {0.29581f, -0.35430f, 0.88710f},
         {-0.94072f, -0.26938f, 0.20609f}, {-0.40365f, -0.83166f, 0.38131f}, {-0.70243f, 0.54875f, 0.45326f},
         {18.44338f, -4.60383f, 27.87275f}, {8.39981f, -25.29687f, 37.36058f}},
        {{{-0.13960f, -0.12400f, -0.95764f, -0.21920f}, {10.58125f, 6.33699f, 8.33123f}}, {{0.81284f, -0.20970f,
         -0.54341f, 0.00231f}, {-16.99362f, 20.1967f, 3.60687f}}, {{0.31238f, 0.19587f, 0.18574f, -0.91079f},
         {-22.93684f, 0.86725f, -14.30262f}}, 60.f, {0.f, 0.f, 10.f}, true, false, {-0.31788f, 0.94399f, 0.08847f},
         {-0.89359f, -0.32948f, 0.30482f}, {0.50121f, 0.33421f, 0.79817f}, {-0.74314f, -0.30629f, 0.59490f},
         {19.05223f, -18.80955f, 5.96618f}, {5.49714f, -27.84828f, -15.62031f}},
        {{{-0.11583f, 0.59004f, 0.09888f, -0.79287f}, {-1.32478f, 4.68583f, -1.56822f}}, {{-0.75513f, -0.51533f,
         -0.15673f, -0.37367f}, {-13.43809f, -15.36792f, -19.57319f}}, {{-0.55585f, 0.33230f, -0.74620f, 0.15420f},
         {-15.37912f, 21.15492f, 14.20148f}}, -2.436f, {-5.18225f, 5.41427f, -1.51720f}, false, true, {0.33142f,
         -0.34837f, -0.87680f}, {0.93537f, -0.00026f, 0.35366f}, {-0.00964f, -0.88693f, 0.46179f}, {-0.94317f,
         -0.14533f, -0.29883f}, {8.05006f, -5.16582f, -26.36584f}, {7.76309f, -31.56213f, -12.62239f}},
        {{{0.43136f, 0.74181f, 0.47422f, -0.19684f}, {-4.60137f, -11.93293f, -0.60630f}}, {{-0.30201f, -0.64090f,
         -0.35678f, -0.60888f}, {-5.58661f, 13.87776f, 21.87486f}}, {{0.42441f, 0.13992f, -0.89416f, -0.02781f},
         {4.73758f, 24.04491f, -3.20484f}}, 3.f, {0.f, 0.f, 10.f}, true, true, {-0.69637f, -0.67844f, 0.23404f},
         {-0.33739f, 0.59730f, 0.72758f}, {-0.69631f, -0.67842f, 0.23425f}, {-0.56332f, 0.31434f, -0.76409f},
         {13.85187f, 6.04623f, -6.81429f}, {31.06197f, 22.81419f, -12.60408f}},
        {{{-0.30357f, 0.07030f, 0.46746f, 0.82726f}, {3.77174f, 1.58593f, 3.45711f}}, {{-0.57692f, 0.12770f,
         -0.61577f, -0.52121f}, {-2.48686f, 13.72504f, 19.20857f}}, {{0.06899f, 0.90174f, 0.42671f, 0.00177f},
         {14.05935f, 15.13246f, 3.48869f}}, 8.f, {0.f, 0.f, 10.f}, false, false, {-0.23023f, 0.82213f, 0.52066f},
         {-0.91352f, 0.00179f, -0.40678f}, {-0.57882f, -0.32557f, 0.74763f}, {-0.81095f, 0.13365f, -0.56964f},
         {-1.69816f, 21.09794f, 15.82206f}, {-13.82357f, 14.27766f, 31.48368f}},
        {{{-0.32611f, -0.09523f, -0.82162f, -0.45773f}, {3.20570f, -6.98f, 4.07383f}}, {{-0.44338f, 0.28293f,
         0.35140f, -0.77451f}, {24.70418f, 6.93116f, 0.04126f}}, {{-0.46666f, 0.63875f, -0.13020f, -0.59771f},
         {-6.33179f, -5.59412f, -22.2054f}}, 0.f, {-5.84864f, -2.48889f, 1.13918f}, true, false, {0.58386f,
         -0.48254f, -0.65288f}, {0.80457f, 0.45136f, 0.38591f}, {0.94047f, -0.31240f, 0.13383f}, {0.33972f, 0.87564f,
         -0.34327f}, {-11.77962f, 5.39970f, 20.82262f}, {-34.12383f, 12.82203f, 17.64288f}},
        {{{0.39786f, -0.06955f, 0.88766f, -0.22115f}, {-4.18748f, -2.87707f, 7.61576f}}, {{-0.04654f, -0.40443f,
         0.87147f, -0.27349f}, {-11.15688f, -6.94851f, 25.02649f}}, {{0.04555f, -0.54021f, 0.07883f, -0.83658f},
         {26.67922f, 2.21836f, -7.56297f}}, -20.f, {0.f, 0.f, 10.f}, false, true, {0.69202f, 0.30548f, 0.65404f},
         {-0.12617f, 0.94328f, -0.30707f}, {0.04985f, 0.91908f, -0.39088f}, {-0.72204f, 0.30357f, 0.62168f},
         {15.36817f, 5.75898f, 26.1111f}, {16.75512f, 31.32712f, 15.23694f}},
        {{{0.77869f, 0.00724f, 0.26557f, 0.56837f}, {8.53081f, -1.26338f, 4.54089f}}, {{-0.57566f, -0.74096f,
         -0.01417f, -0.34551f}, {-6.36433f, 21.00549f, -16.48565f}}, {{0.04457f, -0.68127f, -0.71454f, -0.15265f},
         {13.76426f, -15.00533f, -9.62943f}}, 25.f, {0.f, 0.f, 10.f}, true, true, {0.72826f, -0.31450f, -0.60886f},
         {0.45124f, -0.44858f, 0.77145f}, {0.26505f, 0.79786f, 0.54143f}, {0.34204f, -0.60280f, 0.72085f},
         {-11.46392f, 7.37147f, 21.24903f}, {-17.43403f, -10.59988f, 9.05357f}},
    };
    SkelMesh mesh;
    for (int parent : {-1, 0, 1, 2}) mesh.bones.push_back({"", parent, {}});
    const auto apart = [](Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
    float turned = 0.f, moved = 0.f, hand = 0.f, bent = 0.f;
    for (const auto& row : rows) {
        LimbPull recoil{1, 2, 3, 3, {row.back, 0, 0}, row.elbow, true, 1.f, row.bone_from_hand, row.joint_flipped, true};
        std::vector<BoneXform> local = {{}, row.arm, row.forearm, row.hand};
        const auto arm = row.arm.rot, held = quat_mul(quat_mul(arm, row.forearm.rot), row.hand.rot);
        recoil.apply(mesh, local.data());
        const auto low = xform_mul(local[1], local[2]), wrist = xform_mul(low, local[3]);
        const auto axis = [](const Quat& q, Vec3 a) { return quat_rotate(q, a); };
        const Vec3 x{1, 0, 0}, y{0, 1, 0};
        turned = std::max({turned, apart(axis(local[1].rot, x), row.arm_x), apart(axis(local[1].rot, y), row.arm_y),
                           apart(axis(low.rot, x), row.forearm_x), apart(axis(low.rot, y), row.forearm_y)});
        moved = std::max({moved, apart(low.pos, row.forearm_at), apart(wrist.pos, row.hand_at), apart(local[1].pos, row.arm.pos)});
        hand = std::max({hand, apart(axis(wrist.rot, x), axis(held, x)), apart(axis(wrist.rot, y), axis(held, y))});
        bent = std::max(bent, apart(axis(arm, x), row.arm_x));
    }
    std::printf("    largest gap: axes %.5f, places %.5f, turn of the hand %.5f\n", turned, moved, hand);
    CHECK(turned < 5e-4f);  // one unit of an angle of the engine is 1e-4
    CHECK(moved < 2e-3f);
    CHECK(hand < 1e-4f);
    CHECK(bent > .5f);  // the upper arm does turn
}

TEST(drawn_poses_retained_plan_survives_either_reader_settling_first) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> local(kBones), want, whole, sparse;
    RetainedPose retained;
    DrawnPoses drawn;
    for (int i = 0; i < 36; ++i) {
        rig.plan.clips[0].time = .01f * i;
        evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
        compose_pose(rig.mesh, local, want);
        drawn.add(rig.plan, sparse);
        drawn.limit(sparse, {3}, retained);
        std::thread render([&] {
            detmath::configure_fp();
            drawn.finish();
        });
        if (i % 3 == 0) drawn.settle();
        if (i % 3 == 1) PlanReader::settle_all();
        retained.read(whole);
        render.join();
        CHECK_EQ(whole.size(), want.size());
        CHECK(!std::memcmp(whole.data(), want.data(), kBones * sizeof(BoneXform)));
    }
}
