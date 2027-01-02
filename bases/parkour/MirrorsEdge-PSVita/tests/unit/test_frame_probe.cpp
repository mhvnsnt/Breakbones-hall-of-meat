#include "test.h"
#include "temp_dir.h"
#include "vita/frame_probe.h"
#include "vita/present_timing.h"
#include <cstring>
#include <fstream>
#include <iterator>
using namespace amr::vita;

TEST(frame_probe_arrival_budget_leaves_room_and_always_progresses) {
    ArrivalBudget b;
    b.sample(13000, 0);
    CHECK_EQ(b.target_us, 17333u);
    b.sample(33000, 20000);
    CHECK_EQ(b.target_us, 17333u);
    b.sample(33000, 1000);
    CHECK_EQ(b.target_us, 1000u);
    b.sample(1000000, 900000);
    CHECK_EQ(b.target_us, 1000u);
    b.sample(600, 500);
    CHECK_EQ(b.target_us, 18000u);
}

TEST(frame_probe_room_ends_before_the_tail_of_the_frame) {
    FrameRoom room;
    CHECK_EQ(room.end(1000, 2), 1000u + 33334u - 1500u - 4000u);
    room.sample(6000);  // a longer tail counts at once
    CHECK_EQ(room.end(0, 2), 33334u - 1500u - 6000u);
    room.sample(2000);  // a shorter one an eighth at a time
    CHECK_EQ(room.tail_us, 5500u);
    for (int i = 0; i < 100; ++i) room.sample(2000);
    CHECK_EQ(room.tail_us, 2000u);
    room.sample(400000);  // one bad frame does not stop the next levels for seconds
    CHECK_EQ(room.tail_us, FrameRoom::kMostTailUs);
    CHECK_EQ(room.end(0, 1), 16667u - 1500u - 10000u);
}

TEST(frame_probe_pad_waits_only_as_long_as_the_frames_before_had_to_spare) {
    PadRoom room;
    CHECK_EQ(room.wait(), 0u);
    for (int i = 0; i < 1000; ++i) room.sample(20000);
    CHECK(room.wait() > 15900 && room.wait() <= 16000);
    room.sample(6000);  // one heavy frame counts at once
    CHECK_EQ(room.wait(), 2000u);
    room.sample(20000);  // and is forgotten slowly
    CHECK_EQ(room.wait(), 2000u + 14000u / 64);
    room.sample(0);
    CHECK_EQ(room.wait(), 0u);
    for (int i = 0; i < 1000; ++i) room.sample(400000);
    CHECK_EQ(room.wait(), PadRoom::kMostUs);
}

TEST(frame_probe_demand_measures_early_late_and_cancelled_loads) {
    LevelDemand d;
    CHECK(!d.observe(10, true, false, false));
    CHECK(!d.observe(20, true, false, true));
    CHECK(d.observe(60, true, true, true));
    CHECK(d.request == 10 && d.margin() == -40);
    CHECK(!d.observe(70, true, true, true));
    CHECK(!d.observe(80, false, false, false));
    CHECK(!d.observe(90, true, false, true));
    CHECK(!d.observe(95, false, false, false));
    CHECK(!d.observe(100, true, true, false));
    CHECK(d.observe(120, true, true, true));
    CHECK(d.request == 100 && d.margin() == 20);
}

TEST(frame_probe_zone_counts_only_request_through_first_flip) {
    ZoneTimings times;
    ZoneTimings::Window result;
    times.begin(3, 210000);
    times.begin(4, 280000);
    times.publish(4, 0, 0, 280000);
    times.publish(5, 0, 2, 380000);
    times.publish(6, 2, 3, 500000);
    CHECK(!times.shown(1, 1000, result));
    CHECK(!times.shown(2, 201000, result));
    CHECK(!times.shown(3, 251000, result));
    CHECK(!times.shown(4, 351000, result));
    CHECK(times.shown(5, 451001, result));
    CHECK(result.first == 3 && result.request == 210000 && result.longest == 100001);
    CHECK(result.worst == 5 && result.slow50 == 2 && result.slow100 == 1);
    CHECK(times.shown(6, 500001, result));
    CHECK(result.from == 2 && result.to == 3 && !result.slow50 && !result.slow100);
}

namespace {
struct Chunk {
    uint32_t records, lost;
    std::string scene, checkpoint;
    std::vector<FrameRecord> frames;
};
std::vector<Chunk> read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string b(std::istreambuf_iterator<char>(in), {});
    std::vector<Chunk> out;
    for (size_t at = 0; at < b.size();) {
        if (b.size() - at < 128 || b.compare(at, 4, "MEFP")) throw std::runtime_error("bad chunk");
        uint32_t h[4];
        std::memcpy(h, b.data() + at + 4, sizeof h);
        CHECK_EQ(h[0], 5u);
        CHECK_EQ(h[1], uint32_t(sizeof(FrameRecord)));
        Chunk c{h[2], h[3], b.data() + at + 20, b.data() + at + 84, {}};
        c.frames.resize(c.records);
        std::memcpy(c.frames.data(), b.data() + at + 128, c.records * sizeof(FrameRecord));
        at += 128 + c.records * sizeof(FrameRecord);
        out.push_back(std::move(c));
    }
    return out;
}
}  // namespace

TEST(frame_probe_writes_each_frame_once_across_scenes) {
    amrtest::TempDir dir("me-probe-XXXXXX");
    const auto path = dir.path + "/frames.bin";
    FrameProbe probe;
    probe.reserve(8);
    for (uint32_t i = 1; i <= 5; ++i) probe.begin()->tick = i;
    CHECK(probe.write(path, "ux0:data/MirrorsEdge/sp01b/E2/scene/Office.vsc", "Office", 3));
    CHECK(probe.write(path, "x", "y", 3));  // nothing new, no chunk
    probe.at(3)->timers.lane_wait = 987;
    probe.at(3)->props = 123;
    probe.at(3)->skinned_vertices = 78000;
    probe.at(3)->particles = 1234;
    probe.at(3)->sprites = 567;
    probe.at(3)->covered = 89;
    probe.at(3)->draw = 77;                 // still open: not in the file yet
    CHECK(probe.write(path, "E3.vsc", "Office_AfterCS", probe.count()));
    const auto chunks = read(path);
    CHECK_EQ(chunks.size(), 2u);
    CHECK(chunks[0].scene == "Office.vsc" && chunks[0].checkpoint == "Office" && chunks[0].lost == 0);
    CHECK_EQ(chunks[0].frames.size(), 3u);
    CHECK_EQ(chunks[1].frames.size(), 2u);
    CHECK_EQ(chunks[1].frames[0].tick, 4u);
    CHECK_EQ(chunks[1].frames[0].draw, 77u);
    CHECK_EQ(chunks[1].frames[0].timers.lane_wait, 987u);
    CHECK_EQ(chunks[1].frames[0].props, 123u);
    CHECK_EQ(chunks[1].frames[0].skinned_vertices, 78000u);
    CHECK_EQ(chunks[1].frames[0].particles, 1234u);
    CHECK_EQ(chunks[1].frames[0].sprites, uint16_t(567));
    CHECK_EQ(chunks[1].frames[0].covered, uint16_t(89));
    CHECK_EQ(chunks[1].frames[1].particles, 0u);
}

TEST(frame_probe_keeps_the_last_frames_and_counts_the_lost_ones) {
    amrtest::TempDir dir("me-probe-XXXXXX");
    const auto path = dir.path + "/frames.bin";
    FrameProbe probe;
    probe.reserve(8);
    for (uint32_t i = 1; i <= 21; ++i) probe.begin()->tick = i;
    CHECK(!probe.at(12) && probe.at(13)->tick == 14);
    CHECK(probe.write(path, "a", "", probe.count()));
    const auto chunks = read(path);
    CHECK_EQ(chunks.size(), 1u);
    CHECK_EQ(chunks[0].lost, 13u);
    CHECK_EQ(chunks[0].frames.size(), 8u);
    for (uint32_t i = 0; i < 8; ++i) CHECK_EQ(chunks[0].frames[i].tick, 14 + i);
}

TEST(frame_probe_off_records_nothing) {
    FrameProbe probe;
    CHECK(!probe.begin() && !probe.at(0) && probe.count() == 0);
    CHECK(probe.write("/nonexistent/frames.bin", "a", "", 1));
}

TEST(frame_probe_phases_without_their_inner_ones_add_up) {
    using namespace amr::perf;
    RootTick row{};
    {
        RootTickScope scope(&row);
        RootZone<RootWorld> world;
        {
            RootZone<RootPawn> pawn;
            RootZone<RootMove> skipped(false);
            RootZone<RootScript> script;
            RootZone<RootCollision> collision;
            RootZone<RootScript> again;  // the time stays with the zone that is open
        }
        RootZone<RootAnimTree> anim;
    }
    uint64_t sum = 0;
    for (int p = 0; p < RootCount; ++p) sum += row.own[p];
    CHECK_EQ(sum, row.ns[RootWorld]);
    CHECK(row.own[RootScript] == row.ns[RootScript] - row.ns[RootCollision]);
    CHECK(!row.inner && !row.active && !row.calls[RootMove] && row.calls[RootScript] == 1);
}

TEST(frame_probe_timers_unwind) {
    using namespace amr::perf;
    FrameTimers row{};
    TickTimers outer(&row);
    auto run = [](FrameTimers* current, bool fail) {
        TickTimers scope(current);
        FrameTimer timer(&FrameTimers::walk);
        const auto start = bench_now();
        while (bench_now() - start < 10000) {}
        if (!fail) return;
        throw 1;
    };
    run(&row, false);
    CHECK(row.walk > 0);
    const auto first = row.walk;
    run(nullptr, false);
    CHECK_EQ(row.walk, first);
    try { run(&row, true); } catch (int) {}
    CHECK(row.walk > first);
    CHECK(tick_timers == &row);
}
