#pragma once

#include <vector>

namespace amr {
class Vm;
class World;
struct Object;

void register_me_gameplay_natives(Vm& vm);
void retain_me_training_assets(World& world);
void update_me_training_opponent(World& world);
Object* me_melee_target(World& world, Object* controller, float max_distance);

enum class MeActionAnim { Playing, Finished, Aborted, Idle };
void start_me_action_anim(World& world, Object* action, const std::vector<Object*>& targets);
MeActionAnim update_me_action_anim(World& world, Object* action, bool stop);
}  // namespace amr
