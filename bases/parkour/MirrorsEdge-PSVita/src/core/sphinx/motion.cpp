#include "motion.h"

#include <algorithm>
#include "core/detmath.h"
#include "core/movement.h"
#include "core/ue_math.h"

namespace amr::sphinx {

std::optional<WalkingRequest> initial_walking(bool valid, uint8_t physics) {
    if (!valid || physics != PHYS_None) return std::nullopt;
    return WalkingRequest{PHYS_Walking, 0, {0, 0, 1}};
}

const char* speed_property(uint8_t physics) {
    if (physics == 4) return "AirSpeed";
    if (physics == 3) return "WaterSpeed";
    return "GroundSpeed";
}

float desired_speed(bool active, float speed, float scale, float mode_speed) {
    if (!active || !(speed > 0) || !(mode_speed > 0)) return 0;
    return std::max(speed, 0.1f * scale) / mode_speed;
}

amr::Vec3 kaim_direction(amr::Vec3 vector) { return {-vector.z, vector.x, vector.y}; }

amr::Vec3 acceleration(amr::Vec3 direction, float rate) {
    const float length = detmath::sqrt(direction.x * direction.x +
        direction.y * direction.y + direction.z * direction.z);
    if (!(length > 0)) return {};
    return {direction.x * rate / length, direction.y * rate / length, direction.z * rate / length};
}

Rot3 desired_heading(Rot3 current, amr::Vec3 facing, std::optional<float> explicit_heading) {
    if (explicit_heading) {
        current.yaw = int32_t((180.f - *explicit_heading) * 182.04167f);
    } else if (facing.x != 0 || facing.y != 0) {
        const float input[3]{facing.x, facing.y, facing.z};
        int32_t rotation[3];
        vector_to_rot(input, rotation);
        current.yaw = rotation[1];
    }
    return current;
}

float planar_squared(amr::Vec3 a, amr::Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y;
    return x * x + y * y;
}

void ApproachTiming::submit(float planar_distance, float speed) {
    timeout = 2.f + 6.f * planar_distance / speed;
    elapsed = refresh_elapsed = 0;
}

bool ApproachTiming::refresh(float interval) {
    if (!(interval > 0) || refresh_elapsed < interval) return false;
    refresh_elapsed = 0;
    return true;
}

bool ApproachTiming::goal_changed(float squared_shift, float tolerance) const {
    return squared_shift > tolerance * tolerance;
}

MovementStatus ApproachTiming::status(bool arrived, bool proximity, bool route_failed) const {
    if (arrived) return MovementStatus::Arrived;
    if (elapsed > timeout) return MovementStatus::TimedOut;
    if (proximity) return MovementStatus::CollisionStop;
    if (route_failed) return MovementStatus::RouteFailed;
    return MovementStatus::Pending;
}

amr::Vec3 approach_candidate(amr::Vec3 target, amr::Vec3 approach, float distance, int32_t yaw_offset) {
    const auto unit = acceleration({approach.x, approach.y, 0}, 1);
    const auto direction = unit.x == 0 && unit.y == 0 ? amr::Vec3{1, 0, 0} : unit;
    float turn[3];
    rot_to_vector(0, yaw_offset, turn);
    return {target.x - (direction.x * turn[0] - direction.y * turn[1]) * distance,
            target.y - (direction.x * turn[1] + direction.y * turn[0]) * distance, target.z};
}

bool ally_distress_wakes(bool in_fight_state) { return !in_fight_state; }
}  // namespace amr::sphinx
