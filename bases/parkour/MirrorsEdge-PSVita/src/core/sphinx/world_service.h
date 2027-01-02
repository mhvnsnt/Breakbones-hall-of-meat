#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace amr {
class World;
class ObjectSet;
struct Object;
struct Name;
struct Vec3;

namespace sphinx {
// Opcode 13 writes the live selector without starting a clip or changing
// collision. The interpreted runner owns advancing the package cursor.
void write_anim_tree_branch(World& world, Object* pawn, int32_t branch);

struct SubconditionEvent;
class WorldService {
public:
    WorldService(World& world, Object* actor);
    ~WorldService();
    void begin_actor(Object* pawn);
    void init_handle(Object* handle);
    void add_handle(Object* handle);
    void activate_level(Object* level);
    void possession(Object* pawn);
    void configure(Object* pawn, Object* action);
    void queue_subcondition(Object* pawn, SubconditionEvent event);
    bool notify_player_hit(Object* attacker);
    bool queue_damage(Object* pawn, int32_t amount, Object* damage_class, uint8_t strength);
    bool queue_death(Object* pawn);
    struct PackagePosition { std::string_view name; int64_t cursor; };
    // External family selector boundary. Resolve against this pawn's cooked
    // package table, then run its authored sequence through the normal executor.
    bool start_named_package(Object* pawn, std::string_view package);
    PackagePosition active_package(Object* pawn) const;
    int32_t shield_reaction_index(Object* pawn, Name package);
    bool queue_shield_react(Object* pawn, int32_t package_index, bool may_break_strikeback);
    // A weapon pre-hit on `pawn` (SPEC-W1-grunt-head-look-strikeback): one
    // combat-row update with the current world time.
    bool pre_attack_hit(Object* pawn, int32_t weapon, bool shield, int32_t shield_index);
    bool force_detach_from_alice(Object* pawn);
    void set_team_shuffle(Object* team, bool enabled);
    void release_scripted_go_to(Object* pawn);
    void animation_ended(Object* pawn, Object* node);
    bool active() const;
    void destroy_actor(Object* actor);
    void remove_level(const ObjectSet& removed);
    void forget_packages(const ObjectSet& removed);
    bool profile_pawn_tick(Object* pawn, float dt);
    void tick(float dt);
    std::string report() const;
    const std::string& failure() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace sphinx
}  // namespace amr
