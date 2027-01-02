#include "test.h"
#include "vita/frame_pipeline.h"
#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <thread>
using amr::vita::FramePipeline;
TEST(frame_pipeline_owner_handoff_and_bounded_slots) {
    FramePipeline p(true);
    const auto game = std::this_thread::get_id();
    auto owner = p.call([] { return std::this_thread::get_id(); });
    CHECK(owner != game);
    int slots[2] = {}, consumed = 0;
    for (int i=1; i<=1000; ++i) {
        p.wait();
        slots[i&1] = i;
        p.submit([&, i] { CHECK(std::this_thread::get_id()==owner); CHECK(slots[i&1]==i); consumed=i; });
    }
    p.wait(); CHECK(consumed==1000);
}
TEST(frame_pipeline_propagates_failure_and_remains_usable) {
    FramePipeline p(true);
    p.submit([] { throw std::runtime_error("render failed"); });
    bool caught=false;
    try { p.wait(); } catch (const std::runtime_error&) { caught=true; }
    CHECK(caught); CHECK(p.call([] { return 42; })==42);
}
TEST(frame_pipeline_off_stays_on_calling_thread) {
    FramePipeline p(false);
    const auto game=std::this_thread::get_id();
    CHECK(p.call([] { return std::this_thread::get_id(); })==game);
    int n=0; p.submit([&] { n=1; }); CHECK(n==1);
}

namespace {
// A display that keeps the job until the test opens it.
struct Gate {
    std::atomic<bool> open{false};
    void pass() { open = true; }
    void hold() const { while (!open) std::this_thread::yield(); }
};
}
TEST(frame_pipeline_release_lets_the_game_go_on_before_the_job_ends) {
    FramePipeline p(true);
    Gate display;
    int shared = 1;
    p.submit([&] { CHECK(shared == 1); p.release(); p.release(); display.hold(); });
    p.wait_released();
    CHECK(p.busy());
    shared = 2;             // the job has let go of it
    p.wait_released();      // nothing left to wait for
    display.pass();
    p.wait();
    CHECK(!p.busy());
    p.wait_released();
    CHECK(p.call([&] { return shared; }) == 2);
}
TEST(frame_pipeline_release_keeps_one_frame_in_flight) {
    FramePipeline p(true);
    int snapshot = 0, seen = 0;            // plain: a thread checker sees a wrong order
    std::atomic<int> running{0}, most{0};
    for (int i = 1; i <= 2000; ++i) {
        if (i % 3) p.wait_released();
        else p.wait();
        snapshot = i;
        if (i % 5 == 0 && p.busy()) std::this_thread::yield();
        p.submit([&, i] {
            most = std::max(most.load(), ++running);
            CHECK(snapshot == i);
            seen = snapshot;
            if (i % 7) p.release();        // some jobs never call it
            --running;
        });
    }
    p.wait();
    CHECK(seen == 2000);
    CHECK(most == 1);
}
TEST(frame_pipeline_failure_opens_both_waits) {
    FramePipeline p(true);
    for (bool before : {true, false}) {
        Gate late;
        p.submit([&, before] {
            if (before) throw std::runtime_error("render failed");
            p.release();
            late.hold();
            throw std::runtime_error("render failed");
        });
        bool first = false, second = false;
        try { p.wait_released(); } catch (const std::runtime_error&) { first = true; }
        CHECK(first == before);
        late.pass();
        try { p.wait(); } catch (const std::runtime_error&) { second = true; }
        CHECK(second == !before);          // told once, never lost
        CHECK(p.call([] { return 42; }) == 42);
    }
    // A failure after release that nobody waited for comes out of the next submit.
    p.submit([&] { p.release(); throw std::runtime_error("late"); });
    bool caught = false;
    try { p.wait_released(); p.submit([] {}); } catch (const std::runtime_error&) { caught = true; }
    CHECK(caught);
    p.wait();
}
