#include "sphinx_boundary_fixtures.h"

#include <iostream>
#include <stdexcept>

#include "core/sphinx/fight.h"
#include "core/sphinx/motion.h"
#include "core/movement.h"
#include "sphinx_test_support.h"

using namespace amr::sphinx;

namespace {

template<class... Values>
void output(const Values&... values) {
    ((std::cout << '\t' << values), ...);
}

template<class T>
std::vector<T> list() {
    size_t count = 0;
    std::cin >> count;
    if (count > 32) throw std::runtime_error("fixture list exceeds bound");
    std::vector<T> values(count);
    for (auto& value : values) std::cin >> value;
    return values;
}

void output_list(const std::vector<std::string>& values) {
    std::cout << '\t';
    for (size_t i = 0; i < values.size(); ++i)
        std::cout << (i ? "," : "") << values[i];
}

struct Animation final : AnimationPort {
    ActionToken active;
    bool start(ActionToken token, const amr::sphinx::Animation&, std::string_view) override {
        active = token;
        return true;
    }
    void release(ActionToken, AnimationEnd) override {}
};

bool animation_order() {
    bool end_first = false;
    std::cin >> end_first;
    Image::Tables tables;
    tables.animations.emplace_back();
    auto image = amr::sphinx::test::tape({test::op(Opcode::PlayAnim)}, std::move(tables));
    auto brain = Brain::create(image, 0, test::owner);
    QueryPort query;
    Animation animation;
    Ports ports{query, &animation, nullptr};
    if (!brain->start(0) || brain->step(0, {}, ports) != Status::Blocked) return false;
    if (end_first) brain->deliver_anim_end(animation.active, AnimationEnd::Completed);
    output(brain->step(0, {}, ports) != Status::Blocked);
    if (!end_first) {
        brain->deliver_anim_end(animation.active, AnimationEnd::Completed);
        output(brain->step(0, {}, ports) != Status::Blocked);
    }
    return true;
}

bool fight_fixture(const std::string& command, const Image& image) {
    if (command == "admit") {
        bool near_first = false;
        int32_t count[2]{}, cap[2]{};
        std::cin >> near_first >> count[0] >> count[1] >> cap[0] >> cap[1];
        output(initial_group(near_first, count, cap));
    } else if (command == "seed") {
        unsigned team_type = 0;
        bool configured = false;
        float delay = 0;
        uint32_t raw = 0;
        std::cin >> team_type >> configured >> delay >> raw;
        const auto modulus = seed_modulus(uint8_t(team_type), configured ? std::optional<float>(delay) : std::nullopt);
        output(bool(modulus), modulus ? seeded_elapsed(raw, *modulus, configured) : 0.f);
    } else if (command == "priority") {
        bool initialized = false, misc_winner = false, ordinary_ready = false;
        std::cin >> initialized >> misc_winner >> ordinary_ready;
        std::vector<Subcondition> rows{{3, {}, 0, 100, -1, -1, 0, misc_winner, false, false, false}};
        const bool sub = initialized && bool(check_subconditions(rows, {{3, {}}}, true, 0));
        output(sub ? 256 : 0, initialized, initialized && !sub && ordinary_ready);
    } else if (command == "ordinary") {
        int32_t variant = 0, group = 0;
        float elapsed = 0, dt = 0, delay = 0;
        uint32_t draw = 0;
        bool empty = false;
        std::cin >> variant >> group >> elapsed >> dt >> delay >> draw >> empty;
        const Id pawn = image.find_pawn("Chapter1_W1_VoT_05_NPC", 80);
        if (pawn == invalid_id || group < 0 || group > 1 || variant < 0) return false;
        const auto fight = read_fight_config(find_fight_config(image, pawn), image.data().pawns[pawn].packages);
        if (size_t(variant) >= fight.variants.size()) return false;
        float last = 0;
        const auto selected = ordinary_attempt(elapsed, dt, last, delay,
            empty ? std::vector<float>{} : fight.variants[variant].weights[group], [&] { return draw; });
        const auto& attacks = fight.attacks[group];
        const Id package = selected && *selected >= 0 && size_t(*selected) < attacks.size() ? attacks[*selected] : invalid_id;
        output(bool(selected), elapsed, bool(selected) && last == elapsed,
               package != invalid_id ? image.text(image.data().packages[package].name) : "");
    } else if (command == "shuffle") {
        bool enabled = false;
        float remaining = 0, dt = 0, backup = 0;
        std::cin >> enabled >> remaining >> dt >> backup;
        std::vector<std::string> groups[2];
        groups[1] = list<std::string>();
        groups[0] = list<std::string>();
        const auto raw = list<uint32_t>();
        size_t draws = 0;
        std::vector<std::string> passes;
        const bool due = advance_shuffle_timer(enabled, remaining, dt, backup);
        if (due) shuffle_team(groups, [&] { return raw.at(draws++); }, [&](int group, size_t slot, const std::string&) {
            if (slot == 0) passes.push_back(group ? "far" : "near");
        });
        output(due, remaining, draws);
        output_list(groups[1]);
        output_list(groups[0]);
        output_list(passes);
    } else if (command == "count") {
        bool active = false, target = false;
        int32_t linked = 0;
        std::cin >> active >> target >> linked;
        const auto flags = list<int32_t>();
        output(attacking_count(active, target, std::vector<bool>(flags.begin(), flags.end())) + linked);
    } else if (command == "trigger") {
        const auto events = list<std::string>();
        TriggerCounter counter;
        for (const auto& event : events) {
            if (event == "transfer-cleanup") counter.reset();
            if (event == "skip" || event == "terminal-cursor-advance" || event == "transfer-cleanup")
                output("-");
            else
                output(counter.evaluate(std::stoi(event)));
        }
    } else if (command == "damage") {
        size_t queued = 0;
        bool valid = false;
        std::cin >> queued >> valid;
        MessageLane lane;
        for (size_t i = 0; i < queued; ++i) if (!lane.enqueue({})) return false;
        output(valid && lane.enqueue({}), 0);
    } else if (command == "phase-transfer") {
        MessageLane lane;
        lane.enqueue({MessageKind::Damage, {}});
        std::vector<std::string> order{"animation_latch_clear"};
        Image::Tables tables;
        tables.animations.emplace_back();
        tables.slots = {0, 1, 2};
        tables.actions = {test::op(Opcode::PlayAnim), test::op(Opcode::RunAnotherPackage, 0, 1, UseCookedIndex),
                          test::op(Opcode::Exit)};
        tables.packages = {{invalid_id, 0, {0, 2}}, {invalid_id, 0, {2, 1}}};
        tables.package_lists = {0, 1};
        tables.pawns.push_back({invalid_id, 0, {0, 2}, {}});
        auto image = std::make_shared<const Image>(std::move(tables));
        auto brain = Brain::create(image, 0, test::owner);
        QueryPort query;
        Animation animation;
        Ports ports{query, &animation, nullptr};
        if (!brain->start(0) || brain->step(0, {}, ports) != Status::Blocked ||
            !brain->deliver_anim_end(animation.active, AnimationEnd::Completed)) return false;
        run_brain_phases(lane, [&] {
            order.emplace_back("executor_poll");
            brain->step(0, {}, ports);
        }, [&] {
            order.emplace_back(brain->status() == Status::Transfer ? "agent_think_transfer_eligible" : "agent_think");
        }, [&](const PendingMessage&) {
            order.emplace_back("damage_dispatch");
        }, [&] {
            order.emplace_back("animation_controller_update");
        });
        output_list(order);
    } else if (command == "phase-messages") {
        MessageLane lane;
        for (const auto& event : list<std::string>()) {
            const auto kind = event == "arrival-second" ? MessageKind::Arrival : MessageKind::Damage;
            lane.enqueue({kind, {1, event}, test::owner});
        }
        std::vector<std::string> order;
        run_brain_phases(lane, [&] { order.emplace_back("executor_poll"); },
            [&] { order.emplace_back("agent_think"); },
            [&](const PendingMessage& event) { order.push_back(event.damage.damage_class); },
            [&] { order.emplace_back("animation_controller_update"); });
        output_list(order);
        output(lane.size());
    } else if (command == "phase-late") {
        MessageLane lane;
        bool first = false, second = false;
        run_brain_phases(lane, [] {}, [] {}, [&](const PendingMessage&) { first = true; },
            [&] { lane.enqueue({MessageKind::Damage, {}}); });
        run_brain_phases(lane, [] {}, [] {}, [&](const PendingMessage&) { second = true; }, [] {});
        output(first, second);
    } else if (command == "anim") {
        return animation_order();
    } else {
        return false;
    }
    return bool(std::cin);
}

bool motion_fixture(const std::string& command) {
    if (command == "speed") {
        bool active = false;
        unsigned mode = 0;
        float speed = 0, scale = 0, divisor = 0;
        std::cin >> active >> mode >> speed >> scale >> divisor;
        output(speed_property(uint8_t(mode)), desired_speed(active, speed, scale, divisor));
    } else if (command == "vector" || command == "acceleration") {
        amr::Vec3 vector;
        std::cin >> vector.x >> vector.y >> vector.z;
        if (command == "vector") {
            vector = kaim_direction(vector);
            output(vector.x, vector.y, vector.z);
        } else {
            float rate = 0;
            std::cin >> rate;
            vector = acceleration(vector, rate);
            output(vector.x, vector.y, vector.z, 0, 0);
        }
    } else if (command == "yaw-step") {
        amr::Rot3 rate{};
        float dt;
        int32_t current, desired;
        bool allowed, forced;
        std::cin >> rate.pitch >> rate.yaw >> rate.roll >> dt >> current >> desired >> allowed >> forced;
        const auto steps = amr::kynapse_rotation_steps(rate, dt, allowed, forced);
        output(steps.pitch, steps.yaw, steps.roll, amr::kynapse_rotation_axis(current, desired, steps.yaw));
    } else if (command == "physics-init") {
        bool valid;
        unsigned physics;
        std::cin >> valid >> physics;
        const auto request = initial_walking(valid, uint8_t(physics));
        if (request) output(unsigned(request->mode), unsigned(request->secondary),
                            request->normal.x, request->normal.y, request->normal.z);
        else output(-1);
    } else if (command == "heading") {
        float explicit_degrees = 0;
        amr::Rot3 current{};
        std::cin >> explicit_degrees >> current.pitch >> current.roll;
        const auto rotation = desired_heading(current, {0, 1, 0}, explicit_degrees);
        output(rotation.pitch, rotation.yaw, rotation.roll);
    } else if (command == "candidate") {
        amr::Vec3 target, direction;
        float distance = 0, scale = 0;
        int first_accepted = 0;
        std::cin >> target.x >> target.y >> target.z >> direction.x >> direction.y >> direction.z
                 >> distance >> scale >> first_accepted;
        std::vector<int32_t> offsets;
        size_t ground_calls = 0;
        const auto chosen = probe_approach(target, direction, distance * scale,
            [&](amr::Vec3 point) { ++ground_calls; return point; },
            [&](amr::Vec3, size_t index, int32_t offset) {
                offsets.push_back(offset);
                return int(index) == first_accepted;
            });
        output(chosen.goal.x, chosen.goal.y, chosen.goal.z, chosen.index, chosen.fallback && ground_calls == offsets.size() + 1);
        for (const auto offset : offsets) output(offset);
    } else if (command == "timeout") {
        float distance = 0, speed = 0, scale = 0;
        std::cin >> distance >> speed >> scale;
        ApproachTiming timing;
        timing.submit(distance, speed * scale);
        output(timing.timeout, timing.elapsed, timing.refresh_elapsed);
    } else if (command == "move-status") {
        bool arrived = false, collision = false, route_failed = false;
        ApproachTiming timing;
        std::cin >> timing.elapsed >> timing.timeout >> arrived >> collision >> route_failed;
        output(timing.status(arrived, collision, route_failed) == MovementStatus::Pending);
    } else if (command == "refresh") {
        ApproachTiming timing;
        float interval = 0, shift = 0, tolerance = 0, scale = 0;
        std::cin >> interval >> timing.refresh_elapsed >> shift >> tolerance >> scale;
        const bool refresh = timing.refresh(interval);
        output(refresh, refresh && timing.goal_changed(shift * shift, tolerance * scale));
    } else if (command == "distress") {
        bool in_fight = false;
        std::cin >> in_fight;
        output(ally_distress_wakes(in_fight));
    } else {
        return false;
    }
    return bool(std::cin);
}
}  // namespace

bool sphinx_boundary_fixture(const std::string& command, const Image& image) {
    if (command.rfind("admission-", 0) == 0) return fight_fixture(command.substr(10), image);
    if (command.rfind("motion-", 0) == 0) return motion_fixture(command.substr(7));
    return false;
}
