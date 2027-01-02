#include "test.h"
#include "vita/memory_probe.h"
#include "vita/phase_pmu.h"
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

using namespace amr;
namespace {
// Each read moves every counter by 3 and is worth nothing else.
struct FakePmu {
    inline static uint32_t work = 0, reads = 0;
    inline static uint64_t us = 0;
    inline static int bad_event = -1, bad_read_from = -1, reset_rc = 0, stops = 0;
    static void clear() { work = reads = 0; us = 0; bad_event = bad_read_from = -1; reset_rc = stops = 0; }
    static int reset() { return reset_rc; }
    static int select(int, uint8_t event) { return event == bad_event ? -5 : 0; }
    static int start() { return 0; }
    static int stop() { ++stops; return 0; }
    static int read(int n, uint32_t* out) {
        if (n == 0 && bad_read_from >= 0 && int(reads) >= bad_read_from) return -9;
        if (n == 0) ++reads;
        *out = 0xffffff00u + work + reads * 3;  // wraps on the way
        return 0;
    }
    static uint64_t now() { return us; }
};
using Probe = vita::PhasePmu<FakePmu>;
struct Lines {
    std::vector<std::string>* out;
    template<class... V> void operator()(const char* format, V... values) const {
        char text[256];
        std::snprintf(text, sizeof text, format, values...);
        out->push_back(text);
    }
};
uint64_t own(const Probe& p, const Probe::Part& part) { return part.value[0] - part.reads * p.read_cost(0); }
}

TEST(phase_pmu_charges_each_group_without_the_ones_inside) {
    FakePmu::clear();
    std::vector<std::string> log;
    static Probe probe;
    probe = {};
    CHECK(probe.start(1, Lines{&log}));
    CHECK_EQ(probe.read_cost(0), 3u);
    const auto before = perf::root_border;
    perf::root_border = [](int phase, bool enter) { probe.border(phase, enter); };
    for (uint32_t frame = 0; frame < 100; ++frame) {
        probe.begin_tick(frame);
        {
            perf::RootTick sample;
            perf::RootTickScope scope(&sample);
            perf::RootZone<perf::RootWorld> world;
            FakePmu::work += 1;
            {
                perf::RootZone<perf::RootScript> script;
                FakePmu::work += 10;
                { perf::RootZone<perf::RootCollision> ray; FakePmu::work += 100; }
                { perf::RootZone<perf::RootSight> sight; FakePmu::work += 1; }
                FakePmu::work += 10;
            }
            { perf::RootZone<perf::RootAnimTree> tree; perf::RootZone<perf::RootPose> pose; FakePmu::work += 1000; }
            FakePmu::work += 1;
        }
        FakePmu::us += 7;
        probe.end_tick();
    }
    perf::root_border = before;
    const auto detailed = probe.ticks(true), quiet = probe.ticks(false);
    CHECK_EQ(detailed + quiet, 100u);
    CHECK(detailed > 30 && quiet > 30);
    CHECK_EQ(own(probe, probe.part(Probe::Script)), detailed * 20);
    CHECK_EQ(own(probe, probe.part(Probe::Collision)), detailed * 100);
    CHECK_EQ(own(probe, probe.part(Probe::Anim)), detailed * 1000);
    CHECK_EQ(own(probe, probe.part(Probe::Kismet)), 0u);
    CHECK_EQ(own(probe, probe.part(Probe::Other)), detailed * 3);
    CHECK_EQ(own(probe, probe.quiet()), quiet * 1123);
    probe.report(Lines{&log});
    CHECK_EQ(FakePmu::stops, 1);
    CHECK(!probe.on());
    CHECK(log.back().find("tick_ends    reads 1.0 cycles 1123 ") != std::string::npos);
}

TEST(phase_pmu_goes_on_without_a_refused_event_and_stops_on_other_errors) {
    std::vector<std::string> log;
    FakePmu::clear();
    FakePmu::bad_event = 0x83;
    Probe partial;
    CHECK(partial.start(2, Lines{&log}));
    CHECK(log.front().find("data_tlb_stall event 83 refused") != std::string::npos);
    partial.begin_tick(1);
    FakePmu::work += 5;
    partial.end_tick();
    partial.report(Lines{&log});
    CHECK(log.back().find("data_tlb_stall -1 ") != std::string::npos);

    FakePmu::clear();
    FakePmu::reset_rc = -1;
    Probe refused;
    CHECK(!refused.start(1, Lines{&log}));
    refused.begin_tick(1);
    refused.border(perf::RootScript, true);
    refused.end_tick();
    CHECK_EQ(FakePmu::reads, 0u);

    FakePmu::clear();
    Probe later;
    CHECK(later.start(3, Lines{&log}));
    FakePmu::bad_read_from = int(FakePmu::reads);
    later.begin_tick(1);
    later.end_tick();
    CHECK(!later.on());
    CHECK_EQ(later.ticks(true) + later.ticks(false), 0u);
}

TEST(memory_probe_chain_visits_every_line_once) {
    std::vector<char> room(vita::kMemoryProbeBytes);
    for (const auto& [count, stride] : {std::pair<size_t, size_t>{256, 32}, {256, 4096}, {256, 65536}, {65536, 256}}) {
        std::vector<bool> seen(room.size() / 32);
        void* first = vita::memory_probe_chain(room.data(), count, stride);
        void* p = first;
        size_t lines = 0;
        do {
            const size_t at = size_t(static_cast<char*>(p) - room.data());
            CHECK(at + sizeof(void*) <= room.size() && at % 32 == 0 && !seen[at / 32]);
            seen[at / 32] = true;
            ++lines;
            p = *static_cast<void**>(p);
        } while (p != first && lines <= count);
        CHECK_EQ(lines, count);
    }
    const auto t = vita::memory_probe(room.data(), [] { return perf::bench_now() / 1000; });
    std::printf("memory probe ns: %.1f %.1f %.1f %.1f\n", t.packed, t.small, t.large, t.far);
    CHECK(t.packed > 0 && t.far > t.packed);
}
