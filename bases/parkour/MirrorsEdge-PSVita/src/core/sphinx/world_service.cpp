#include "world_service.h"

#include <algorithm>
#include <cmath>
#ifdef AMR_FIGHT_DIAGNOSTICS
#include <chrono>
#include <cstdio>
#include <cstdlib>
#endif
#include <map>
#include <set>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/linker.h"
#include "core/level_collision.h"
#include "core/detmath.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/natives_kynapse.h"
#include "core/npc_notifies.h"
#include "core/nav/movement_port.h"
#include "core/player.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "core/streaming.h"
#include "core/ue_math.h"
#include "core/world.h"
#include "compiler.h"
#include "fight.h"
#include "motion.h"
#include "runner.h"

// Only log arguments belong here. In particular, enqueue messages before
// tracing their admission so diagnostics cannot change the simulation.
#ifdef AMR_FIGHT_DIAGNOSTICS
#define SPHINX_TRACE(entity, ...) (entity).trace_line(__VA_ARGS__)
#else
// Keep arguments type-checked without evaluating them.
#define SPHINX_TRACE(entity, ...) do { if constexpr (false) (entity).trace_line(__VA_ARGS__); } while (false)
#endif

namespace amr::sphinx {
namespace {

template<class T>
T load(const uint8_t* address) {
    T value;
    std::memcpy(&value, address, sizeof value);
    return value;
}

struct Reflected {
    const Struct* type = nullptr;
    uint8_t* data = nullptr;
    World* world = nullptr;
    Object* object = nullptr;

    explicit operator bool() const { return type && data; }
    Property* field(const char* key) const {
        if (!*this) return nullptr;
        return world ? world->prop_of(object, key) : type->find_prop(names().make(key));
    }

    template<class T>
    T get(const char* key, PropKind kind) const {
        const auto* p = field(key);
        return p && p->pk == kind && p->size() == sizeof(T) ? load<T>(data + p->offset) : T{};
    }

    template<class T>
    void set(const char* key, PropKind kind, T value) const {
        const auto* p = field(key);
        if (p && p->pk == kind && p->size() == sizeof(T)) std::memcpy(data + p->offset, &value, sizeof value);
    }

    void flag(const char* key, bool value) const {
        const auto* p = field(key);
        if (p && p->pk == PropKind::Bool) bool_set(p, data + p->offset, value);
    }

    Reflected child(const char* key) const {
        const auto* p = field(key);
        return p && p->pk == PropKind::Struct ? Reflected{prop_struct_type(p), data + p->offset} : Reflected{};
    }

    std::pair<ScriptArray, const Property*> array(const char* key) const {
        const auto* p = field(key);
        if (!p || p->pk != PropKind::Array) return {};
        return {load<ScriptArray>(data + p->offset), prop_inner(p)};
    }

    Reflected row(const char* key, int32_t index) const {
        const auto [items, inner] = array(key);
        if (!inner || inner->pk != PropKind::Struct || !items.data || index < 0 || index >= items.num)
            return {};
        return {prop_struct_type(inner), static_cast<uint8_t*>(items.data) + size_t(index) * prop_element_stride(inner)};
    }
};

Reflected view(Object* object, World* world = nullptr) {
    return object ? Reflected{object->cls, object->props, world, object} : Reflected{};
}
Vec3 convert(amr::Vec3 p) { return {p.x, p.y, p.z}; }

const char* condition_name(Selector selector) {
    switch (selector) {
        case Selector::LastSequenceHitPlayer: return "LastSequenceHitPlayer";
        case Selector::NoBlockToPlayer: return "NoBlockToPlayer";
        case Selector::DistPlayer: return "DistPlayer";
        case Selector::DistPlayerZ: return "DistPlayerZ";
        case Selector::AnglePlayer: return "AnglePlayer";
        case Selector::SelfHpAbsolute: return "SelfHpAbsolute";
        case Selector::SelfInPlayerCamaraView: return "SelfInPlayerCamaraView";
        case Selector::CheckCurrentConditionIndex: return "CheckCurrentConditionIndex";
        case Selector::CheckComponentAttach: return "CheckComponentAttach";
        case Selector::NumberOfTeammatesAttacking: return "NumberOfTeammatesAttacking";
        case Selector::TriggerCountZero: return "TriggerCountZero";
        case Selector::CheckNPCAttachedActorAlive: return "CheckNPCAttachedActorAlive";
        case Selector::CheckAliceAtNPCLeftOrRight: return "CheckAliceAtNPCLeftOrRight";
        case Selector::CheckGDGlobeValue: return "CheckGD_GlobeValue";
    }
    return "UnknownCondition";
}

using Phase = FightPhase;
}  // namespace

struct WorldService::Impl {
    struct Entity;
    struct Team {
        Object* owner;
        Object* target = nullptr;
        bool active = false;
        bool shuffle_enabled = false;
        float shuffle_remaining = 0, shuffle_delay = 0;
        uint32_t shuffle_rng;
        std::vector<Entity*> rosters[2];
        std::vector<Team*> linked;
    };

    struct Entity final : QueryPort, AnimationPort, MovementPort {
        Impl& service;
        Object* pawn;
        Object* archetype;
        Object* source_handle;
        Object* live_handle;
        Object* controller = nullptr;
        Object* team = nullptr;
        Team* roster = nullptr;
        size_t team_slot = 0;
        Object* target = nullptr;
        uint64_t target_generation = 0;
        std::shared_ptr<const Image> image;
        Id pawn_id;
        Handle handle;
        std::unique_ptr<Brain> brain;
        KynapseBrain initial_brain;
        FightConfig fight;
        std::weak_ptr<const nav::Level> nav_level;
        nav::MovementPort walking;
        ApproachRequest approach{};
        amr::Vec3 approach_goal{};
        ApproachTiming approach_timing;
        bool moving = false;
        int group = -1;
        Phase phase = Phase::Admission;
        bool accept_strikeback = true;
        bool accept_shield_react = true;
        Phase return_phase = Phase::Idle;
        bool no_death_package = false;
        Id health_reaction = invalid_id;
        float fight_time = 0, last_attack = 0, last_taunt = 0, last_bik = 0;
        std::set<Id> announced;  // event packages with the attack-process bit
        GoToAgent go_to;
        uint8_t movement_override = 0;  // executor +0xEC
        struct SavedFightContext {
            SavedMovement movement;
            Phase phase;
        };
        std::vector<SavedFightContext> saved_contexts;
        std::optional<float> previous_horizontal_distance;
        bool configured = false;
        bool added = false;
        int32_t warning_index = -1;
        MiscEventLane events;
        MessageLane messages;
        ComboState combo;  // strikeback combat info
        std::string_view last_node = "-";
        Id last_node_asset = invalid_id;
        uint32_t last_node_slot = 0;
#ifdef AMR_FIGHT_DIAGNOSTICS
        double pawn_physics_ms = 0;
#endif
        const char* missing_condition = nullptr;
        uint8_t missing_selector = 0;
        std::optional<ActionToken> animation_token;
        Object* animation_node = nullptr;
        Object* animation_slot = nullptr;
        float animation_blend_out = 0;
        Name animation_name;
        float timed_animation = 0;
        Rot3 saved_rotation_rate{};
        Rot3 attachment_rotation_rate{};
        bool attachment_active = false;
        int32_t globe[16]{};
        struct ParticleBinding {
            Object* component = nullptr;
            Object* mesh = nullptr;
            Name socket, bone;
        };
        std::map<Id, ParticleBinding> particles;

        Entity(Impl& service, Object* pawn, Object* archetype, Object* source_handle, Object* live_handle,
               std::shared_ptr<const Image> image, Id pawn_id, Handle handle)
            : service(service), pawn(pawn), archetype(archetype), source_handle(source_handle), live_handle(live_handle),
              image(std::move(image)), pawn_id(pawn_id), handle(handle),
              brain(Brain::create(this->image, pawn_id, handle,
                  {uint32_t(handle.slot * 747796405u + handle.generation)})),
              fight(read_fight_config(find_fight_config(*this->image, pawn_id), pawn_def().packages)),
              messages(handle) {
            if (brain && has_outer_health_receiver()) brain->configure_variant_count(int32_t(fight.variants.size()));
        }

        World& world() const { return service.world; }
        AnimTreeRuntime* animtree() const {
            return animtree_runtime(world(), view(pawn, &world()).get<Object*>("Mesh", PropKind::Component));
        }
        const PawnDef& pawn_def() const { return image->data().pawns[pawn_id]; }
        Config config() const { return {*image, image->data().records[pawn_def().record].fields}; }

        template<class... Args>
        void trace_line(const char* fmt, Args... args) const {
#ifdef AMR_FIGHT_DIAGNOSTICS
            if (!service.trace) return;
            std::fprintf(stderr, "SPHINX f%d npc=%u ", world().frame(), handle.slot);
            if constexpr (sizeof...(args) > 0) std::fprintf(stderr, fmt, args...);
            else std::fputs(fmt, stderr);
            std::fputc('\n', stderr);
#endif
        }

        void fail(std::string error) {
            if (service.failure.empty()) service.failure = std::move(error);
            SPHINX_TRACE(*this, "FAIL %s", service.failure.c_str());
        }

        void cache_controller() {
            if (!added) return;
            Object* next = world().get_object(pawn, "Controller");
            if (!world().is_live(next) || !next->is_a(service.controller_class) ||
                world().get_object(next, "Pawn") != pawn) next = nullptr;
            if (next == controller) return;
            if (controller) kynapse_clear_entity(controller);
            controller = next;
            if (controller) {
                KynapseEntity created;
                created.has_brain = bool(brain);
                created.brain = initial_brain;
                created.pawn = pawn;
                created.brain.active = configured;
                created.brain.enemy = target;
                kynapse_cache_entity(controller, created);
                SPHINX_TRACE(*this, "entity callback controller=%s", controller->path().c_str());
            }
        }

        // A new fight target, mirrored into the cached brain's enemy slot.
        void set_target(Object* next) {
            target = next;
            ++target_generation;
            if (auto* entity = controller ? kynapse_entity(controller) : nullptr) entity->brain.enemy = target;
        }

        void retire() {
            if (controller) kynapse_clear_entity(controller);
            if (brain) brain->retire();
            set_pawn_kynapse_rotation(pawn, false);
            leave_roster();
            world().set_bool(live_handle, "creationDone", false);
            world().set_bool(live_handle, "entityAddedToWorld", false);
        }

        void sample_position() const {
            const auto location = world().get_vec(pawn, "Location");
            const auto current = brain->location();
            const auto package = package_name(current.package);
            SPHINX_TRACE(*this, "tick pkg=%.*s cursor=%lld node=%.*s phase=%d status=%d variant=%d draws=%llu hidden=%d phys=%u xyz=%.6f,%.6f,%.6f",
                int(package.size()), package.data(), static_cast<long long>(current.cursor), int(last_node.size()), last_node.data(),
                int(phase), int(brain->status()), brain->variant(), static_cast<unsigned long long>(brain->rng_draws()),
                world().get_bool(pawn, "bHidden"), unsigned(world().get_byte(pawn, "Physics")), location.x, location.y, location.z);
        }

        std::string_view package_name(Id id) const {
            return id < image->data().packages.size() ? image->text(image->data().packages[id].name) : "-";
        }

        Id death_package() {
            auto& w = world();
            const auto generic = named_package(*image, pawn_def().packages, "Death");
            if (generic != invalid_id ||
                !pawn->is_a(world().linker().find_class("AliceGame.AliceGameDoomGrubPawn"))) return generic;
            // NotifyDied has already published the DamageType CDO's weapon
            // identity. Both strengths choose the same tag for each Grub lane.
            const auto weapon = view(pawn, &w).get<uint8_t>("DiedByWeaponIndectify", PropKind::Byte);
            const auto* field = pawn->cls->find_prop(names().make("DiedByWeaponIndectify"));
            const auto* values = field && field->ref && field->ref->kind == ObjKind::Enum
                ? static_cast<const Enum*>(field->ref) : nullptr;
            if (!values || weapon >= values->values.size()) return invalid_id;
            const auto name = names().str(values->values[weapon]);
            const char* property = nullptr;
            if (name == "DTWI_AliceWeaponVB" || name == "DTWI_AliceWeaponHH")
                property = "DeathByLightMeleePackage";
            if (name == "DTWI_AliceWeaponES" || name == "DTWI_AliceWeaponTC")
                property = "DeathByLightRangePackage";
            if (!property) return invalid_id;
            return named_package(*image, pawn_def().packages, config().text(property));
        }

        bool enter(Id id) {
            close_package();
            if (!brain->start(id)) {
                fail("unresolved fight event package");
                return false;
            }
            saved_contexts.clear();
            return true;
        }

        void leave_roster() {
            if (!roster || group < 0) return;
            auto& members = roster->rosters[group];
            members.erase(std::remove(members.begin(), members.end(), this), members.end());
            for (size_t i = 0; i < members.size(); ++i) members[i]->team_slot = i;
            roster->active = !roster->rosters[0].empty() || !roster->rosters[1].empty();
            roster = nullptr;
            group = -1;
        }

        bool admit() {
            roster = &service.team_for(team, fight.shuffle_delay);
            roster->active = true;
            roster->target = target;
            const int32_t occupied[2]{int32_t(roster->rosters[0].size()), int32_t(roster->rosters[1].size())};
            group = initial_group(fight.near_first, occupied, fight.capacity);
            auto& members = roster->rosters[group];
            team_slot = members.size();
            members.push_back(this);
            variant_changed(handle, 0, 0, true);
            const auto delay = fight.variants.empty() ? std::nullopt : std::optional<float>(fight.variants[0].delay[group]);
            const auto modulus = seed_modulus(world().get_byte(team, "TeamType"), delay);
            if (modulus) {
                const auto raw = brain->random();
                fight_time = seeded_elapsed(raw, *modulus, bool(delay));
                SPHINX_TRACE(*this, "rng admission raw=%u modulus=%u elapsed=%.6f", raw, *modulus, fight_time);
            }
            auto tag = config().text("WarningPackagePrimary");
            const auto alternatives = config().array("WarningPackageAlternateArray");
            if (warning_index >= 0 && uint32_t(warning_index) < alternatives.count)
                tag = image->text(image->data().values[alternatives.first + warning_index].data);
            const Id warning = named_package(*image, pawn_def().packages, tag);
            SPHINX_TRACE(*this, "admission group=%s counts=%d,%d warning=%.*s", group ? "far" : "near",
                  occupied[0], occupied[1], int(tag.size()), tag.data());
            if (warning == invalid_id) phase = Phase::Idle;
            else if (enter(warning)) phase = Phase::Warning;
            return true;
        }

        uint32_t draw(const char* site, uint32_t bound) {
            const auto raw = brain->random();
            SPHINX_TRACE(*this, "rng %s raw=%u draw=%u", site, raw, raw % bound);
            return raw % bound;
        }

        bool subcondition_inputs() {
            if (phase == Phase::Admission || phase == Phase::Warning) return false;
            const auto& variant = fight.variants[brain->variant()];
            auto& rows = fight.subconditions[brain->variant()];
            const auto sub = check_subconditions(rows, events.events(),
                                                variant.check_subconditions[group], draw("subcondition", 100));
            if (!retail_extent_enabled()) events.clear();
            if (!sub) return false;

            const auto package = brain->location().package;
            const bool health_break = phase == Phase::Health && package < image->data().packages.size() &&
                Config{*image, image->data().records[image->data().packages[package].record].fields}.
                    integer("CanBreakBySubCondition");
            const bool accepted = retail_extent_enabled()
                ? subcondition_can_interrupt(phase, sub->can_break, health_break)
                : phase == Phase::Idle || health_break || (phase == Phase::Attack && sub->can_break);
            SPHINX_TRACE(*this, "subcondition type=%u result=256 slot=%d phase=%d accepted=%d cursor=%lld", unsigned(sub->accepted_type),
                  sub->slot, int(phase), accepted, static_cast<long long>(brain->location().cursor));
#ifdef AMR_FIGHT_DIAGNOSTICS
            if (service.trace)
                for (const auto& row : rows)
                    SPHINX_TRACE(*this, "subcondition row type=%u live_limit=%lld", unsigned(row.type), static_cast<long long>(row.remaining));
#endif

            if (accepted && sub->slot >= 0 && size_t(sub->slot) < fight.misc.size()) {
                close_package();
                const bool resume = sub->resume && phase != Phase::Idle &&
                    brain->status() != Status::Idle && brain->status() != Status::Complete;
                if (brain->interrupt(fight.misc[sub->slot], resume)) {
                    sync_saved_contexts();
                    leave_strikeback();
                    cleanup(CleanupPath::EnteredSubcondition);
                    phase = Phase::Subcondition;
                } else fail("unresolved subcondition package");
            }
            return true;
        }

        void attack_input(const Inputs& in, float dt) {
            if (phase == Phase::Admission || phase == Phase::Warning || phase == Phase::Dead) return;
            // A cooked death event can leave a body alive in the world
            // without a named Death package. It is not a new attacker.
            if (retail_extent_enabled() && in.health <= 0) return;
            const auto& variant = fight.variants[brain->variant()];
            const bool blocked = brain->status() == Status::Blocked;
            if (blocked || phase != Phase::Idle) {
                fight_time += dt;
                return;
            }
            const bool default_melee = group && variant.far_default_melee;
            const int dispatch_group = default_melee ? 0 : group;
            int32_t pick;
            if (default_melee) {
                if (!advance_attack_timer(fight_time, dt, last_attack, variant.delay[group])) return;
                pick = variant.far_default_slot;
                last_attack = fight_time;
            } else {
                const auto attempt = ordinary_attempt(fight_time, dt, last_attack, variant.delay[group],
                    variant.weights[group], [&] { return draw("attack", 100); });
                if (!attempt) return;
                pick = *attempt;
            }
            const float dx = in.player_position->x - in.pawn_position.x;
            const float dy = in.player_position->y - in.pawn_position.y;
            const bool in_range = group || dx * dx + dy * dy <= fight.near_limit_squared;
            const int slot = admit_attack(pick, false, in_range);
            const auto& table = fight.attacks[dispatch_group];
            if (slot < 0) {
                SPHINX_TRACE(*this, "attack rejected pick=%d in_range=%d phase=%d", pick, in_range, int(phase));
                return;
            }
            // Preserve the consumed timer/RNG and never select a fallback slot
            // for a scripted retail encounter with no authored package here.
            if (table.empty()) return;
            if (size_t(slot) >= table.size() || table[slot] == invalid_id) {
                if (retail_extent_enabled()) {
                    SPHINX_TRACE(*this, "attack skipped: unresolved dispatch group=%d slot=%d rows=%zu",
                                 dispatch_group, slot, table.size());
                } else {
                    fail("attack dispatch index out of range on " + pawn->cls->path() +
                         " group=" + std::to_string(dispatch_group) + " slot=" + std::to_string(slot) +
                         " size=" + std::to_string(table.size()));
                }
                return;
            }
            const auto name = package_name(table[slot]);
            SPHINX_TRACE(*this, "attack group=%s slot=%d package=%.*s", group ? "far" : "near", slot, int(name.size()), name.data());
            if (enter(table[slot])) phase = Phase::Attack;
        }

        // One positive pre-hit repetition against this pawn (retail
        // 0x822A45F8): the fight agent's current condition row decides.
        void pre_attack_hit(int32_t weapon, bool shield, int32_t shield_index, Object* attacker_target, float now) {
            if (brain->variant() < 0 || size_t(brain->variant()) >= fight.variants.size()) return;
            const auto& rows = fight.variants[brain->variant()].strikebacks;
            const bool queued = strikeback_hit(rows, combo, weapon, shield, shield_index,
                uint64_t(reinterpret_cast<uintptr_t>(attacker_target)), now, [&] { return draw("strikeback", 100); });
            SPHINX_TRACE(*this, "pre-hit weapon=%d shield=%d count=%d latch=%d", weapon, shield, combo.count, combo.latch);
            if (queued) {
                const bool accepted = messages.post_strikeback(weapon, shield);
                SPHINX_TRACE(*this, "strikeback enqueue accepted=%d", accepted);
            }
        }

        // Brain message 16 (retail 0x8229BFB8): the same weapon and shield
        // pair in the current condition gives the package; FightStrikBack
        // Enter runs the action-27 restore and Execute starts the package.
        void strikeback(int32_t weapon, bool shield) {
            if (!accept_strikeback ||
                (phase == Phase::Strikeback && !fight_strikeback_accepts(int32_t(MessageKind::Strikeback)))) {
                SPHINX_TRACE(*this, "strikeback message disabled in FightStrikBack");
                return;
            }
            const StrikebackRow* row = brain->variant() >= 0 && size_t(brain->variant()) < fight.variants.size()
                ? find_strikeback(fight.variants[brain->variant()].strikebacks, weapon, shield) : nullptr;
            if (!row || row->package == invalid_id) {
                SPHINX_TRACE(*this, "strikeback message without a package weapon=%d shield=%d", weapon, shield);
                return;
            }
            close_package();
            if (!brain->interrupt(row->package, false)) {
                fail("unresolved strikeback package");
                return;
            }
            sync_saved_contexts();
            cleanup(CleanupPath::EnteredStrikeback);
            phase = Phase::Strikeback;
            const auto name = package_name(row->package);
            SPHINX_TRACE(*this, "strikeback package=%.*s", int(name.size()), name.data());
        }

        void shield_react(int32_t index, bool may_break_strikeback) {
            // The documented message 17 lane is the StrikeBack receiver.
            if (!accept_shield_react || phase != Phase::Strikeback ||
                !may_break_strikeback || index < 0 || uint32_t(index) >= pawn_def().packages.count) return;
            close_package();
            if (!brain->interrupt(image->data().package_lists[pawn_def().packages.first + uint32_t(index)], false)) {
                fail("unresolved shield reaction package");
                return;
            }
            leave_strikeback();
            sync_saved_contexts();
            cleanup(CleanupPath::EnteredShieldReaction);
            phase = Phase::ShieldReaction;
        }

        bool has_outer_health_receiver() const {
            const auto family = image->text(pawn_def().family);
            return family == "AliceGameMadcapPawn" || family == "AliceGameEyePotPawn";
        }

        Id health_reaction_at(int32_t hp) const {
            const auto max = has_outer_health_receiver()
                ? std::optional<int32_t>{view(pawn).get<int32_t>("HealthMax", PropKind::Int)} : std::nullopt;
            return health_package(*image, pawn_id, hp, max);
        }

        bool damage(const DamageMessage& message) override {
            const bool outer = has_outer_health_receiver();
            // Warning/admission precede the outer Fight receiver. The nested
            // FightStrikBack and HealthEvent receivers still sit inside Fight.
            if (outer && (phase == Phase::Admission || phase == Phase::Warning || phase == Phase::Death)) return true;
            const auto hp = view(pawn, &world()).get<int32_t>("Health", PropKind::Int);
            const auto status = brain->status();
            const bool running = outer ? status == Status::Running || status == Status::Blocked || status == Status::Transfer
                                       : phase != Phase::Idle;
            const auto change = health_event_switch(hp, message.amount, running,
                [&](int32_t health) { return health_reaction_at(health); },
                [&](Id package) {
                    return Config{*image, image->data().records[image->data().packages[package].record].fields}.
                        integer("ShouldReturnOriginalPackage") != 0;
                });
            SPHINX_TRACE(*this, "damage amount=%d strength=%u class=%.*s health=%d reaction=%d", message.amount,
                  unsigned(message.strength), int(message.damage_class.size()), message.damage_class.data(), hp,
                  change.change);
            if (change.change) {
                if (outer && phase == Phase::Health) {
                    if (!brain->save_health_continuation(change.save)) return false;
                    sync_saved_contexts();
                    return true;
                }
                close_package();
                if (!brain->interrupt(change.after, change.save)) return false;
                sync_saved_contexts();
                cleanup(CleanupPath::EnteredHealth);
                leave_strikeback();
                phase = Phase::Health;
                health_reaction = change.after;
            }
            return true;
        }

        void trace_failure() {
            if (brain->status() != Status::Failed) return;
            std::string error = std::string(package_name(brain->location().package)) + "/" + std::string(last_node);
            if (missing_condition) error += std::string("/") + missing_condition + " (" + std::to_string(missing_selector) + ")";
            error += " runner failure " + std::to_string(int(brain->failure()));
            if (last_node_asset < image->data().assets.size()) {
                const auto& asset = image->data().assets[last_node_asset];
                error += " at " + std::string(image->text(asset.package)) + ":" +
                    std::to_string(asset.export_number) + " slot " + std::to_string(last_node_slot);
            }
            fail(std::move(error));
        }

        // SequencePackageFinshed on a normal finish, restore true.
        // SequencePackageFinshed's movement part on `path`. The DoomGeneral
        // entity always owns its fight agent.
        void cleanup(CleanupPath path) {
            if (!cleanup_restores(path) || movement_override != 1) return;
            const int32_t index = brain->variant();
            std::optional<VariantMovement> variant;
            if (index >= 0 && size_t(index) < fight.variants.size())
                variant = VariantMovement{fight.variants[index].turn_rate, fight.variants[index].speed * service.scale};
            Rot3 rate = world().get_rot(pawn, "RotationRate");
            finish_package_movement(true, true, variant ? &*variant : nullptr, movement_override, rate, &go_to);
            world().set_rot(pawn, "RotationRate", rate);
            SPHINX_TRACE(*this, "package cleanup path=%d restore rate=%d,%d,%d goto_speed=%.3f", int(path), rate.pitch, rate.yaw,
                  rate.roll, go_to.speed);
        }

        // FightStrikBack Exit: leaving the state drops the combo count and the
        // strikeback latch.
        void leave_strikeback() {
            if (phase != Phase::Strikeback) return;
            strikeback_exit(combo);
            SPHINX_TRACE(*this, "strikeback exit");
        }

        void sync_saved_contexts() {
            while (saved_contexts.size() > brain->saved_contexts()) saved_contexts.pop_back();
            while (saved_contexts.size() < brain->saved_contexts())
                saved_contexts.push_back({save_movement(world().get_rot(pawn, "RotationRate"), go_to), phase});
        }

        void settle_complete() {
            if (brain->status() != Status::Complete) return;
            close_package();
            cleanup(CleanupPath::NormalFinish);
            sync_saved_contexts();
            const auto saved = saved_contexts.empty()
                ? std::optional<SavedFightContext>{} : std::optional<SavedFightContext>{saved_contexts.back()};
            if (brain->resume_saved()) {
                cleanup(CleanupPath::Resume);
                if (saved) {
                    Rot3 rate = world().get_rot(pawn, "RotationRate");
                    resume_movement(saved->movement, rate, go_to);
                    world().set_rot(pawn, "RotationRate", rate);
                    phase = saved->phase;
                }
                sync_saved_contexts();
            } else if (phase != Phase::Dead) {
                leave_strikeback();
                phase = Phase::Idle;
            }
        }

        // The general sequence cleanup clears the leaving package's
        // attack-process bit.
        void close_package() { announced.erase(brain->location().package); }

        // A member counts while its brain runs an active package whose
        // attack-process bit is set.
        bool announced_now() const {
            const Status status = brain->status();
            const bool running = status == Status::Running || status == Status::Blocked || status == Status::Boundary;
            return running && announced.count(brain->location().package);
        }

        void cancel_fight() {
            brain->cancel(true);
            saved_contexts.clear();
            leave_roster();
            announced.clear();
            leave_strikeback();
            phase = Phase::Admission;
            accept_strikeback = accept_shield_react = true;
            return_phase = Phase::Idle;
            previous_horizontal_distance.reset();
            health_reaction = invalid_id;
            events.clear();
            messages.drain([](const PendingMessage&) {});
            fight_time = last_attack = last_taunt = last_bik = 0;
            world().set_bool(pawn, "bDesiredRotationSet", false);
        }

        void invalidate_references(const ObjectSet& removed) {
            auto* player = world().local_player();
            const bool lost_target = removed.count(target) ||
                (target && player && removed.count(player->controller()));
            const bool lost_team = removed.count(team);
            const bool lost_controller = removed.count(controller);
            auto* mesh = view(pawn, &world()).get<Object*>("Mesh", PropKind::Component);
            const bool lost_animation = removed.count(animation_node) || removed.count(animation_slot) ||
                (animation_token && (removed.count(mesh) ||
                    removed.count(world().get_object(mesh, "AnimTreeTemplate"))));
            if (lost_target) {
                if (player && world().get_object(player->controller(), "Pawn") == target)
                    world().set_object(player->controller(), "Pawn", nullptr);
                set_target(nullptr);
            }
            if (lost_team || lost_target || lost_controller || lost_animation) cancel_fight();
            if (lost_target) cleanup(CleanupPath::TargetDeadCancel);
            if (lost_team) {
                team = nullptr;
                world().set_object(pawn, "MyTeam", nullptr);
            }
            if (lost_controller) {
                kynapse_clear_entity(controller);
                controller = nullptr;
                world().set_object(pawn, "Controller", nullptr);
            }
            for (auto it = particles.begin(); it != particles.end(); ) {
                if (removed.count(it->second.component)) {
                    it = particles.erase(it);
                } else {
                    if (removed.count(it->second.mesh)) {
                        it->second.mesh = nullptr;
                        world().set_bool(it->second.component, "bAttached", false);
                    }
                    ++it;
                }
            }
        }

        void enqueue_misc(SubconditionEvent event) {
            const bool accepted = events.enqueue(event);
            SPHINX_TRACE(*this, "event enqueue type=%u info=%d,%d accepted=%d", unsigned(event.type),
                  event.info1, event.info2, accepted);
        }

        Object* collision_player() {
            size_t next = 0;
            const auto* cls = world().linker().find_class("Engine.PlayerController");
            if (!cls) return nullptr;
            while (auto* pc = world().next_actor_of_class(cls, &next)) {
                if (!world().is_live(pc)) continue;
                auto* player_pawn = world().get_object(pc, "Pawn");
                if (world().is_live(player_pawn) && world().get_object(player_pawn, "Controller") == pc)
                    return player_pawn;
            }
            return nullptr;
        }

        void common_info(const Inputs& in) {
            const auto& rows = fight.subconditions[brain->variant()];
            const bool samples_contact = std::any_of(rows.begin(), rows.end(), [](const Subcondition& row) {
                return row.type == 8 || row.type == 9;
            });
            if (!samples_contact || phase == Phase::Dead) return;
            const float distance = common_horizontal_distance_squared(in.pawn_position, *in.player_position);
            const auto previous = previous_horizontal_distance;
            previous_horizontal_distance = distance;

            // Common info uses actor boxes. It is independent of the two actors'
            // collision participation and the presence of a Kismet listener.
            auto* player_pawn = collision_player();
            if (player_pawn && shapes_overlap(actor_shape(world(), pawn), actor_shape(world(), player_pawn))) {
                world().event_parms(controller, "ActiveAIEventTrigger", [](Function* fn, uint8_t* parms) {
                    if (const auto* type = fn->find_prop(names().make("Type")); type && type->pk == PropKind::Byte)
                        parms[type->offset] = 2;
                });
                SPHINX_TRACE(*this, "ordinary collision message 7 accepted=%d", messages.post_player_collision());
            }
            if (previous)
                if (auto event = common_horizontal_event(*previous, distance)) enqueue_misc(std::move(*event));
        }

        void step(float dt) {
            auto* state = kynapse_controller_brain(world(), controller);
            if (!added || !configured || !state || !state->active || state->state == 1 || state->state == 6 ||
                !world().get_bool(pawn, "bIsFighting") || world().get_bool(pawn, "bIsSleeping") || !world().is_live(team))
                return;
            if (phase == Phase::Dead && pawn->is_a(service.bolterfly_class) &&
                (no_death_package || brain->status() == Status::Complete)) {
                const bool was_hidden = world().get_bool(pawn, "bHidden");
                const bool notify = npc_prepare_fight_dead_notification(world(), pawn);
                SPHINX_TRACE(*this, "FightDead cursor=%lld runner=0 hidden=%d->1 can_lock=%d locked=%d notify=%d",
                    static_cast<long long>(brain->location().cursor), was_hidden,
                    world().get_bool(pawn, "bCanBeLockedOn"), world().get_bool(pawn, "bLockedOn"), notify);
                if (notify) {
                    world().event(pawn, "SphinxNotifyDestory");
                    state->state = 6;
                }
                return;
            }
            auto* player = world().local_player();
            auto* next_target = player ? world().get_object(player->controller(), "Pawn") : nullptr;
            if (target != next_target) {
                if (target) {
                    cancel_fight();
                    cleanup(CleanupPath::TargetDeadCancel);
                }
                set_target(next_target);
            }
            if (!world().is_live(target)) return;
            if (phase == Phase::Admission && !admit()) return;
            if (roster) roster->target = target;
            if (animation_token && !animation_node) {
                timed_animation -= dt;
                if (timed_animation <= 0) brain->deliver_anim_end(*animation_token, AnimationEnd::Completed);
            }
            const Inputs in{{target->id, target_generation}, convert(world().get_vec(pawn, "Location")),
                            convert(world().get_vec(target, "Location")), world().get_rot(pawn, "Rotation").yaw,
                            view(pawn, &world()).get<int32_t>("Health", PropKind::Int), service.scale};
            if (brain->status() == Status::Transfer) {
                // The sender kept the override (cleanup false); the receiving
                // jump-state Enter runs the forced cleanup first.
                sync_saved_contexts();
                close_package();
                cleanup(CleanupPath::TransferReceiver);
                // In the compatibility executor, a package transfer stays
                // inside its outer phase (e.g. EyePot's warning sequence).
                if (brain->enter_transfer() && retail_extent_enabled()) phase = Phase::Transferred;
            }
            settle_complete();
            bool skip_health_exec = false;
            if (phase == Phase::Health) {
                const Id reaction = health_reaction_at(in.health);
                // No eligible HealthEvent package suppresses only its
                // executor. Inputs and the pending death message still run.
                skip_health_exec = reaction == invalid_id && has_outer_health_receiver();
                if (!skip_health_exec && reaction != health_reaction) {
                    health_reaction = reaction;
                    if (reaction == invalid_id) {
                        close_package();
                        brain->cancel();
                        phase = Phase::Idle;
                    } else if (has_outer_health_receiver()) {
                        if (!brain->refresh_health_package(reaction)) return;
                    } else if (!enter(reaction)) {
                        return;
                    } else {
                        sync_saved_contexts();
                        cleanup(CleanupPath::EnteredHealth);
                    }
                }
            }

            if (brain->variant() < 0 || size_t(brain->variant()) >= fight.variants.size()) {
                fail("fight variant index out of range");
                return;
            }
            Ports ports{*this, this, this};

            if (retail_extent_enabled() && !fight.subconditions[brain->variant()].empty()) {
                // Poll the old action before the fight input. Its next cursor
                // belongs to Think and can be superseded by a new package.
                brain->poll_action(dt, in, ports);
                common_info(in);
                if (!subcondition_inputs()) attack_input(in, dt);
                if (service.failure.empty()) brain->execute_actions(in, ports);
                trace_failure();
            } else {
                // Existing ordinary attack timing for variants without any
                // authored subcondition rows.
                const bool continuing = phase != Phase::Idle;
                if (continuing && !skip_health_exec) brain->step(dt, in, ports);
                trace_failure();
                if (service.failure.empty()) {
                    settle_complete();
                    if (!subcondition_inputs()) attack_input(in, dt);
                    if (!continuing && service.failure.empty()) brain->step(dt, in, ports);
                    trace_failure();
                }
            }

            const auto receive = [&](const PendingMessage& event) {
                if (!service.failure.empty()) return;
                if (event.kind == MessageKind::Death) {
                    if (!(event.recipient == handle)) return;
                    SPHINX_TRACE(*this, "death notify source=%u", event.auxiliary_source.slot);
                    const Id death = death_package();
                    if (death != invalid_id) close_package();
                    if (death != invalid_id && brain->interrupt(death, false)) {
                        // FightDead Enter restores before the Death package.
                        leave_strikeback();
                        sync_saved_contexts();
                        cleanup(CleanupPath::EnteredDeath);
                        if (pawn->is_a(service.bolterfly_class)) phase = Phase::Dead;
                        else if (has_outer_health_receiver()) phase = Phase::Death;
                    } else if (death == invalid_id && pawn->is_a(service.bolterfly_class)) {
                        // Missing named data is not the no-package selection.
                        const auto none = [&](const char* field) {
                            return world().get_name(pawn, field).none();
                        };
                        no_death_package = none("DeathByLightMeleePackage") && none("DeathByHeavyMeleePackage") &&
                                           none("DeathByLightRangePackage") && none("DeathByHeavyRangePackage");
                        if (no_death_package) {
                            close_package();
                            cleanup(CleanupPath::EnteredDeath);
                            phase = Phase::Dead;
                        }
                    }
                    return;
                }
                if (event.kind == MessageKind::PlayerCollision) {
                    // This runtime's common-info pass is already in outer Fight.
                    // Ordinary message 7 does not replace the inner package there.
                    SPHINX_TRACE(*this, "ordinary collision received in outer Fight");
                    return;
                }
                if (event.kind == MessageKind::Strikeback) {
                    strikeback(event.weapon, event.shield);
                    return;
                }
                if (event.kind == MessageKind::ShieldReact) {
                    if (event.recipient == handle)
                        shield_react(event.package_index, event.may_break_strikeback);
                    return;
                }
                if (event.kind != MessageKind::Damage) {
                    SPHINX_TRACE(*this, "movement message=%d", event.kind == MessageKind::Arrival ? 2 : 3);
                    return;
                }
                const auto& damage = event.damage;
                brain->deliver_damage({event.recipient, {}, damage.amount, {}, {}, damage.damage_class,
                                       damage.strength}, ports);
                trace_failure();
            };
            if (retail_extent_enabled()) dispatch_blackboard(events, messages, receive);
            else messages.drain(receive);
            if (animation_node && !world().get_bool(animation_node, "bPlaying"))
                brain->deliver_anim_end(*animation_token, AnimationEnd::Interrupted);
        }

        void visit(Handle, Id package, uint32_t slot) override {
            const auto& t = image->data();
            const auto& action = t.actions[t.slots[t.packages[package].slots.first + slot]];
            last_node = image->text(t.records[action.record].type);
            last_node_asset = t.records[action.record].asset;
            last_node_slot = slot;
            const auto tag = package_name(package);
            SPHINX_TRACE(*this, "visit package=%.*s cursor=%u node=%.*s", int(tag.size()), tag.data(), slot, int(last_node.size()), last_node.data());
        }

        void condition_result(Handle, const Condition& row, std::optional<int32_t> result) override {
            auto name = condition_name(row.selector);
            if (!result) {
                missing_condition = name;
                missing_selector = uint8_t(row.selector);
            }
            SPHINX_TRACE(*this, "condition %s extra=%d comparison=%u expected=%d result=%d valid=%d",
                name, row.extra, unsigned(row.comparison), row.value, result.value_or(0), bool(result));
        }

        void random_jump(Handle, uint32_t raw, uint32_t count) override {
            SPHINX_TRACE(*this, "rng random_jump raw=%u draw=%u", raw, raw % count);
        }

        std::optional<int32_t> condition(Handle, const Inputs& in, const Condition& row) override {
            switch (row.selector) {
                case Selector::NoBlockToPlayer: {
                    if (!in.player_position) return std::nullopt;
                    if (row.extra != 0 && row.extra != 1) return 1;
                    const float radius = 0.9f * actor_shape(world(), target).half_extent.x;
                    const auto from = world().get_vec(pawn, "Location");
                    const auto to = world().get_vec(target, "Location");
                    const amr::Vec3 start{from.x, from.y, from.z + world().get_float(pawn, "EyeHeight")};
                    const amr::Vec3 extent{radius, radius, 0};
                    CollisionHit actors;
                    if (actor_trace(world(), pawn, start, to, extent, true, &actors) && actors.actor != target) return 0;
                    SweepHit geometry;
                    auto* collision = collision_world();
                    const auto filter = blocking_volume_trace_filter(pawn);
                    LineTraceQuery query;
                    query.filter = &filter;
                    return !collision || !collision->line_trace(start, to, extent, &geometry, nullptr, -2.f, true,
                                                                SweepContact::Any, filter ? &query : nullptr) ||
                           geometry.actor == target || (actors.hit && actors.actor == target && actors.time <= geometry.time);
                }
                case Selector::SelfInPlayerCamaraView: {
                    PlayerCameraPOV pov;
                    const bool camera_valid = world().local_player()->camera_pov(&pov);
                    SPHINX_TRACE(*this, "camera valid=%d yaw=%d pitch=%d fov=%.3f xyz=%.3f,%.3f,%.3f", camera_valid,
                          pov.rotation.yaw, pov.rotation.pitch, pov.fov, pov.location.x, pov.location.y, pov.location.z);
                    if (!camera_valid) return 0;
                    float forward[3];
                    rot_to_vector(pov.rotation.pitch, pov.rotation.yaw, forward);
                    const float dx = in.pawn_position.x - pov.location.x;
                    const float dy = in.pawn_position.y - pov.location.y;
                    const float dz = in.pawn_position.z - pov.location.z;
                    const float depth = forward[0] * dx + forward[1] * dy + forward[2] * dz;
                    const float half_angle = pov.fov * 0.00872664626f;
                    const float cosine = detmath::cos(half_angle);
                    return depth > 0 && depth * depth >= (dx * dx + dy * dy + dz * dz) * cosine * cosine;
                }
                case Selector::NumberOfTeammatesAttacking: {
                    if (!roster) return 0;
                    int32_t count = service.attacking(*roster);
                    for (const Team* other : roster->linked) count += service.attacking(*other);
                    return count;
                }
                case Selector::CheckAliceAtNPCLeftOrRight: {
                    if (!in.player_position) return std::nullopt;
                    float direction[3];
                    rot_to_vector(0, in.pawn_yaw, direction);
                    const auto player = *in.player_position;
                    return direction[0] * (player.y - in.pawn_position.y) -
                           direction[1] * (player.x - in.pawn_position.x) >= 0;
                }
                case Selector::CheckComponentAttach: {
                    const auto component = view(pawn, &world()).row("NPCAttachmentComponentsArray", row.extra);
                    return component.get<Object*>("CurrentAttachmentMeshComponent", PropKind::Component) != nullptr;
                }
                case Selector::CheckNPCAttachedActorAlive: {
                    // 0x822A7480 passes AdditionPassParam as the attachment
                    // index. Alive is independent of the attachment's awake bit.
                    auto* actor = apt::property(pawn, "NPCAttachedActors").element(row.extra)
                                      .field("AttachedActor").object();
                    return world().is_live(actor) && view(actor, &world()).get<int32_t>("HP", PropKind::Int) > 0;
                }
                case Selector::CheckCurrentConditionIndex: return brain->variant();
                case Selector::CheckGDGlobeValue: return row.extra >= 0 && row.extra < 16 ? globe[row.extra] : -1;
                default: return std::nullopt;
            }
        }

        Object* resolve_asset(Value value) const {
            if (value.kind != ValueKind::Object || value.data >= image->data().assets.size())
                return nullptr;
            const auto& key = image->data().assets[value.data];
            if (!key.export_number) return world().linker().find(std::string(image->text(key.fallback_path)));
            for (const auto& package : world().linker().packages())
                if (package->name() == image->text(key.package))
                    return world().linker().resolve(package.get(), int32_t(key.export_number));
            return nullptr;
        }

        bool play_particle(Id source, const Config& fields) {
            // The host runs the lowest PhysX presentation level.
            if (!fields.integer("bLoadIfPhysXLevel0")) return true;
            Object* particle = resolve_asset(fields.get("Particle"));
            auto* component_class = world().linker().find_class("Engine.ParticleSystemComponent");
            if (!particle || !component_class) return false;
            const auto part = view(pawn, &world()).row("NPCAttachmentComponentsArray", fields.integer("ComponentIndex"));
            auto& binding = particles[source];
            if (!binding.component) binding.component = world().new_subobject(component_class, pawn);
            binding.mesh = part.get<Object*>("CurrentAttachmentMeshComponent", PropKind::Component);
            if (!binding.mesh) binding.mesh = view(pawn, &world()).get<Object*>("Mesh", PropKind::Component);
            binding.socket = names().make_split(std::string(fields.text("Socket")));
            binding.bone = names().make_split(std::string(fields.text("Bone")));
            world().set_bool(binding.component, "bAttached", fields.integer("bAttach"));
            world().set_bool(binding.component, "bIgnoreOwnerHidden", fields.integer("bIgnoreOwnerHiddenIfAttached"));
            world().set_float(binding.component, "Scale", fields.real("DrawScale"));
            activate_particle_component(world(), binding.component, particle);
            world().note_once("Sphinx: particles dispatch to component state with socket metadata; host has no particle simulation");
            SPHINX_TRACE(*this, "particle socket=%s component=%d", names().str(binding.socket).c_str(), fields.integer("ComponentIndex"));
            return true;
        }

        bool action(Handle, const Image& data, const Action& action) override {
            const Config fields{data, data.data().records[action.record].fields};
            switch (uint8_t(action.opcode)) {
                case 1: {
                    Object* cue = resolve_asset(fields.get("Sound"));
                    if (!cue) return false;
                    if (auto* audio = audio_instance()) audio->actor_play_sound(pawn, cue, nullptr, false, nullptr);
                    return true;
                }
                case 3: return play_particle(action.record, fields);
                case uint8_t(Opcode::DestroyComponent): {
                    const int32_t index = fields.integer("ComponentIndex", -1);
                    npc_destroy_attachment_component(world(), pawn, index);
                    SPHINX_TRACE(*this, "destroy component index=%d", index);
                    return true;
                }

                case uint8_t(Opcode::ChangeMaterial): {
                    Object* material = resolve_asset({data.data().records[action.record].asset, 0, ValueKind::Object});
                    if (pawn->is_a(service.bolterfly_class)) {
                        npc_change_material(world(), pawn, material);
                        return true;
                    }
                    return npc_change_health_material(world(), pawn, material);
                }
                case 10:
                    // Reflected LockTargetsSet(LockIndex, bEnabled); the script
                    // bounds-checks the signed index.
                    npc_lock_targets_set(world(), pawn, fields.integer("LockIndex"), fields.integer("bEnabled"));
                    return true;
                case 11: {
                    const auto indices = fields.array("ComponentArrayIndex");
                    for (Id i = 0; i < indices.count; ++i) {
                        const auto& value = data.data().values[indices.first + i];
                        if (value.kind == ValueKind::Int)
                            npc_unattach_component(world(), pawn, int32_t(value.data));
                    }
                    return true;
                }
                case 12:
                    npc_set_shield_active(world(), pawn, fields.integer("ShieldIndex"),
                                          fields.integer("Actived") != 0);
                    return true;
                case 13:
                    write_anim_tree_branch(world(), pawn, fields.integer("BranchIndex"));
                    return true;
                case 18: {
                    // Authored positive SetHealth lane, e.g. EyePot PowerUp.
                    // Lethal sets and signed helper paths have separate receivers.
                    const float value = fields.real("absolute_HealthSetValue");
                    if (!fields.integer("bSetHealthValue") || !(value >= 1.f && value < 2147483648.f))
                        return false;
                    auto receiver = view(pawn,&world());
                    const auto hp = std::min(int32_t(value),receiver.get<int32_t>("HealthMax",PropKind::Int));
                    if (hp <= 0) return false;
                    receiver.set("Health",PropKind::Int,hp);
                    SPHINX_TRACE(*this,"modify pawn health set=%d",hp);
                    return true;
                }
                case 19:
                    npc_set_no_damage_effect(world(), pawn, fields.integer("NoDamageEffect"),
                                             fields.integer("BlockVorpalBlade"), fields.integer("BlockHobbyHorse"),
                                             fields.integer("BlockEyeStaff"), fields.integer("BlockTeapotCannon"),
                                             fields.integer("BlockNPCProject"));
                    return true;
                case 20:
                    world().set_float(pawn, "AbsKnockBackScale", fields.real("AbsKnockBackScale"));
                    world().set_float(pawn, "AbsKnockBackTotalTime", fields.real("AbsKnockBackTotalTime"));
                    return true;
                case 21:
                    actor_set_physics(world(), pawn, uint8_t(fields.integer("SetPhysics")));
                    return true;
                case 25:
                    fail("AttachAlice: host pawn attachment is not implemented");
                    return false;
                case 27: {
                    Rot3 rate = world().get_rot(pawn, "RotationRate");
                    modify_rotate_and_speed(fields, service.scale, movement_override, rate, &go_to);
                    world().set_rot(pawn, "RotationRate", rate);
                    SPHINX_TRACE(*this, "modify rotate rate=%d,%d,%d goto_speed=%.3f", rate.pitch, rate.yaw, rate.roll, go_to.speed);
                    return true;
                }
                case 28:
                    // Reflected pawn ToggleSkeletalControl: StartLookatAlice or
                    // DisableHeadTrack in the cooked script.
                    npc_toggle_skeletal_control(world(), pawn, std::string(fields.text("ControlName")).c_str(),
                                                fields.integer("Active"));
                    return true;
                case 16: {
                    const auto tag = fields.text("ActiveEventName");
                    if (auto* kismet = world().kismet(); kismet && !tag.empty())
                        kismet->send_remote(names().make_split(std::string(tag)), pawn);
                    return true;
                }
                case 29:
                    // The attack-process bit of the current event package.
                    if (fields.integer("Actived")) announced.insert(brain->location().package);
                    else announced.erase(brain->location().package);
                    return true;
                case 30: {
                    const int32_t socket = fields.integer("TargetSocketIndex");
                    const bool active = fields.integer("Actived") != 0;
                    return world().event_parms(pawn, "ToggleTargetSocketCritical", [&](Function* fn, uint8_t* parms) {
                        if (auto* p = fn->find_prop(names().make("SocketIndex")))
                            put_int(parms + p->offset, socket);
                        if (auto* p = fn->find_prop(names().make("bActive")))
                            bool_set(p, parms + p->offset, active);
                    });
                }
                case 31: {
                    const auto rotation = fields.child("DamageRotationRate");
                    npc_set_damage_animation(world(), pawn, uint8_t(fields.integer("DamageStrength")),
                        fields.integer("AnimIndex", -1),
                        {rotation.integer("Pitch"), rotation.integer("Yaw"), rotation.integer("Roll")},
                        fields.integer("bKnockBack") != 0, fields.integer("bPhysicalAnim") != 0);
                    return true;
                }
                case 33: {
                    const uint8_t mode = uint8_t(fields.integer("CollisionType"));
                    world().set_byte(pawn, "CollisionType", mode);
                    // The family collision setters apply the authored BlockAll
                    // and NoCollision lanes. DoomGeneral's existing first-fight
                    // adapter uses its Kismet collision gate to change live flags.
                    const auto family = image->text(pawn_def().family);
                    if (family == "AliceGameIceSnarkPawn")
                        world().event_parms(pawn, "SetCollisionType", [&](Function* fn, uint8_t* parms) {
                            for (auto* p : fn->own_props) {
                                if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Byte) {
                                    parms[p->offset] = mode;
                                    break;
                                }
                            }
                        });
                    const bool identified_setter = family == "AliceGameDoomGrubPawn" ||
                        family == "AliceGameMadcapPawn" || family == "AliceGameEyePotPawn";
                    if (identified_setter && (mode == 1 || mode == 2)) {
                        auto* component = view(pawn, &world()).get<Object*>("CollisionComponent", PropKind::Component);
                        if (component) {
                            const bool block = mode == 2;
                            world().set_bool(pawn, "bCollideActors", block);
                            world().set_bool(pawn, "bBlockActors", block);
                            world().set_bool(pawn, "BlockRigidBody", block);
                            world().set_bool(component, "CollideActors", block);
                            world().set_bool(component, "BlockRigidBody", block);
                            if (block) {
                                world().set_bool(component, "BlockActors", true);
                                world().set_bool(component, "BlockZeroExtent", true);
                                world().set_bool(component, "BlockNonZeroExtent", true);
                            }
                        }
                    }
                    world().set_bool(pawn, "bSkipCheckVorpalBlade", !fields.integer("bBlockVB"));
                    world().set_bool(pawn, "bSkipCheckHobbyHorse", !fields.integer("bBlockHH"));
                    world().set_bool(pawn, "bSkipCheckEyeStaff", !fields.integer("bBlockES"));
                    world().set_bool(pawn, "bSkipCheckTeapotCannon", !fields.integer("bBlockTC"));
                    return true;
                }
                case 34:
                    npc_set_attachment_component_hidden(world(), pawn, fields.integer("ComponentID", -1),
                                                        fields.integer("bHide", 1) != 0);
                    return true;
                case 37: {
                    // SPEC-sphinx-chapter-actions, 0x82294214. Only row 0
                    // pointing to the pawn's own mesh is a scale receiver.
                    const auto row = apt::property(pawn, "NPCAttachmentComponentsArray").element(0);
                    auto* mesh = row.field("CurrentAttachmentMeshComponent").object();
                    if (mesh && mesh == apt::property(pawn, "Mesh").object())
                        world().set_float(mesh, "Scale", fields.real("DesiredScale"));
                    return true;
                }
                case 38:
                    npc_kill_attached_actor(world(), pawn, fields.integer("ActorID", -1));
                    return true;
                case 39:
                    npc_toggle_attached_actor(world(), pawn, fields.integer("ActorID"), fields.integer("bActive"),
                                              fields.integer("HP"));
                    return true;
                case 40:
                    // The pawn's attached-actor visibility virtual, shared with
                    // AliceAnimNotify_SetHideNPCAttachActor. A missing actor
                    // leaves state unchanged.
                    npc_set_attached_hidden(world(), pawn, fields.integer("ActorID"), fields.integer("bHidden"));
                    return true;
                case 41: {
                    // PlayAnimOnAttachedActor (SPEC-W1-grunt-attached-anim-and-interrupts):
                    // the receiver plays the attached actor's config; the
                    // action never blocks and advances even when skipped.
                    const int32_t id = fields.integer("ActorID");
                    const int32_t index = fields.integer("AnimIndex");
                    const AttachedAnim result = npc_play_attached_anim(world(), pawn, id, index);
                    SPHINX_TRACE(*this, "attached anim actor=%d index=%d result=%d", id, index, int(result));
                    return true;
                }
                case 42:
                    npc_set_pawn_hidden(world(), pawn, fields.integer("bHide"));
                    return true;
                case uint8_t(Opcode::ToggleSubcondition):
                    if (!find_fight_config(*image, pawn_id).fields.count ||
                        !toggle_subconditions(fight, fields)) {
                        fail("ToggleSubcondition: missing fight configuration or invalid condition rows");
                        return false;
                    }
                    SPHINX_TRACE(*this, "subcondition toggle variant=%d near=%d far=%d details=%u",
                          fields.integer("ConditionIndex"), fields.integer("NearGroupSubConditionCheckActive", 1),
                          fields.integer("FarGroupSubConditionCheckActive", 1), fields.array("DetailToggle").count);
                    return true;
                case 44:
                    return npc_toggle_loop_sound(world(), pawn, fields.integer("SoundID"),
                                                 fields.integer("bEnable") != 0, fields.real("FadeTime"));
                case 45:
                    // The cooked pawn script owns the cached particle slot and
                    // its socket attachment, including the Destroyed cleanup.
                    return world().event_parms(pawn, "ToggleLoopParticle", [&](Function* fn, uint8_t* parms) {
                        if (auto* p = fn->find_prop(names().make("ParticleID")))
                            put_int(parms + p->offset, fields.integer("ParticleID"));
                        if (auto* p = fn->find_prop(names().make("bEnable")))
                            bool_set(p, parms + p->offset, fields.integer("bEnable") != 0);
                    });
                case 46:
                    // RES-0031: the opcode assigns the pawn's bypass bit, not
                    // the target volume's collision state.
                    if (pawn->is_a(world().linker().find_class("AliceGame.AliceGameKynapsePawn")))
                        world().set_bool(pawn, "bSkipBlockingCheckWithDesiredBlockingVolumn",
                                         fields.integer("bSkipBlockCheck") != 0);
                    npc_set_skip_desired_blocking(world(), pawn, fields.integer("bSkipBlockCheck") != 0);
                    return true;
                case 47: {
                    if (pawn->is_a(world().linker().find_class("AliceGame.AliceGameKynapsePawn"))) {
                        world().set_bool(pawn, "bSkipBlockingCheckWithAlice", fields.integer("bSkipBlockCheck") != 0);
                        world().set_bool(pawn, "bSkipBlockingCheckWithOtherNPC", fields.integer("bSkipBlockCheckWithNPC") != 0);
                    }
                    return true;
                }
                case 50:
                    world().set_bool(world().get_object(pawn,"Controller"),"bGodMode",fields.integer("Actived") != 0);
                    return true;
                case 52: {
                    // The retail branch updates different bits on the cylinder
                    // and the mesh independently, without replacing either.
                    const bool cylinder = fields.integer("SwitchToCyliderCollision", 1) != 0;
                    world().set_bool(apt::property(pawn, "CylinderComponent").object(), "BlockActors", cylinder);
                    world().set_bool(apt::property(pawn, "Mesh").object(), "BlockNonZeroExtent", !cylinder);
                    return true;
                }
                case 54: {
                    const int32_t index = fields.integer("Index");
                    if (index >= 0 && index < 16) globe[index] = fields.integer("Value");
                    return true;
                }
                case 60:
                    accept_strikeback = fields.integer("bAcceptStrikeBack", 1) != 0;
                    accept_shield_react = fields.integer("bAcceptShieldReact", 1) != 0;
                    return true;
                case 61:
                    // 0x822937C0 writes max health only. The following
                    // authored health node, if any, owns current HP.
                    view(pawn, &world()).set("HealthMax", PropKind::Int, fields.integer("MaxHealthValue"));
                    return true;
                case 49:
                    fight.update_distances(fields);
                    return true;
                default: return false;
            }
        }

        bool allow_attach(Handle) override {
            if (!world().is_live(target)) return true;
            bool allowed = false;
            const bool ok = world().event_parms(target, "AllowNPCAttach", {},
                [&](Function* fn, const uint8_t* parms) {
                    if (const auto* result = fn->return_prop)
                        allowed = bool_get(result, parms + result->offset);
                });
            if (!ok) fail("AttachAlice: AllowNPCAttach failed");
            return ok && allowed;
        }

        bool send_attach_notification(const char* event, const char* parameter) {
            if (!world().is_live(target)) return true;
            return world().event_parms(target, event, [&](Function* fn, uint8_t* parms) {
                if (const auto* slot = fn->find_prop(names().make(parameter)))
                    std::memcpy(parms + slot->offset, &pawn, sizeof pawn);
            });
        }

        bool attach_started(Handle, const Image&, const Action&) override {
            return send_attach_notification("NotifyAttachNPC", "AttachPawn");
        }

        void attach_admitted(Handle, const Animation& animation) override {
            attachment_active = true;
            attachment_rotation_rate = world().get_rot(pawn, "RotationRate");
            world().set_rot(pawn, "RotationRate", {animation.pitch, animation.yaw, animation.roll});
        }

        bool attach_timed_out(Handle) override {
            return send_attach_notification("NotifyDetachNPC", "DetachPawn");
        }

        void attach_finished(Handle) override {
            world().set_rot(pawn, "RotationRate", attachment_rotation_rate);
            attachment_active = false;
        }

        void variant_changed(Handle, int32_t current, int32_t previous, bool clean) override {
            SPHINX_TRACE(*this, "variant current=%d previous=%d clean=%d", current, previous, clean);
            if (current < 0 || size_t(current) >= fight.variants.size()) return;
            const auto& variant = fight.variants[current];
            if (clean) last_attack = last_taunt = last_bik = fight_time;
            if (variant.restore_limits)
                for (auto& row : fight.subconditions[current]) row.remaining = row.backup;
            // The variant change uses the GoTo cached-rate setter, which also
            // writes the pawn.
            go_to.speed = variant.speed * service.scale;
            go_to.rotation_rate = variant.turn_rate;
            world().set_rot(pawn, "RotationRate", variant.turn_rate);
        }

        bool start(ActionToken token, const Animation& animation, std::string_view metadata) override {
            const auto range = config().array("NPCAnimationParaConfigs");
            auto reject = [&](const char* reason) {
                SPHINX_TRACE(*this, "animation rejected index=%d reason=%s", animation.index, reason);
                return false;
            };
            if (animation.index < 0 || uint32_t(animation.index) >= range.count) return reject("index");
            if (animation.switch_lock_target) return reject("switch lock target");
            const auto& table = image->data().values;
            const auto row = table[range.first + animation.index];
            const Config clip{*image, {row.data, row.count}};
            const Range choices = clip.array("AnimationNames");
            if (!choices.count) return reject("no names");
            const bool looping = clip.integer("bLoop") != 0;
            if (looping && !attachment_active) return reject("loop");
            if (!clip.integer("bCauseActorAnimEnd")) return reject("no actor anim end");
            Name name = names().make_split(std::string(image->text(table[choices.first +
                (choices.count > 1 ? draw("anim_variant", choices.count) : 0)].data)));
            auto* tree = animtree();
            auto* sequence = tree ? tree->find_sequence(name) : nullptr;
            if (!sequence) {
                SPHINX_TRACE(*this, "animation missing name=%s", names().str(name).c_str());
                return reject("sequence not found");
            }
            const float configured_rate = clip.real("PlayRate");
            const float rate = configured_rate > 0.0001f ? configured_rate : 1.f;
            const float sequence_length = world().get_float(sequence, "SequenceLength");
            const float sequence_rate = world().get_float(sequence, "RateScale");
            if (!(sequence_length > 0 && sequence_rate > 0)) return reject("rate or length");
            int32_t slot_index = clip.integer("BlendNodeIndex");
            if (slot_index < 0) return reject("blend node");
            animation_node = nullptr;
            animation_slot = nullptr;
            animation_blend_out = clip.real("BlendOutTime");
            for (Object* node : tree->nodes()) {
                if (node->is_a(service.npc_slot_class)) {
                    const auto receiver = view(node);
                    const int32_t child = receiver.get<int32_t>("DynamicStartIndex", PropKind::Int) + slot_index;
                    if (child > receiver.get<int32_t>("DynamicEndIndex", PropKind::Int)) break;
                    auto* sequence_node = receiver.row("Children", child).get<Object*>("Anim", PropKind::Object);
                    if (sequence_node && tree->set_anim(sequence_node, name) &&
                        tree->playback_length(sequence_node) > 0 &&
                        tree->play_anim(sequence_node, looping, rate, true, 0, false) &&
                        tree->set_active_child(node, child, clip.real("BlendInTime"))) {
                        animation_node = sequence_node;
                        animation_slot = node;
                        receiver.set("CurrentDynamicAnimIndex", PropKind::Int, child);
                        receiver.flag("bIsPlayingCustomAnim", true);
                    }
                    break;
                }
                if (!node->is_a(service.slot_class)) continue;
                if (slot_index-- != 0) continue;
                if (tree->play_custom_anim(node, name, rate, clip.real("BlendInTime"), animation_blend_out,
                                           looping, true, 0) > 0)
                    animation_node = tree->custom_sequence(node);
                break;
            }
            if (animation_node) {
                world().set_bool(animation_node, "bCauseActorAnimEnd", true);
            } else {
                if (attachment_active) return reject("no attach animation receiver");
                timed_animation = sequence_length / (rate * sequence_rate);
                world().note_once("Sphinx: unsupported NPC animation blend receiver, using AnimSequence length for AnimEnd");
            }
            saved_rotation_rate = world().get_rot(pawn, "RotationRate");
            world().set_rot(pawn, "RotationRate", {animation.pitch, animation.yaw, animation.roll});
            animation_token = token;
            animation_name = name;
            SPHINX_TRACE(*this, "animation index=%d name=%s metadata=%.*s sequence=%.6f timed=%d",
                  animation.index, names().str(name).c_str(), int(metadata.size()), metadata.data(), sequence_length, !animation_node);
            return true;
        }

        void release(ActionToken token, AnimationEnd reason) override {
            if (!animation_token || !(*animation_token == token)) return;
            if (auto* tree = animation_node ? animtree() : nullptr) {
                if (reason != AnimationEnd::Completed) tree->stop_anim(animation_node);
                if (animation_slot) {
                    tree->set_active_child(animation_slot, 0, std::max(0.f, animation_blend_out));
                    view(animation_slot).flag("bIsPlayingCustomAnim", false);
                }
            }
            SPHINX_TRACE(*this, "animation end name=%s reason=%d", names().str(animation_name).c_str(), int(reason));
            world().set_rot(pawn, "RotationRate", saved_rotation_rate);
            animation_token.reset();
            animation_node = nullptr;
            animation_slot = nullptr;
        }

        bool start(ActionToken, const ApproachRequest& request) override {
            SPHINX_TRACE(*this, "movement request standoff=%.3f speed=%.3f refresh=%.3f tolerance=%.3f camera=%d",
                  request.standoff_uu, request.speed_uu_per_s, request.refresh_seconds,
                  request.tolerance_uu, request.camera_direction);
            const auto* streaming = streaming_instance();
            if (!streaming || !target) return false;
            nav_level = streaming->navigation(archetype->package->name());
            approach = request;
            if (!(approach.speed_uu_per_s > 0)) approach.speed_uu_per_s = go_to.speed;
            if (!(approach.speed_uu_per_s > 0)) return false;
            approach_timing = {};
            moving = false;
            return true;
        }

        amr::Vec3 choose_goal(const nav::Level& level, uint32_t graph, amr::Vec3 from, amr::Vec3 to) {
            amr::Vec3 direction{to.x - from.x, to.y - from.y, 0};
            PlayerCameraPOV pov;
            if (approach.camera_direction && world().local_player()->camera_pov(&pov)) {
                float facing[3];
                rot_to_vector(0, pov.rotation.yaw, facing);
                direction = {-facing[0], -facing[1], 0};
            }
            const auto shape = actor_shape(world(), pawn);
            const amr::Vec3 extent{shape.half_extent.x * 0.9f, shape.half_extent.y * 0.9f,
                                   shape.half_extent.z * 0.9f};
            auto* geometry = collision_world();
            const auto candidate = probe_approach(to, direction, approach.standoff_uu, [&](amr::Vec3 point) {
                SweepHit floor;
                if (geometry && geometry->line_trace(point, {point.x, point.y, point.z - 800},
                                                     {}, &floor, nullptr, 0.f, true))
                    point.z = floor.location.z + shape.half_extent.z;
                return point;
            }, [&](amr::Vec3 point, size_t index, int32_t offset) {
                bool blocked = false;
                if (auto* forest = level_collision_world()) blocked = forest->point_check(point, extent);
                else if (auto* local = dynamic_cast<GeometryCollisionWorld*>(geometry))
                    blocked = local->geometry.point_check(point, extent);
                const auto mesh = level.graphs[graph].mesh;
                const bool accepted = !blocked || (mesh < level.meshes.size() && nav::can_go(level.meshes[mesh], from, point));
                SPHINX_TRACE(*this, "movement probe index=%zu yaw_offset=%d blocked=%d accepted=%d", index, offset, blocked, accepted);
                return accepted;
            });
            SPHINX_TRACE(*this, "movement candidate index=%zu fallback=%d xyz=%.6f,%.6f,%.6f", candidate.index,
                  candidate.fallback, candidate.goal.x, candidate.goal.y, candidate.goal.z);
            return candidate.goal;
        }

        bool proximity_stop(amr::Vec3 from) {
            if (!approach.stop_on_npc) return false;
            const auto self = actor_shape(world(), pawn);
            size_t cursor = 0;
            while (auto* other = world().next_actor_of_class(world().pawn_class(), &cursor)) {
                if (other == pawn || !world().is_live(other) || world().get_bool(other, "bHidden")) continue;
                const auto shape = actor_shape(world(), other);
                if (!shape.valid()) continue;
                const auto position = world().get_vec(other, "Location");
                const float reach = self.half_extent.x + shape.half_extent.x;
                if (planar_squared(position, from) > reach * reach) continue;
                const float x = position.x - from.x, y = position.y - from.y;
                if (x * (approach_goal.x - from.x) + y * (approach_goal.y - from.y) > 0) return true;
            }
            return false;
        }

        void actuate(amr::Vec3 direction, amr::Vec3 facing, bool active) {
            const uint8_t mode = world().get_byte(pawn, "Physics");
            const float divisor = world().get_float(pawn, speed_property(mode));
            const float planned_speed = detmath::sqrt(direction.x * direction.x + direction.y * direction.y);
            world().set_float(pawn, "DesiredSpeed", desired_speed(active, planned_speed, service.scale, divisor));
            world().set_vec(pawn, "Acceleration", acceleration(direction, world().get_float(pawn, "AccelRate")));
            if (facing.x != 0 || facing.y != 0) {
                world().set_rot(pawn, "DesiredRotation", desired_heading(world().get_rot(pawn, "Rotation"), facing));
                world().set_bool(pawn, "bDesiredRotationSet", true);
            }
            set_pawn_use_desired_speed(pawn, active);
            // CUnrealAction::ApplyEntityAction tail (SPEC-W1-sphinx-movement
            // step 3): a pawn still in PHYS_None gets PHYS_Walking through its
            // normal physics setter, so the setter's side effects run.
            if (const auto walking = initial_walking(true, world().get_byte(pawn, "Physics"))) {
                actor_set_physics(world(), pawn, walking->mode);
                SPHINX_TRACE(*this, "bridge physics none -> %u", unsigned(world().get_byte(pawn, "Physics")));
            }
        }

        MovementStatus poll(ActionToken, float dt, const Inputs& in) override {
            if (!target || !(in.target == approach.target)) return MovementStatus::Cancelled;
            const auto level = nav_level.lock();
            if (!level || level->layers.empty()) return MovementStatus::RouteFailed;
            const uint32_t graph = level->layers[0].graph;
            if (graph >= level->graphs.size()) return MovementStatus::RouteFailed;
            const amr::Vec3 from = world().get_vec(pawn, "Location"), to = world().get_vec(target, "Location");
            if (moving) {
                approach_timing.elapsed += dt;
                approach_timing.refresh_elapsed += dt;
            }
            if (!moving || approach_timing.refresh(approach.refresh_seconds)) {
                const auto next = choose_goal(*level, graph, from, to);
                if (!moving || approach_timing.goal_changed(planar_squared(next, approach_goal), approach.tolerance_uu)) {
                    approach_goal = next;
                    approach_timing.submit(detmath::sqrt(planar_squared(from, next)), approach.speed_uu_per_s);
                    nav::MoveOptions options;
                    options.speed = approach.speed_uu_per_s;
                    options.timeout_ticks = UINT32_MAX;
                    options.stop_on_collision = false;
                    walking.request_destination(nav_level, graph, from, approach_goal, options);
                    moving = true;
                    SPHINX_TRACE(*this, "movement submit timeout=%.6f", approach_timing.timeout);
                }
            }
            const nav::MoveStep move = walking.tick(from, dt, false, 8);
            const auto status = approach_timing.status(move.status == nav::MoveStatus::arrived,
                                                       proximity_stop(from), move.status == nav::MoveStatus::route_failure);
            if (status == MovementStatus::Arrived || status == MovementStatus::RouteFailed)
                messages.enqueue({status == MovementStatus::Arrived ? MessageKind::Arrival : MessageKind::RouteFailure, {}});
            if (status != MovementStatus::Pending) return status;
            const amr::Vec3 facing = approach.face_player ?
                amr::Vec3{to.x - from.x, to.y - from.y, 0} : move.velocity;
            actuate(move.velocity, facing, move.status == nav::MoveStatus::moving);
            return MovementStatus::Pending;
        }

        void release(ActionToken, MovementStatus reason) override {
            SPHINX_TRACE(*this, "movement end reason=%d waypoints=%zu elapsed=%.6f", int(reason), walking.route().size(), approach_timing.elapsed);
            walking.cancel();
            actuate({}, {}, false);
            moving = false;
        }

    };

    World& world;
    Object* actor;
    Class* controller_class;
    Class* slot_class;
    Class* npc_slot_class;
    Class* bolterfly_class;
    float scale;
#ifdef AMR_FIGHT_DIAGNOSTICS
    bool trace = std::getenv("AMR_SPHINX_TRACE") != nullptr;
    bool profile = std::getenv("AMR_SPHINX_PROFILE") != nullptr;
    std::vector<double> milliseconds;
#endif
    uint64_t generation = 0;
    std::map<const Package*, std::shared_ptr<const Image>> images;
    std::vector<std::unique_ptr<Entity>> entities;
    std::vector<std::unique_ptr<Team>> teams;
    ObjectSet destroyed_during_tick;
    bool ticking = false;
    std::string failure;

    Impl(World& world, Object* actor)
        : world(world), actor(actor),
          controller_class(world.linker().find_class("Kynapse.KynapseAIController")),
          slot_class(world.linker().find_class("Engine.AnimNodeSlot")),
          npc_slot_class(world.linker().find_class("AliceGame.AliceGameAnimNode_BlendBySlot_NPC")),
          bolterfly_class(world.linker().find_class("AliceGame.AliceGameBolterflyPawn")),
          scale(world.get_float(actor, "World_OneMeter")) {}
    ~Impl() { for (auto& entity : entities) entity->retire(); }

    std::shared_ptr<const Image> compile(const Package& package) {
        if (auto it = images.find(&package); it != images.end()) return it->second;
        auto compiled = compile_level(world.linker(), package);
        if (!compiled.image) world.note_once("Sphinx image: " + compiled.error);
        images.emplace(&package, compiled.image);
        return compiled.image;
    }

    Team& team_for(Object* owner, float delay) {
        for (auto& team : teams) if (team->owner == owner) return *team;
        auto& team = teams.emplace_back(std::make_unique<Team>());
        team->owner = owner;
        team->shuffle_remaining = team->shuffle_delay = delay;
        team->shuffle_rng = uint32_t(teams.size()) * 747796405u;
        return *team;
    }

    int32_t attacking(const Team& team) {
        if (!team.active || !world.is_live(team.target)) return 0;
        int32_t count = 0;
        for (const auto& group : team.rosters)
            for (const Entity* member : group)
                if (member->announced_now() && kynapse_controller_brain(world, member->controller))
                    ++count;
        return count;
    }

    void shuffle(float dt) {
        for (auto& team : teams) {
            if (!team->active || !advance_shuffle_timer(team->shuffle_enabled, team->shuffle_remaining, dt, team->shuffle_delay))
                continue;
            shuffle_team(team->rosters, [&] {
                team->shuffle_rng = team->shuffle_rng * 1664525u + 1013904223u;
                return team->shuffle_rng;
            }, [&](int group, size_t slot, Entity* member) {
                // Store the new roster socket. Candidate geometry is owned
                // by navigation when the agent issues an approach request.
                member->team_slot = slot;
                SPHINX_TRACE(*member, "team socket refresh group=%d slot=%zu", group, slot);
            });
        }
    }

    Entity* entity_for(Object* pawn) {
        for (auto& entity : entities) if (entity->pawn == pawn) return entity.get();
        return nullptr;
    }
};

void write_anim_tree_branch(World& world, Object* pawn, int32_t branch) {
    view(pawn, &world).set("SphinxEventAnimTreeBranchIndex", PropKind::Int, branch);
}

WorldService::WorldService(World& world, Object* actor) : impl_(std::make_unique<Impl>(world, actor)) {}
WorldService::~WorldService() = default;

void WorldService::activate_level(Object* level) {
    if (level && level->package) impl_->compile(*level->package);
}

void WorldService::begin_actor(Object* pawn) {
    auto& p = *impl_;
    if (!p.actor || !p.world.is_live(pawn) || !pawn->is_a(p.world.pawn_class()) || p.entity_for(pawn)) return;
    auto* handle = view(pawn, &p.world).get<Object*>("KynapseHandle", PropKind::Component);
    if (!handle || !view(handle).get<Object*>("KEntityDefinition", PropKind::Object)) return;
    if (p.world.get_object(handle, "Owner") != pawn) {
        auto* instance = p.world.new_subobject(handle->cls, pawn, handle);
        view(pawn, &p.world).set("KynapseHandle", PropKind::Component, instance);
        handle = instance;
    }
    if (!p.world.get_bool(handle, "creationDone")) init_handle(handle);
    if (!p.world.get_bool(handle, "entityAddedToWorld")) add_handle(handle);
}

void WorldService::init_handle(Object* handle) {
    auto& p = *impl_;
    auto* pawn = p.world.get_object(handle, "Owner");
    if (!p.actor || !p.world.is_live(pawn) || !pawn->is_a(p.world.pawn_class()) || p.entity_for(pawn)) return;
    auto* definition = view(handle).get<Object*>("KEntityDefinition", PropKind::Object);
    auto* brain_def = view(definition).get<Object*>("KynapseBrainDefinition", PropKind::Object);
    if (!brain_def || str_get(view(brain_def).get<ScriptArray>("ClassName", PropKind::Str)) != "AliceGameSphinxNPCBrain") return;
    auto* source = pawn->archetype ? pawn->archetype : pawn;
    if (!source->package || source->export_index < 0) return;
    auto image = p.compile(*source->package);
    if (!image) return;
    const Id id = image->find_pawn(source->package->name(), source->export_index + 1);
    if (id == invalid_id) {
        p.world.note_once("Sphinx: no image pawn for " + source->path());
        return;
    }
    const auto generation = ++p.generation;
    auto entity = std::make_unique<Impl::Entity>(p, pawn, source, handle->archetype, handle,
        std::move(image), id, Handle{uint32_t(generation), generation});
    // RES-0055 qualifies the RR_02 NPC package's initialized Mini Grunts.
    // Keep older encounter bridges unchanged until their startup and damage
    // gates are qualified against the normal-state transition.
    if (source->package->name() == "Chapter1_W2_RR_02_NPC")
        entity->initial_brain.finish_init(bool(entity->brain));
    SPHINX_TRACE(*entity, "handle initialized definition=%s", definition->path().c_str());
    p.entities.push_back(std::move(entity));
}

void WorldService::add_handle(Object* handle) {
    auto& p = *impl_;
    auto* entity = p.entity_for(p.world.get_object(handle, "Owner"));
    if (!p.actor || !entity || entity->live_handle != handle || entity->added) return;
    // The host completes the creation callback synchronously on Add.
    entity->added = true;
    set_pawn_kynapse_rotation(entity->pawn, true);
    p.world.set_bool(handle, "entityAddedToWorld", true);
    p.world.set_bool(handle, "creationDone", true);
    SPHINX_TRACE(*entity, "handle added");
    entity->cache_controller();
}

void WorldService::possession(Object* pawn) {
    if (auto* entity = impl_->entity_for(pawn)) entity->cache_controller();
}

void WorldService::configure(Object* pawn, Object* action) {
    auto* entity = impl_->entity_for(pawn);
    if (!entity) return;
    entity->cache_controller();
    auto& w = impl_->world;
    auto* guard = kynapse_controller_brain(w, entity->controller);
    if (!guard) return;
    for (const char* flag : {"bIsSleeping", "bIsIdle", "bIsWandering", "bIsFollowingPath",
                             "bIsFighting", "bNotifyTeammateToFight"})
        w.set_bool(pawn, flag, w.get_bool(action, flag));
    w.set_bool(pawn, "bIsUsingSphinxConfigInit", true);
    entity->warning_index = view(action).get<int32_t>("AlternateWarningPackageIndex", PropKind::Int);
    view(pawn, &w).set("ConfigWarningAlternateIndex", PropKind::Int, entity->warning_index);
    if (w.get_bool(action, "bOverWritteSightDistance") && entity->controller)
        w.set_float(entity->controller, "SightRadius", w.get_float(action, "OverWritteSightDistanceValue"));
    bool has_wander_volume = false;
    const auto [configs, inner] = view(action).array("ConfigObjects");
    const auto* entries = static_cast<Object* const*>(configs.data);
    for (int32_t i = 0; entries && inner && inner->pk == PropKind::Object && i < configs.num; ++i) {
        Object* config = entries[i];
        if (!config || !config->cls) continue;
        if (config->is_a(w.linker().find_class("Kynapse.SphinxTeamContainer"))) {
            w.set_object(pawn, "MyTeam", config);
            entity->team = config;
        } else if (config->is_a(w.linker().find_class("Engine.Route"))) {
            w.set_object(pawn, "FollowRoute", config);
        } else if (config->is_a(w.linker().find_class("Engine.Volume"))) {
            w.set_object(pawn, "WanderVolume", config);
            has_wander_volume = true;
        }
    }
    if (w.get_bool(pawn, "bIsWandering") && !has_wander_volume) w.set_object(pawn, "WanderVolume", nullptr);
    guard->active = true;
    entity->configured = true;
    SPHINX_TRACE(*entity, "configured fighting=%d warning=%d team=%s", w.get_bool(pawn, "bIsFighting"),
                  entity->warning_index, entity->team ? entity->team->path().c_str() : "-");
}

void WorldService::queue_subcondition(Object* pawn, SubconditionEvent event) {
    if (auto* entity = impl_->entity_for(pawn); entity && entity->brain)
        entity->enqueue_misc(std::move(event));
}

bool WorldService::notify_player_hit(Object* attacker) {
    auto* entity = impl_->entity_for(attacker);
    const auto* bridge = entity ? kynapse_controller_brain(impl_->world, entity->controller) : nullptr;
    return bridge && entity->brain && entity->brain->deliver_player_hit(
        {entity->handle,true,entity->controller != nullptr,true});
}

bool WorldService::queue_damage(Object* pawn, int32_t amount, Object* damage_class, uint8_t strength) {
    auto* entity = impl_->entity_for(pawn);
    if (!entity || !entity->brain) return false;
    const auto* guard = kynapse_controller_brain(impl_->world, entity->controller);
    if (!guard) return false;
    if (!kynapse_damage_notification_allowed(impl_->world, pawn, guard->state)) {
        SPHINX_TRACE(*entity, "damage gated amount=%d state=%d", amount, guard->state);
        return false;
    }
    const bool accepted = entity->messages.post_damage(amount, damage_class ? damage_class->path() : std::string(), strength);
    SPHINX_TRACE(*entity, "damage enqueue amount=%d accepted=%d state=%d", amount, accepted, guard->state);
    return accepted;
}

bool WorldService::pre_attack_hit(Object* pawn, int32_t weapon, bool shield, int32_t shield_index) {
    auto* entity = impl_->entity_for(pawn);
    if (!entity || !entity->brain) return false;
    entity->pre_attack_hit(weapon, shield, shield_index, pawn, impl_->world.get_float(impl_->world.world_info(), "TimeSeconds"));
    return true;
}

bool WorldService::queue_death(Object* pawn) {
    auto* entity = impl_->entity_for(pawn);
    if (!entity || !entity->brain) return false;
    const bool accepted = entity->messages.post_death();
    SPHINX_TRACE(*entity, "death enqueue accepted=%d", accepted);
    return accepted;
}

bool WorldService::start_named_package(Object* pawn, std::string_view package) {
    auto* entity = impl_->entity_for(pawn);
    if (!entity || !entity->brain || !entity->configured || entity->phase == Phase::Admission ||
        entity->phase == Phase::Dead || !impl_->world.is_live(pawn))
        return false;
    const auto id = named_package(*entity->image, entity->pawn_def().packages, package);
    if (id == invalid_id || !entity->enter(id)) return false;
    entity->phase = Phase::Subcondition;
    return true;
}

WorldService::PackagePosition WorldService::active_package(Object* pawn) const {
    const auto* entity = impl_->entity_for(pawn);
    if (!entity || !entity->brain) return {{}, -1};
    const auto location = entity->brain->location();
    return {entity->package_name(location.package), location.cursor};
}

int32_t WorldService::shield_reaction_index(Object* pawn, Name package) {
    auto* entity = impl_->entity_for(pawn);
    if (!entity || !entity->brain || package.none()) return -1;
    const auto range = entity->pawn_def().packages;
    const auto& lists = entity->image->data().package_lists;
    for (uint32_t i = 0; i < range.count; ++i)
        if (names().make_split(std::string(entity->package_name(lists[range.first + i]))) == package) return int32_t(i);
    return -1;
}

bool WorldService::queue_shield_react(Object* pawn, int32_t package_index, bool may_break_strikeback) {
    auto* entity = impl_->entity_for(pawn);
    return entity && entity->brain && entity->messages.post_shield_react(package_index, may_break_strikeback);
}

bool WorldService::force_detach_from_alice(Object* pawn) {
    auto* entity = impl_->entity_for(pawn);
    return entity && entity->brain && entity->brain->force_detach_from_alice();
}

void WorldService::set_team_shuffle(Object* team, bool enabled) {
    for (auto& roster : impl_->teams)
        if (roster->owner == team) roster->shuffle_enabled = enabled;
}

void WorldService::release_scripted_go_to(Object* pawn) {
    if (auto* entity = impl_->entity_for(pawn); entity && entity->moving)
        entity->release({}, MovementStatus::Cancelled);
}

void WorldService::animation_ended(Object* pawn, Object* node) {
    auto* entity = impl_->entity_for(pawn);
    if (entity && entity->animation_token && entity->animation_node == node) {
        entity->brain->deliver_anim_end(*entity->animation_token, AnimationEnd::Completed);
        return;
    }
    if (entity)
        SPHINX_TRACE(*entity, "anim end ignored node=%s active=%s token=%d", node ? node->path().c_str() : "None",
                      entity->animation_node ? entity->animation_node->path().c_str() : "None",
                      bool(entity->animation_token));
}

bool WorldService::active() const { return impl_->actor != nullptr; }

void WorldService::destroy_actor(Object* actor) {
    if (impl_->ticking && actor != impl_->actor) {
        impl_->destroyed_during_tick.insert(actor);
        return;
    }
    remove_level({actor});
}

void WorldService::remove_level(const ObjectSet& removed) {
    auto& p = *impl_;
    if (removed.count(p.actor)) p.actor = nullptr;
    auto drop = [&](const std::unique_ptr<Impl::Entity>& entity) {
        entity->invalidate_references(removed);
        if (p.actor && !removed.count(entity->pawn) && !removed.count(entity->archetype) &&
            !removed.count(entity->source_handle) && !removed.count(entity->live_handle)) return false;
        entity->retire();
        return true;
    };
    p.entities.erase(std::remove_if(p.entities.begin(), p.entities.end(), drop), p.entities.end());
    for (auto& team : p.teams) {
        if (removed.count(team->target)) team->target = nullptr;
        team->linked.erase(std::remove_if(team->linked.begin(), team->linked.end(),
            [&](const Impl::Team* other) { return removed.count(other->owner); }), team->linked.end());
    }
    p.teams.erase(std::remove_if(p.teams.begin(), p.teams.end(),
        [&](const auto& team) { return removed.count(team->owner); }), p.teams.end());
}

void WorldService::forget_packages(const ObjectSet& removed) {
    // An image can be compiled from an archetype package with no ULevel export.
    if (impl_->images.empty()) return;
    const Package* last = nullptr;
    for (Object* object : removed) {
        if (!object || !object->package || object->package == last) continue;
        last = object->package;
        impl_->images.erase(last);
    }
}

#ifdef AMR_FIGHT_DIAGNOSTICS
bool WorldService::profile_pawn_tick(Object* pawn, float dt) {
    auto& p = *impl_;
    if (!p.profile) return false;
    auto* entity = p.entity_for(pawn);
    if (!entity || !entity->configured) return false;
    const auto before = std::chrono::steady_clock::now();
    tick_pawn(p.world, pawn, dt);
    if (auto* survivor = p.entity_for(pawn))
        survivor->pawn_physics_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - before).count();
    return true;
}
#endif

void WorldService::tick(float dt) {
    auto& p = *impl_;
    if (!p.actor) return;
    // The Dying callback must be synchronous, but its Destroy requests must
    // not invalidate this traversal or its current middleware brain.
    p.ticking = true;
    for (auto& entity : p.entities) {
        if (!p.world.is_live(entity->pawn)) continue;
#ifdef AMR_FIGHT_DIAGNOSTICS
        using Clock = std::chrono::steady_clock;
        const auto before = p.profile ? Clock::now() : Clock::time_point{};
#endif
        entity->cache_controller();
        entity->step(dt);
#ifdef AMR_FIGHT_DIAGNOSTICS
        if (p.profile && entity->configured)
            p.milliseconds.push_back(entity->pawn_physics_ms +
                std::chrono::duration<double, std::milli>(Clock::now() - before).count());
        entity->pawn_physics_ms = 0;
        if (p.trace) entity->sample_position();
#endif
    }
    p.ticking = false;
    if (!p.destroyed_during_tick.empty()) {
        const auto removed = std::move(p.destroyed_during_tick);
        p.destroyed_during_tick.clear();
        remove_level(removed);
    }
    p.shuffle(dt);
}

#ifdef AMR_FIGHT_DIAGNOSTICS
std::string WorldService::report() const {
    if (impl_->milliseconds.empty()) return {};
    auto sorted = impl_->milliseconds;
    std::sort(sorted.begin(), sorted.end());
    double sum = 0;
    for (double ms : sorted) sum += ms;
    char line[180];
    std::snprintf(line, sizeof line, "Sphinx host profile %zu grunt-ticks mean %.6f ms p50 %.6f ms p95 %.6f ms max %.6f ms",
                  sorted.size(), sum / sorted.size(), sorted[sorted.size()/2],
                  sorted[((sorted.size()-1)*95)/100], sorted.back());
    return line;
}
#endif

const std::string& WorldService::failure() const { return impl_->failure; }
}  // namespace amr::sphinx
