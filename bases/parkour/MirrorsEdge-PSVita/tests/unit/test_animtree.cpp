// Unit tests for the animation tree's blend weights, sequence time advance and
// slot (SetActiveChild / custom anim) transitions.
#include <cmath>

#include "core/animtree.h"
#include "test.h"

using namespace amr;

namespace {

bool near(float a, float b, float tol = 1e-5f) { return std::fabs(a - b) <= tol; }

}  // namespace

// --- blend weights ----------------------------------------------------------
TEST(animtree_blend_snap) {
    AnimBlendState b;
    b.reset(3, 0);
    CHECK_EQ(b.child_count, 3);
    CHECK_NEAR(b.weight_of(0), 1.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.0f, 1e-5f);
    b.set_target(2, 0.0f);
    CHECK_EQ(b.target, 2);
    CHECK_NEAR(b.weight_of(0), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(2), 1.0f, 1e-5f);
    CHECK(!b.blending());
}

TEST(animtree_blend_cross_fade) {
    AnimBlendState b;
    b.reset(4, 0);
    b.set_target(2, 0.4f);
    CHECK(b.blending());
    b.tick(0.2f);
    CHECK_NEAR(b.weight_of(0), 0.5f, 1e-5f);
    CHECK_NEAR(b.weight_of(2), 0.5f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(3), 0.0f, 1e-5f);
    float sum = 0.0f;
    for (int i = 0; i < 4; ++i) sum += b.weight_of(i);
    CHECK_NEAR(sum, 1.0f, 1e-5f);
    b.tick(0.2f);
    CHECK(!b.blending());
    CHECK_NEAR(b.weight_of(0), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(2), 1.0f, 1e-5f);
}

TEST(animtree_blend_retarget_mid_fade) {
    AnimBlendState b;
    b.reset(2, 0);
    b.set_target(1, 1.0f);
    b.tick(0.25f);
    CHECK_NEAR(b.weight_of(0), 0.75f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.25f, 1e-5f);
    // The engine starts the new fade from the current weights, not from the
    // original target, so a rapid idle/run/idle transition never pops.
    b.set_target(0, 0.5f);
    b.tick(0.25f);
    CHECK_NEAR(b.weight_of(0), 0.875f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.125f, 1e-5f);
}

TEST(animtree_blend_rejects_bad_index) {
    AnimBlendState b;
    b.reset(2, 1);
    b.set_target(-1, 0.2f);
    b.set_target(5, 0.2f);
    CHECK_EQ(b.target, 1);
    CHECK_NEAR(b.weight_of(1), 1.0f, 1e-5f);
}

// --- sequence advance and end ----------------------------------------------
TEST(animtree_sequence_loop_wrap) {
    AnimSequenceState s;
    s.play(true, 1.0f, 0.0f);
    s.length = 1.0f;
    CHECK(!s.tick(0.6f, 1.0f));
    CHECK_NEAR(s.time, 0.6f, 1e-5f);
    CHECK(!s.tick(0.6f, 1.0f));
    CHECK_NEAR(s.time, 0.2f, 1e-5f);  // wrapped, still playing
    CHECK(s.playing);
}

TEST(animtree_sequence_end) {
    AnimSequenceState s;
    s.play(false, 1.0f, 0.0f);
    s.length = 1.0f;
    CHECK(!s.tick(0.5f, 1.0f));
    CHECK(s.tick(0.7f, 1.0f));  // reports the end once
    CHECK(!s.playing);
    CHECK_NEAR(s.time, 1.0f, 1e-5f);
    CHECK(!s.tick(0.1f, 1.0f));  // no second end
}

TEST(animtree_sequence_rate_and_global) {
    AnimSequenceState s;
    s.play(true, 2.0f, 0.0f);
    s.length = 2.0f;
    s.tick(0.25f, 1.0f);  // 2 * 0.25
    CHECK_NEAR(s.time, 0.5f, 1e-5f);
    s.tick(0.25f, 0.5f);  // 2 * 0.5 * 0.25
    CHECK_NEAR(s.time, 0.75f, 1e-5f);
    s.stop();
    CHECK(!s.tick(1.0f, 1.0f));
    CHECK_NEAR(s.time, 0.0f, 1e-5f);
}

TEST(animtree_sequence_set_position) {
    AnimSequenceState s;
    s.length = 2.0f;
    s.looping = true;
    s.set_position(2.5f);
    CHECK_NEAR(s.time, 0.5f, 1e-5f);
    s.looping = false;
    s.set_position(3.0f);
    CHECK_NEAR(s.time, 2.0f, 1e-5f);
    s.set_position(-1.0f);
    CHECK_NEAR(s.time, 0.0f, 1e-5f);
    CHECK(!s.playing);
}

// --- sequence playback rate -------------------------------------------------
TEST(animtree_loop_travel_measure) {
    std::vector<Vec3> straight{{0, 0, 0}, {0, 90, 0}, {0, 180, 0}};
    CHECK_NEAR(animtree_loop_travel(straight), 180.0f, 1e-4f);
    std::vector<Vec3> in_place{{2, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    CHECK_NEAR(animtree_loop_travel(in_place), 0.0f, 1e-5f);
    CHECK_NEAR(animtree_loop_travel({}), 0.0f, 1e-5f);
}

TEST(animtree_sequence_rate_scales_anim_ratescale) {
    // AliceL_Run: node Rate 1, AnimSequence.RateScale 1.1. The old live path
    // ignored RateScale; the effective rate must be 1.1.
    bool scaled = true;
    CHECK_NEAR(animtree_sequence_rate(1.0f, 1.1f, 0.0f, 0.7333f, 0.0f, true, &scaled), 1.1f,
               1e-5f);
    CHECK(!scaled);
    // Wonderland run bakes Rate 1.1 into the node and RateScale 1.0. The
    // speed sync still lands on the clip's 340.6 uu/s at rate 1.0.
    CHECK_NEAR(animtree_sequence_rate(1.1f, 1.0f, 261.1f, 0.7667f, 340.6f, true, &scaled), 1.1f,
               0.02f);
}

TEST(animtree_sequence_rate_keeps_original_cadence_at_any_ground_speed) {
    bool scaled = true;
    for (float speed : {40.f, 150.f, 400.f, 585.f}) {
        CHECK_NEAR(animtree_sequence_rate(1.f, 1.1f, 179.985f, .733333f, speed,
                                         true, &scaled), 1.1f, 1e-5f);
        CHECK(!scaled);
        CHECK_NEAR(animtree_sequence_rate(1.f, 1.2f, 146.278f, 1.233333f, speed,
                                         true, &scaled), 1.2f, 1e-5f);
    }
}

TEST(animtree_sequence_rate_leaves_idle_and_stopped) {
    bool scaled = true;
    // An idle's tiny sway is not a stride.
    CHECK_NEAR(animtree_sequence_rate(1.0f, 1.0f, 0.3f, 3.1f, 585.0f, true, &scaled), 1.0f,
               1e-5f);
    CHECK(!scaled);
    // Standing still keeps the authored rate (the run is fading out).
    CHECK_NEAR(animtree_sequence_rate(1.0f, 1.1f, 180.0f, 0.7333f, 0.0f, true, &scaled), 1.1f,
               1e-5f);
    CHECK(!scaled);
    // The host A/B switch restores the authored rate.
    CHECK_NEAR(animtree_sequence_rate(1.0f, 1.1f, 180.0f, 0.7333f, 585.0f, false, &scaled), 1.1f,
               1e-5f);
    CHECK(!scaled);
}

TEST(animtree_sequence_rate_preserves_authored_direction_and_scale) {
    bool scaled = true;
    CHECK_NEAR(animtree_sequence_rate(-2.f, 1.1f, 180.f, .7333f, 58500.f,
                                     true, &scaled), -2.2f, 1e-5f);
    CHECK(!scaled);
    CHECK_NEAR(animtree_sequence_rate(0.f, 1.1f, 180.f, .7333f, 6.f,
                                     true, &scaled), 0.f, 1e-5f);
}

TEST(animtree_slot_activate_and_return) {
    // BlendBySlot_Alice: child 0 is the static tree, child 1 is a dynamic slot.
    AnimBlendState slot;
    slot.reset(4, 0);
    // Script PlayCustomAnim -> SetActiveChild(1, 0.2)
    slot.set_target(1, 0.2f);
    slot.tick(0.1f);
    CHECK_NEAR(slot.weight_of(0), 0.5f, 1e-5f);
    CHECK_NEAR(slot.weight_of(1), 0.5f, 1e-5f);

    // The custom sequence ends: the slot fades back to the static child.
    slot.tick(0.1f);
    CHECK_NEAR(slot.weight_of(1), 1.0f, 1e-5f);
    slot.set_target(0, 0.2f);
    slot.tick(0.2f);
    CHECK_NEAR(slot.weight_of(0), 1.0f, 1e-5f);
    CHECK_NEAR(slot.weight_of(1), 0.0f, 1e-5f);
}

TEST(animtree_slot_never_loops_forever) {
    // A one-shot slot animation stops at its length and is reported once; the
    // owning slot then returns to its base child.
    AnimSequenceState custom;
    custom.play(false, 1.0f, 0.0f);
    custom.length = 0.5f;
    CHECK(!custom.tick(0.3f, 1.0f));
    CHECK(custom.tick(0.3f, 1.0f));
    CHECK(!custom.playing);
    CHECK_NEAR(custom.time, 0.5f, 1e-5f);

    AnimBlendState slot;
    slot.reset(2, 1);  // slot active at start
    slot.set_target(0, 0.1f);
    slot.tick(0.1f);
    CHECK_NEAR(slot.weight_of(0), 1.0f, 1e-5f);
}

// TV-0032 instant-notify-at-first-advance-start and
// instant-notify-at-advance-end-deferred: an advance fires keys in
// [from, to); a key at the end waits for the next advance.
TEST(animtree_tv0032_notify_window_is_start_inclusive_end_exclusive) {
    CHECK(anim_notify_fires(0.0f, 0.0f, 0.04375f, 0.966667f, false));
    CHECK(!anim_notify_fires(0.375f, 0.25f, 0.375f, 0.966667f, false));
    CHECK(anim_notify_fires(0.375f, 0.375f, 0.5f, 0.966667f, false));
    // A non-looping advance that reaches the end takes the end key; a
    // wrapped looping advance takes [from, length] and [0, to).
    CHECK(anim_notify_fires(0.966667f, 0.9f, 0.966667f, 0.966667f, false));
    CHECK(anim_notify_fires(0.95f, 0.9f, 0.05f, 1.0f, true));
    CHECK(anim_notify_fires(0.0f, 0.9f, 0.05f, 1.0f, true));
    CHECK(!anim_notify_fires(0.05f, 0.9f, 0.05f, 1.0f, true));
    CHECK(!anim_notify_fires(0.1f, 0.1f, 0.1f, 1.0f, false));  // no advance
}

TEST(animtree_tv0041_loop_wrap_keeps_playing_and_does_not_report_end) {
    AnimSequenceState sequence;
    sequence.length = 1.f;
    sequence.play(true, 1.f, 0.9375f);
    CHECK(!sequence.tick(0.125f, 1.f));
    CHECK_EQ(sequence.time, 0.0625f);
    CHECK(sequence.playing);

    sequence.play(false, 1.f, 0.9375f);
    CHECK(sequence.tick(0.125f, 1.f));
    CHECK_EQ(sequence.time, 1.f);
    CHECK(!sequence.playing);
}

TEST(animtree_unseen_pose_waits_for_a_full_second) {
    CHECK(!amr::defer_unseen_pose(4.f, 3.f, false));
    CHECK(amr::defer_unseen_pose(4.01f, 3.f, false));
    CHECK(!amr::defer_unseen_pose(4.01f, 3.f, true));
    CHECK(!amr::defer_unseen_pose(2.f, 3.f, false));
}
