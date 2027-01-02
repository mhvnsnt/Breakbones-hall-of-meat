#pragma once

#include <optional>
#include "core/vm.h"
#include "runner.h"

namespace amr::sphinx {

struct WalkingRequest { uint8_t mode, secondary; amr::Vec3 normal; };
// Models the separate retail action bridge for lab fixtures.
std::optional<WalkingRequest> initial_walking(bool valid, uint8_t physics);
const char* speed_property(uint8_t physics);
float desired_speed(bool active, float speed, float scale, float mode_speed);
amr::Vec3 kaim_direction(amr::Vec3 vector);
amr::Vec3 acceleration(amr::Vec3 direction, float rate);
Rot3 desired_heading(Rot3 current, amr::Vec3 facing, std::optional<float> explicit_heading = {});
float planar_squared(amr::Vec3 a, amr::Vec3 b);

struct ApproachTiming {
    float timeout = 0, elapsed = 0, refresh_elapsed = 0;
    void submit(float planar_distance, float speed);
    bool refresh(float interval);
    bool goal_changed(float squared_shift, float tolerance) const;
    MovementStatus status(bool arrived, bool proximity, bool route_failed) const;
};

struct Candidate {
    amr::Vec3 goal;
    size_t index;
    bool fallback;
};

amr::Vec3 approach_candidate(amr::Vec3 target, amr::Vec3 approach, float distance, int32_t yaw_offset);
bool ally_distress_wakes(bool in_fight_state);

template<class Ground, class Accept>
Candidate probe_approach(amr::Vec3 target, amr::Vec3 direction, float distance, Ground ground, Accept accept) {
    constexpr int32_t offsets[] = {0, 5461, -5461, 10922, -10922, 16384, -16384, 21845, -21845, 27306, -27306};
    for (size_t i = 0; i < std::size(offsets); ++i) {
        const auto candidate = ground(approach_candidate(target, direction, distance, offsets[i]));
        if (accept(candidate, i, offsets[i])) return {candidate, i, false};
    }
    return {ground(approach_candidate(target, direction, distance, 0)), 0, true};
}
}  // namespace amr::sphinx
