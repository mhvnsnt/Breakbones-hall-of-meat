#pragma once
#include <functional>

namespace amr {
struct Rot3;
struct Vec3;
struct Rot3;
class Vm;
class World;
struct Object;

void register_me_ai_natives(Vm& vm);
// ATdAIManager::Tick: who throws a grenade, and how fast the bots turn.
void me_tick_ai_manager(World& world, Object* manager, float dt);
// The manager knows a guard from the tick in which the PC makes him: its scripts
// share turns, path searches and news by the length of that list. A guard who is
// still made has an empty place there. `count` such places in all.
void me_keep_guard_places(World& world, int count);
// The guard who came last takes the empty place that has `before` others in front.
void me_take_guard_place(World& world, Object* controller, int before);
void me_check_bot_fire(World& world, Object* controller);
void me_set_last_seen(World& world, Object* manager, Object* enemy, Vec3 place);
// ATdBotPawn::IsCrouching: down, or on his way down or up.
// 011E8850: is this pawn near enough and in front of him, so that the lines of sight are worth a look.
bool me_bot_may_see(World& world, Object* controller, Object* target);
bool me_bot_crouches(World& world, Object* pawn);
bool me_bot_busy_crouching(World& world, Object* pawn); // only on his way
bool me_bot_crouch_state(World& world, Object* pawn);   // only once there
void me_bot_set_rotation(World& world, Object* pawn, Rot3 rotation); // ATdBotPawn::TdSetRotation
void me_tick_bot_aim(World& world, Object* controller, float dt);
// AController::CanHear (00FA67E0) and the one of the policemen (011E86C0): theirs hears nothing while he has an enemy, and
// leaves his alertness out. `clear`: no wall of the level between his eyes and the noise.
bool me_hears_noise(World& w, Object* controller, Object* listener, Vec3 noise, float loudness,
                    const std::function<bool(Vec3 eyes)>& clear);
// ATdAIController::Tick (011E7B30). Without a living pawn the controller does nothing at all: no state, no timer.
bool me_bot_ticks(World& w, Object* bot);
void me_tick_bot_sight(World& world, Object* controller);
void me_tick_pilot_sight(World& world, Object* controller);
// AController::LineOfSightTo, from his eyes or from a given place.
bool me_line_of_sight(World& world, Object* controller, Object* other, const Vec3* from = nullptr);
// AController::CanSeeByPoints: from a place with a look, by the sight of his pawn.
bool me_can_see_by_points(World& world, Object* controller, Vec3 from, Vec3 to, Rot3 look);
// EnemyDistance, EnemyDir and EnemyDot for the training partner, who has no Team.
void me_track_player_without_team(World& world, Object* controller);
void me_update_route_distance(World& world, Object* controller);
}  // namespace amr
