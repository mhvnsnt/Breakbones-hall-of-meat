#pragma once

#include <memory>
#include <optional>

#include "image.h"

namespace amr::sphinx {

// Integration supplies a fresh nonzero generation on every reuse of a slot,
// including reuse after a level reload. The same type can identify a target.
struct Handle {
    uint32_t slot = 0;
    uint64_t generation = 0;
    bool operator==(const Handle& rhs) const {
        return slot == rhs.slot && generation == rhs.generation;
    }
};

struct ActionToken {
    Handle owner;
    uint64_t sequence = 0;
    bool operator==(const ActionToken& rhs) const {
        return owner == rhs.owner && sequence == rhs.sequence;
    }
};

enum class AnimationEnd { Completed, Interrupted, Cancelled };

class AnimationPort {
public:
    virtual ~AnimationPort() = default;
    // On success, the port owns saved rotation and optional lock state until
    // release. A failed start must leave the pawn unchanged.
    virtual bool start(ActionToken token, const Animation& config, std::string_view name) = 0;
    virtual void release(ActionToken token, AnimationEnd reason) = 0;
};

struct ApproachRequest {
    Handle target;
    float standoff_uu;
    float speed_uu_per_s;
    float refresh_seconds;
    float tolerance_uu;
    bool face_player;
    bool stop_on_npc;
    bool camera_direction;
};

enum class MovementStatus { Pending, Arrived, TimedOut, CollisionStop, RouteFailed, Cancelled };

struct Inputs;

class MovementPort {
public:
    virtual ~MovementPort() = default;
    // Start on the first blocking update. Poll acquires/refreshes the route
    // and may immediately report arrival or route failure.
    virtual bool start(ActionToken token, const ApproachRequest& request) = 0;
    virtual MovementStatus poll(ActionToken token, float dt, const Inputs& inputs) = 0;
    virtual void release(ActionToken token, MovementStatus reason) = 0;
};

struct Inputs {
    Handle target;
    Vec3 pawn_position;
    std::optional<Vec3> player_position;
    int32_t pawn_yaw = 0;
    int32_t health = 0;
    float world_units_per_meter = 1;  // 100 in stock W1, 1 without a Kynapse world
};

struct DamageMessage {
    Handle recipient;
    Handle instigator;
    int32_t amount = 0;
    Vec3 hit_location;
    Vec3 momentum;
    std::string_view damage_class;  // borrowed for this call
    uint8_t strength = 0;
};

struct PlayerHitMessage {
    Handle attacker;
    bool victim_is_player = false;
    bool owner_controller_resolved = false;
    bool compatible_brain_resolved = false;
};

class QueryPort {
public:
    virtual ~QueryPort() = default;
    virtual std::optional<int32_t> condition(Handle, const Inputs&, const Condition&) {
        return std::nullopt;
    }
    // Optional immediate-action dispatch, including cosmetic actions. A deliberate cosmetic-only
    // no-op can return true. Missing gameplay actions must return false.
    virtual bool action(Handle, const Image&, const Action&) { return false; }
    virtual bool allow_attach(Handle) { return true; }
    virtual void attach_admitted(Handle, const Animation&) {}
    virtual bool attach_started(Handle owner, const Image& image, const Action& attachment) {
        return action(owner, image, attachment);
    }
    virtual bool attach_timed_out(Handle) { return false; }
    virtual void attach_finished(Handle) {}
    virtual void variant_changed(Handle, int32_t /*current*/, int32_t /*previous*/,
                                 bool /*clean_old*/) {}
    // Route the typed message to the fight/reaction policy. The runner does
    // not pick a damage package or reorder AnimEnd and damage on its own.
    virtual bool damage(const DamageMessage&) { return false; }
    virtual void condition_result(Handle, const Condition&, std::optional<int32_t>) {}
    virtual void random_jump(Handle, uint32_t, uint32_t) {}
    virtual void visit(Handle, Id /*package*/, uint32_t /*slot*/) {}
};

struct Ports {
    QueryPort& queries;
    AnimationPort* animation = nullptr;
    MovementPort* movement = nullptr;
};

enum class Status { Idle, Running, Blocked, Boundary, Complete, Transfer, Failed, Retired };
enum class Failure {
    None, ExpiredImage, InvalidDelta, InvalidSlot, MissingAction, MissingInput,
    UnsupportedCondition, UnhandledAction, UnknownPackage, ContextLimit,
    Runaway, AnimationRejected, MovementRejected, UnhandledDamage, TokenLimit
};

struct Location {
    Id package = invalid_id;
    int64_t cursor = 0;
};

struct Transfer {
    Id package = invalid_id;
    Id name = 0;  // requested tag, for diagnostics even when no receiver exists
};

struct BrainInit {
    uint32_t seed = 0;
    int32_t variant = 0;
    int32_t previous_variant = 0;
    bool hit_player = false;
};

std::optional<int32_t> distance_player(const Inputs& inputs);
std::optional<int32_t> angle_player(const Inputs& inputs);

class TriggerCounter {
public:
    int32_t evaluate(int32_t input);
    void reset() { value_.reset(); }
private:
    std::optional<int32_t> value_;
};

class Brain {
public:
    static constexpr uint32_t immediate_limit = 128;
    static constexpr size_t context_limit = 224;

    static std::unique_ptr<Brain> create(const std::shared_ptr<const Image>& image,
                                         Id pawn, Handle owner, BrainInit init = {});
    Brain(const Brain&) = delete;
    Brain& operator=(const Brain&) = delete;

    // Enter an owned package from the selector. A fresh entry clears the stack
    // and releases any active action. Call retire before tearing down the ports.
    bool start(Id package);
    bool enter_transfer();
    bool interrupt(Id package, bool resume);
    // HealthEvent entry is not repeated when a later notification chooses a different band.
    bool save_health_continuation(bool resume);
    bool refresh_health_package(Id package);

    void configure_variant_count(int32_t count) { variant_count_ = count; }
    std::optional<int64_t> saved_cursor() const;
    uint32_t random();
    bool resume_saved();
    void cancel(bool reset_variant = false);
    void retire();
    Status poll_action(float dt, const Inputs& inputs, Ports& ports);
    Status execute_actions(const Inputs& inputs, Ports& ports);
    Status step(float dt, const Inputs& inputs, Ports& ports);
    bool deliver_anim_end(ActionToken token, AnimationEnd reason);
    bool deliver_player_hit(const PlayerHitMessage& hit);
    bool deliver_damage(const DamageMessage& damage, Ports& ports);
    bool force_detach_from_alice();

    Status status() const { return status_; }
    Failure failure() const { return failure_; }
    Location location() const { return location_; }
    Id active_action() const { return active_; }
    int32_t variant() const { return variant_; }
    int32_t previous_variant() const { return previous_variant_; }
    bool hit_player() const { return hit_player_; }
    float wait_remaining() const { return wait_remaining_; }
    uint64_t rng_draws() const { return rng_draws_; }
    size_t saved_contexts() const { return saved_.size(); }
    Transfer transfer() const { return transfer_; }

private:
    struct Context { Id package; int64_t cursor; };
    enum class AttachPhase { Start, Holding, Detaching };
    static_assert(sizeof(Context) * context_limit <= 3584, "runner continuation storage");

    Brain(const std::shared_ptr<const Image>& image, Id pawn, Handle owner, BrainInit init);
    bool owns(const Image& image, Id package) const;
    void enter(Location location);
    void release(MovementStatus movement_reason = MovementStatus::Cancelled);
    Status fail(Failure failure);
    bool poll(const Image& image, float dt, const Inputs& inputs, Ports& ports);
    bool poll_attach(const Image& image, const Action& action, float dt, Ports& ports);
    bool start_animation(const Image& image, const Animation& animation, Ports& ports);
    bool test(const Image& image, const Action& action, const Inputs& inputs, Ports& ports);
    void request(const Image& image, const Action& action, uint32_t count);
    bool new_token();
    bool alive(Handle owner) const;

    std::weak_ptr<const Image> image_;
    Id pawn_;
    Handle owner_;
    Location location_;
    Transfer transfer_;
    std::vector<Context> saved_;
    Id active_ = invalid_id;
    Opcode blocker_ = Opcode::Exit;
    Status status_ = Status::Idle;
    Failure failure_ = Failure::None;
    int32_t variant_;
    int32_t previous_variant_;
    int32_t variant_count_ = -1;  // Unqualified families retain their existing policy.
    bool hit_player_;
    bool wait_initialized_ = false;
    AttachPhase attach_phase_ = AttachPhase::Start;
    AnimationPort* active_animation_ = nullptr;
    MovementPort* active_movement_ = nullptr;
    QueryPort* active_attachment_ = nullptr;
    std::optional<AnimationEnd> anim_end_;
    float wait_remaining_ = 0;
    uint64_t sequence_ = 0;
    TriggerCounter trigger_count_;
    uint32_t rng_;
    uint64_t rng_draws_ = 0;
};

}  // namespace amr::sphinx
