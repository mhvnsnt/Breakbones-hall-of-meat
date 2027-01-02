#include "runner.h"

#include <algorithm>
#include <cmath>

#include "core/detmath.h"
#include "core/ue_math.h"

namespace amr::sphinx {

std::optional<int32_t> distance_player(const Inputs& inputs) {
    if (!inputs.player_position) return std::nullopt;
    const auto& player = *inputs.player_position;
    const auto& pawn = inputs.pawn_position;
    const float x = player.x - pawn.x, y = player.y - pawn.y, z = player.z - pawn.z;
    const float distance = detmath::sqrt(x*x + y*y + z*z);
    if (!std::isfinite(distance) || distance >= 2147483648.f) return std::nullopt;
    return static_cast<int32_t>(distance);
}

std::optional<int32_t> angle_player(const Inputs& inputs) {
    if (!inputs.player_position) return std::nullopt;
    const float x = inputs.player_position->x - inputs.pawn_position.x;
    const float y = inputs.player_position->y - inputs.pawn_position.y;
    if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
    int32_t rot[3];
    const float direction[3] = {x, y, 0.f};
    vector_to_rot(direction, rot);
    const auto target = static_cast<uint16_t>(rot[1]);
    const auto pawn = static_cast<uint16_t>(inputs.pawn_yaw);
    int32_t diff = std::abs(int32_t(target) - int32_t(pawn));
    if (diff > 32767) diff = 65535 - diff;
    return 2 * static_cast<int32_t>(float(diff) * 360.f / 65535.f);
}

int32_t TriggerCounter::evaluate(int32_t input) {
    if (value_) return --*value_;
    if (input > 0) value_ = input;
    return value_.value_or(0);
}

Brain::Brain(const std::shared_ptr<const Image>& image, Id pawn, Handle owner, BrainInit init)
    : image_(image), pawn_(pawn), owner_(owner), variant_(init.variant),
      previous_variant_(init.previous_variant), hit_player_(init.hit_player), rng_(init.seed) {}

std::unique_ptr<Brain> Brain::create(const std::shared_ptr<const Image>& image,
                                     Id pawn, Handle owner, BrainInit init) {
    if (!image || pawn >= image->data().pawns.size() || owner.generation == 0) return nullptr;
    return std::unique_ptr<Brain>(new Brain(image, pawn, owner, init));
}

bool Brain::owns(const Image& image, Id package) const {
    const auto& t = image.data();
    const auto& pawn = t.pawns[pawn_];
    if (package >= t.packages.size()) return false;
    for (auto list : {pawn.packages, pawn.health_packages}) {
        auto first = t.package_lists.begin() + list.first;
        auto last = first + list.count;
        if (std::find(first, last, package) != last) return true;
    }
    return false;
}

void Brain::enter(Location location) {
    location_ = location;
    trigger_count_.reset();
    transfer_ = {};
    failure_ = Failure::None;
    status_ = Status::Running;
    wait_remaining_ = 0;
}

bool Brain::start(Id package) {
    const auto image = image_.lock();
    if (status_ == Status::Retired || !image || !owns(*image, package)) return false;
    release();
    saved_.clear();
    enter({package, 0});
    return true;
}

bool Brain::interrupt(Id package, bool resume) {
    const auto image = image_.lock();
    if (status_ == Status::Retired || !image || !owns(*image, package) ||
        (resume && saved_.size() == context_limit)) return false;
    if (resume && status_ == Status::Transfer) saved_.push_back({transfer_.package, -1});
    else if (resume) saved_.push_back({location_.package, location_.cursor - 1});
    else saved_.clear();
    release();
    enter({package, 0});
    return true;
}

bool Brain::save_health_continuation(bool resume) {
    if (!resume) saved_.clear();
    else if (saved_.size() == context_limit) return false;
    else if (status_ == Status::Transfer) saved_.push_back({transfer_.package, -1});
    else saved_.push_back({location_.package, location_.cursor - 1});
    return true;
}

bool Brain::refresh_health_package(Id package) {
    const auto image = image_.lock();
    if (!image || !owns(*image, package) || status_ == Status::Retired) return false;
    location_.package = package;
    return true;
}

std::optional<int64_t> Brain::saved_cursor() const {
    return saved_.empty() ? std::nullopt : std::optional<int64_t>{saved_.back().cursor};
}

bool Brain::enter_transfer() {
    if (status_ != Status::Transfer || image_.expired()) return false;
    enter({transfer_.package, 0});
    return true;
}

bool Brain::resume_saved() {
    if (status_ != Status::Complete || saved_.empty() || image_.expired()) return false;
    auto context = saved_.back();
    saved_.pop_back();
    enter({context.package, context.cursor + 1});
    return true;
}

void Brain::release(MovementStatus movement_reason) {
    auto* animation = active_animation_;
    auto* movement = active_movement_;
    auto* attachment = active_attachment_;
    const auto end = anim_end_.value_or(AnimationEnd::Cancelled);
    active_ = invalid_id;
    active_animation_ = nullptr;
    active_movement_ = nullptr;
    active_attachment_ = nullptr;
    anim_end_.reset();
    wait_initialized_ = false;
    attach_phase_ = AttachPhase::Start;
    const ActionToken token{owner_, sequence_};
    if (animation) animation->release(token, end);
    if (movement) movement->release(token, movement_reason);
    if (attachment) attachment->attach_finished(owner_);
}

void Brain::cancel(bool reset_variant) {
    if (status_ == Status::Retired) return;
    status_ = Status::Idle;
    location_ = {};
    failure_ = Failure::None;
    trigger_count_.reset();
    release();
    saved_.clear();
    transfer_ = {};
    if (reset_variant) variant_ = previous_variant_ = 0;
    hit_player_ = false;
}

void Brain::retire() {
    cancel();
    status_ = Status::Retired;
}

Status Brain::fail(Failure failure) {
    failure_ = failure;
    trigger_count_.reset();
    status_ = Status::Failed;
    release();
    saved_.clear();
    return status_;
}

bool Brain::new_token() {
    if (sequence_ == UINT64_MAX) {
        fail(Failure::TokenLimit);
        return false;
    }
    ++sequence_;
    return true;
}

bool Brain::alive(Handle owner) const {
    return owner_ == owner && status_ != Status::Retired && status_ != Status::Failed && !image_.expired();
}

bool Brain::deliver_anim_end(ActionToken token, AnimationEnd reason) {
    if (!alive(token.owner) || active_ == invalid_id ||
        (blocker_ != Opcode::PlayAnim && blocker_ != Opcode::AttachAlice) ||
        !active_animation_ || token.sequence != sequence_ || anim_end_ || reason == AnimationEnd::Cancelled)
        return false;
    anim_end_ = reason;
    return true;
}

bool Brain::force_detach_from_alice() {
    if (active_ == invalid_id || blocker_ != Opcode::AttachAlice) return false;
    if (attach_phase_ == AttachPhase::Holding) wait_remaining_ = 0.f;
    return true;
}

bool Brain::deliver_player_hit(const PlayerHitMessage& hit) {
    if (!alive(hit.attacker) || !hit.victim_is_player ||
        !hit.owner_controller_resolved || !hit.compatible_brain_resolved) return false;
    hit_player_ = true;
    return true;
}

bool Brain::deliver_damage(const DamageMessage& damage, Ports& ports) {
    if (!alive(damage.recipient)) return false;
    if (ports.queries.damage(damage)) return true;
    fail(Failure::UnhandledDamage);
    return false;
}

uint32_t Brain::random() {
    ++rng_draws_;
    rng_ = rng_ * 1664525u + 1013904223u;
    return rng_;
}

bool Brain::test(const Image& image, const Action& action, const Inputs& inputs, Ports& ports) {
    const auto& rows = image.data().conditions;
    for (Id i = action.operand.first; i < action.operand.first + action.operand.count; ++i) {
        const auto& row = rows[i];
        std::optional<int32_t> actual;
        Failure missing = Failure::MissingInput;
        switch (row.selector) {
            case Selector::TriggerCountZero: actual = trigger_count_.evaluate(row.extra); break;
            case Selector::DistPlayer: actual = distance_player(inputs); break;
            case Selector::DistPlayerZ:
                if (inputs.player_position) {
                    const float distance = std::abs(inputs.pawn_position.z - inputs.player_position->z);
                    if (distance < 2147483648.f) actual = static_cast<int32_t>(distance);
                }
                break;
            case Selector::AnglePlayer: actual = angle_player(inputs); break;
            case Selector::SelfHpAbsolute: actual = inputs.health; break;
            case Selector::LastSequenceHitPlayer: actual = hit_player_; break;
            case Selector::CheckCurrentConditionIndex: actual = variant_; break;
            default:
                actual = ports.queries.condition(owner_, inputs, row);
                missing = Failure::UnsupportedCondition;
                break;
        }
        ports.queries.condition_result(owner_, row, actual);
        if (!actual) {
            fail(missing);
            return false;
        }
        switch (row.comparison) {
            case Comparison::Equal: if (*actual == row.value) continue; break;
            case Comparison::Greater: if (*actual > row.value) continue; break;
            case Comparison::Less: if (*actual < row.value) continue; break;
            default: break;
        }
        return false;
    }
    return true;
}

void Brain::request(const Image& image, const Action& action, uint32_t count) {
    const auto& t = image.data();
    const auto list = t.pawns[pawn_].packages;
    transfer_ = {invalid_id, action.operand.first};
    if (action.flags & UseCookedIndex) {
        if (action.argument >= 0 && uint32_t(action.argument) < list.count)
            transfer_.package = t.package_lists[list.first + action.argument];
    } else {
        for (Id i = list.first; i < list.first + list.count; ++i) {
            const Id package = t.package_lists[i];
            if (package != invalid_id && image.same_name(t.packages[package].name, transfer_.name)) {
                transfer_.package = package;
                break;
            }
        }
    }
    if (transfer_.package == invalid_id) {
        fail(Failure::UnknownPackage);
        return;
    }
    if (action.flags & SaveContext) {
        if (saved_.size() == context_limit) {
            fail(Failure::ContextLimit);
            return;
        }
        if (saved_.size() == saved_.capacity())
            saved_.reserve(std::min(context_limit, std::max<size_t>(4, saved_.size() * 2)));
        saved_.push_back({location_.package, location_.cursor});
    } else {
        saved_.clear();
    }
    location_.cursor = count;
    trigger_count_.reset();
    status_ = Status::Transfer;
}

bool Brain::start_animation(const Image& image, const Animation& animation, Ports& ports) {
    active_animation_ = ports.animation;  // Accept an inline animation end during start.
    if (!active_animation_ || !active_animation_->start({owner_, sequence_}, animation, image.text(animation.name))) {
        active_animation_ = nullptr;
        fail(Failure::AnimationRejected);
        return false;
    }
    if (animation.clear_hit) hit_player_ = false;
    return true;
}

bool Brain::poll_attach(const Image& image, const Action& action, float dt, Ports& ports) {
    const auto& attachments = image.data().attachments;
    if (action.operand.first >= attachments.size()) {
        fail(Failure::MissingAction);
        return false;
    }
    const auto& setup = attachments[action.operand.first];
    if (attach_phase_ == AttachPhase::Start) {
        if (!start_animation(image, setup.attach, ports)) return false;
        if (!ports.queries.attach_started(owner_, image, action)) {
            fail(Failure::UnhandledAction);
            return false;
        }
        attach_phase_ = AttachPhase::Holding;
        wait_remaining_ = setup.time;
        return false;
    }
    if (attach_phase_ == AttachPhase::Detaching) return anim_end_.has_value();
    if (!anim_end_ && wait_remaining_ > 0.f) {
        wait_remaining_ -= dt;
        return false;
    }

    const bool timed_out = !anim_end_;
    auto* previous = active_animation_;
    active_animation_ = nullptr;
    previous->release({owner_, sequence_}, anim_end_.value_or(AnimationEnd::Cancelled));
    anim_end_.reset();
    if (!new_token() || !start_animation(image, setup.detach, ports)) return false;
    attach_phase_ = AttachPhase::Detaching;
    if (timed_out && !ports.queries.attach_timed_out(owner_)) fail(Failure::UnhandledAction);
    return false;
}

bool Brain::poll(const Image& image, float dt, const Inputs& inputs, Ports& ports) {
    const auto& t = image.data();
    const auto& action = t.actions[active_];
    switch (blocker_) {
        case Opcode::WaitTime:
            if (!wait_initialized_) {
                wait_remaining_ = t.waits[action.operand.first];
                wait_initialized_ = true;
            }
            if (wait_remaining_ > 0) {
                wait_remaining_ -= dt;
                return false;
            }
            break;
        case Opcode::PlayAnim:
            if (!anim_end_) return false;
            break;
        case Opcode::AttachAlice:
            if (!poll_attach(image, action, dt, ports)) return false;
            break;
        case Opcode::PreAttackDist: {
            const ActionToken token{owner_, sequence_};
            if (!active_movement_) {
                const auto& approach = t.approaches[action.operand.first];
                const float scale = inputs.world_units_per_meter;
                const ApproachRequest request{inputs.target, approach.distance_m * scale,
                    approach.speed_m_per_s * scale, approach.refresh_seconds,
                    approach.tolerance_m * scale, approach.face_player,
                    approach.stop_on_npc, approach.camera_direction};
                if (!(scale > 0) || !std::isfinite(request.standoff_uu) ||
                    !std::isfinite(request.speed_uu_per_s) || !std::isfinite(request.tolerance_uu) ||
                    !ports.movement || !ports.movement->start(token, request)) {
                    fail(Failure::MovementRejected);
                    return false;
                }
                active_movement_ = ports.movement;
            }
            const auto outcome = active_movement_->poll(token, dt, inputs);
            if (outcome == MovementStatus::Pending) return false;
            release(outcome);
            status_ = Status::Running;
            return true;
        }
        default: break;  // only the three built-in blockers install active_
    }
    release();
    status_ = Status::Running;
    return true;
}

Status Brain::poll_action(float dt, const Inputs& inputs, Ports& ports) {
    if (status_ != Status::Running && status_ != Status::Blocked && status_ != Status::Boundary)
        return status_;
    const auto image = image_.lock();
    if (!image) return fail(Failure::ExpiredImage);
    if (!std::isfinite(dt) || dt < 0) return fail(Failure::InvalidDelta);
    if (status_ == Status::Blocked) poll(*image, dt, inputs, ports);
    return status_;
}

Status Brain::step(float dt, const Inputs& inputs, Ports& ports) {
    poll_action(dt, inputs, ports);
    return execute_actions(inputs, ports);
}

Status Brain::execute_actions(const Inputs& inputs, Ports& ports) {
    if (status_ != Status::Running && status_ != Status::Boundary) return status_;
    const auto image = image_.lock();
    if (!image) return fail(Failure::ExpiredImage);
    const auto& t = image->data();
    const auto slots = t.packages[location_.package].slots;
    for (uint32_t visits = 0; ; ++visits) {
        auto& cursor = location_.cursor;
        if (cursor < 0) return fail(Failure::InvalidSlot);
        if (cursor > slots.count) {
            trigger_count_.reset();
            return status_ = Status::Complete;
        }
        if (cursor == slots.count) {
            ++cursor;
            return status_ = Status::Boundary;
        }
        const Id id = t.slots[slots.first + cursor];
        if (id == invalid_id) return fail(Failure::MissingAction);
        const auto& action = t.actions[id];
        const bool blocking = action.opcode == Opcode::WaitTime || action.opcode == Opcode::PlayAnim ||
                              action.opcode == Opcode::PreAttackDist || action.opcode == Opcode::AttachAlice;
        if (visits == immediate_limit && !blocking) return fail(Failure::Runaway);
        ports.queries.visit(owner_, location_.package, uint32_t(cursor));

        switch (action.opcode) {
            case Opcode::Exit: cursor = slots.count; break;
            case Opcode::ConditionJump: {
                const bool pass = test(*image, action, inputs, ports);
                if (status_ == Status::Failed) return status_;
                cursor = pass ? cursor + 1 : action.argument;
                break;
            }
            case Opcode::RandomJump:
                if (action.operand.count) {
                    const uint32_t raw = random();
                    ports.queries.random_jump(owner_, raw, action.operand.count);
                    cursor = t.targets[action.operand.first + raw % action.operand.count];
                } else {
                    ++cursor;
                }
                break;
            case Opcode::RunAnotherPackage:
                request(*image, action, slots.count);
                return status_;
            case Opcode::ChangeFightConditionIndex: {
                const int32_t next = (action.flags & RestorePrevious) ? previous_variant_ : action.argument;
                const bool valid = variant_count_ < 0 || (next >= 0 && next < variant_count_);
                if (valid) {
                    if (next != variant_ || variant_count_ >= 0) {
                        previous_variant_ = variant_;
                        variant_ = next;
                    }
                    ports.queries.variant_changed(owner_, variant_, previous_variant_, action.flags & CleanOld);
                }
                if (action.flags & BreakPackage) {
                    cursor = slots.count;
                    trigger_count_.reset();
                    return status_ = Status::Complete;
                }
                ++cursor;
                break;
            }
            case Opcode::WaitTime:
            case Opcode::PreAttackDist:
            case Opcode::AttachAlice:
            case Opcode::PlayAnim: {
                if (action.opcode == Opcode::AttachAlice && !ports.queries.allow_attach(owner_)) {
                    ++cursor;
                    break;
                }
                if (action.opcode != Opcode::WaitTime && !new_token()) return status_;
                active_ = id;
                blocker_ = action.opcode;
                if (blocker_ == Opcode::AttachAlice) {
                    if (action.operand.first >= t.attachments.size()) return fail(Failure::MissingAction);
                    active_attachment_ = &ports.queries;
                    active_attachment_->attach_admitted(owner_, t.attachments[action.operand.first].attach);
                }
                if (blocker_ == Opcode::WaitTime || blocker_ == Opcode::AttachAlice) wait_remaining_ = 0;
                if (blocker_ == Opcode::PlayAnim && !start_animation(*image, t.animations[action.operand.first], ports))
                    return status_;
                ++cursor;
                return status_ = Status::Blocked;
            }
            default:
                if (!ports.queries.action(owner_, *image, action))
                    return fail(Failure::UnhandledAction);
                ++cursor;
                break;
        }
    }
}

}  // namespace amr::sphinx
