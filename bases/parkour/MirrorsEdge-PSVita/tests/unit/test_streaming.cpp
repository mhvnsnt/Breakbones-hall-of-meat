// Streaming request, visibility and failure transitions, package loading
// and collection. The late-load cases use the optional SP00 data stage.
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/actor_collision.h"
#include "core/arrival_timing.h"
#include "core/checkpoint.h"
#include "core/collision.h"
#include <cstring>
#include "core/instance.h"
#include "core/me_campaign.h"
#include "core/me_sp01.h"
#include "core/streaming.h"
#include "core/world.h"
#include "test.h"
#include "pkg_builder.h"
#include "core/script.h"

using namespace amr;
using namespace amrtest;

namespace {

bool has_action(const std::vector<StreamingState::Action>& actions, size_t index,
                StreamingState::ActionKind kind) {
    for (const StreamingState::Action& a : actions)
        if (a.index == index && a.kind == kind) return true;
    return false;
}

}  // namespace

TEST(me_stream_admission_rechecks_changed_providers_after_a_pause) {
    constexpr auto replay = [] {
        StreamProviders scan;
        size_t seen = 0;
        const auto match = [&](size_t i) { return i == seen++; };
        const auto expired = [] { return true; };
        if (scan.check(1, 39, match, expired) != StreamProviders::Pending || seen != 16) return false;
        if (scan.check(1, 39, match, expired) != StreamProviders::Pending || seen != 32) return false;
        if (scan.check(1, 39, match, expired) != StreamProviders::Same || seen != 39) return false;

        // A provider in the first batch leaves while the second batch waits.
        seen = 0;
        if (scan.check(2, 39, match, expired) != StreamProviders::Pending) return false;
        if (scan.check(3, 39, [](size_t i) { return i != 3; }, expired) != StreamProviders::Changed) return false;
        seen = 0;
        return scan.check(4, 39, match, [] { return false; }) == StreamProviders::Same && seen == 39;
    };
    static_assert(replay());
    CHECK(replay());
}

TEST(streaming_arrival_accounts_nested_reads_once_and_restores_owner) {
    using Phase = ArrivalPhase;
    ArrivalTiming timing(100);
    auto outer = timing.enter(Phase::Instantiate, 105);
    auto nested = timing.enter(Phase::Read, 115);
    timing.enter(nested, 132);
    timing.enter(outer, 152);
    timing.enter(Phase::Other, 160);
    CHECK_EQ(timing[Phase::Instantiate], 30u);
    CHECK_EQ(timing[Phase::Read], 17u);
    CHECK_EQ(timing[Phase::Other], 13u);
    uint64_t sum = 0;
    for (auto part : timing.us) sum += part;
    CHECK_EQ(sum, timing.total());
    CHECK_EQ(sum, 60u);
    CHECK(!arrival_timing);
    {
        ArrivalTick tick;
        ArrivalZone zone(Phase::Unload);
        try {
            ArrivalTick inner;
            ArrivalZone gc(Phase::GC);
            throw 1;
        } catch (int) {}
        CHECK(arrival_timing == &tick.timing);
        CHECK(tick.timing.phase == Phase::Unload);
    }
    CHECK(!arrival_timing);
}

TEST(streaming_owner_excludes_gaps_and_other_levels) {
    ArrivalProfile arrival;
    ArrivalTiming a(5);
    a.enter(ArrivalPhase::Read, 5);
    auto b = a;
    b.enter(ArrivalPhase::Other, 20);
    b.card_bytes = 40;
    b.card_reads = 1;
    arrival.add("first", a, b);
    b.enter(ArrivalPhase::Link, 1000);
    auto c = b;
    c.enter(ArrivalPhase::Other, 1007);
    arrival.add("second", b, c);
    CHECK_EQ(arrival.sum.total(), 22u);
    CHECK_EQ(arrival.sum[ArrivalPhase::Read], 15u);
    CHECK_EQ(arrival.sum[ArrivalPhase::Link], 7u);
    CHECK_EQ(arrival.sum.card_bytes, 40u);
    CHECK_EQ(arrival.longest, 15u);
    CHECK(std::string(arrival.label) == "first");
    ArrivalProfile departure;
    {
        ArrivalBlock block(departure, "clear", ArrivalPhase::Unload);
        arrival_read(7);
    }
    CHECK(!arrival_timing && departure.sum.card_bytes == 7 && departure.sum.card_reads == 1);
    CHECK_EQ(arrival.sum.card_reads, 1u);
}

TEST(streaming_departures_follow_descriptor_visits) {
    StreamingState state;
    StreamVisits drops;
    for (auto name : {"first", "second", "third"}) state.add_level(name, name, true);
    for (auto name : {"third", "first", "second"}) state.release_request(name);
    for (unsigned tick = 0; tick <= 29; ++tick) {
        const bool gone = tick >= 24;
        CHECK_EQ(drops.visit(true, gone), tick == 29);
        CHECK_EQ(drops.counter(), gone ? 29 - tick : 0u);
        CHECK(drops.visit(false, true));
        CHECK(!drops.visit(false, false));
        CHECK_EQ(drops.counter(), gone ? 29 - tick : 0u);
        auto actions = state.plan();
        drops.begin_tick();
        drops.select(actions);
        const auto phase = tick % 11;
        CHECK_EQ(actions.size(), size_t(!gone && phase < 2));
        if (actions.empty()) continue;
        auto a = actions.front();
        CHECK_EQ(a.index, size_t(tick / 11));
        CHECK(a.kind == (phase ? StreamingState::ActionKind::kUnload : StreamingState::ActionKind::kHide));
        state.begin_action(a);
        if (phase) state.unloaded(a.index);
        else drops.consume();
    }
}

// A level waits for the memory of the display. Two others have to go: both hide before the first of them is cleared,
// since the clear waits for the level that waits.
TEST(streaming_a_level_without_room_lets_all_that_leave_hide_first) {
    using Kind = StreamingState::ActionKind;
    StreamingState state;
    StreamVisits visits;
    for (auto name : {"first", "second"}) state.add_level(name, name, true);
    state.add_level("new", "new");
    for (auto name : {"first", "second"}) state.release_request(name);
    state.request("new", true);
    std::vector<size_t> hidden;
    for (unsigned tick = 0; tick < 23; ++tick) {
        auto actions = state.plan();
        visits.begin_tick();
        visits.select(actions, true);
        if (actions.empty() || actions.front().kind != Kind::kHide) continue;
        CHECK(visits.eligible());
        hidden.push_back(actions.front().index);
        state.begin_action(actions.front());
        visits.consume();
    }
    CHECK((hidden == std::vector<size_t>{0, 1}));
}

TEST(streaming_one_visit_per_eleven_ticks_including_after_the_last_member) {
    StreamVisits visits;
    StreamingState levels;
    const auto old = levels.add_level("old", "old", true);
    levels.add_level("new", "new");
    levels.release_request("old");
    for (unsigned tick = 0; tick <= 22; ++tick) {
        visits.begin_tick();
        if (tick == 7) levels.request("new", true);
        auto actions = levels.plan();
        visits.select(actions);
        CHECK_EQ(actions.size(), size_t(tick == 0 || tick == 1 || tick == 11 || tick == 22));
        if (actions.empty()) continue;
        if (tick == 1) {
            CHECK(actions.front().kind == StreamingState::ActionKind::kUnload);
            levels.unloaded(old);
        } else {
            CHECK(visits.eligible());
            if (!tick) levels.begin_action(actions.front());
            else CHECK(actions.front().kind == StreamingState::ActionKind::kLoad);
            visits.consume();
        }
    }
}

TEST(streaming_initial_levels_start_loaded_and_visible) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Doctor_Ins", "Chapter1_L1_Doctor_Ins", true);
    CHECK_EQ(i, size_t(0));
    std::vector<StreamingState::Action> a = s.update();
    CHECK(a.empty());
    CHECK(s.is_loaded("Chapter1_L1_Doctor_Ins"));
    CHECK(s.is_visible("Chapter1_L1_Doctor_Ins"));
    CHECK(s.all_loaded({"Chapter1_L1_Doctor_Ins"}));
    CHECK(s.all_visible({"Chapter1_L1_Doctor_Ins"}));
}

TEST(streaming_kismet_request_loads_then_shows) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Sound_01", "Chapter1_L1_Sound_01");
    CHECK(s.request("Chapter1_L1_Sound_01", true));
    std::vector<StreamingState::Action> a = s.update();
    CHECK_EQ(a.size(), size_t(1));
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    CHECK(!s.is_loaded("Chapter1_L1_Sound_01"));
    CHECK(!s.is_visible("Chapter1_L1_Sound_01"));

    s.loaded(i);
    CHECK(s.is_loaded("Chapter1_L1_Sound_01"));
    a = s.update();
    CHECK_EQ(a.size(), size_t(1));
    CHECK(has_action(a, i, StreamingState::ActionKind::kShow));
    CHECK(s.is_visible("Chapter1_L1_Sound_01"));
    CHECK(s.update().empty());
}

TEST(streaming_load_without_visibility_stays_hidden) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Music_01", "Chapter1_L1_Music_01");
    CHECK(s.request("Chapter1_L1_Music_01", false));
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    s.loaded(i);
    CHECK(s.update().empty());
    CHECK(s.is_loaded("Chapter1_L1_Music_01"));
    CHECK(!s.is_visible("Chapter1_L1_Music_01"));
}

TEST(streaming_volume_coverage_requests_load_and_visibility) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Roof_01", "Chapter1_L1_Roof_01");
    CHECK(s.volume_request("Chapter1_L1_Roof_01", true, true));
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    s.loaded(i);
    a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kShow));
    CHECK(s.is_visible("Chapter1_L1_Roof_01"));

    // Hiding is applied immediately; collection waits for the caller to service kUnload.
    s.clear_volume_requests();
    a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kHide));
    CHECK(s.is_loaded("Chapter1_L1_Roof_01"));
    CHECK(!s.is_visible("Chapter1_L1_Roof_01"));
}

TEST(streaming_kismet_request_survives_volume_loss) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Minge_01", "Chapter1_L1_Minge_01");
    s.request("Chapter1_L1_Minge_01", true);
    s.loaded(i);
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kShow));
    s.clear_volume_requests();
    CHECK(s.update().empty());
    CHECK(s.is_visible("Chapter1_L1_Minge_01"));
    CHECK(s.release_request("Chapter1_L1_Minge_01"));
    a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kHide));
}

TEST(streaming_failed_level_is_not_retried) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_Missing", "Chapter1_L1_Missing");
    s.request("Chapter1_L1_Missing", true);
    std::vector<StreamingState::Action> a = s.update();
    CHECK(has_action(a, i, StreamingState::ActionKind::kLoad));
    s.failed(i);
    CHECK(s.update().empty());
    CHECK(!s.is_loaded("Chapter1_L1_Missing"));
    CHECK(s.any_failed({"Chapter1_L1_Missing"}));
}

TEST(streaming_multiple_levels_report_readiness) {
    StreamingState s;
    const size_t a = s.add_level("A", "PackageA");
    const size_t b = s.add_level("B", "PackageB");
    s.request("A", true);
    s.request("B", false);
    std::vector<StreamingState::Action> actions = s.update();
    CHECK(has_action(actions, a, StreamingState::ActionKind::kLoad));
    CHECK(has_action(actions, b, StreamingState::ActionKind::kLoad));
    CHECK(!s.all_loaded({"A", "B"}));
    s.loaded(a);
    CHECK(!s.all_loaded({"A", "B"}));
    s.loaded(b);
    CHECK(s.all_loaded({"A", "B"}));
    CHECK(!s.all_visible({"A", "B"}));
    actions = s.update();
    CHECK(has_action(actions, a, StreamingState::ActionKind::kShow));
    CHECK(s.all_visible({"A"}));
    CHECK(!s.all_visible({"A", "B"}));
    CHECK(!s.any_failed({"A", "B"}));
}

TEST(streaming_unknown_requests_are_ignored) {
    StreamingState s;
    s.add_level("Known", "PackageKnown");
    CHECK(!s.request("Unknown", true));
    CHECK(!s.request("Unknown", false));
    CHECK(!s.release_request("Unknown"));
    CHECK(s.volume_request("Known", true, true));
    CHECK(!s.volume_request("Unknown", true, true));
    s.clear_volume_requests();
    CHECK(s.update().empty());
}

TEST(streaming_duplicate_descriptor_preserves_worldinfo_spelling_and_transitions) {
    StreamingState s;
    const auto index = s.add_level("Escape_R1_LW", "Escape_R1_LW");
    CHECK_EQ(s.add_level("escape_r1_lw", "unused"), index);
    CHECK_EQ(s.size(), size_t(1));
    CHECK(s.request("Escape_R1_Lw", true));
    CHECK(has_action(s.update(), index, StreamingState::ActionKind::kLoad));
    s.loaded(index);
    CHECK(has_action(s.update(), index, StreamingState::ActionKind::kShow));
    CHECK(s.levels()[index].package == "Escape_R1_LW");
    CHECK(s.release_request("ESCAPE_R1_LW"));
    CHECK(s.volume_request("escape_r1_lw", true, false));
    CHECK(has_action(s.update(), index, StreamingState::ActionKind::kHide));
    CHECK(s.is_loaded("escape_r1_lw"));
}

TEST(streaming_volume_prefers_streaming_usage_and_inherits_legacy_usage) {
    Property usage, streaming_usage;
    usage.name = names().make("Usage");
    streaming_usage.name = names().make("StreamingUsage");
    usage.pk = streaming_usage.pk = PropKind::Byte;
    usage.offset = 0;
    streaming_usage.offset = 1;
    Class v690, v536;
    v690.own_props = {&usage, &streaming_usage};
    v536.own_props = {&usage};
    uint8_t defaults[] = {0, 1};
    Object volume, cdo;
    volume.cls = &v690;
    volume.props = defaults;
    CHECK_EQ(Streaming::volume_usage(&volume), 1);
    // An explicit zero in the modern field must win too.
    uint8_t overridden[] = {1, 0};
    volume.props = overridden;
    CHECK_EQ(Streaming::volume_usage(&volume), 0);

    volume.cls = cdo.cls = &v536;
    v536.cdo = &cdo;
    cdo.props = defaults;
    volume.props = nullptr;
    CHECK_EQ(Streaming::volume_usage(&volume), 0);
    volume.props = overridden;
    CHECK_EQ(Streaming::volume_usage(&volume), 1);
}

TEST(streaming_long_mixed_case_names_share_all_request_paths) {
    StreamingState s;
    const std::string package = "Stormdrain_Std-StdP_Slc_Spt";
    const std::string alias = "stormdrain_STD-STDP_SLC_spt";
    const auto index = s.add_level(package, package, true);
    s.add_level(package + "_2", package + "_2");
    CHECK(s.find(alias) == &s.levels()[index]);
    CHECK(s.is_loaded(alias) && s.is_visible(alias));
    CHECK(s.release_request(alias));
    CHECK(s.volume_request(alias, true, true));
    CHECK(s.update().empty());
    s.clear_volume_requests();
    CheckpointLevelState row{};
    row.name = alias;
    row.load = true;
    row.visible = true;
    s.checkpoint_request(row);
    CHECK(s.update().empty());
    CHECK(!s.wants_loaded(alias + "_2"));
    CHECK(!s.find(alias + "_3"));
}

TEST(streaming_sync_visibility_applies_without_a_load) {
    StreamingState s;
    const size_t i = s.add_level("Chapter1_L1_LSP_Pubs", "Chapter1_L1_LSP_Pubs");
    s.request("Chapter1_L1_LSP_Pubs", true);
    s.update();
    s.loaded(i);
    CHECK(s.sync_visibility(i));
    CHECK(s.is_visible("Chapter1_L1_LSP_Pubs"));
    CHECK(!s.sync_visibility(i));
}

TEST(streaming_load_rule_counts_one_package_per_budget) {
    CHECK_EQ(stream_load_frames(0), 1);
    CHECK_EQ(stream_load_frames(1), 2);
    CHECK_EQ(stream_load_frames(kStreamBytesPerFrame), 2);
    CHECK_EQ(stream_load_frames(kStreamBytesPerFrame + 1), 3);
    CHECK_EQ(stream_load_frames(10 * kStreamBytesPerFrame), 11);
    // The measured PackageName order is FIFO and one package is in flight.
    CHECK_EQ(kFirstStreamDelayFrames, 15);
}

TEST(streaming_queue_completes_fifo_one_per_frame) {
    StreamingQueue q;
    CHECK(!q.busy());
    CHECK_EQ(q.tick(), StreamingQueue::kNone);
    q.push(11, 2);
    q.push(22, 1);
    q.push(33, 3);
    CHECK(q.busy());
    CHECK_EQ(q.size(), size_t(3));
    CHECK_EQ(q.tick(), StreamingQueue::kNone);  // 11, frame 1
    CHECK_EQ(q.tick(), size_t(11));             // 11 completes on frame 2
    CHECK_EQ(q.tick(), size_t(22));             // 22 starts and completes
    CHECK_EQ(q.tick(), StreamingQueue::kNone);  // 33, frame 1
    CHECK_EQ(q.tick(), StreamingQueue::kNone);  // 33, frame 2
    CHECK_EQ(q.tick(), size_t(33));
    CHECK(!q.busy());
    CHECK_EQ(q.tick(), StreamingQueue::kNone);
}

TEST(streaming_checkpoint_record_is_the_measured_chapter_start) {
    const ChapterCheckpoint& cp = chapter1_checkpoint();
    CHECK(std::string(cp.map) == "Chapter1_L1_P");
    CHECK(std::string(cp.start_node) == "PathNode_9");
    CHECK(std::fabs(cp.location.x - 35915.6484f) < 0.001f);
    CHECK(std::fabs(cp.location.y - 1735.9916f) < 0.001f);
    CHECK(std::fabs(cp.location.z - 116781.9922f) < 0.001f);
    CHECK_EQ(cp.yaw, -32768);
    CHECK_EQ(cp.levels.size(), size_t(15));
    bool pubs = false, office = false;
    for (const CheckpointLevel& l : cp.levels) {
        if (std::string(l.package) == "Chapter1_L1_LSP_Pubs") {
            pubs = true;
            CHECK(l.load);
            CHECK(l.visible);
        }
        if (std::string(l.package) == "Chapter1_L1_Doctor_Office") office = true;
    }
    CHECK(pubs);
    CHECK(!office);  // the save stores load=0 visible=0 for Doctor_Office
    CHECK(checkpoint_start_mode("checkpoint"));
    CHECK(checkpoint_start_mode("playerstart"));
    CHECK(!checkpoint_start_mode(""));
    CHECK(!checkpoint_start_mode("continue"));
}

TEST(streaming_unload_then_reenter_reloads) {
    StreamingState s;
    size_t i=s.add_level("Room","Room");
    s.volume_request("Room",true,true); s.update(); s.loaded(i); s.update();
    s.clear_volume_requests();
    auto a=s.update();
    CHECK(has_action(a,i,StreamingState::ActionKind::kHide));
    CHECK(has_action(a,i,StreamingState::ActionKind::kUnload));
    s.unloaded(i);
    CHECK(!s.is_loaded("Room")); CHECK(s.update().empty());
    s.volume_request("Room",true,true);
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kLoad));
    s.loaded(i); s.sync_visibility(i); CHECK(s.is_visible("Room"));
}
TEST(streaming_cancel_pending_and_reenter) {
    StreamingState s; size_t i=s.add_level("Room","Room");
    s.request("Room",true); s.update(); s.release_request("Room");
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kUnload));
    s.unloaded(i); s.request("Room",true);
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kLoad));
}
TEST(streaming_initial_request_can_be_released) {
    StreamingState s; size_t i=s.add_level("Room","Room",true);
    s.release_request("Room"); CHECK(!s.wants_loaded("Room"));
    CHECK(has_action(s.update(),i,StreamingState::ActionKind::kUnload));
}
TEST(streaming_queue_cancel_active_and_queued) {
    StreamingQueue q; q.push(0,5);q.push(1,3);q.push(2,2);
    CHECK_EQ(q.tick(),StreamingQueue::kNone); q.cancel(0); q.cancel(1);
    CHECK_EQ(q.size(),size_t(1)); CHECK_EQ(q.tick(),StreamingQueue::kNone); CHECK_EQ(q.tick(),size_t(2));
    CHECK(!q.busy());
}

TEST(streaming_path_index_transfers_only_unambiguous_keys) {
    PathIndex live;
    Object earlier, incoming, alias, missing;
    live.add("map.actor_2", &earlier);
    std::string scratch;
    {
        PathIndex staged;
        staged.add("map.actor_2", &incoming);
        staged.add("first", &alias);
        staged.add("second", &alias);
        CHECK(!live.adopt_path(staged, &missing, scratch));
        CHECK(!live.adopt_path(staged, &alias, scratch));
        CHECK(live.adopt_path(staged, &incoming, scratch));
    }
    size_t count = 0;
    const auto* candidates = live.lookup("map.actor_2", &count);
    CHECK(count == 2 && candidates[0] == &earlier && candidates[1] == &incoming);
    live.remove({&incoming});
    candidates = live.lookup("map.actor_2", &count);
    CHECK(count == 1 && candidates[0] == &earlier);
}

// The index of a level comes in as a whole and is entered later. No answer may
// show the difference, whatever is asked, added or removed in between.
TEST(streaming_path_index_absorbs_a_level_and_enters_it_later) {
    std::mt19937 random(7);
    size_t left = 0;
    for (int round = 0; round < 40; ++round) {
        constexpr size_t kPaths = 900;
        // The same steps on an index that enters each path at once.
        std::vector<Object> objects(3000), plain(3000);
        PathIndex late, now;
        const auto path = [](size_t i) { return "map.room.actor_" + std::to_string(i); };
        size_t next = 0;
        const auto both = [&](size_t p) {
            late.add(path(p), &objects[next]);
            now.add(path(p), &plain[next]);
            ++next;
        };
        const auto same = [&](size_t p) {
            size_t a = 0, b = 0;
            const auto* x = late.lookup(path(p), &a);
            const auto* y = now.lookup(path(p), &b);
            bool equal = !x == !y && a == b;
            for (size_t i = 0; equal && i < a; ++i) equal = x[i] - objects.data() == y[i] - plain.data();
            return equal;
        };
        for (size_t i = 0; i < 500; ++i) both(random() % kPaths);
        for (int level = 0; level < 2; ++level) {
            PathIndex staged;
            for (size_t p = 0; p < kPaths; ++p) {
                if (random() % 2) continue;
                staged.add(path(p), &objects[next]);
                now.add(path(p), &plain[next]);
                ++next;
            }
            const size_t size = staged.size();
            CHECK(staged.single(&objects[next - 1]));
            late.absorb(staged);
            CHECK_EQ(late.unsettled(), size);
            CHECK_EQ(staged.size(), size_t(0));
            bool equal = true;
            for (int step = 0; step < 60; ++step) {
                const size_t p = random() % kPaths;
                if (step % 5 == 0) both(p);
                else if (step % 5 == 1) late.settle(3);
                else equal &= same(p);
            }
            CHECK(equal);
            left += late.unsettled();
        }
        if (round % 2) CHECK(late.settle());
        ObjectSet gone, plain_gone;
        for (size_t i = 0; i < next; i += 3) gone.insert(&objects[i]), plain_gone.insert(&plain[i]);
        CHECK_EQ(late.remove(gone), now.remove(plain_gone));
        CHECK_EQ(late.unsettled(), size_t(0));
        CHECK_EQ(late.size(), now.size());
        bool equal = true;
        for (size_t p = 0; p < kPaths; ++p) equal &= same(p);
        CHECK(equal);
        for (size_t i = 0; i < next; ++i) equal &= objects[i].lifetime == 0 || i % 3;
        CHECK(equal);
    }
    CHECK(left > 1000);
}

// A lookup writes to the index while a level enters. Another thread must not ask then.
TEST(streaming_path_index_fails_for_another_thread_while_a_level_enters) {
    PathIndex live;
    Object old, fresh, last;
    live.add("map.old", &old);
    const auto elsewhere = [&](const char* path) {
        std::string error;
        std::thread([&] {
            try {
                live.lookup(path, nullptr);
            } catch (const std::logic_error& e) {
                error = e.what();
            }
        }).join();
        return error;
    };
    CHECK(elsewhere("map.old").empty());
    PathIndex staged;
    staged.add("map.fresh", &fresh);
    staged.add("map.last", &last);
    live.absorb(staged);
    for (const char* path : {"map.fresh", "map.old", "map.none"})
        CHECK(elsewhere(path).find(path) != std::string::npos);
    CHECK_EQ(live.unsettled(), size_t(2));  // and it entered nothing
    CHECK(live.contains("map.fresh") && live.contains("map.old"));
    CHECK(live.settle());
    CHECK(elsewhere("map.fresh").empty());
}

TEST(streaming_path_index_collects_duplicates_and_allows_same_path_reload) {
    PathIndex p; Object a,b,c;
    p.add("pkg.room.actor",&a);p.add("pkg.room.actor",&b);p.add("other",&c);
    p.remove({&a});size_t n=0;auto refs=p.lookup("pkg.room.actor",&n);
    CHECK_EQ(n,size_t(1));CHECK(refs && refs[0]==&b);
    p.remove({&b});CHECK(!p.contains("pkg.room.actor"));CHECK(p.contains("other"));
    p.add("pkg.room.actor",&a);refs=p.lookup("pkg.room.actor",&n);CHECK_EQ(n,size_t(1));CHECK(refs[0]==&a);
}

TEST(streaming_path_index_repairs_wrapping_clusters_and_keeps_candidate_order) {
    // These keys all start probing at slot 1023 in the initial table.
    PathIndex p;
    Object a, b, c, d;
    p.add("key502", &a);
    p.add("key1149", &b);
    p.add("key1422", &a);
    p.add("key1422", &a);
    for (auto* object : {&a, &c, &a, &b, &d}) p.add("key1691", object);
    p.add("key1978", &c);
    p.compact();
    p.remove({&a});
    CHECK_EQ(p.size(), size_t(3));
    CHECK(!p.contains("key502") && !p.contains("key1422"));
    CHECK(p.contains("key1149") && p.contains("key1978"));
    size_t n = 0;
    auto refs = p.lookup("key1691", &n);
    CHECK(refs && n == 3 && refs[0] == &c && refs[1] == &b && refs[2] == &d);
    p.add("key2445", &a);
    p.remove({&d});  // only the candidate list shrinks
    refs = p.lookup("key1691", &n);
    CHECK(refs && n == 2 && refs[0] == &c && refs[1] == &b);
    p.remove({&c, &b});
    CHECK_EQ(p.size(), size_t(1));
    CHECK(p.contains("key2445"));
    p.remove({&a});
    CHECK_EQ(p.size(), size_t(0));
    p.add("key502", &d);
    CHECK(p.contains("key502"));
}

TEST(streaming_path_index_reuses_pools_across_growth_and_multiple_unloads) {
    PathIndex p;
    Object group[7];
    for (size_t i = 0; i < 4096; ++i)
        p.add("map." + std::to_string(i), &group[i % 7]);
    for (size_t pass = 0; pass < 7; ++pass) {
        p.remove({&group[pass]});
        for (size_t i = 0; i < 4096; ++i) {
            auto refs = p.lookup("map." + std::to_string(i), nullptr);
            if (i % 7 <= pass) CHECK(!refs);
            else CHECK(refs && *refs == &group[i % 7]);
        }
        p.compact();
    }
    CHECK_EQ(p.size(), size_t(0));
}

namespace {
template <class Verify>
void check_late_pc_package(const std::string& late, Verify verify) {
    const char* data = std::getenv("ME_SP00_DATA");
    if (!data) return;
    const std::string plain = std::string(data) + "/plain/";
    const auto load = [&](const std::string& name, std::string* error) {
        return Package::load_file(plain + name + ".upk", Package::Mode::kStream, error);
    };
    // Stop startup before the package under test, then feed it to the
    // same incremental reader as a newly requested level.
    Linker lk;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
        if (name == late) break;
        std::string error;
        auto pkg = load(name, &error);
        CHECK(pkg);
        if (!pkg) return;
        lk.add_package(std::move(pkg));
    }
    const bool ready = lk.link() && instantiate_all(lk, nullptr);
    CHECK(ready);
    if (!ready) return;
    Vm vm(lk);
    World world(lk, vm);
    Streaming stream(lk, vm, world);
    stream.set_loader(load);
    const bool loaded = stream.load_asset_package(late);
    CHECK(loaded);
    if (loaded) verify(lk, world, stream.stats());
}
}  // namespace

TEST(streaming_me_sp00_late_swing_volume_reads_the_pc_state_frame) {
    check_late_pc_package("Tutorial_p", [](Linker& lk, World& world, const StreamingStats&) {
        auto* bar = lk.find("Tutorial_p.TheWorld.PersistentLevel.TdSwingVolume_2");
        CHECK(bar && (bar->flags & RF_HasStack));
        if (!bar) return;
        // Reading LatentAction as a 16-bit field leaves these properties at
        // class defaults even though the package itself linked successfully.
        const auto n = world.get_vec(bar, "WallNormal");
        CHECK_NEAR(n.x*n.x + n.y*n.y + n.z*n.z, 1.f, .001f);
        const auto shape = actor_shape(world, bar);
        CHECK(shape.kind == ActorShape::Kind::Bounds);
        CHECK(shape.component && shape.component->outer == bar);
    });
}

TEST(streaming_me_sp00_default_objects_with_has_stack_omit_the_frame) {
    check_late_pc_package("Tp", [](Linker& lk, World&, const StreamingStats& stats) {
        // Tp's instances are class defaults. TpSystem and TpSystemBase
        // carry HasStack, but their bodies contain only NetIndex and None.
        int defaults = 0, flagged = 0;
        for (auto* object : lk.package_exports(lk.packages().size() - 1)) {
            if (!object || !(object->flags & RF_ClassDefaultObject)) continue;
            ++defaults;
            if (object->flags & RF_HasStack) ++flagged;
        }
        CHECK_EQ(flagged, 2);
        CHECK_EQ(stats.objects, defaults);
    });
}

namespace {
// PkgBuilder emits fixed-size, big-endian v690 export rows with zero
// export flags. These fixtures have no bodies or variable-length net tables.
std::unique_ptr<Package> flare_fixture(const std::string& file, bool map, const char* type,
                                       bool duplicate = false) {
    PkgBuilder b;
    const auto core = b.import("Core", "Package", 0, "Core");
    const auto pkg = b.import("Core", "Class", core, "Package");
    const auto engine = b.import("Core", "Package", 0, "Engine");
    const auto cls = b.import("Core", "Class", engine, type);
    const int root = map ? b.add_export(pkg, 0, 0, "FX_TextureGeneric") : 0;
    const int group = b.add_export(pkg, 0, root, map ? "LIGHT" : "Light");
    if (map) {
        b.import("Engine", "Texture2D", group, "T_FX_BoatFlare_01_D");
    } else {
        b.add_export(cls, 0, group, "t_fx_boatflare_01_d");
        if (duplicate) b.add_export(cls, 0, group, "T_FX_BoatFlare_01_D");
    }
    auto bytes = b.build();
    if (map) {
        constexpr size_t row = 68, flags = 40;
        bytes[bytes.size() - 2 * row + flags + 3] = 1;
        bytes[bytes.size() - row + flags + 3] = 1;
    }
    std::string error;
    return Package::load(file, std::move(bytes), &error);
}
}  // namespace

#ifdef AMR_TEST_SWITCHES
TEST(streaming_prediction_keeps_live_providers_before_private_fallback) {
    PkgBuilder startup;
    const int root = startup.import("Core", "Package", 0, "Incoming");
    startup.import("Core", "Object", root, "Existing");
    std::string error;
    Linker live;
    live.add_package(Package::load("Startup", startup.build(), &error));
    CHECK(live.link());
    auto* placeholder = live.find("Incoming.Existing");
    CHECK(placeholder && placeholder->synthesized);
    if (!placeholder) return;

    PkgBuilder b;
    const int core = b.import("Core", "Package", 0, "Core");
    const int cls = b.import("Core", "Class", core, "Object");
    const int incoming = b.import("Core", "Package", 0, "Incoming");
    b.import("Core", "Object", incoming, "Existing");
    b.import("Core", "Object", incoming, "Local");
    b.import("Core", "Object", -7, "Child");  // The next import supplies its outer on pass two.
    CHECK_EQ(b.import("Core", "Package", 0, "Missing"), -7);
    b.add_export(cls, 0, 0, "Existing");
    b.add_export(cls, 0, 0, "Local");
    auto package = Package::load("Incoming", b.build(), &error);
    CHECK(package);
    if (!package) return;
    Vm vm(live);
    World world(live, vm);
    Streaming stream(live, vm, world);
    auto model = std::make_shared<StreamModel>();
    model->record_us["imports"] = 1;
    stream.simulate(model);
    const double before = model->now_us;
    stream.predict_imports_for_test(std::move(package), [&](const auto& providers, const auto& bound) {
        CHECK_EQ(providers.size(), 7u);
        CHECK_EQ(bound.size(), 7u);
        if (providers.size() != 7 || bound.size() != 7) return;
        CHECK(providers[2] && providers[2] == bound[2]);
        CHECK(providers[3] == placeholder && bound[3] && bound[3] != placeholder && bound[3]->export_index == 0);
        CHECK(!providers[4] && bound[4] && bound[4]->export_index == 1);
        CHECK(!providers[5] && bound[5] && bound[5]->synthesized && bound[5]->outer == bound[6]);
        CHECK(!providers[6] && bound[6]);
    });
    CHECK_EQ(model->now_us - before, 14.0);  // Both visits still charge every import.
}
#endif

TEST(streaming_forced_group_requires_one_qualified_export_of_the_imported_class) {
    enum class Owner { Exact, Absent, WrongClass, Duplicate };
    for (Owner owner : {Owner::Exact, Owner::Absent, Owner::WrongClass, Owner::Duplicate}) {
        Linker lk;
        lk.add_package(flare_fixture("Unrelated", false, "Texture2D"));
        if (owner != Owner::Absent)
            lk.add_package(flare_fixture("FX_TextureGeneric", false,
                                          owner == Owner::WrongClass ? "SoundNodeWave" : "Texture2D",
                                          owner == Owner::Duplicate));
        auto map = flare_fixture("Escape_R1_Spt", true, "Texture2D");
        CHECK(map);
        if (!map) return;
        auto* requester = map.get();
        const auto index = -int32_t(map->imports().size());
        lk.add_package(std::move(map));
        CHECK(lk.link());
        auto* result = lk.resolve(requester, index);
        if (owner != Owner::Exact) {
            CHECK(!result);
            CHECK_EQ(lk.stats().imports_unresolved, 1);
            continue;
        }
        CHECK(result && result == lk.resolve(lk.packages()[1].get(), 2));
        CHECK_EQ(lk.stats().imports_unresolved, 0);
        std::string error;
        std::vector<Object*> exports;
        CHECK(lk.link_package(flare_fixture("Stormdrain_All_SPT", true, "Texture2D"),
                              &exports, &error));
        CHECK(lk.resolve(lk.packages().back().get(), index) == result);
    }
}

TEST(streaming_numbered_fname_and_literal_suffix_survive_forced_group_reload) {
    PkgBuilder assets;
    const int core = assets.import("Core", "Package", 0, "Core");
    const int pkg = assets.import("Core", "Class", core, "Package");
    const int engine = assets.import("Core", "Package", 0, "Engine");
    const int wave = assets.import("Core", "Class", engine, "SoundNodeWave");
    const int group = assets.add_export(pkg, 0, 0, "Single");
    const int literal = assets.add_export(wave, 0, group, "Foo_1");
    const int numbered = assets.add_export(wave, 0, group, "Foo");
    auto bytes = assets.build();
    // Low bytes of big-endian suffix and flags in PkgBuilder's bodyless rows.
    constexpr size_t row = 68, suffix = 16 + 3, flags = 40 + 3;
    bytes[bytes.size() - row + suffix] = 2;
    std::string error;
    Linker lk;
    auto owner = Package::load("Audio", std::move(bytes), &error);
    CHECK(owner);
    if (!owner) return;
    const auto* file = owner.get();
    lk.add_package(std::move(owner));
    CHECK(lk.link());
    auto* a = lk.resolve(file, literal);
    auto* b = lk.resolve(file, numbered);
    CHECK(a && b && a != b);
    if (!a || !b) return;
    CHECK(a->path() == b->path());
    CHECK(a->name == names().make("Foo_1", 0));
    CHECK(b->name == names().make("Foo", 2));

    PkgBuilder map;
    const int map_core = map.import("Core", "Package", 0, "Core");
    const int map_pkg = map.import("Core", "Class", map_core, "Package");
    const int root = map.add_export(map_pkg, 0, 0, "AUDIO");
    const int single = map.add_export(map_pkg, 0, root, "single");
    const int literal_ref = map.import("Engine", "SoundNodeWave", single, "foo_1");
    const int numbered_ref = map.import("Engine", "SoundNodeWave", single, "foo");
    auto image = map.build();
    const auto exports_at = image.size() - 2 * row;
    image[exports_at - 1] = 2;  // last import ends with its FName number
    image[exports_at + flags] = image[exports_at + row + flags] = 1;
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<Object*> exports;
        auto level = Package::load("Room", image, &error);
        auto* requester = level.get();
        const bool linked = lk.link_package(std::move(level), &exports, &error);
        CHECK(linked);
        if (!linked) return;
        CHECK(lk.resolve(requester, literal_ref) == a);
        CHECK(lk.resolve(requester, numbered_ref) == b);
        CHECK_EQ(lk.stats().imports_unresolved, 0);
        CHECK_EQ(exports.size(), size_t(2));
        CHECK(lk.unload_package("Room", {exports.begin(), exports.end()}));
        CHECK_EQ(lk.packages().size(), size_t(1));
        CHECK(lk.resolve(file, literal) == a && lk.resolve(file, numbered) == b);
    }
}

// Every zone of Flight and Jacknife, cold, from the PC packages.
TEST(streaming_campaign_flight_and_jacknife_cold_restores) {
    const char* root = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!root) {
        amrtest::skip("ME_CAMPAIGN_PLAIN unset");
        return;
    }
    const std::string dir = std::string(root) + "/";
    for (bool flight : {true, false}) {
        const std::string persistent = flight ? "Escape_p" : "Stormdrain_p";
        const auto* chapter = campaign::chapter_for_map(persistent);
        CHECK(chapter);
        if (!chapter) return;
        std::set<std::set<std::string>> seen;
        int zone = 0;
        for (const auto& levels : chapter->zones) {
            CHECK(!levels.empty() && levels.front() == persistent);
            if (levels.empty()) return;
            CHECK(seen.emplace(levels.begin(), levels.end()).second);
            auto packages = sp01::packages({"FX_TextureGeneric", "A_VO_SP_Static"});
            packages.insert(packages.end(), levels.begin(), levels.end());
            Linker lk;
            std::string error;
            for (const auto& name : packages) {
                auto p = Package::load_file(dir + name + ".upk", Package::Mode::kStream, &error);
                CHECK(p && p->summary().is_me());
                if (!p) return;
                lk.add_package(std::move(p));
            }
            CHECK(lk.link());
            CHECK(lk.errors().empty());
            CHECK_EQ(lk.stats().imports_unresolved, 0);
            CHECK_EQ(lk.stats().fields_failed, 0);
            CHECK_EQ(lk.stats().scripts_failed, 0);
            CHECK_EQ(lk.stats().scripts_ok, lk.stats().scripts);
            InstanceStats st;
            CHECK(instantiate_all(lk, &st));
            CHECK_EQ(st.tags_failed, 0);
            CHECK_EQ(st.failures, 0);
            bool flare = false, wave = false;
            for (const auto& p : lk.packages()) {
                for (size_t i = 0; i < p->imports().size(); ++i) {
                    const Name n = p->imports()[i].name;
                    const bool radio = n == names().make("A_VO_Static_RadioNoise", 20);
                    if (!radio && n != names().make("T_FX_BoatFlare_01_D")) continue;
                    const auto index = -int32_t(i) - 1;
                    auto* target = lk.resolve(p.get(), index);
                    CHECK(target && target->package && !target->synthesized && target->name == n);
                    if (!target || !target->package) return;
                    const auto owner = names().make(radio ? "A_VO_SP_Static" : "FX_TextureGeneric");
                    CHECK(target->package->fname() == owner);
                    CHECK_EQ(target->export_index + 1, radio ? 40 : 82);
                    CHECK(target->cls == lk.find_class(radio ? "Engine.SoundNodeWave" : "Engine.Texture2D"));
                    CHECK(NameTable::lower(target->path()) == NameTable::lower(p->path_of(index)));
                    if (radio) wave = true;
                    else flare = true;
                }
            }
            if (flight ? (zone == 1 || (zone >= 4 && zone <= 6)) : zone <= 7) CHECK(flare);
            if (!flight && zone >= 1 && zone <= 4) CHECK(wave);
            if (zone++ != 0) continue;
            Vm vm(lk);
            World world(lk, vm);
            CHECK(world.adopt_levels(levels, &error));
            if (!world.world_info()) return;
            Streaming stream(lk, vm, world);
            CHECK(stream.initialize({}, &error));
            CHECK_EQ(stream.state().size(), flight ? 57u : 68u);
            auto* map = world.world_info()->package;
            if (flight) {
                auto* active = stream.descriptor_level(lk.resolve(map, 1133));
                CHECK(active && active->package == "Escape_R1_LW");
                CHECK(stream.descriptor_level(lk.resolve(map, 1132)) == active);
                CHECK(!stream.descriptor_level(nullptr));
                CHECK(!stream.descriptor_level(world.world_info()));
                CHECK(stream.request("Escape_R1_Lw", true));
                CHECK(stream.state().wants_visible("Escape_R1_LW"));
            } else {
                auto* cls = lk.find_class("Engine.LevelStreamingVolume");
                CHECK(cls && cls->cdo && stream.volume_usage(cls->cdo) == 0);
                for (int id : {794, 797, 798, 803}) {
                    auto* volume = lk.resolve(map, id);
                    CHECK(volume && volume->is_a(cls));
                    CHECK_EQ(stream.volume_usage(volume), 0);
                }
                CHECK_EQ(stream.volume_usage(lk.resolve(map, 791)), 1);
            }
        }
        CHECK_EQ(zone, flight ? 9 : 11);
    }
}

TEST(streaming_linker_unload_reuses_slots_and_clears_bytecode_constants) {
    Linker lk; CHECK(lk.link());
    amrtest::PkgBuilder b;
    int core=b.import("Core","Package",0,"Core");
    int cls=b.import("Core","Class",core,"Object");
    int exp=b.add_export(cls,0,0,"Item"); b.body(exp).i32(0); b.put_name(b.body(exp),"None");
    const auto bytes=b.build(); std::string error; std::vector<Object*> exports;
    CHECK(lk.link_package(Package::load("Room",bytes,&error),&exports,&error));
    CHECK_EQ(exports.size(),size_t(1)); auto* dead=exports[0]; uint32_t id=dead->id;
    CHECK(lk.find("Room.Item")==dead);
    Class* script=lk.find_class("Core.Class"); CHECK(script);
    script->script.assign(10,0); script->script[0]=EX_ObjectConst;
    std::memcpy(script->script.data()+1,&id,4);script->script[9]=EX_EndOfScript;
    CHECK(lk.unload_package("Room",{dead})); CHECK(!lk.object(id));CHECK(!lk.find("Room.Item"));
    CHECK_EQ(mem_u32(script->script.data()+1),0u);
    size_t slots=lk.objects().size();
    for(int i=0;i<20;++i) {
        exports.clear(); CHECK(lk.link_package(Package::load("Room",bytes,&error),&exports,&error));
        CHECK_EQ(lk.objects().size(),slots); CHECK(lk.find("Room.Item")==exports[0]);
        CHECK(lk.unload_package("Room",{exports[0]}));
    }
}

TEST(streaming_package_resolution_survives_earlier_slot_removal) {
    Linker lk;
    CHECK(lk.link());
    PkgBuilder b;
    const int core = b.import("Core", "Package", 0, "Core");
    const int cls = b.import("Core", "Class", core, "Object");
    const int item = b.add_export(cls, 0, 0, "Item");
    b.body(item).i32(0);
    b.put_name(b.body(item), "None");
    const auto bytes = b.build();
    std::string error;
    std::vector<Object*> first, second;
    CHECK(lk.link_package(Package::load("First", bytes, &error), &first, &error));
    CHECK(lk.link_package(Package::load("Second", bytes, &error), &second, &error));
    if (first.empty() || second.empty()) return;
    auto* pkg = second.front()->package;
    auto* imported = lk.resolve(pkg, cls);
    CHECK(imported);
    CHECK(lk.unload_package("First", {first.front()}));
    CHECK(lk.resolve(pkg, 1) == second.front());
    CHECK(lk.resolve(pkg, cls) == imported);
    CHECK(!lk.resolve(pkg, INT32_MIN));
    CHECK(!lk.resolve(pkg, 2));
}

TEST(streaming_linker_unload_preserves_survivors_in_a_large_removal_set) {
    // VM-created objects need not have distinct linker IDs. Only their
    // addresses identify which references to clear during collection.
    std::vector<Object> peers(4096);
    Linker lk;
    CHECK(lk.link());
    PkgBuilder builder;
    const int core = builder.import("Core", "Package", 0, "Core");
    const int cls = builder.import("Core", "Class", core, "Object");
    for (int i = 0; i < 128; ++i) {
        const int e = builder.add_export(cls, 0, 0, "Item" + std::to_string(i));
        builder.body(e).i32(0);
        builder.put_name(builder.body(e), "None");
    }
    const auto bytes = builder.build();
    std::string error;
    std::vector<Object*> keep, drop;
    CHECK(lk.link_package(Package::load("Keep", bytes, &error), &keep, &error));
    CHECK(lk.link_package(Package::load("Drop", bytes, &error), &drop, &error));
    CHECK_EQ(keep.size(), 128u);
    CHECK_EQ(drop.size(), keep.size());
    if (keep.size() != 128 || drop.size() != keep.size()) return;

    ObjectSet removed(drop.begin(), drop.end());
    for (size_t i = 0; i < peers.size(); i += 2) removed.insert(&peers[i]);
    std::vector<uint32_t> ids;
    for (size_t i = 0; i < keep.size(); ++i) {
        ids.push_back(keep[i]->id);
        keep[i]->outer = &peers[2 * i];
        keep[i]->archetype = &peers[2 * i + 1];
    }
    CHECK(lk.unload_package("Drop", removed));
    for (size_t i = 0; i < keep.size(); ++i) {
        CHECK(!lk.find("Drop.Item" + std::to_string(i)));
        CHECK(lk.find("Keep.Item" + std::to_string(i)) == keep[i]);
        Object* live = lk.object(ids[i]);
        CHECK(live == keep[i]);
        if (!live) continue;
        CHECK(!live->outer);
        CHECK(live->archetype == &peers[2 * i + 1]);
    }
}

namespace {
// Two packages of plain objects, of which "Room" can leave, and VM objects
// with one reference property.
struct DepartureFixture {
    Property ref;
    Class holder;  // outlives the VM objects made from it
    Linker lk;
    Vm vm{lk};
    std::vector<uint8_t> image;
    std::vector<Object*> keep, room;
    std::string error;

    explicit DepartureFixture(Collector mode, int count = 8) {
        ref.pk = PropKind::Object;
        ref.array_dim = 1;
        ref.elem_size = sizeof(Object*);
        holder.linked = true;
        holder.props_size = sizeof(Object*);
        holder.all_props = {&ref};
        CHECK(lk.link());
        // Check mode tracks synthetic packages too, then the mode under test runs.
        lk.set_collector(Collector::Check);
        lk.track_departures({}, vm);
        CHECK(lk.tracks_departures());
        lk.set_collector(mode);
        PkgBuilder b;
        const int core = b.import("Core", "Package", 0, "Core");
        const int cls = b.import("Core", "Class", core, "Object");
        for (int i = 0; i < count; ++i) {
            const int e = b.add_export(cls, 0, 0, "Item" + std::to_string(i));
            b.body(e).i32(0);
            b.put_name(b.body(e), "None");
        }
        image = b.build();
        CHECK(lk.link_package(Package::load("Keep", image, &error), &keep, &error, false));
        load_room();
        CHECK_EQ(room.size(), size_t(count));
    }
    void load_room() {
        room.clear();
        CHECK(lk.link_package(Package::load("Room", image, &error), &room, &error));
        CHECK_EQ(room.size(), keep.size());
    }
    ObjectSet exports() const { return {room.begin(), room.end()}; }
    Object* held(Object* owner) const {
        Object* value;
        std::memcpy(&value, owner->props, sizeof value);
        return value;
    }
};
}  // namespace

TEST(me_departure_dependency_budget_and_repeated_reclaim) {
    DepartureFixture t(Collector::Indexed, 257);
    t.lk.defer_reclaim(true);
    const auto slots = t.lk.objects().size();
    for (unsigned pass = 1; pass <= 8; ++pass) {
        // A foreign provider at the far end of a cycle must still be held.
        for (size_t i = 1; i < t.room.size(); ++i) t.room[i - 1]->archetype = t.room[i];
        t.room.back()->archetype = t.keep[0];
        t.keep[0]->archetype = t.room.front();
        note_reference(t.keep[0], t.room.front());
        {
            Linker::DependencyScan scan;
            scan.begin(t.lk, *t.room.front()->package, {t.room.front()});
            CHECK(!scan.step(t.lk, 0));
            CHECK_EQ(scan.visited, 0u);
            CHECK(!scan.step(t.lk, SIZE_MAX, 1));  // expired, one clock batch at most
            CHECK_EQ(scan.visited, 16u);
            while (!scan.work.empty()) {
                const auto before = scan.visited;
                scan.step(t.lk, pass);
                CHECK(scan.visited > before && scan.visited - before <= pass);
                CHECK(t.lk.find("Room.Item0") == t.room.front());
            }
            CHECK(scan.providers.count(t.keep[0]->package));
            CHECK(scan.visited >= t.room.size() + 1);
        }
        t.lk.clear_departed({"Room"}, t.vm.unload_objects(t.exports()));
        t.lk.purge_departed();
        CHECK(!t.keep[0]->archetype);
        // The first step can reclaim just the package backing.
        const auto limit = 1 + (t.lk.departed_objects() + 15) / 16;
        for (size_t step = 0; t.lk.departed_objects() && step < limit; ++step) {
            const auto before = t.lk.departed_objects();
            t.lk.reclaim(0);
            CHECK(before - t.lk.departed_objects() <= 16);
        }
        CHECK_EQ(t.lk.departed_objects(), 0u);
        CHECK(t.lk.reclaim(0));
        t.load_room();
        CHECK_EQ(t.lk.objects().size(), slots);
        CHECK_EQ(t.lk.missed_references(), 0u);
    }
}

TEST(streaming_departure_clears_reported_references_like_the_full_walk) {
    for (const auto mode : {Collector::Indexed, Collector::Full, Collector::Check}) {
        DepartureFixture t(mode);
        Object* keeper = t.vm.new_object(&t.holder, nullptr, Name{});
        Object* child = t.vm.new_object(&t.holder, t.room[1], Name{});
        Object* grandchild = t.vm.new_object(&t.holder, child, Name{});
        store_reference(keeper, 0, grandchild);
        t.keep[2]->archetype = t.room[3];
        note_reference(t.keep[2], t.room[3]);
        t.keep[4]->archetype = t.keep[5];
        note_reference(t.keep[4], t.keep[5]);
        std::vector<uint32_t> ids;
        for (auto* o : t.room) ids.push_back(o->id);

        const auto removed = t.vm.unload_objects(t.exports());
        CHECK_EQ(removed.size(), t.room.size() + 2);
        CHECK(!t.held(keeper));
        CHECK(t.lk.unload_package("Room", removed));
        CHECK(!t.keep[2]->archetype);
        CHECK(t.keep[4]->archetype == t.keep[5]);
        if (mode != Collector::Full) CHECK_EQ(t.lk.holders(), 0u);
        CHECK_EQ(t.lk.missed_references(), 0u);
        CHECK_EQ(t.lk.departed_objects(), 0u);
        for (const auto id : ids) CHECK(!t.lk.object(id));
        CHECK(!t.lk.find("Room.Item3") && t.lk.find("Keep.Item3") == t.keep[3]);
        // The slots return in the same order whatever the collector.
        t.load_room();
        for (size_t i = 0; i < ids.size(); ++i) CHECK_EQ(t.room[i]->id, ids[ids.size() - 1 - i]);
    }
}

TEST(streaming_departure_check_catches_one_unreported_reference) {
    const auto fails = [](DepartureFixture& t) {
        try {
            const auto removed = t.vm.unload_objects(t.exports());
            t.lk.unload_package("Room", removed);
        } catch (const std::logic_error&) {
            return true;
        }
        return false;
    };
    {
        DepartureFixture t(Collector::Check);
        t.keep[2]->archetype = t.room[3];  // raw store, on purpose
        CHECK(fails(t));
        CHECK_EQ(t.lk.missed_references(), 1u);
    }
    {
        DepartureFixture t(Collector::Check);
        Object* keeper = t.vm.new_object(&t.holder, nullptr, Name{});
        std::memcpy(keeper->props, &t.room[3], sizeof(Object*));
        CHECK(fails(t));
        CHECK_EQ(t.lk.missed_references(), 1u);
    }
    {
        // The audit finds it before anything leaves.
        DepartureFixture t(Collector::Check);
        CHECK_EQ(t.lk.audit_holders(t.vm), 0u);
        t.keep[2]->outer = t.room[3];
        CHECK_EQ(t.lk.audit_holders(t.vm), 1u);
        CHECK_EQ(t.lk.audit_holders(t.vm), 0u);
    }
}

TEST(streaming_departure_clears_in_one_step_and_purges_later) {
    DepartureFixture t(Collector::Indexed);
    t.lk.defer_reclaim(true);
    t.keep[2]->archetype = t.room[3];
    note_reference(t.keep[2], t.room[3]);
    Object* runtime = t.vm.new_object(&t.holder, t.room[0], Name{});
    CHECK(runtime);
    const size_t slots = t.lk.objects().size();
    const uint32_t first = t.room[0]->id;
    const auto removed = t.vm.unload_objects(t.exports());
    t.lk.clear_departed({"Room"}, removed);
    // Complete for everything that can look: no reference, path or slot.
    CHECK(!t.keep[2]->archetype && !t.lk.find("Room.Item3") && !t.lk.object(first));
    CHECK_EQ(t.lk.departed_objects(), t.room.size() + 1);
    // No slot is given out again before the purge.
    std::vector<Object*> second;
    CHECK(t.lk.link_package(Package::load("Second", t.image, &t.error), &second, &t.error));
    CHECK_EQ(t.lk.objects().size(), slots + second.size() + 1);  // and the package object
    CHECK(!t.lk.object(first));
    t.lk.purge_departed();
    CHECK_EQ(t.lk.departed_objects(), t.room.size() + 1);
    while (!t.lk.reclaim(0)) {}
    CHECK_EQ(t.lk.departed_objects(), 0u);
    t.load_room();
    CHECK_EQ(t.lk.objects().size(), slots + second.size() + 1);  // and the package object
    CHECK(t.lk.object(first) == t.room.back());
}

// The path of what left goes with its memory. Until then no lookup gives it, and
// a level that returns takes its place.
TEST(streaming_departure_leaves_its_paths_to_the_reclaim) {
    DepartureFixture t(Collector::Indexed);
    t.lk.defer_reclaim(true);
    const auto paths = [&] { return t.lk.memory_report().path_entries; };
    const auto before = paths();
    const auto leave = [&] {
        t.lk.clear_departed({"Room"}, t.vm.unload_objects(t.exports()));
        t.lk.purge_departed();
    };
    leave();
    for (int i = 0; i < 8; ++i) CHECK(!t.lk.find("Room.Item" + std::to_string(i)));
    CHECK_EQ(paths(), before);  // nothing was taken out in this step
    t.load_room();
    const auto found = [&] {
        for (int i = 0; i < 8; ++i)
            if (t.lk.find("Room.Item" + std::to_string(i)) != t.room[size_t(i)]) return false;
        return true;
    };
    CHECK(found());
    CHECK_EQ(paths(), before);
    leave();
    t.load_room();
    while (!t.lk.reclaim(0)) CHECK(found());
    CHECK(found());
    CHECK_EQ(paths(), before);
    leave();
    while (!t.lk.reclaim(0)) {}
    CHECK(paths() + 8 <= before);
    CHECK(!t.lk.find("Room.Item0") && t.lk.find("Keep.Item0") == t.keep[0]);
}

TEST(object_set_answers_like_a_tree) {
    std::vector<uint64_t> memory(40000);
    const auto at = [&](size_t i) { return reinterpret_cast<Object*>(&memory[i]); };
    uint32_t seed = 7;
    const auto pick = [&](uint32_t n) { return (seed = seed * 1664525u + 1013904223u) >> 8, (seed >> 8) % n; };
    for (const size_t size : {0u, 1u, 7u, 8u, 9u, 700u, 13737u}) {
        ObjectSet set;
        std::set<const Object*> tree;
        if (size == 700) set.reserve(100);
        for (size_t i = 0; i < size; ++i) {
            auto* o = at(pick(uint32_t(memory.size())));
            CHECK_EQ(set.insert(o), tree.insert(o).second);
        }
        CHECK_EQ(set.size(), tree.size());
        size_t wrong = 0;
        for (size_t i = 0; i < memory.size(); ++i) wrong += set.count(at(i)) != tree.count(at(i));
        CHECK_EQ(wrong, 0u);
        CHECK_EQ(set.count(nullptr), 0u);
        set.clear();
        CHECK(!set.count(at(3)) && set.insert(at(3)) && set.count(at(3)) && !set.count(at(4)));
    }
}

TEST(streaming_vm_collects_outer_closure_and_fixes_survivors) {
    Linker lk; Vm vm(lk); Object level;
    Property ref; ref.pk=PropKind::Object;ref.array_dim=1;ref.elem_size=sizeof(Object*);ref.offset=0;
    Class cls; cls.linked=true;cls.props_size=sizeof(Object*);cls.all_props={&ref};
    Object* child=vm.new_object(&cls,&level,Name{});
    Object* grandchild=vm.new_object(&cls,child,Name{});
    Object* keeper=vm.new_object(&cls,nullptr,Name{});
    std::memcpy(keeper->props,&grandchild,sizeof grandchild);
    vm.state_of(grandchild).code_offset=123;
    auto removed=vm.unload_candidates({&level}); CHECK(removed.count(child));CHECK(removed.count(grandchild));CHECK(!removed.count(keeper));
    vm.unload_objects(removed);Object* out=keeper;
    std::memcpy(&out,keeper->props,sizeof out);CHECK(out==nullptr);
    Object* replacement=vm.new_object(&cls,nullptr,Name{});CHECK_EQ(vm.state_of(replacement).code_offset,-1);
    vm.unload_objects({keeper,replacement});
}

#ifdef AMR_TEST_SWITCHES
TEST(departure_dependencies_moving_brush) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const char* table = std::getenv("ME_STORY_TABLE");
    if (!data || !plain || !table) return amrtest::skip("needs ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_STORY_TABLE");
    if (!campaign::chapter_for_id("SP08")) {
        std::ifstream in(table);
        campaign::add_chapters(in);
    }
    const auto* chapter = campaign::chapter_for_id("SP08");
    if (!chapter) throw std::runtime_error("missing SP08");
    const auto& levels = chapter->zones.at(5);
    MeRuntime rt;
    auto& lk = rt.linker;
    sp01::boot(rt, data, plain, levels, "INT");
    World world(lk, *rt.vm);
    Streaming stream(lk, *rt.vm, world);
    size_t index = 0;
    while (index < lk.packages().size() && lk.packages()[index]->name() != "Convoy_Chase_Spt") ++index;
    if (index == lk.packages().size()) throw std::runtime_error("missing Convoy_Chase_Spt");
    const auto& exports = lk.package_exports(index);
    std::string why;
    auto image = Package::load_file(lk.packages()[index]->source_path(), Package::Mode::kStream, &why);
    if (!image) throw std::runtime_error(why);
    for (size_t i = 0; i < exports.size(); ++i) (void)image->export_reader(i);
    const auto requests = stream.prepare_brushes_for_test(*image, exports);
    CHECK_EQ(requests.size(), 1u);
    const auto e = requests.at(0);
    const auto& ex = image->exports().at(e);
    auto* model = exports.at(e)->outer;
    CHECK(lk.find_export_child(model, names().make("Polys")) == exports.at(e));
    CHECK(world.get_object(model->outer, "Brush") == model ||
          world.get_object(world.get_object(model->outer, "BrushComponent"), "Brush") == model);
    std::vector<uint8_t> expected(ex.serial_size), actual(ex.serial_size);
    CHECK(lk.packages()[index]->read_range(ex.serial_offset, expected.data(), expected.size()));
    // Use the real binding code with the same linked child, once on a
    // cold reader without its prefix, then on the worker-prepared image.
    const auto bind = [&](Package& source) {
        struct RestorePackage {
            Object* object;
            Package* original;
            ~RestorePackage() { object->package = original; }
        } restore{exports[e], exports[e]->package};
        exports[e]->package = &source;
        CollisionGeometry geometry;
        const auto before = io_counters();
        if (!geometry.bind_moving_brushes(lk, {model->outer}, &why)) throw std::runtime_error(why);
        return io_delta(before);
    };
    auto cold = Package::load_file(image->source_path(), Package::Mode::kStream, &why);
    if (!cold) throw std::runtime_error(why);
    cold->keep_bodies({});
    const auto old = bind(*cold);
    CHECK(old.reads > 0 && cold->late_bodies() == 1);
    AsyncPackageLoader worker("", "");
    CHECK(!worker.start_meshes(*image, requests, actual.size()));
    CHECK(worker.start_meshes(*image, requests, actual.size() + 256));
    CHECK(worker.poll_meshes(*image, false));
    {
        ArrivalTick tick;
        const auto before = io_counters();
        const auto staged = bind(*image);
        CHECK_EQ(staged.requests, 0u);
        std::printf("    brush bytes=%zu disk_bytes=%llu -> %llu reads=%llu -> %llu\n", actual.size(),
                    (unsigned long long)old.disk_bytes, (unsigned long long)staged.disk_bytes,
                    (unsigned long long)old.reads, (unsigned long long)staged.reads);
        auto r = image->export_reader(e);
        CHECK(r.ok() && r.loaded() && r.loaded() < actual.size());
        CHECK(!std::memcmp(r.data(), expected.data(), r.loaded()));
        CHECK(image->read_range(ex.serial_offset, actual.data(), actual.size()));
        CHECK(actual == expected);
        CHECK_EQ(io_delta(before).requests, 0u);
        CHECK_EQ(tick.finish().card_reads, 0u);
        CHECK_EQ(image->late_bodies(), 0u);
    }
    image->discard_staged_assets();
    CHECK(image->read_range(ex.serial_offset, actual.data(), actual.size()));
    CHECK(actual == expected);
    CHECK(world.script_errors().empty() && lk.errors().empty() && image->io_error().empty());
    CHECK(take_native_export_errors().empty());
}
#endif
