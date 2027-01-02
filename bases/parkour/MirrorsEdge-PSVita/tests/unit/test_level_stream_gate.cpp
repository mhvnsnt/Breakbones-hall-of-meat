#include "core/level_stream_gate.h"
#include "test.h"

TEST(level_stream_gate_requires_both_payloads_in_either_order) {
    amr::LevelStreamGate gate;
    CHECK(!gate.request(""));
    for (bool game_first : {true, false}) {
        auto id = gate.request("Roof");
        CHECK(id && id == gate.request("Roof"));
        CHECK(!gate.publish(id));
        CHECK(game_first ? gate.game_ready(id) : gate.display_ready(id));
        CHECK(!gate.ready(id));
        CHECK(!gate.publish(id));
        CHECK(!gate.release(id));
        CHECK(game_first ? gate.display_ready(id) : gate.game_ready(id));
        CHECK(gate.ready(id));
        CHECK(gate.entries().count(id) && !gate.entries().at(id).published);
        CHECK(gate.publish(id));
        CHECK(gate.entries().count(id) && gate.entries().at(id).published);
        CHECK(!gate.publish(id));
        CHECK(!gate.cancel(id));
        CHECK(gate.release(id));
        CHECK(!gate.ready(id));
        CHECK(!gate.release(id));
    }
}

TEST(level_stream_gate_continue_rejects_stale_completions) {
    amr::LevelStreamGate gate;
    auto old = gate.request("Roof");
    auto other = gate.request("Street");
    CHECK(gate.game_ready(old));
    CHECK(gate.display_ready(other));
    CHECK(gate.cancel(old));
    auto next = gate.request("Roof");
    CHECK(next != old);
    CHECK(gate.game_ready(next));
    CHECK(!gate.display_ready(old));
    CHECK(!gate.publish(next));
    CHECK(!gate.cancel(old));
    CHECK(gate.game_ready(other));
    CHECK(gate.publish(other));
    CHECK(gate.display_ready(next));
    CHECK(gate.cancel(next));
    CHECK(gate.release(other));
    CHECK(gate.entries().empty());
}
