#include "test.h"
#include "vita/tick_pmu.h"

namespace {
struct FakePmu {
    inline static int resets, selects, starts, stops, reads;
    inline static int reset_rc, start_rc, bad_select = -1, bad_read = -1;
    inline static uint32_t values[6];
    inline static uint8_t events[6];
    static void clear() {
        resets = selects = starts = stops = reads = reset_rc = start_rc = 0;
        bad_select = bad_read = -1;
        for (int i = 0; i < 6; ++i) values[i] = events[i] = 0;
    }
    static int reset() { ++resets; return reset_rc; }
    static int select(int n, uint8_t event) {
        ++selects; events[n] = event; return n == bad_select ? -7 : 0;
    }
    static int start() { ++starts; return start_rc; }
    static int stop() { ++stops; return 0; }
    static int read(int n, uint32_t* p) {
        ++reads;
        if (n == bad_read) return -7;
        *p = values[n]; return 0;
    }
};
void silent_log(const char*, ...) {}
using Probe = amr::vita::TickPmu<FakePmu>;
}

TEST(tick_pmu_accumulates_only_bracketed_work_and_stops_once) {
    FakePmu::clear();
    Probe p;
    for (int i = 0; i < 6; ++i) FakePmu::values[i] = 100 + i;
    p.begin(silent_log);
    CHECK_EQ(FakePmu::resets, 1);
    CHECK_EQ(FakePmu::selects, 6);
    CHECK_EQ(FakePmu::starts, 1);
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ(FakePmu::events[i], p.events[i]);
        FakePmu::values[i] += i + 1;
    }
    p.end(silent_log);
    CHECK_EQ(p.frames, 1u);
    for (int i = 0; i < 6; ++i) CHECK_EQ(p.totals[i], uint64_t(i + 1));
    // Work outside the brackets is not included in the next delta.
    for (auto& v : FakePmu::values) v += 1000;
    p.begin(silent_log);
    for (auto& v : FakePmu::values) v += 10;
    p.end(silent_log);
    CHECK_EQ(p.frames, 2u);
    for (int i = 0; i < 6; ++i) CHECK_EQ(p.totals[i], uint64_t(i + 11));
    p.report(silent_log);
    p.report(silent_log);
    CHECK_EQ(FakePmu::stops, 1);
}

TEST(tick_pmu_handles_one_32_bit_counter_wrap) {
    FakePmu::clear();
    Probe p;
    for (auto& v : FakePmu::values) v = 0xfffffff0u;
    p.begin(silent_log);
    for (auto& v : FakePmu::values) v = 0x20;
    p.end(silent_log);
    CHECK_EQ(p.frames, 1u);
    for (auto total : p.totals) CHECK_EQ(total, 48u);
    p.report(silent_log);
}

TEST(tick_pmu_disables_on_api_errors_and_discards_incomplete_frames) {
    for (int stage = 0; stage < 5; ++stage) {
        FakePmu::clear();
        Probe p;
        if (stage == 0) FakePmu::reset_rc = -7;
        if (stage == 1) FakePmu::bad_select = 2;
        if (stage == 2) FakePmu::start_rc = -7;
        if (stage == 3) FakePmu::bad_read = 2;
        p.begin(silent_log);
        if (stage == 4) FakePmu::bad_read = 2;
        for (auto& v : FakePmu::values) v += 100;
        p.end(silent_log);
        CHECK(!p.active);
        CHECK_EQ(p.frames, 0u);
        for (auto total : p.totals) CHECK_EQ(total, 0u);
        const int read_calls = FakePmu::reads;
        p.begin(silent_log);
        p.end(silent_log);
        p.report(silent_log);
        CHECK_EQ(FakePmu::resets, 1);
        CHECK_EQ(FakePmu::reads, read_calls);
        CHECK_EQ(FakePmu::stops, stage >= 3 ? 1 : 0);
    }
}
