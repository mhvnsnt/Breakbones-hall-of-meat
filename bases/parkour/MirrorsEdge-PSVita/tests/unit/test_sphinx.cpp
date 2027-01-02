#include <cstring>
#include <memory>
#include <optional>

#include "sphinx_test_support.h"
#include "core/names.h"
#include "core/sphinx/fight.h"
#include "core/sphinx/motion.h"
#include "test.h"

using namespace amr::sphinx;
using namespace amr::sphinx::test;

namespace {

struct Probe : QueryPort, AnimationPort, MovementPort {
    std::vector<uint32_t> visits;
    std::vector<Selector> queries;
    std::optional<int32_t> answer;
    std::vector<int32_t> variants;
    bool cleaned = false;
    bool handle_damage = false;
    int32_t damage_amount = 0;
    bool accept_animation = true;
    bool accept_attach = false;
    bool attach_allowed = true;
    unsigned attach_admissions = 0;
    unsigned attach_completions = 0;
    unsigned attach_timeouts = 0;
    bool accept_movement = true;
    ActionToken anim;
    ActionToken move;
    Animation config;
    std::string clip;
    std::vector<AnimationEnd> animation_ends;
    ApproachRequest request{};
    unsigned movement_starts = 0;
    MovementStatus movement_status = MovementStatus::Pending;
    std::vector<MovementStatus> movement_ends;

    void visit(Handle, Id, uint32_t slot) override { visits.push_back(slot); }
    std::optional<int32_t> condition(Handle, const Inputs&, const Condition& row) override {
        queries.push_back(row.selector);
        return answer;
    }

    void variant_changed(Handle, int32_t variant, int32_t, bool clean) override {
        variants.push_back(variant);
        cleaned = clean;
    }
    bool damage(const DamageMessage& message) override {
        damage_amount = message.amount;
        return handle_damage;
    }
    bool action(Handle, const Image&, const Action& action) override {
        return accept_attach && action.opcode == Opcode::AttachAlice;
    }
    bool allow_attach(Handle) override { return attach_allowed; }
    void attach_admitted(Handle, const Animation&) override { ++attach_admissions; }
    bool attach_timed_out(Handle) override { ++attach_timeouts; return true; }
    void attach_finished(Handle) override { ++attach_completions; }
    bool start(ActionToken token, const Animation& setup, std::string_view name) override {
        anim = token;
        config = setup;
        clip = name;
        return accept_animation;
    }
    void release(ActionToken, AnimationEnd reason) override { animation_ends.push_back(reason); }
    bool start(ActionToken token, const ApproachRequest& objective) override {
        move = token;
        request = objective;
        ++movement_starts;
        return accept_movement;
    }
    MovementStatus poll(ActionToken, float, const Inputs&) override { return movement_status; }
    void release(ActionToken, MovementStatus reason) override { movement_ends.push_back(reason); }
};

Action conditions(Id count, int32_t fail) {
    auto condition = op(Opcode::ConditionJump, 0, fail);
    condition.operand.count = count;
    return condition;
}

// Three owned packages A -> B -> C. Two extra slots after A's and B's
// transfers make the resumed cursor observable.
std::shared_ptr<const Image> transfer_tape(uint8_t second_flags, int32_t cooked_index = 2,
                                           Id target_name = 5) {
    Image::Tables t;
    constexpr char names[] = "\0A\0B\0C\0b";
    t.text.assign(names, names + sizeof names);
    t.actions = {
        op(Opcode::RunAnotherPackage, 7, -1, SaveContext), op(Opcode::ChangeFightConditionIndex, 0, 5),
        op(Opcode::RunAnotherPackage, target_name, cooked_index, second_flags),
        op(Opcode::ChangeFightConditionIndex, 0, 4), op(Opcode::Exit)
    };
    t.slots = {0, 1, 2, 3, 4};
    t.packages = {{invalid_id, 1, {0, 2}}, {invalid_id, 3, {2, 2}}, {invalid_id, 5, {4, 1}}};
    t.package_lists = {0, 1, 2, 1, 0};
    t.pawns = {{invalid_id, 0, {0, 3}, {}}, {invalid_id, 0, {3, 2}, {}}};
    return std::make_shared<const Image>(std::move(t));
}

}  // namespace

TEST(sphinx_tv0036_immediate_subcondition_toggle_and_scan) {
    FightConfig fight;
    fight.variants.resize(2);
    for (auto& variant : fight.variants)
        variant.check_subconditions[0] = variant.check_subconditions[1] = true;
    fight.subconditions = {{
        {4, {}, 0, 100, 2, 5, 0, true, true, false, false},
        {4, {}, 0, 100, 2, 5, 1, true, false, false, false},
        {4, {}, 0, 100, 2, 5, 2, false, true, false, false},
    }, {
        {4, {}, 0, 100, 2, 5, 0, true, true, false, false},
        {4, {}, 0, 100, 2, 5, 1, false, false, false, false},
        {4, {}, 0, 100, 2, 5, 2, true, true, false, false},
    }};

    struct ToggleProbe : Probe {
        FightConfig& fight;
        explicit ToggleProbe(FightConfig& config) : fight(config) {}
        bool action(Handle, const Image& image, const Action& action) override {
            return action.opcode == Opcode::ToggleSubcondition &&
                toggle_subconditions(fight, {image, {0, uint32_t(image.data().fields.size())}});
        }
    };
    auto apply = [&](uint32_t slot, uint32_t index, bool near, bool far,
                     std::vector<uint8_t> detail = {}) {
        Image::Tables table;
        const auto text = [&](std::string_view name) {
            const auto offset = Id(table.text.size());
            table.text.insert(table.text.end(), name.begin(), name.end());
            table.text.push_back(0);
            return offset;
        };
        table.fields = {
            {text("ConditionIndex"), {index, 0, ValueKind::Int}},
            {text("NearGroupSubConditionCheckActive"), {near, 0, ValueKind::Bool}},
            {text("FarGroupSubConditionCheckActive"), {far, 0, ValueKind::Bool}},
            {text("DetailToggle"), {0, uint16_t(detail.size()), ValueKind::Array}},
        };
        for (auto value : detail) table.values.push_back({value, 0, ValueKind::Byte});
        std::vector<Action> actions(slot, op(Opcode::RandomJump));
        actions.push_back(op(Opcode::ToggleSubcondition));
        auto image = tape(std::move(actions), std::move(table));
        auto brain = Brain::create(image, 0, owner);
        CHECK(brain && brain->start(0));
        if (!brain) return;
        ToggleProbe probe(fight);
        Ports ports{probe};
        CHECK(brain->step(0.f, {}, ports) == Status::Boundary);
        CHECK_EQ(probe.visits.size(), slot + 1);
        CHECK_EQ(brain->location().cursor, slot + 2); // past the package-end marker
        CHECK_EQ(brain->variant(), 0);
        CHECK_EQ(brain->rng_draws(), 0u);
    };

    apply(3, 0, false, false);
    CHECK(!fight.variants[0].check_subconditions[0] && !fight.variants[0].check_subconditions[1]);
    CHECK(fight.subconditions[0][0].active && fight.subconditions[0][1].active);
    for (int group : {0, 1}) {
        auto result = check_subconditions(fight.subconditions[0], {{4, {}}},
                                          fight.variants[0].check_subconditions[group], 0);
        CHECK(result && result->slot == 0);
    }
    CHECK_EQ(fight.subconditions[0][0].remaining, 0);
    CHECK_EQ(fight.subconditions[0][1].remaining, 2);
    CHECK_EQ(fight.subconditions[0][2].remaining, 2);
    apply(12, 0, true, true);
    CHECK(fight.variants[0].check_subconditions[0] && fight.variants[0].check_subconditions[1]);
    apply(14, 0, false, false);
    CHECK(!fight.variants[0].check_subconditions[0] && !fight.variants[0].check_subconditions[1]);

    apply(0, 1, false, true, {2, 3});
    CHECK(!fight.variants[0].check_subconditions[0] && !fight.variants[0].check_subconditions[1]);
    CHECK(!fight.variants[1].check_subconditions[0] && fight.variants[1].check_subconditions[1]);
    auto& rows = fight.subconditions[1];
    CHECK(!rows[0].active && rows[1].active && rows[2].active);
    CHECK(rows[0].always && !rows[1].always && rows[2].always);
    for (const auto& row : rows) {
        CHECK_EQ(row.remaining, 2);
        CHECK_EQ(row.backup, 5);
    }
    apply(7, 2, true, false, {1});
    CHECK(!fight.variants[1].check_subconditions[0] && fight.variants[1].check_subconditions[1]);
    CHECK(!rows[0].active && rows[1].active && rows[2].active);
}

TEST(sphinx_condition_jump_signed_short_circuit_and_absolute_target) {
    Image::Tables t;
    t.conditions = {
        {Selector::SelfHpAbsolute, Comparison::Greater, 0, -20},
        {Selector::SelfHpAbsolute, Comparison::Less, 0, -5},
        {Selector::NoBlockToPlayer, Comparison::Equal, 3, -1},
        {Selector::SelfInPlayerCamaraView, Comparison::Equal, 0, 0},
    };
    const auto image = tape({conditions(4, 2), op(Opcode(50)), op(Opcode::Exit)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Inputs inputs;
    inputs.health = -10;
    Probe probe;
    probe.answer = -2;
    Ports ports{probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, inputs, ports) == Status::Boundary);
    CHECK((probe.visits == std::vector<uint32_t>{0, 2}));
    CHECK((probe.queries == std::vector<Selector>{Selector::NoBlockToPlayer}));
}

TEST(sphinx_condition_jump_empty_and_unsupported_comparator) {
    Image::Tables t;
    t.conditions = {{Selector::SelfHpAbsolute, Comparison(255), 0, 0}};
    const auto image = tape({conditions(0, -1), conditions(1, 3), op(Opcode(50)), op(Opcode::Exit)},
                            std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Probe probe;
    Ports ports{probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Boundary);
    CHECK((probe.visits == std::vector<uint32_t>{0, 1, 3}));
}

TEST(sphinx_conditions_distance_yaw_health_variant_and_hit) {
    Inputs in;
    in.player_position = Vec3{0, 240, 100};
    in.pawn_yaw = 16021;  // +Y yaw 16384, delta 363 returns 2 * trunc(1.994...) = 2
    in.health = -5;
    CHECK_EQ(distance_player(in).value(), 260);
    CHECK_EQ(angle_player(in).value(), 2);
    in.pawn_yaw = 16019;  // delta 365 crosses the two-degree threshold
    CHECK_EQ(angle_player(in).value(), 4);
    in.pawn_yaw = 16021;
    Image::Tables t;
    t.conditions = {
        {Selector::DistPlayer, Comparison::Equal, 0, 260},
        {Selector::AnglePlayer, Comparison::Equal, 0, 2},
        {Selector::SelfHpAbsolute, Comparison::Equal, 0, -5},
        {Selector::CheckCurrentConditionIndex, Comparison::Equal, 0, 3},
        {Selector::LastSequenceHitPlayer, Comparison::Equal, 0, 1},
    };
    const auto image = tape({conditions(5, 2), op(Opcode::Exit), op(Opcode(50))}, std::move(t));
    auto brain = Brain::create(image, 0, owner, {0, 3});
    Probe probe;
    Ports ports{probe};
    CHECK(brain->deliver_player_hit({owner, true, true, true}));
    CHECK(brain->start(0));
    CHECK(brain->step(0, in, ports) == Status::Boundary);
    CHECK((probe.visits == std::vector<uint32_t>{0, 1}));
    CHECK(probe.queries.empty());

    in.player_position = Vec3{250.75f, 0, 0};
    CHECK_EQ(distance_player(in).value(), 250);
    in.pawn_yaw = -182;  // wrap: 65535 - 65354 is 181, and truncates below one degree
    CHECK_EQ(angle_player(in).value(), 0);
    in.pawn_yaw = -184;
    CHECK_EQ(angle_player(in).value(), 2);
    in.pawn_yaw = 32768;  // 65535-based fold yields 32767, hence 358
    CHECK_EQ(angle_player(in).value(), 358);
    in.player_position.reset();
    CHECK(!angle_player(in));
    CHECK(!distance_player(in));
    CHECK(brain->start(0));
    CHECK(brain->step(0, in, ports) == Status::Failed);
    CHECK(brain->failure() == Failure::MissingInput);
}

TEST(sphinx_reached_unsupported_condition_and_gameplay_action_fail) {
    Image::Tables t;
    t.conditions = {{Selector::CheckComponentAttach, Comparison::Equal, 1, 0}};
    const auto image = tape({conditions(1, 2), op(Opcode(50)), op(Opcode::Exit)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Probe probe;
    Ports ports{probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Failed);
    CHECK(brain->failure() == Failure::UnsupportedCondition);
    CHECK_EQ(brain->location().cursor, 0);
    probe.answer = 0;
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Failed);
    CHECK(brain->failure() == Failure::UnhandledAction);
    CHECK_EQ(brain->location().cursor, 1);
}

TEST(sphinx_random_streams_and_runaway_guard) {
    Action random = op(Opcode::RandomJump);
    random.operand.count = 3;
    Image::Tables t;
    t.targets = {1, 2, 2};  // duplicates retain authored weight
    const auto image = tape({random, op(Opcode::Exit), op(Opcode::Exit)}, std::move(t));
    auto a = Brain::create(image, 0, owner, {0});
    auto b = Brain::create(image, 0, {owner.slot + 1, owner.generation}, {0});
    Probe ap, bp;
    Ports aport{ap}, bport{bp};
    for (int i = 0; i < 10; ++i) {
        CHECK(a->start(0));
        CHECK(a->step(0, {}, aport) == Status::Boundary);
    }
    for (int i = 0; i < 10; ++i) {
        CHECK(b->start(0));
        CHECK(b->step(0, {}, bport) == Status::Boundary);
    }
    CHECK(ap.visits == bp.visits);
    CHECK_EQ(a->rng_draws(), 10u);

    const auto cycle = tape({conditions(1, 0)}, [] {
        Image::Tables data;
        data.conditions = {{Selector::SelfHpAbsolute, Comparison::Greater, 0, 0}};
        return data;
    }());
    auto brain = Brain::create(cycle, 0, owner);
    ap.visits.clear();
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, aport) == Status::Failed);
    CHECK(brain->failure() == Failure::Runaway);
    CHECK_EQ(ap.visits.size(), Brain::immediate_limit);
}

TEST(sphinx_transfer_owner_context_and_nested_returns) {
    const auto image = transfer_tape(SaveContext | UseCookedIndex);
    auto brain = Brain::create(image, 0, owner);
    auto other = Brain::create(image, 1, {owner.slot + 1, owner.generation});
    Probe probe;
    Ports ports{probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Transfer);
    CHECK_EQ(brain->location().cursor, 2);
    CHECK_EQ(brain->transfer().package, 1u);
    CHECK_EQ(brain->saved_contexts(), 1u);
    CHECK(brain->enter_transfer());
    CHECK(brain->step(0, {}, ports) == Status::Transfer);
    CHECK_EQ(brain->transfer().package, 2u);
    CHECK_EQ(brain->saved_contexts(), 2u);
    CHECK(brain->enter_transfer());
    CHECK(brain->step(0, {}, ports) == Status::Boundary);
    CHECK(!brain->resume_saved());
    CHECK(brain->step(0, {}, ports) == Status::Complete);
    CHECK(brain->resume_saved());
    CHECK_EQ(brain->location().package, 1u);
    CHECK_EQ(brain->location().cursor, 1);
    CHECK(brain->step(0, {}, ports) == Status::Boundary);
    CHECK_EQ(brain->variant(), 4);
    CHECK(brain->step(0, {}, ports) == Status::Complete);
    CHECK(brain->resume_saved());
    CHECK_EQ(brain->location().package, 0u);
    CHECK_EQ(brain->location().cursor, 1);
    CHECK(brain->step(0, {}, ports) == Status::Boundary);
    CHECK_EQ(brain->variant(), 5);
    CHECK_EQ(brain->saved_contexts(), 0u);

    CHECK(!other->start(2));
    CHECK(other->start(1));
    CHECK(other->step(0, {}, ports) == Status::Failed);
    CHECK(other->failure() == Failure::UnknownPackage);
}

TEST(sphinx_transfer_without_return_discards_stack) {
    const auto image = transfer_tape(0);
    auto brain = Brain::create(image, 0, owner);
    QueryPort query;
    Ports ports{query};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Transfer);
    CHECK_EQ(brain->saved_contexts(), 1u);
    CHECK(brain->enter_transfer());
    CHECK(brain->step(0, {}, ports) == Status::Transfer);
    CHECK_EQ(brain->saved_contexts(), 0u);
    CHECK(brain->enter_transfer());
    CHECK(brain->step(0, {}, ports) == Status::Boundary);
    CHECK(brain->step(0, {}, ports) == Status::Complete);
    CHECK(!brain->resume_saved());
}

TEST(sphinx_recursive_transfers_have_a_bounded_context_stack) {
    const auto image = transfer_tape(SaveContext | UseCookedIndex, 1);
    auto brain = Brain::create(image, 0, owner);
    QueryPort query;
    Ports ports{query};
    CHECK(brain->start(1));
    for (size_t i = 0; i < Brain::context_limit; ++i) {
        CHECK(brain->step(0, {}, ports) == Status::Transfer);
        CHECK(brain->enter_transfer());
    }
    CHECK(brain->step(0, {}, ports) == Status::Failed);
    CHECK(brain->failure() == Failure::ContextLimit);
    CHECK_EQ(brain->saved_contexts(), 0u);
}

TEST(sphinx_variant_restore_clean_and_immediate_break) {
    const auto image = tape({op(Opcode::ChangeFightConditionIndex, 0, 5),
        op(Opcode::ChangeFightConditionIndex, 0, -1, RestorePrevious | CleanOld | BreakPackage),
        op(Opcode(50))});
    auto brain = Brain::create(image, 0, owner, {0, 2, -3});
    Probe probe;
    Ports ports{probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Complete);
    CHECK_EQ(brain->location().cursor, 3);
    CHECK_EQ(brain->variant(), 2);
    CHECK_EQ(brain->previous_variant(), 5);
    CHECK(probe.cleaned);
    CHECK((probe.variants == std::vector<int32_t>{5, 2}));
    CHECK((probe.visits == std::vector<uint32_t>{0, 1}));
}

TEST(sphinx_wait_overshoot_remains_blocked_until_next_poll) {
    Image::Tables t;
    t.waits = {0.1f};
    const auto image = tape({op(Opcode::WaitTime)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    QueryPort query;
    Ports ports{query};
    CHECK(brain->start(0));
    CHECK(brain->step(1.f, {}, ports) == Status::Blocked);
    CHECK_EQ(brain->location().cursor, 1);
    CHECK_EQ(brain->wait_remaining(), 0.f);
    CHECK(brain->step(0.25f, {}, ports) == Status::Blocked);
    CHECK(brain->wait_remaining() < 0.f);
    CHECK(brain->step(0.25f, {}, ports) == Status::Boundary);
    CHECK_EQ(brain->location().cursor, 2);
    CHECK(brain->active_action() == invalid_id);
    CHECK(brain->step(0.25f, {}, ports) == Status::Complete);
}

TEST(sphinx_animation_token_latch_and_rotation_release) {
    Image::Tables t;
    t.animations = {{1, 14, 10, 20000, 20, -1, true, true, true}};
    constexpr char clip[] = "\0attack";
    t.text.assign(clip, clip + sizeof clip);
    const auto image = tape({op(Opcode::PlayAnim), op(Opcode::PlayAnim)}, std::move(t));
    auto brain = Brain::create(image, 0, owner, {0, 0, 0, true});
    Probe probe;
    Ports ports{probe, &probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Blocked);
    const auto first = probe.anim;
    CHECK_EQ(probe.config.index, 14);
    CHECK_EQ(probe.config.yaw, 20000);
    CHECK(probe.clip == "attack");
    CHECK(!brain->hit_player());
    CHECK(brain->step(1, {}, ports) == Status::Blocked);
    CHECK(brain->deliver_anim_end(first, AnimationEnd::Completed));
    CHECK(!brain->deliver_anim_end(first, AnimationEnd::Completed));
    CHECK(probe.animation_ends.empty());
    CHECK(brain->step(0, {}, ports) == Status::Blocked);
    CHECK((probe.animation_ends == std::vector<AnimationEnd>{AnimationEnd::Completed}));
    CHECK(!brain->deliver_anim_end(first, AnimationEnd::Completed));
    auto stale = probe.anim;
    ++stale.owner.generation;
    CHECK(!brain->deliver_anim_end(stale, AnimationEnd::Completed));
    CHECK(brain->deliver_anim_end(probe.anim, AnimationEnd::Interrupted));
    CHECK(brain->step(0, {}, ports) == Status::Boundary);
    CHECK((probe.animation_ends == std::vector<AnimationEnd>{AnimationEnd::Completed, AnimationEnd::Interrupted}));
    CHECK(brain->step(0, {}, ports) == Status::Complete);
}

TEST(sphinx_missing_ports_rejected_and_expired_image_releases_active_action) {
    Image::Tables t;
    t.animations = {{}};
    auto image = tape({op(Opcode::PlayAnim)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Probe probe;
    Ports missing{probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, missing) == Status::Failed);
    CHECK(brain->failure() == Failure::AnimationRejected);

    Ports ports{probe, &probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Blocked);
    image.reset();
    CHECK(!brain->deliver_anim_end(probe.anim, AnimationEnd::Completed));
    CHECK(brain->step(0, {}, ports) == Status::Failed);
    CHECK(brain->failure() == Failure::ExpiredImage);
    CHECK((probe.animation_ends == std::vector<AnimationEnd>{AnimationEnd::Cancelled}));
    brain->retire();
    CHECK_EQ(probe.animation_ends.size(), 1u);
}

TEST(sphinx_approach_scales_and_releases_for_all_terminal_outcomes) {
    Image::Tables t;
    t.approaches = {{2.5f, 4.f, 0.25f, 0.25f, true, true, true}};
    const auto image = tape({op(Opcode::PreAttackDist)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    for (const auto outcome : {MovementStatus::Arrived, MovementStatus::TimedOut,
                               MovementStatus::CollisionStop, MovementStatus::RouteFailed}) {
        Probe probe;
        Ports ports{probe, nullptr, &probe};
        Inputs in;
        in.world_units_per_meter = 100;
        CHECK(brain->start(0));
        CHECK(brain->step(1, in, ports) == Status::Blocked);
        CHECK_EQ(brain->location().cursor, 1);
        CHECK_EQ(probe.movement_starts, 0u);
        CHECK(brain->step(0.25f, in, ports) == Status::Blocked);
        CHECK_EQ(probe.movement_starts, 1u);
        CHECK_EQ(probe.request.standoff_uu, 250.f);
        CHECK_EQ(probe.request.speed_uu_per_s, 400.f);
        CHECK_EQ(probe.request.tolerance_uu, 25.f);
        CHECK_EQ(probe.request.refresh_seconds, 0.25f);
        CHECK(probe.request.face_player && probe.request.stop_on_npc && probe.request.camera_direction);
        CHECK(brain->step(0.25f, in, ports) == Status::Blocked);
        CHECK(probe.movement_ends.empty());
        probe.movement_status = outcome;
        CHECK(brain->step(0.25f, in, ports) == Status::Boundary);
        CHECK_EQ(probe.movement_starts, 1u);
        CHECK((probe.movement_ends == std::vector<MovementStatus>{outcome}));
    }
}

TEST(sphinx_damage_delivery_checks_generation_and_uses_explicit_policy) {
    Image::Tables t;
    t.approaches = {{}};
    const auto image = tape({op(Opcode::PreAttackDist)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Probe probe;
    Ports ports{probe, nullptr, &probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Blocked);
    CHECK(brain->step(0, {}, ports) == Status::Blocked);
    DamageMessage message;
    message.recipient = {owner.slot, owner.generation - 1};
    message.amount = 8;
    CHECK(!brain->deliver_damage(message, ports));
    CHECK_EQ(probe.damage_amount, 0);
    CHECK(!brain->deliver_player_hit({message.recipient, true, true, true}));
    message.recipient = owner;
    probe.handle_damage = true;
    CHECK(brain->deliver_damage(message, ports));
    CHECK_EQ(probe.damage_amount, 8);
    CHECK(brain->status() == Status::Blocked);
    probe.handle_damage = false;
    CHECK(!brain->deliver_damage(message, ports));
    CHECK(brain->failure() == Failure::UnhandledDamage);
    CHECK((probe.movement_ends == std::vector<MovementStatus>{MovementStatus::Cancelled}));
    brain->retire();
    CHECK(!brain->deliver_damage(message, ports));
}

TEST(sphinx_combat_notifications_keep_both_caps_and_distinct_death_rules) {
    MiscEventLane misc;
    CHECK(misc.enqueue({0, {}, 0, 0}));
    CHECK_EQ(misc.events().size(), 1u);
    CHECK_EQ(misc.events()[0].type, 0);
    CHECK_EQ(misc.events()[0].info1, 0);
    CHECK_EQ(misc.events()[0].info2, 0);
    CHECK(misc.events()[0].name.empty());
    misc.clear();
    CHECK(misc.enqueue({4, {}, 0, 0}));
    CHECK(misc.enqueue({14, {}, 10, 9}));
    CHECK(misc.enqueue({14, {}, -1, 2}));
    CHECK_EQ(misc.events().size(), 2u);
    CHECK_EQ(misc.events()[0].type, 4);
    CHECK_EQ(misc.events()[1].type, 14);
    CHECK_EQ(misc.events()[1].info1, 10);
    CHECK_EQ(misc.events()[1].info2, 9);
    for (int i = 0; i < 28; ++i) CHECK(misc.enqueue({9, {}, i, i+1}));
    CHECK(!misc.enqueue({14, {}, 0, 0}));
    CHECK_EQ(misc.events()[29].info2, 28);
    misc.clear();
    CHECK(misc.events().empty());

    const Handle auxiliary{77, 1};
    MessageLane messages(owner, auxiliary);
    for (int i = 0; i < 19; ++i) CHECK(messages.post_death());
    CHECK_EQ(messages.size(), 19u);
    CHECK(messages.post_damage(12, "Vorpal", 3));
    CHECK_EQ(messages.size(), 20u);
    CHECK(!messages.post_death());
    int deaths = 0;
    messages.drain([&](const PendingMessage& event) {
        CHECK(event.recipient == owner);
        CHECK(event.auxiliary_source == auxiliary);
        if (event.kind == MessageKind::Damage) {
            CHECK_EQ(deaths, 19);
            CHECK_EQ(int(event.kind), 4);
            CHECK_EQ(event.damage.amount, 12);
            CHECK_EQ(event.damage.strength, 3);
            CHECK(event.damage.damage_class == "Vorpal");
        } else {
            CHECK_EQ(int(event.kind), 14);
            ++deaths;
        }
    });
    CHECK_EQ(deaths, 19);
    CHECK_EQ(messages.size(), 0u);
}

TEST(sphinx_force_detach_zeroes_the_active_timer_and_defers_detach) {
    Image::Tables t;
    const char names[] = "\0attach\0detach";
    t.text.assign(names, names + sizeof names);
    t.attachments = {{{1, 0}, {8, 1}, 2.f}};
    const auto image = tape({op(Opcode::AttachAlice), op(Opcode::Exit)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Probe probe;
    probe.accept_attach = true;
    Ports ports{probe, &probe};
    CHECK(!brain->force_detach_from_alice());
    CHECK(brain->start(0));
    CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
    CHECK(brain->force_detach_from_alice());
    CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
    CHECK_EQ(brain->wait_remaining(), 2.f);
    CHECK(probe.clip == "attach");
    const auto attaching = probe.anim;
    CHECK(brain->force_detach_from_alice());
    CHECK_EQ(brain->wait_remaining(), 0.f);
    CHECK_EQ(probe.attach_timeouts, 0u);
    CHECK(probe.clip == "attach");
    CHECK(probe.animation_ends.empty());

    CHECK(brain->step(.0625f, {}, ports) == Status::Blocked);
    CHECK(probe.clip == "detach");
    CHECK_EQ(probe.attach_timeouts, 1u);
    CHECK(!brain->deliver_anim_end(attaching, AnimationEnd::Completed));
    CHECK(brain->force_detach_from_alice());
    CHECK_EQ(probe.attach_timeouts, 1u);
    CHECK(brain->deliver_anim_end(probe.anim, AnimationEnd::Completed));
    CHECK(brain->step(0.f, {}, ports) == Status::Boundary);
    CHECK(!brain->force_detach_from_alice());

    CHECK(brain->start(0));
    CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
    CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
    CHECK(brain->step(2.125f, {}, ports) == Status::Blocked);
    CHECK_EQ(brain->wait_remaining(), -.125f);
    CHECK(probe.clip == "attach");
    CHECK_EQ(probe.attach_timeouts, 1u);
    CHECK(brain->step(.0625f, {}, ports) == Status::Blocked);
    CHECK(probe.clip == "detach");
    CHECK_EQ(probe.attach_timeouts, 2u);
    brain->retire();
}

TEST(sphinx_tv0037_attach_denial_advances_and_inactive_animation_skips_timeout) {
    Image::Tables t;
    const char names[] = "\0attach\0detach";
    t.text.assign(names, names + sizeof names);
    t.attachments = {{{1, 1}, {8, 2}, 4.8f}};
    const auto image = tape({op(Opcode::AttachAlice), op(Opcode::Exit)}, std::move(t));
    auto brain = Brain::create(image, 0, owner);
    Probe probe;
    probe.attach_allowed = false;
    Ports ports{probe, &probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0.f, {}, ports) == Status::Boundary);
    CHECK_EQ(probe.attach_admissions, 0u);
    CHECK(probe.clip.empty());

    probe.attach_allowed = true;
    probe.accept_attach = true;
    CHECK(brain->start(0));
    CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
    CHECK_EQ(probe.attach_admissions, 1u);
    CHECK(probe.clip.empty());
    CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
    CHECK_EQ(brain->wait_remaining(), 4.8f);
    CHECK_EQ(probe.config.index, 1);
    CHECK(brain->deliver_anim_end(probe.anim, AnimationEnd::Completed));
    CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
    CHECK_EQ(probe.config.index, 2);
    CHECK_EQ(probe.attach_timeouts, 0u);
    CHECK(brain->deliver_anim_end(probe.anim, AnimationEnd::Completed));
    CHECK(brain->step(0.f, {}, ports) == Status::Boundary);
    CHECK_EQ(probe.attach_completions, 1u);
}

// --- TV-0024 · Sphinx action 27 ModifyRotateAndSpeed -------------------------
namespace {

constexpr uint8_t kModifyRotateAndSpeed = 27;

uint32_t float_bits(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// One package whose `slot` holds action 27 and whose next slot is a WaitTime.
// Earlier slots are RandomJumps with no targets, which only advance the cursor.
// A missing rotation or speed leaves that field out of the record.
std::shared_ptr<const Image> rotate_speed_tape(std::optional<amr::Rot3> rotation,
                                               std::optional<float> speed, uint32_t slot) {
    Image::Tables t;
    constexpr char text[] = "\0SetRotation\0Pitch\0Yaw\0Roll\0SetSpeed";
    t.text.assign(text, text + sizeof text);
    const Id set_rotation = 1, pitch = 13, yaw = 19, roll = 23, set_speed = 28;
    std::vector<Field> record;
    if (rotation) {
        t.fields = {{pitch, {uint32_t(rotation->pitch), 0, ValueKind::Int}},
                    {yaw, {uint32_t(rotation->yaw), 0, ValueKind::Int}},
                    {roll, {uint32_t(rotation->roll), 0, ValueKind::Int}}};
        record.push_back({set_rotation, {0, 3, ValueKind::Struct}});
    }
    if (speed) record.push_back({set_speed, {float_bits(*speed), 0, ValueKind::Float}});
    const Id first = Id(t.fields.size());
    t.fields.insert(t.fields.end(), record.begin(), record.end());
    t.records = {{invalid_id, 0, invalid_id, {first, uint32_t(record.size())}}};
    t.waits = {1.f};
    std::vector<Action> actions(slot, op(Opcode::RandomJump));
    Action modify = op(Opcode(kModifyRotateAndSpeed));
    modify.record = 0;
    actions.push_back(modify);
    actions.push_back(op(Opcode::WaitTime, 0));
    return tape(std::move(actions), std::move(t));
}

struct RotateSpeedProbe : Probe {
    float world_one_meter = 100;
    bool goto_present = true;
    uint8_t override_flag = 0;
    amr::Rot3 pawn_rate{};
    GoToAgent go_to;

    bool action(Handle, const Image& image, const Action& action) override {
        if (uint8_t(action.opcode) != kModifyRotateAndSpeed) return false;
        modify_rotate_and_speed({image, image.data().records[action.record].fields}, world_one_meter,
                                override_flag, pawn_rate, goto_present ? &go_to : nullptr);
        return true;
    }
};

bool same(amr::Rot3 a, amr::Rot3 b) { return a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll; }

// Runs the tape until the WaitTime after action 27 blocks. Returns the slot
// that follows action 27 when it neither failed nor blocked.
int64_t run_rotate_speed(RotateSpeedProbe& probe, std::shared_ptr<const Image> image, uint32_t slot) {
    auto brain = Brain::create(image, 0, owner);
    Ports ports{probe, &probe, &probe};
    if (!brain->start(0)) return -1;
    if (brain->step(0, {}, ports) != Status::Blocked) return -1;
    if (probe.visits.size() != slot + 2 || probe.visits[slot] != slot) return -1;
    return probe.visits[slot + 1];
}

}  // namespace

TEST(sphinx_tv0024_wave2_warning_authored_zero_is_applied) {
    RotateSpeedProbe probe;
    probe.go_to.speed = 400;
    CHECK_EQ(run_rotate_speed(probe, rotate_speed_tape(amr::Rot3{0, 65536, 0}, std::nullopt, 4), 4), 5);
    CHECK_EQ(probe.override_flag, 1);
    CHECK(same(probe.pawn_rate, {0, 65536, 0}));
    CHECK(same(probe.go_to.rotation_rate, {0, 65536, 0}));
    CHECK_EQ(probe.go_to.speed, 0.f);
}

TEST(sphinx_tv0024_default_rotator_is_an_ordinary_rate) {
    RotateSpeedProbe probe;
    probe.world_one_meter = 1;  // no Kynapse world
    CHECK_EQ(run_rotate_speed(probe, rotate_speed_tape(std::nullopt, 2.5f, 9), 9), 10);
    CHECK_EQ(probe.override_flag, 1);
    CHECK(same(probe.pawn_rate, {20000, 20000, 20000}));
    CHECK(same(probe.go_to.rotation_rate, {20000, 20000, 20000}));
    CHECK_EQ(probe.go_to.speed, 2.5f);
}

TEST(sphinx_tv0024_zero_axes_and_signed_speed_copy) {
    RotateSpeedProbe probe;
    probe.pawn_rate = {1, 2, 3};
    CHECK_EQ(run_rotate_speed(probe, rotate_speed_tape(amr::Rot3{0, 0, 0}, -2.5f, 4), 4), 5);
    CHECK_EQ(probe.override_flag, 1);
    CHECK(same(probe.pawn_rate, {0, 0, 0}));
    CHECK(same(probe.go_to.rotation_rate, {0, 0, 0}));
    CHECK_EQ(probe.go_to.speed, -250.f);
}

TEST(sphinx_tv0024_no_goto_still_writes_pawn_and_advances) {
    RotateSpeedProbe probe;
    probe.goto_present = false;
    probe.go_to = {123.f, {7, 8, 9}};
    CHECK_EQ(run_rotate_speed(probe, rotate_speed_tape(amr::Rot3{3, 4, 5}, 9.f, 0), 0), 1);
    CHECK_EQ(probe.override_flag, 1);
    CHECK(same(probe.pawn_rate, {3, 4, 5}));
    CHECK_EQ(probe.go_to.speed, 123.f);
    CHECK(same(probe.go_to.rotation_rate, {7, 8, 9}));
}

TEST(sphinx_tv0024_normal_cleanup_restores_current_variant) {
    uint8_t flag = 1;
    amr::Rot3 pawn{0, 65536, 0};
    GoToAgent go_to{0.f, {0, 65536, 0}};
    const VariantMovement variant{{0, 21845, 0}, 400.f};
    finish_package_movement(true, true, &variant, flag, pawn, &go_to);
    CHECK_EQ(flag, 0);
    CHECK(same(pawn, {0, 21845, 0}));
    CHECK_EQ(go_to.speed, 400.f);
    CHECK(same(go_to.rotation_rate, {0, 65536, 0}));

    // A second finish has no override left to restore.
    pawn = {1, 1, 1};
    finish_package_movement(true, true, &variant, flag, pawn, &go_to);
    CHECK(same(pawn, {1, 1, 1}));
}

TEST(sphinx_tv0024_cleanup_without_variant_or_fight_agent) {
    uint8_t flag = 1;
    amr::Rot3 pawn{0, 65536, 0};
    GoToAgent go_to{50.f, {0, 65536, 0}};
    finish_package_movement(true, true, nullptr, flag, pawn, &go_to);
    CHECK_EQ(flag, 0);
    CHECK(same(pawn, {0, 0, 0}));
    CHECK_EQ(go_to.speed, 0.f);

    flag = 1;
    pawn = {0, 65536, 0};
    go_to.speed = 50.f;
    const VariantMovement variant{{0, 21845, 0}, 400.f};
    finish_package_movement(true, false, &variant, flag, pawn, &go_to);
    CHECK_EQ(flag, 0);
    CHECK(same(pawn, {0, 65536, 0}));
    CHECK_EQ(go_to.speed, 50.f);
}

TEST(sphinx_tv0024_transfer_cleanup_retains_movement_override) {
    uint8_t flag = 1;
    amr::Rot3 pawn{0, 65536, 0};
    GoToAgent go_to{0.f, {0, 65536, 0}};
    const VariantMovement variant{{0, 21845, 0}, 400.f};
    finish_package_movement(false, true, &variant, flag, pawn, &go_to);
    CHECK_EQ(flag, 1);
    CHECK(same(pawn, {0, 65536, 0}));
    CHECK_EQ(go_to.speed, 0.f);
}

// Sphinx rebuilds clip, socket, bone and control names from image text. UE3
// FName construction splits a trailing "_<digits>" into the instance number.
TEST(sphinx_image_names_split_the_ue3_number_suffix) {
    auto& table = amr::names();
    const amr::Name die = table.make_split("Grunt_Min_die_2");
    CHECK(die == table.make("Grunt_Min_die", 3));
    CHECK(table.str(die) == "Grunt_Min_die_2");
    CHECK(table.make_split("Grunt_Min_attack_01_C") == table.make("Grunt_Min_attack_01_C"));
    CHECK(table.make_split("Rocket_04") == table.make("Rocket_04"));
    CHECK(table.make_split("Rocket_0") == table.make("Rocket", 1));
    CHECK(table.make_split("Bone12") == table.make("Bone12"));
    CHECK(table.make_split("Big_2147483647") == table.make("Big", INT32_MIN));
    CHECK(table.str(table.make("Big", INT32_MIN)) == "Big_2147483647");
    CHECK(table.make_split("Big_2147483648") == table.make("Big_2147483648"));
    CHECK(table.make_split("").none());
}

// TV-0025 movement-bridge-walking-independent-of-visibility: the
// ApplyEntityAction tail asks for Walking (secondary 0, up) only from None;
// speed, animation and visibility do not gate it.
TEST(sphinx_tv0025_bridge_tail_walks_only_from_none) {
    const auto none = initial_walking(true, 0);
    CHECK(none.has_value());
    if (none) {
        CHECK_EQ(int(none->mode), 1);
        CHECK_EQ(int(none->secondary), 0);
        CHECK(none->normal.x == 0.f && none->normal.y == 0.f && none->normal.z == 1.f);
    }
    CHECK(!initial_walking(true, 1).has_value());  // Walking
    CHECK(!initial_walking(true, 2).has_value());  // Falling
    CHECK(!initial_walking(false, 0).has_value());  // no valid action at the tail
}

// TV-0025-attached-and-restore: transfer, resume and interrupt paths.
TEST(sphinx_tv0025_transfer_preserves_at_sender_restores_on_entry) {
    uint8_t flag = 1;
    amr::Rot3 pawn{0, 65536, 0};
    GoToAgent go_to{0.f, {0, 65536, 0}};
    const VariantMovement variant{{0, 21845, 0}, 400.f};
    finish_package_movement(cleanup_restores(CleanupPath::TransferSender), true, &variant, flag, pawn, &go_to);
    CHECK_EQ(flag, 1);
    CHECK(same(pawn, {0, 65536, 0}));
    CHECK_EQ(go_to.speed, 0.f);
    finish_package_movement(cleanup_restores(CleanupPath::TransferReceiver), true, &variant, flag, pawn, &go_to);
    CHECK_EQ(flag, 0);
    CHECK(same(pawn, {0, 21845, 0}));
    CHECK_EQ(go_to.speed, 400.f);
}

TEST(sphinx_tv0025_resume_reapplies_values_without_rearming_override) {
    uint8_t flag = 0;  // after the resume cleanup
    amr::Rot3 pawn{0, 21845, 0};
    GoToAgent go_to{400.f, {0, 21845, 0}};
    const SavedMovement saved = save_movement({0, 65536, 0}, GoToAgent{0.f, {0, 65536, 0}});
    CHECK(cleanup_restores(CleanupPath::Resume));
    resume_movement(saved, pawn, go_to);
    CHECK(same(pawn, {0, 65536, 0}));
    CHECK_EQ(go_to.speed, 0.f);
    CHECK(same(go_to.rotation_rate, {0, 21845, 0}));
    CHECK_EQ(flag, 0);
}

TEST(sphinx_tv0025_interrupt_restores_on_replacement_not_on_enqueue) {
    const CleanupPath paths[] = {CleanupPath::DamageEnqueued, CleanupPath::AnimationStopped,
                                 CleanupPath::RejectedSubcondition, CleanupPath::EnteredHealth,
                                 CleanupPath::EnteredStrikeback, CleanupPath::EnteredDeath,
                                 CleanupPath::EnteredSubcondition, CleanupPath::TargetDeadCancel};
    const bool expected[] = {false, false, false, true, true, true, true, true};
    for (size_t i = 0; i < 8; ++i) {
        uint8_t flag = 1;
        amr::Rot3 pawn{0, 65536, 0};
        GoToAgent go_to{0.f, {0, 65536, 0}};
        const VariantMovement variant{{0, 21845, 0}, 400.f};
        CHECK_EQ(cleanup_restores(paths[i]), expected[i]);
        finish_package_movement(cleanup_restores(paths[i]), true, &variant, flag, pawn, &go_to);
        CHECK_EQ(flag, expected[i] ? 0 : 1);
        CHECK(same(pawn, expected[i] ? amr::Rot3{0, 21845, 0} : amr::Rot3{0, 65536, 0}));
    }
    CHECK(cleanup_restores(CleanupPath::EnteredShieldReaction));
    CHECK(cleanup_restores(CleanupPath::NormalFinish));
}

// TV-0025-wave2 announce-team-scan-gates-second-grunt: the scan counts every
// announced member, so B sees 1 while A is announced and 0 after A clears.
TEST(sphinx_tv0025_announce_team_scan_gates_second_grunt) {
    std::vector<bool> announced{true, false};  // grunt_a set, grunt_b checks
    CHECK_EQ(attacking_count(true, true, announced), 1);
    CHECK(!(attacking_count(true, true, announced) < 1));  // B's "< 1" gate fails
    announced[0] = false;
    CHECK_EQ(attacking_count(true, true, announced), 0);
    CHECK(attacking_count(true, true, announced) < 1);
    CHECK_EQ(attacking_count(true, true, {true}), 1);  // A counts itself while announced
}

// TV-0027 fight-strikback-message-filter: FightStrikBack.Enter enables
// TakeDamage, ShieldReact and Dead only.
TEST(sphinx_tv0027_fight_strikeback_message_filter) {
    const int32_t ids[] = {2, 4, 5, 16, 17, 18, 14};
    const bool enabled[] = {false, true, false, false, true, false, true};
    for (int i = 0; i < 7; ++i) CHECK_EQ(fight_strikeback_accepts(ids[i]), enabled[i]);
}

// TV-0027 different-health-package-can-interrupt and
// grunt-without-health-event-table: lookups at pre-hit health then current
// health; a different, non-null package switches and saves a running
// executor when it requests resumption; an empty table never switches.
TEST(sphinx_tv0027_health_event_switch) {
    std::vector<int32_t> looked_up;
    const Id react = 7;
    auto lookup = [&](int32_t health) {
        looked_up.push_back(health);
        return health <= 24 ? react : invalid_id;
    };
    const auto change = health_event_switch(24, 6, true, lookup, [&](Id id) { return id == react; });
    CHECK_EQ(looked_up.size(), size_t(2));
    if (looked_up.size() == 2) {
        CHECK_EQ(looked_up[0], 30);
        CHECK_EQ(looked_up[1], 24);
    }
    CHECK(change.change);
    CHECK(change.after == react);
    CHECK(change.save);
    CHECK(!health_event_switch(24, 6, false, lookup, [](Id) { return true; }).save);
    CHECK(!health_event_switch(20, 2, true, lookup, [](Id) { return true; }).change);  // same package
    const auto empty = health_event_switch(24, 6, true, [](int32_t) { return invalid_id; }, [](Id) { return true; });
    CHECK(!empty.change);
    CHECK(!empty.save);
}

TEST(sphinx_tv0030_shield_message_carries_permission_without_filtering_submission) {
    MessageLane lane({5, 6}, {7, 8});
    CHECK(lane.post_shield_react(7, false));
    CHECK(lane.post_shield_react(7, true));
    int count = 0;
    lane.drain([&](const PendingMessage& event) {
        CHECK(event.kind == MessageKind::ShieldReact);
        CHECK_EQ(event.recipient.slot, 5u);
        CHECK_EQ(event.auxiliary_source.slot, 7u);
        CHECK_EQ(event.package_index, 7);
        CHECK_EQ(event.may_break_strikeback, count != 0);
        ++count;
    });
    CHECK_EQ(count, 2);
}

TEST(sphinx_tv0030_madcap_and_eyepot_health_bands) {
    Image::Tables t;
    constexpr char keys[] = "\0AbsoulteHealthValue\0HealthPercent\0HealthMax";
    t.text.assign(keys, keys + sizeof keys);
    t.fields = {{1, {46}}, {1, {26}}, {1, {21}}, {21, {60}}, {35, {50}}, {35, {30}}};
    t.records = {{invalid_id,0,invalid_id,{0,1}}, {invalid_id,0,invalid_id,{1,1}},
                 {invalid_id,0,invalid_id,{2,1}}, {invalid_id,0,invalid_id,{3,1}},
                 {invalid_id,0,invalid_id,{4,1}}, {invalid_id,0,invalid_id,{5,1}}};
    t.packages = {{0,0,{}}, {1,0,{}}, {2,0,{}}, {3,0,{}}};
    t.package_lists = {0,1,2,3};
    t.pawns = {{4,0,{}, {0,3}}, {5,0,{}, {3,1}}};
    const Image image(std::move(t));
    CHECK_EQ(health_threshold({image, {3,1}}, 30), 17);
    CHECK_EQ(health_package(image, 1, 21, 40), 3u);
    CHECK(health_package(image, 1, 23, 40) == invalid_id);
    struct Case { Id family; int hp, damage; bool fight, running, resume; Id before, after; bool change, save; };
    const Case vectors[] = {
        {0, 46, 4, true, true, false, invalid_id, invalid_id, false, false}, // eye-before-first-band
        {0, 45, 5, true, true, false, invalid_id, 0, true, false}, // eye-enters-first-band
        {0, 26, 19, true, true, false, 0, 0, false, false}, // eye-26-remains-in-first-band
        {0, 25, 1, true, true, false, 0, 1, true, false}, // eye-25-enters-middle-band
        {0, 21, 4, true, true, false, 1, 1, false, false}, // eye-21-remains-in-middle-band
        {0, 20, 1, true, true, false, 1, 2, true, false}, // eye-20-enters-last-band
        {0, 20, 30, true, true, false, invalid_id, 2, true, false}, // eye-non-pepper-single-hit-skips-two-bands
        {0, 0, 20, true, true, false, 2, invalid_id, false, false}, // eye-lethal-hp-does-not-run-health-event
        {0, 20, 8, true, true, false, 0, 2, true, false}, // eye-health-no-reentry
        {0, 20, 10, true, true, false, 0, 2, true, false}, // eye-health-uses-live-hp-at-dequeue
        {0, 25, 1, true, true, false, 0, 1, true, false}, // eye-can-interrupt-strikeback-outer-fight
        {0, 45, 5, false, false, false, invalid_id, 0, false, false}, // eye-outer-not-in-fight
        {0, 25, 1, true, true, true, 0, 1, true, true}, // eye-synthetic-opt-in-preserve-running-context
        {0, 25, 1, true, false, true, 0, 1, true, false}, // eye-synthetic-opt-in-no-running-context
        {1, 17, 1, true, true, false, invalid_id, invalid_id, false, false}, // madcap-percent-18-to-17-misses
        {1, 16, 1, true, true, false, invalid_id, 3, true, false}, // madcap-percent-17-to-16-enters
        {1, 15, 1, true, true, false, 3, 3, false, false}, // madcap-percent-16-to-15-no-reenter
        {1, -1, 31, true, true, false, invalid_id, invalid_id, false, false}, // madcap-lethal-does-not-run-health-event
        {1, 30, 10, true, true, false, invalid_id, invalid_id, false, false}, // madcap-no-health-change-with-damage-message
    };
    for (const auto& test : vectors) {
        const auto reaction = health_event_switch(test.hp, test.damage, test.running,
            [&](int32_t hp) { return health_package(image, test.family, hp); },
            [&](Id) { return test.resume; });
        CHECK_EQ(reaction.before, test.before);
        CHECK_EQ(reaction.after, test.after);
        CHECK((test.fight && reaction.change) == test.change);
        CHECK((test.fight && reaction.save) == test.save);
    }
}

TEST(sphinx_tv0030_health_package_refresh_preserves_cursor) {
    const auto image = transfer_tape(0);
    auto brain = Brain::create(image, 0, owner);
    Probe probe;
    Ports ports{probe};
    CHECK(brain->start(0));
    CHECK(brain->step(0, {}, ports) == Status::Transfer);
    CHECK_EQ(brain->location().cursor, 2);
    CHECK(brain->save_health_continuation(false));
    CHECK_EQ(brain->saved_contexts(), size_t(0));
    CHECK(brain->refresh_health_package(1));
    CHECK_EQ(brain->location().package, 1u);
    CHECK_EQ(brain->location().cursor, 2);
}

TEST(sphinx_tv0031_opcode46_advances_without_a_latent_action) {
    struct DesiredVolumeProbe : Probe {
        unsigned calls = 0;
        bool action(Handle, const Image&, const Action& action) override {
            CHECK(action.opcode == Opcode::ToggleDesiredBlockingCheck);
            ++calls;
            // The receiver also completes when there is no compatible pawn.
            return true;
        }
    };
    for (uint32_t slot : {2u, 7u}) {
        Image::Tables tables;
        tables.waits = {1.f};
        std::vector<Action> actions(slot, op(Opcode::RandomJump));
        actions.push_back(op(Opcode::ToggleDesiredBlockingCheck));
        actions.push_back(op(Opcode::WaitTime, 0));
        auto image = tape(std::move(actions), std::move(tables));
        CHECK(image);
        if (!image) continue;
        auto brain = Brain::create(image, 0, owner);
        CHECK(brain);
        if (!brain) continue;
        DesiredVolumeProbe probe;
        Ports ports{probe, &probe, &probe};
        CHECK(brain->start(0));
        CHECK(brain->step(0.f, {}, ports) == Status::Blocked);
        CHECK_EQ(probe.calls, 1u);
        CHECK_EQ(probe.visits.size(), slot + 2);
        if (probe.visits.size() == slot + 2)
            CHECK_EQ(probe.visits.back(), slot + 1);
    }
}

TEST(sphinx_tv0040_common_horizontal_records_are_published_with_retail_payloads) {
    CHECK_EQ(common_horizontal_distance_squared({3, 5, 800}, {33, 45, -600}), 2500.f);
    struct Crossing {
        float before, after;
        uint8_t type;
        int32_t info1, info2;
        bool accepts;
    };
    const Crossing crossings[] = {
        {3600, 2500, 9, 3600, 2500, true},
        {2500, 1600, 9, 2500, 1600, true},
        {2500.75f, 2500.25f, 9, 2500, 2500, true},
        {2401, 1600, 9, 2401, 1600, false},
        {3600, 2601, 9, 3600, 2601, false},
        {2500, 2500, 0, 0, 0, false},
        {1600, 3600, 10, 1600, 3600, false},
    };
    for (const auto& vector : crossings) {
        const auto record = common_horizontal_event(vector.before, vector.after);
        CHECK_EQ(bool(record), vector.type != 0);
        std::vector<SubconditionEvent> events;
        if (record) {
            CHECK_EQ(record->type, vector.type);
            CHECK_EQ(record->info1, vector.info1);
            CHECK_EQ(record->info2, vector.info2);
            events.push_back(*record);
        }
        std::vector<Subcondition> rows{{9, {}, 50, 100, 1, 1, 0, true, false, false, false}};
        CHECK_EQ(bool(check_subconditions(rows, events, true, 37)), vector.accepts);
        CHECK_EQ(rows[0].remaining, vector.accepts ? 0 : 1);
    }
}

TEST(sphinx_tv0040_polls_obsolete_action_before_contact_then_executes_attach_cursor) {
    Image::Tables tables;
    tables.animations = {{}};
    tables.attachments = {{}};
    tables.attachments[0].time = 4.8f;
    tables.actions = {op(Opcode::PlayAnim), op(Opcode::ToggleSubcondition),
                      op(Opcode::ToggleNpcGodMode), op(Opcode::AttachAlice), op(Opcode::Exit),
                      op(Opcode::RunAnotherPackage, 0, 1, UseCookedIndex)};
    tables.slots = {5};
    tables.slots.insert(tables.slots.end(), 13, 1);
    tables.slots.insert(tables.slots.end(), {0, 1, 4});
    tables.slots.insert(tables.slots.end(), 7, 1);
    tables.slots.insert(tables.slots.end(), {2, 3, 4});
    tables.packages = {{invalid_id, 0, {0, 1}}, {invalid_id, 0, {1, 16}}, {invalid_id, 0, {17, 10}}};
    tables.package_lists = {0, 1, 2};
    tables.pawns = {{invalid_id, 0, {0, 3}, {}}};
    const auto image = std::make_shared<const Image>(std::move(tables));

    struct AttachProbe : Probe {
        bool enabled = true;
        bool god = false;
        bool action(Handle handle, const Image& image, const Action& action) override {
            if (action.opcode == Opcode::ToggleSubcondition) {
                if (visits.size() == 1) enabled = false;
                return true;
            }
            if (action.opcode == Opcode::ToggleNpcGodMode) {
                god = true;
                return true;
            }
            return Probe::action(handle, image, action);
        }
    };
    struct Vector { bool touch, crossing, completed; uint8_t last_type; int64_t limit8, limit9; };
    for (const Vector vector : {Vector{true, true, false, 9, 0, 0}, Vector{true, false, false, 8, 0, 1},
                                Vector{false, true, false, 9, 1, 0}, Vector{false, true, true, 9, 1, 0}}) {
        AttachProbe probe;
        probe.accept_attach = true;
        auto brain = Brain::create(image, 0, owner);
        Ports ports{probe, &probe, nullptr};
        CHECK(brain && brain->start(0));
        CHECK(brain->step(0, {}, ports) == Status::Transfer);
        CHECK(brain->enter_transfer());
        CHECK(brain->step(0, {}, ports) == Status::Blocked);
        const auto old_token = probe.anim;
        CHECK_EQ(brain->location().cursor, 14);
        if (vector.completed) CHECK(brain->deliver_anim_end(old_token, AnimationEnd::Completed));
        probe.visits.clear();
        probe.enabled = true;
        const auto polled = brain->poll_action(1.f / 30.f, {}, ports);
        CHECK(polled == (vector.completed ? Status::Running : Status::Blocked));
        CHECK(probe.visits.empty());
        CHECK_EQ(brain->location().cursor, 14);
        CHECK_EQ(brain->active_action() == invalid_id, vector.completed);

        std::vector<SubconditionEvent> records;
        if (vector.touch) records.push_back({8, {}, 0, 0});
        if (vector.crossing) records.push_back({9, {}, 3600, 1600});
        std::vector<Subcondition> rows{{8, {}, 0, 100, 1, 1, 0, true, false, false, false},
                                       {9, {}, 50, 100, 1, 1, 0, true, false, false, false}};
        const auto result = check_subconditions(rows, records, true, 37);
        CHECK(result);
        if (!result) continue;
        CHECK_EQ(result->slot, 0);
        CHECK_EQ(result->accepted_type, vector.last_type);
        CHECK_EQ(rows[0].remaining, vector.limit8);
        CHECK_EQ(rows[1].remaining, vector.limit9);
        CHECK(!result->can_break && !result->resume);
        CHECK(subcondition_can_interrupt(FightPhase::Transferred, result->can_break, false));
        CHECK(brain->interrupt(2, result->resume));
        CHECK_EQ(brain->location().cursor, 0);
        CHECK_EQ(brain->active_action(), invalid_id);
        CHECK_EQ(brain->saved_contexts(), 0u);
        CHECK(brain->execute_actions({}, ports) == Status::Blocked);
        CHECK_EQ(brain->location().package, 2u);
        CHECK_EQ(brain->location().cursor, 9);
        CHECK_EQ(brain->active_action(), 3u);
        CHECK(probe.god && !probe.enabled);
        CHECK(!brain->deliver_anim_end(old_token, AnimationEnd::Completed));
        for (int tick = 345; tick <= 351; ++tick) {
            CHECK(brain->step(1.f / 30.f, {}, ports) == Status::Blocked);
            CHECK_EQ(brain->location().package, 2u);
        }
        brain->retire();
    }
}

TEST(sphinx_tv0040_row_charges_and_retirement_are_independent_of_fight_admission) {
    const std::vector<SubconditionEvent> both{{8, {}, 0, 0}, {9, {}, 3600, 1600}};
    std::vector<Subcondition> rows{{8, {}, 0, 100, 1, 1, 0, true, false, false, false},
                                   {9, {}, 50, 100, 1, 1, 0, true, false, false, false}};
    CHECK(!check_subconditions(rows, both, false, 37));
    CHECK_EQ(rows[0].remaining, 1);
    CHECK_EQ(rows[1].remaining, 1);
    rows[0].remaining = rows[1].remaining = 0;
    CHECK(!check_subconditions(rows, both, true, 37));
    rows[0].remaining = -1;
    rows[1].remaining = -3;
    CHECK(check_subconditions(rows, both, true, 99));
    CHECK_EQ(rows[0].remaining, -2);
    CHECK_EQ(rows[1].remaining, -4);

    for (const auto phase : {FightPhase::Subcondition, FightPhase::Health, FightPhase::Dead}) {
        rows[0].remaining = rows[1].remaining = 1;
        CHECK(check_subconditions(rows, {{8, {}, 0, 0}}, true, 37));
        CHECK(!subcondition_can_interrupt(phase, false, false));
        CHECK_EQ(rows[0].remaining, 0);
        CHECK_EQ(rows[1].remaining, 1);
    }
    CHECK(subcondition_can_interrupt(FightPhase::Subcondition, true, false));
    CHECK(subcondition_can_interrupt(FightPhase::Health, false, true));
    CHECK(subcondition_can_interrupt(FightPhase::Attack, false, false));

    MiscEventLane misc;
    MessageLane messages(owner);
    CHECK(messages.post_player_collision());
    CHECK(!check_subconditions(rows, misc.events(), true, 37));
    for (const auto& event : both) CHECK(misc.enqueue(event));
    dispatch_blackboard(misc, messages, [&](const PendingMessage& message) {
        CHECK(message.kind == MessageKind::PlayerCollision);
        CHECK(misc.enqueue({3, {}, 0, 0}));
    });
    CHECK_EQ(misc.events().size(), 1u);
    CHECK_EQ(misc.events().back().type, 3);
}

TEST(sphinx_tv0043_npc_landing_record_is_deduplicated_and_retired_after_the_reader) {
    const SubconditionEvent landing{kNpcLandedFromFalling, {}};
    MiscEventLane misc;
    for (int i = 0; i < 4; ++i) CHECK(misc.enqueue({8, {}}));
    CHECK(misc.enqueue(landing));
    CHECK(misc.enqueue(landing));
    CHECK_EQ(misc.events().size(), 5u);
    CHECK_EQ(misc.events().back().info1, 0);
    CHECK_EQ(misc.events().back().info2, 0);
    for (int i = 5; i < 30; ++i) CHECK(misc.enqueue({8, {}}));
    CHECK(!misc.enqueue(landing));  // Capacity is checked before deduplication.
    misc.clear();
    for (int i = 0; i < 30; ++i) CHECK(misc.enqueue({8, {}}));
    CHECK(!misc.enqueue(landing));
    CHECK_EQ(misc.events().size(), 30u);

    misc.clear();
    CHECK(misc.enqueue(landing));
    std::vector<Subcondition> rows;
    CHECK(!check_subconditions(rows, misc.events(), true, 42));
    rows.push_back({kNpcLandedFromFalling, {}, 0, 100, 1, 1, 2, true, false, false, false});
    CHECK(!check_subconditions(rows, misc.events(), false, 42));
    const auto selected = check_subconditions(rows, misc.events(), true, 42);
    CHECK(selected && selected->accepted_type == 14 && selected->slot == 2);
    CHECK_EQ(rows.front().remaining, 0);
    MessageLane messages(owner);
    dispatch_blackboard(misc, messages, [](const PendingMessage&) {});
    CHECK(misc.events().empty());
}
