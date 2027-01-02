#pragma once

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <string>
#include "runner.h"
#include "core/vm.h"

namespace amr::sphinx {

// Read-only view of a config record or of a struct within that record.
struct Config {
    const Image& image;
    Range fields;
    Value get(std::string_view key) const;
    Config child(std::string_view key) const;
    Config reference(std::string_view key) const;
    Range array(std::string_view key) const;
    int32_t integer(std::string_view key, int32_t fallback = 0) const;
    float real(std::string_view key) const;
    std::string_view text(std::string_view key) const;
};

// One StrikBackDataArray row of a fight condition
// (SPEC-W1-grunt-head-look-strikeback). `package` is the resolved event
// package, invalid_id when the row names none.
struct StrikebackRow {
    int32_t weapon = 0;
    bool shield = false, special_index = false, ability = false;
    int32_t shield_index[2]{};
    int32_t min_combo = 0;
    float interval = 0;
    float chance = 0;
    Id package = invalid_id;
};

struct FightVariant {
    std::vector<float> weights[2];
    float delay[2]{};
    bool check_subconditions[2]{};
    bool restore_limits = false;
    bool far_default_melee = false;
    int32_t far_default_slot = 0;
    float speed = 0;
    Rot3 turn_rate{};
    bool scripted_facing_only = false;
    std::vector<StrikebackRow> strikebacks;
};

struct Subcondition {
    uint8_t type;
    std::string name;
    float parameter, chance;
    int64_t remaining, backup;
    int32_t slot;
    bool active, always, can_break, resume;
};

struct SubconditionEvent {
    uint8_t type;
    std::string name;
    int32_t info1 = 0, info2 = 0, info3 = 0;
};
constexpr uint8_t kNpcLandedFromFalling = 14;

class MiscEventLane {
public:
    bool enqueue(SubconditionEvent event);
    const std::vector<SubconditionEvent>& events() const { return events_; }
    void clear() { events_.clear(); }
    void retire_prefix(size_t count);
private:
    std::vector<SubconditionEvent> events_;
};

struct SubconditionResult {
    int32_t slot;
    bool can_break, resume;
    uint8_t accepted_type;
};

enum class FightPhase { Admission, Warning, Idle, Attack, Subcondition, Health, Strikeback, Transferred, Dead, ShieldReaction, Death };

bool subcondition_can_interrupt(FightPhase phase, bool row_break, bool health_break);
float common_horizontal_distance_squared(Vec3 pawn, Vec3 target);
std::optional<SubconditionEvent> common_horizontal_event(float previous, float current);

struct FightConfig {
    // Arrays are indexed by group (0 near, 1 far). Package references use
    // resolved IDs in the owning pawn's image.
    std::vector<Id> attacks[2], misc;
    std::vector<FightVariant> variants;
    std::vector<std::vector<Subcondition>> subconditions;
    float distance[2]{}, distance_offset[2]{};
    float near_skip_factor = 0;
    float near_limit_squared = 0;
    void update_distances(Config config);
    int32_t capacity[2]{};
    bool near_first = true;
    float shuffle_delay = 0;
};

Id named_package(const Image& image, Range package_list, std::string_view tag);
FightConfig read_fight_config(Config config, Range packages);
Config find_fight_config(const Image& image, Id pawn);
bool toggle_subconditions(FightConfig& fight, Config action);
int initial_group(bool near_first, const int32_t (&occupied)[2], const int32_t (&capacity)[2]);
std::optional<uint32_t> seed_modulus(uint8_t team_type, std::optional<float> delay);
float seeded_elapsed(uint32_t raw, uint32_t modulus, bool has_config);

bool advance_attack_timer(float& elapsed, float dt, float last_attack, float delay);
bool advance_shuffle_timer(bool enabled, float& remaining, float dt, float delay);
int32_t attacking_count(bool active, bool has_target, const std::vector<bool>& attack_process);

template<class T, class Draw>
void shuffle_roster(std::vector<T>& roster, Draw draw) {
    if (roster.size() < 2) return;
    if (roster.size() == 2) {
        std::swap(roster[0], roster[1]);
        return;
    }
    std::vector<T> shuffled;
    std::vector<bool> used(roster.size());
    do {
        shuffled.clear();
        std::fill(used.begin(), used.end(), false);
        while (shuffled.size() < roster.size()) {
            const size_t index = draw() % roster.size();
            if (used[index]) continue;
            shuffled.push_back(roster[index]);
            used[index] = true;
        }
    } while (shuffled == roster);
    roster.swap(shuffled);
}

template<class T, class Draw, class Refresh>
void shuffle_team(std::vector<T> (&rosters)[2], Draw draw, Refresh refresh) {
    for (int group : {1, 0}) shuffle_roster(rosters[group], draw);
    for (int group : {1, 0})
        for (size_t slot = 0; slot < rosters[group].size(); ++slot)
            refresh(group, slot, rosters[group][slot]);
}

struct PendingDamage {
    int32_t amount = 0;
    std::string damage_class;
    uint8_t strength = 0;
};

enum class MessageKind { Arrival = 2, RouteFailure = 3, Damage = 4, PlayerCollision = 7, Death = 14, Strikeback = 16, ShieldReact = 17 };

struct PendingMessage {
    MessageKind kind = MessageKind::Damage;
    PendingDamage damage;
    Handle recipient{};
    Handle auxiliary_source{};
    int32_t weapon = 0;   // Strikeback only
    bool shield = false;  // Strikeback only
    int32_t package_index = -1;
    bool may_break_strikeback = false;
};

class MessageLane {
public:
    explicit MessageLane(Handle recipient = {}, Handle auxiliary_source = {})
        : recipient_(recipient), auxiliary_source_(auxiliary_source) {}
    bool post_damage(int32_t amount, std::string damage_class, uint8_t strength);
    bool post_player_collision();
    bool post_death();
    bool post_strikeback(int32_t weapon, bool shield);
    bool post_shield_react(int32_t package_index, bool may_break_strikeback);
    bool enqueue(PendingMessage event);
    size_t size() const { return events_.size(); }

    template<class Receive>
    void drain(Receive receive) {
        for (size_t i = 0; i < events_.size(); ++i) {
            // Callbacks can append. Keep the current message independent of
            // vector storage and include new records in this blackboard pass.
            const auto event = std::move(events_[i]);
            receive(event);
        }
        events_.clear();
    }
private:
    static constexpr size_t capacity = 20;
    Handle recipient_, auxiliary_source_;
    std::vector<PendingMessage> events_;
};

template<class Executor, class Agent, class Receive, class Animation>
void run_brain_phases(MessageLane& lane, Executor executor, Agent agent, Receive receive, Animation animation) {
    executor();
    agent();
    lane.drain(receive);
    animation();
}

template<class Receive>
void dispatch_blackboard(MiscEventLane& misc, MessageLane& messages, Receive receive) {
    const auto marked = misc.events().size();
    messages.drain(receive);
    misc.retire_prefix(marked);
}

int32_t weighted_slot(const std::vector<float>& weights, uint32_t draw);

template<class Draw>
std::optional<int32_t> ordinary_attempt(float& elapsed, float dt, float& last_attack, float delay,
    const std::vector<float>& weights, Draw draw) {
    if (!advance_attack_timer(elapsed, dt, last_attack, delay)) return std::nullopt;
    const auto slot = weighted_slot(weights, draw());
    last_attack = elapsed;
    return slot;
}

// The GoTo agent fields Sphinx movement actions write: movement speed in
// world units (retail +0x94) and the cached rotation rate (+0x9C..+0xA4).
struct GoToAgent {
    float speed = 0;
    Rot3 rotation_rate{};
};

// The current fight variant's movement values: its rotator and its speed
// already converted to world units.
struct VariantMovement {
    Rot3 rotation_rate{};
    float speed = 0;
};

// Sphinx action 27, SphinxSequenceModifyRotateAndSpeed. Sets the executor's
// movement-override flag, copies SetRotation verbatim to the pawn's rotation
// rate and, with a GoTo agent, writes float32(SetSpeed * world_one_meter) and
// the same rotator to it. An absent SetRotation takes the class default
// (20000,20000,20000); an absent SetSpeed is a real zero. Pass 1 for
// world_one_meter without a Kynapse world. The runner advances the cursor.
void modify_rotate_and_speed(Config action, float world_one_meter, uint8_t& override_flag,
                             Rot3& pawn_rotation_rate, GoToAgent* go_to);

// The movement part of SphinxSequenceEventExecutor::SequencePackageFinshed.
// With restore and the flag exactly 1, clears the flag and, with the fight
// agent present, writes the current variant's rotator to the pawn and its
// speed to GoTo (zero for both without a current variant). This path leaves
// the GoTo cached rotation rate alone. Transfer cleanup passes restore false.
void finish_package_movement(bool restore, bool fight_agent, const VariantMovement* variant,
                             uint8_t& override_flag, Rot3& pawn_rotation_rate, GoToAgent* go_to);

// The sequence paths of SPEC-W1-grunt-attached-anim-and-interrupts. Each
// either runs SequencePackageFinshed with restore true (the forced cleanup
// 0x822A4578 or the normal terminal cleanup) or leaves the override alone.
enum class CleanupPath {
    NormalFinish, TransferSender, TransferReceiver, Resume, AnimationStopped, DamageEnqueued,
    RejectedSubcondition, EnteredHealth, EnteredStrikeback, EnteredShieldReaction, EnteredDeath,
    EnteredSubcondition, TargetDeadCancel
};
bool cleanup_restores(CleanupPath path);

// The pawn RotationRate and GoTo speed a saved package frame keeps. Resuming
// reinstalls both after the resume cleanup; it does not re-arm the override
// flag or touch the GoTo cached rotator.
struct SavedMovement {
    Rot3 pawn_rotation_rate{};
    float goto_speed = 0;
};
SavedMovement save_movement(Rot3 pawn_rotation_rate, const GoToAgent& go_to);
void resume_movement(const SavedMovement& saved, Rot3& pawn_rotation_rate, GoToAgent& go_to);

// The brain's combat info for strikeback admission: the tracked pawn (0 when
// empty), the streak count and its last hit, the auxiliary combo word and the
// strikeback latch.
struct ComboState {
    uint64_t pawn = 0;
    int32_t count = 0;
    float last_time = 0;
    bool last_shield = false;
    uint32_t auxiliary = 0;
    bool latch = false;
};

// The first row matching both weapon type and shield bool, or null.
const StrikebackRow* find_strikeback(const std::vector<StrikebackRow>& rows, int32_t weapon, bool shield);

// One positive pre-hit repetition (retail 0x822A45F8). Without a matching row
// nothing changes and nothing is drawn. Otherwise the streak extends only for
// the same tracked pawn and shield bool, strictly inside ComboInterval and,
// for a shield row with the special-index rule, on one of its two indices; a
// broken streak restarts at one and clears the auxiliary word, keeping the
// tracked pawn. With count >= the row minimum, the latch clear and the
// ability set, `draw` runs once (rand() % 100) and the latch is set when the
// row chance is greater. Returns true when the latch was set, which is when
// retail posts brain message 16.
bool strikeback_hit(const std::vector<StrikebackRow>& rows, ComboState& state, int32_t weapon, bool shield,
                    int32_t shield_index, uint64_t pawn, float now, const std::function<uint32_t()>& draw);

// FightStrikBack Exit (0x822A4798 with false): drops the count and the latch.
void strikeback_exit(ComboState& state);

// FightStrikBack.Enter's FightAgent message table (0x832F5A30): enabled for
// TakeDamage (4, whose FightAgent handler is a no-op), ShieldReact (17) and
// Dead (14); disabled for ArriveDestination (2), PreAttack (5), StrikBack
// (16) and SpecialHit (18).
bool fight_strikeback_accepts(int32_t message_id);

// The DoomGeneral TakeDamage handler (0x82B36FA8) while its FSM is in Fight:
// look up the health-event package at pre-hit health (health + damage), then
// at current health; switch the nested FightAgent to HealthEvent only for a
// different, non-null package. A running executor is saved when that package
// requests resumption (ShouldReturnOriginalPackage, mask 0x40000000).
struct HealthSwitch {
    Id before = invalid_id, after = invalid_id;
    bool change = false, save = false;
};
template<class Lookup, class Resume>
HealthSwitch health_event_switch(int32_t health, int32_t damage, bool running, Lookup lookup, Resume resume) {
    HealthSwitch result;
    result.before = lookup(health + damage);
    result.after = lookup(health);
    result.change = result.after != invalid_id && result.after != result.before;
    result.save = result.change && running && resume(result.after);
    return result;
}

int32_t admit_attack(int32_t slot, bool blocked, bool in_range);
std::optional<SubconditionResult> check_subconditions(std::vector<Subcondition>& rows,
    const std::vector<SubconditionEvent>& events, bool group_enabled, uint32_t draw);
int32_t health_threshold(Config package, int32_t max_health);
Id health_package(const Image& image, Id pawn, int32_t health, std::optional<int32_t> live_max = {});
}  // namespace amr::sphinx
