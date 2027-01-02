#include "fight.h"

#include <cmath>
#include <cstring>

namespace amr::sphinx {

Value Config::get(std::string_view key) const {
    if (const Field* field = image.find_field(fields, key)) return field->value;
    return {};
}

Config Config::child(std::string_view key) const {
    const Value value = get(key);
    return {image, {value.data, value.count}};
}

Config Config::reference(std::string_view key) const {
    const Value value = get(key);
    if (value.kind == ValueKind::Object || value.kind == ValueKind::Component) {
        const Id id = image.find_record(value.data);
        if (id != invalid_id) return {image, image.data().records[id].fields};
    }
    return {image, {}};
}

Range Config::array(std::string_view key) const {
    const Value value = get(key);
    return value.kind == ValueKind::Array ? Range{value.data, value.count} : Range{};
}

int32_t Config::integer(std::string_view key, int32_t fallback) const {
    if (const Field* field = image.find_field(fields, key)) return int32_t(field->value.data);
    return fallback;
}

static float real_value(Value value) {
    float number;
    std::memcpy(&number, &value.data, sizeof number);
    return number;
}

float Config::real(std::string_view key) const { return real_value(get(key)); }

std::string_view Config::text(std::string_view key) const {
    return image.text(get(key).data);
}

Id named_package(const Image& image, Range list, std::string_view tag) {
    if (tag.empty() || tag == "None") return invalid_id;
    const auto& t = image.data();
    for (Id i = list.first; i < list.first + list.count; ++i) {
        const Id id = t.package_lists[i];
        if (id < t.packages.size() && image.text(t.packages[id].name) == tag) return id;
    }
    return invalid_id;
}

void FightConfig::update_distances(Config config) {
    distance[0] = config.real("m_NearGroupDistance");
    distance[1] = config.real("m_FarGroupDistance");
    distance_offset[0] = config.real("m_NearGroupDistanceOffset");
    distance_offset[1] = config.real("m_FarGroupDistanceOffset");
    near_first = config.integer("m_ChooseNearGroupFirst");
    const float limit = distance[0] * near_skip_factor;
    near_limit_squared = limit * limit;
}

FightConfig read_fight_config(Config config, Range packages) {
    const auto& t = config.image.data();
    FightConfig fight;
    fight.near_skip_factor = config.real("m_NearGroupSkipCheckMultiFactor");
    fight.update_distances(config);
    fight.shuffle_delay = config.real("m_ShuffleDelay");
    fight.capacity[0] = config.integer("m_NearGroupMaxPawn");
    fight.capacity[1] = config.integer("m_FarGroupMaxPawn");
    auto read_dispatch = [&](const char* table, const char* index, const char* tag, std::vector<Id>& out) {
        const Range rows = config.array(table);
        for (Id i = rows.first; i < rows.first + rows.count; ++i) {
            Config row{config.image, {t.values[i].data, t.values[i].count}};
            const int32_t slot = row.integer(index, -1);
            out.push_back(slot >= 0 && uint32_t(slot) < packages.count
                ? t.package_lists[packages.first + slot]
                : named_package(config.image, packages, row.text(tag)));
        }
    };
    read_dispatch("m_MeleeAttackInfo", "MAttackEventIndex", "MAttackEventNameTag", fight.attacks[0]);
    read_dispatch("m_RangeAttackInfo", "RAttackEventIndex", "RAttackEventNameTag", fight.attacks[1]);
    read_dispatch("m_MiscActionInfo", "MiscEventIndex", "MiscEventNameTag", fight.misc);
    const Range variants = config.array("m_ConditionArray");
    for (Id i = variants.first; i < variants.first + variants.count; ++i) {
        const Config row{config.image, {t.values[i].data, t.values[i].count}};
        FightVariant variant;
        for (int group = 0; group < 2; ++group) {
            const Range weights = row.array(group ? "FarGroup_RConditionAttackChance" : "NearGroup_MConditionAttackChance");
            for (Id j = weights.first; j < weights.first + weights.count; ++j)
                variant.weights[group].push_back(real_value(t.values[j]));
            variant.delay[group] = row.real(group ? "RConditionStateAttackDelay" : "MConditionStateAttackDelay");
            variant.check_subconditions[group] = row.integer(group ? "FarGroup_UseSubConditionAction" : "NearGroup_UseSubConditionAction");
        }
        variant.restore_limits = row.integer("bRestoreMaxTriggerForSubConditions");
        variant.far_default_melee = row.integer("FarGroup_UseDefaultMeleeAttack");
        variant.far_default_slot = row.integer("FarGroup_DefaultMeleeAttackIndex");
        variant.speed = row.real("m_Speed");
        const auto rotation = row.child("m_RotationRate");
        variant.turn_rate = {rotation.integer("Pitch"), rotation.integer("Yaw"), rotation.integer("Roll")};
        variant.scripted_facing_only = row.integer("m_bFaceAliceOnlyInScriptedSphinxSequenceEvent");
        const Range strikebacks = row.array("StrikBackDataArray");
        for (Id j = strikebacks.first; j < strikebacks.first + strikebacks.count; ++j) {
            const Config data{config.image, {t.values[j].data, t.values[j].count}};
            StrikebackRow strikeback;
            strikeback.weapon = data.integer("WeaponType");
            strikeback.shield = data.integer("bIsShield");
            strikeback.special_index = data.integer("bUseSpecialAssignShieldIndex");
            strikeback.shield_index[0] = data.integer("SpecialAssignShieldIndex1");
            strikeback.shield_index[1] = data.integer("SpecialAssignShieldIndex2");
            strikeback.ability = data.integer("bHaveStrikBackAblity");
            strikeback.min_combo = data.integer("MinComboCountActiveStrikBack");
            strikeback.interval = data.real("ComboInterval");
            strikeback.chance = data.real("ChangeActiveStrikBack");
            // The cooked index is -1 until the runtime resolves the name tag.
            const int32_t slot = data.integer("StrikBackEventsIndex", -1);
            strikeback.package = slot >= 0 && uint32_t(slot) < packages.count
                ? t.package_lists[packages.first + slot]
                : named_package(config.image, packages, data.text("StrikBackEventsNameTag"));
            variant.strikebacks.push_back(strikeback);
        }
        fight.variants.push_back(std::move(variant));

        auto& subconditions = fight.subconditions.emplace_back();
        const Range subs = row.array("SubConditionChance");
        for (Id j = subs.first; j < subs.first + subs.count; ++j) {
            const Config sub{config.image, {t.values[j].data, t.values[j].count}};
            auto name = sub.text("ParamStr1Fname");
            if (name.empty()) name = sub.text("ParamStr1");
            subconditions.push_back({uint8_t(sub.integer("ConditionType")), std::string(name),
                sub.real("ParamValue1"), sub.real("MiscActionChance"), sub.integer("MaxTriggerTimes"),
                sub.integer("MaxTriggerTimesBackUp"), sub.integer("MiscEventIndex"),
                sub.integer("bActived") != 0, sub.integer("bAlwaysCheck") != 0,
                sub.integer("DoBreakCurrentSubConditionEvent") != 0, sub.integer("DoReturnOriginalPackage") != 0});
        }
    }
    return fight;
}

Config find_fight_config(const Image& image, Id pawn) {
    const auto& t = image.data();
    Config config{image, t.records[t.pawns[pawn].record].fields};
    // Match the native fight config against the owning brain definition.
    const Config definition = config.reference("KynapseHandle").reference("KEntityDefinition");
    const auto brain = definition.get("KynapseBrainDefinition");
    if (brain.kind != ValueKind::Object || brain.data == invalid_id) return {image, {}};
    const Id owner = brain.data;
    for (const Record& record : t.records)
        if (record.owner == owner && image.text(record.type) == "SphinxAgentFight")
            return {image, record.fields};
    return {image, {}};
}

bool toggle_subconditions(FightConfig& fight, Config action) {
    const int32_t index = action.integer("ConditionIndex");
    if (index < 0) return false;
    if (size_t(index) >= fight.variants.size()) return true;

    auto& rows = fight.subconditions[index];
    const auto detail = action.array("DetailToggle");
    // The retail loop assumes authored bytes never outnumber the live rows.
    if (detail.count > rows.size()) return false;
    auto& variant = fight.variants[index];
    variant.check_subconditions[0] = action.integer("NearGroupSubConditionCheckActive", 1) != 0;
    variant.check_subconditions[1] = action.integer("FarGroupSubConditionCheckActive", 1) != 0;
    for (uint32_t i = 0; i < detail.count; ++i)
        rows[i].active = (action.image.data().values[detail.first + i].data & 1u) != 0;
    return true;
}

int initial_group(bool near_first, const int32_t (&occupied)[2], const int32_t (&capacity)[2]) {
    const int preferred = near_first ? 0 : 1;
    return occupied[preferred] == capacity[preferred] ? 1 - preferred : preferred;
}

std::optional<uint32_t> seed_modulus(uint8_t team_type, std::optional<float> delay) {
    if (team_type == 1) return std::nullopt;
    if (!delay) return 6;
    if (!(*delay > 0) || *delay >= 21474836.f) return std::nullopt;
    return uint32_t(1 - int32_t(-100.f * *delay));
}

float seeded_elapsed(uint32_t raw, uint32_t modulus, bool has_config) {
    return float(raw % modulus) * (has_config ? 0.01f : 1.f);
}

bool advance_attack_timer(float& elapsed, float dt, float last_attack, float delay) {
    elapsed += dt;
    return elapsed - last_attack >= delay;
}

bool advance_shuffle_timer(bool enabled, float& remaining, float dt, float delay) {
    if (!enabled) return false;
    remaining -= dt;
    if (remaining >= 0) return false;
    remaining = delay;
    return true;
}

int32_t attacking_count(bool active, bool has_target, const std::vector<bool>& attack_process) {
    return active && has_target ? int32_t(std::count(attack_process.begin(), attack_process.end(), true)) : 0;
}

bool MiscEventLane::enqueue(SubconditionEvent event) {
    if (events_.size() == 30) return false;
    if (event.type == kNpcLandedFromFalling && std::any_of(events_.begin(), events_.end(),
        [](const auto& queued) { return queued.type == kNpcLandedFromFalling; })) return true;
    events_.push_back(std::move(event));
    return true;
}

void MiscEventLane::retire_prefix(size_t count) {
    events_.erase(events_.begin(), events_.begin() + std::min(count, events_.size()));
}

bool MessageLane::enqueue(PendingMessage event) {
    if (events_.size() == capacity) return false;
    events_.push_back(std::move(event));
    return true;
}

bool MessageLane::post_damage(int32_t amount, std::string damage_class, uint8_t strength) {
    return enqueue({MessageKind::Damage, {amount, std::move(damage_class), strength}, recipient_, auxiliary_source_});
}

bool MessageLane::post_player_collision() {
    return enqueue({MessageKind::PlayerCollision, {}, recipient_, auxiliary_source_});
}

bool MessageLane::post_death() {
    return enqueue({MessageKind::Death, {}, recipient_, auxiliary_source_});
}

bool MessageLane::post_strikeback(int32_t weapon, bool shield) {
    PendingMessage event{MessageKind::Strikeback, {}, recipient_, auxiliary_source_};
    event.weapon = weapon;
    event.shield = shield;
    return enqueue(std::move(event));
}

bool MessageLane::post_shield_react(int32_t package_index, bool may_break_strikeback) {
    PendingMessage event{MessageKind::ShieldReact, {}, recipient_, auxiliary_source_};
    event.package_index = package_index;
    event.may_break_strikeback = may_break_strikeback;
    return enqueue(std::move(event));
}

const StrikebackRow* find_strikeback(const std::vector<StrikebackRow>& rows, int32_t weapon, bool shield) {
    for (const auto& row : rows)
        if (row.weapon == weapon && row.shield == shield) return &row;
    return nullptr;
}

bool strikeback_hit(const std::vector<StrikebackRow>& rows, ComboState& state, int32_t weapon, bool shield,
                    int32_t shield_index, uint64_t pawn, float now, const std::function<uint32_t()>& draw) {
    const StrikebackRow* row = find_strikeback(rows, weapon, shield);
    if (!row) return false;
    if (!state.pawn) state.pawn = pawn;
    bool streak = state.pawn == pawn && state.last_shield == shield && now - state.last_time < row->interval;
    if (streak && row->shield && row->special_index)
        streak = shield_index == row->shield_index[0] || shield_index == row->shield_index[1];
    if (streak) {
        ++state.count;
    } else {
        state.count = 1;
        state.auxiliary = 0;
    }
    state.last_time = now;
    state.last_shield = shield;
    if (state.count < row->min_combo || state.latch || !row->ability) return false;
    if (!(row->chance > float(draw() % 100))) return false;
    state.latch = true;
    return true;
}

void strikeback_exit(ComboState& state) {
    state.count = 0;
    state.latch = false;
}

bool fight_strikeback_accepts(int32_t message_id) {
    return message_id == 4 || message_id == 14 || message_id == 17;
}

int32_t weighted_slot(const std::vector<float>& weights, uint32_t draw) {
    int32_t total = 0;
    for (size_t i = 0; i < weights.size(); ++i) {
        if (float(draw) < float(total) + weights[i]) return int32_t(i);
        total += int32_t(weights[i]);
    }
    return -1;
}

int32_t admit_attack(int32_t slot, bool blocked, bool in_range) {
    return blocked || !in_range ? -1 : slot;
}

bool subcondition_can_interrupt(FightPhase phase, bool row_break, bool health_break) {
    switch (phase) {
        case FightPhase::Admission:
        case FightPhase::Warning:
        case FightPhase::Dead: return false;
        case FightPhase::Health: return health_break;
        case FightPhase::Subcondition: return row_break;
        default: return true;
    }
}

float common_horizontal_distance_squared(Vec3 pawn, Vec3 target) {
    const float dx = target.x - pawn.x;
    const float dy = target.y - pawn.y;
    return std::fma(dy, dy, dx * dx);
}

std::optional<SubconditionEvent> common_horizontal_event(float previous, float current) {
    constexpr float int_limit = 2147483648.f;
    if (previous == current || !(previous >= 0.f && previous < int_limit) ||
        !(current >= 0.f && current < int_limit)) return std::nullopt;
    return SubconditionEvent{uint8_t(previous > current ? 9 : 10), {}, int32_t(previous), int32_t(current)};
}

std::optional<SubconditionResult> check_subconditions(std::vector<Subcondition>& rows,
    const std::vector<SubconditionEvent>& events, bool group_enabled, uint32_t draw) {
    std::optional<SubconditionResult> result;
    for (auto& row : rows) {
        if (!row.active || (!group_enabled && !row.always)) continue;
        for (const auto& event : events) {
            if (event.type != row.type || float(draw) > row.chance || !row.remaining) continue;
            switch (event.type) {
                case 2: if (row.name != event.name) continue; break;
                case 0: case 3: case 4: case 8: case kNpcLandedFromFalling: break;
                case 9: {
                    const float squared = row.parameter * row.parameter;
                    if (!(squared >= 0 && squared < 2147483648.f)) continue;
                    const int32_t threshold = int32_t(squared);
                    if (event.info1 < threshold || event.info2 > threshold) continue;
                    break;
                }
                default: continue;
            }
            --row.remaining;
            result = SubconditionResult{row.slot, row.can_break, row.resume, event.type};
        }
    }
    return result;
}

int32_t health_threshold(Config package, int32_t max_health) {
    const int32_t absolute = package.integer("AbsoulteHealthValue");
    return absolute > 0 ? absolute : int32_t(float(package.integer("HealthPercent")) * 0.01f * float(max_health));
}

Id health_package(const Image& image, Id pawn, int32_t health, std::optional<int32_t> live_max) {
    if (health <= 0) return invalid_id;
    const auto& t = image.data();
    const auto& def = t.pawns[pawn];
    const Config archetype{image, t.records[def.record].fields};
    auto threshold = [&](Id id) {
        if (id >= t.packages.size()) return 0;
        return health_threshold({image, t.records[t.packages[id].record].fields}, live_max.value_or(archetype.integer("HealthMax")));
    };
    const Range list = def.health_packages;
    for (Id i = list.first; i < list.first + list.count; ++i) {
        const Id id = t.package_lists[i];
        const int32_t lower = i + 1 < list.first + list.count ? threshold(t.package_lists[i + 1]) : 0;
        if (health < threshold(id) && health >= lower) return id;
    }
    return invalid_id;
}

void modify_rotate_and_speed(Config action, float world_one_meter, uint8_t& override_flag,
                             Rot3& pawn_rotation_rate, GoToAgent* go_to) {
    constexpr int32_t class_default = 20000;
    const Config rotation = action.child("SetRotation");
    const Rot3 rate{rotation.integer("Pitch", class_default), rotation.integer("Yaw", class_default),
                    rotation.integer("Roll", class_default)};
    override_flag = 1;
    pawn_rotation_rate = rate;
    if (!go_to) return;
    go_to->speed = float(action.real("SetSpeed") * world_one_meter);
    // The retail cached-rate setter writes GoTo, then the pawn again.
    go_to->rotation_rate = rate;
    pawn_rotation_rate = rate;
}

void finish_package_movement(bool restore, bool fight_agent, const VariantMovement* variant,
                             uint8_t& override_flag, Rot3& pawn_rotation_rate, GoToAgent* go_to) {
    if (!restore || override_flag != 1) return;
    override_flag = 0;
    if (!fight_agent) return;
    const VariantMovement current = variant ? *variant : VariantMovement{};
    pawn_rotation_rate = current.rotation_rate;
    if (go_to) go_to->speed = current.speed;
}

bool cleanup_restores(CleanupPath path) {
    switch (path) {
        case CleanupPath::NormalFinish:
        case CleanupPath::TransferReceiver:
        case CleanupPath::Resume:
        case CleanupPath::EnteredHealth:
        case CleanupPath::EnteredStrikeback:
        case CleanupPath::EnteredShieldReaction:
        case CleanupPath::EnteredDeath:
        case CleanupPath::EnteredSubcondition:
        case CleanupPath::TargetDeadCancel:
            return true;
        case CleanupPath::TransferSender:
        case CleanupPath::AnimationStopped:
        case CleanupPath::DamageEnqueued:
        case CleanupPath::RejectedSubcondition:
            return false;
    }
    return false;
}

SavedMovement save_movement(Rot3 pawn_rotation_rate, const GoToAgent& go_to) {
    return {pawn_rotation_rate, go_to.speed};
}

void resume_movement(const SavedMovement& saved, Rot3& pawn_rotation_rate, GoToAgent& go_to) {
    pawn_rotation_rate = saved.pawn_rotation_rate;
    go_to.speed = saved.goto_speed;
}

}  // namespace amr::sphinx
