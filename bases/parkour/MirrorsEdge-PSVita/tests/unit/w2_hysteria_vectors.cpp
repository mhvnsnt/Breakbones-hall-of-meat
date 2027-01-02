#include "w2_hysteria_vectors.h"

#include "core/game.h"
#include "core/kismet.h"
#include "core/npc_notifies.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/ui_bridge.h"
#include "core/weapon_contact.h"
#include "core/world.h"

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace amr {
namespace {

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

template<class T>
T& scalar(World& w, Object* o, const char* name, PropKind kind) {
    auto* p = w.prop_of(o, name);
    check(p && p->pk == kind && p->elem_size == sizeof(T), name);
    return *reinterpret_cast<T*>(o->props + p->offset);
}

Object* exported(const ScenarioFrame& f, const char* package, int number) {
    for (const auto& pkg : f.linker->packages())
        if (pkg->name() == package) {
            Object* o = f.linker->resolve(pkg.get(), number);
            check(o && o->props, "missing cooked vector export");
            return o;
        }
    throw std::runtime_error("missing cooked vector package");
}

void tick(World& w, Object* pawn, float dt) {
    check(w.event_parms(pawn, "CheckHysteriaMode", [&](Function* fn, uint8_t* parms) {
        for (auto* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float)
                put_float(parms + p->offset, dt);
    }), "cooked CheckHysteriaMode failed");
}

struct StateRestore {
    Object* actor;
    StateFrame* prior;
    StateFrame staged;
    StateRestore(World& w, Object* a, State* state) : actor(a), prior(a->state) {
        staged.owner = const_cast<Vm*>(&w.vm());
        staged.state = state;
        staged.next_owner = prior;
        actor->state = &staged;
    }
    ~StateRestore() { actor->state = prior; }
};

constexpr std::array<const char*, 7> state_fields{
    "bInHysteriaMode", "bHysteriaPlaying", "bHysteriaTriggered", "bEverAboveRetriggerHealth",
    "bCanHysteriaRetrigger", "bMatchHysteriaModeCondition", "bDeferredLeaveHysteriaMode",
};

bool found(const std::string& line, const char* needle) { return line.find(needle) != std::string::npos; }

void verify_script_tick(const ScenarioFrame& f, Object* manager, Object* horse, std::istream& row) {
    auto& w = *f.world;
    Object* pawn = f.game->pawn;
    int health = 0;
    bool permission, enable, anytime, cinematic, cheat, dead, horse_combo;
    float left, duration, delta;
    int counter;
    row >> health >> permission >> enable >> anytime >> cinematic >> cheat >> dead >> horse_combo
        >> left >> duration >> delta >> counter;
    std::array<bool, 7> inputs{}, expect{};
    for (bool& bit : inputs) row >> bit;
    for (bool& bit : expect) row >> bit;
    float want_left;
    int want_counter;
    std::string want_event;
    float trigger, reactive;
    row >> want_left >> want_counter >> trigger >> reactive;
    check(w.get_float(pawn, "TriggrHealth") == trigger && w.get_float(pawn, "ReactiveHealth") == reactive,
          "incorrect fixture thresholds");
    check(bool(row), "malformed tick vector");

    scalar<int32_t>(w, pawn, "Health", PropKind::Int) = health;
    w.set_bool(pawn, "bCanHysteria", permission);
    w.set_bool(pawn, "bEnableHysteria", enable);
    w.set_bool(pawn, "bActivateHysterialAnytime", anytime);
    w.set_float(pawn, "HysteriaLeftTime", left);
    w.set_float(pawn, "HysteriaDuration", duration);
    scalar<int32_t>(w, pawn, "HysteriaClockCounter", PropKind::Int) = counter;
    w.set_bool(manager, "bCanHysteria", cheat);
    w.set_bool(f.game->player_input, "bDisableInputInCinematic", cinematic);
    for (size_t i = 0; i < inputs.size(); ++i) w.set_bool(pawn, state_fields[i], inputs[i]);
    w.set_bool(pawn, "bOnQuitHysteriaMode", false);

    w.set_byte(horse, "CurrentComboState", 3);
    w.set_object(pawn, "Weapon", horse_combo ? horse : nullptr);
    auto* dead_state = dead ? f.linker->find("AliceGame.AlicePlayerController.Dead", "State") : nullptr;
    check(!dead || (dead_state && dead_state->kind == ObjKind::State), "missing cooked Dead state");
    const auto* old_state = w.script_state(f.game->player_controller);
    StateRestore control(w, f.game->player_controller,
                         dead_state ? static_cast<State*>(dead_state) : old_state ? old_state->state : nullptr);

    auto* evt = exported(f, "Chapter1_W2_RR_02_S", 995);
    scalar<int32_t>(w, evt, "TriggerCount", PropKind::Int) = 0;
    const auto& trace = w.kismet()->trace_lines();
    const auto begin = trace.size();
    tick(w, pawn, delta);
    for (size_t i = 0; i < expect.size(); ++i) check(w.get_bool(pawn, state_fields[i]) == expect[i], state_fields[i]);
    check(w.get_float(pawn, "HysteriaLeftTime") == want_left, "incorrect remaining time");
    const int32_t actual_counter = scalar<int32_t>(w, pawn, "HysteriaClockCounter", PropKind::Int);
    if (actual_counter != want_counter)
        throw std::runtime_error("incorrect clock counter " + std::to_string(actual_counter) +
                                 ", expected " + std::to_string(want_counter));
    std::vector<std::string> logical;
    bool finished = false;
    for (size_t i = begin; i < trace.size(); ++i) {
        const auto& line = trace[i].second;
        if (found(line, "HUD HysteriaReady")) logical.emplace_back("HysteriaReady");
        if (found(line, "HUD CancelHysteriaReady")) logical.emplace_back("CancelHysteriaReady");
        if (auto pos = line.find("HUD CancelHysteriaCount "); pos != std::string::npos)
            logical.push_back("CancelHysteriaCount:" + line.substr(pos + std::strlen("HUD CancelHysteriaCount ")));
        if (found(line, "EC_Hysteria.Started")) {
            check(found(line, "active=0 playing=0"), "Started not before active and playing");
            logical.emplace_back("EC_Hysteria.Started");
        }
        if (found(line, "EC_Hysteria.Finished")) {
            check(found(line, "active=1"), "Finished not before active was cleared");
            if (inputs[1] && found(line, "playing=0")) logical.emplace_back("StopHysteriaMode");
            logical.emplace_back("EC_Hysteria.Finished");
            finished = true;
        }
    }
    if (!finished && inputs[0] && inputs[1] && !expect[1])
        logical.emplace_back("StopHysteriaMode");
    std::vector<std::string> expected;
    while (row >> want_event) expected.push_back(want_event);
    if (expected != logical) {
        for (const auto& line : logical) std::cerr << "logical " << line << '\n';
        throw std::runtime_error("wrong ordered logical events");
    }
}

struct NotifyRow { Object* notify; float time; };
std::vector<NotifyRow> clip_notifies(World& w, Object* clip) {
    Property* p = w.prop_of(clip, "Notifies");
    auto* inner = prop_inner(p);
    auto* type = prop_struct_type(inner);
    check(p && p->pk == PropKind::Array && inner && type, "missing clip notify array");
    const auto& a = *reinterpret_cast<ScriptArray*>(clip->props + p->offset);
    auto* time = type->find_prop(names().make("Time"));
    auto* notify = type->find_prop(names().make("Notify"));
    check(time && notify, "invalid clip notify structure");
    std::vector<NotifyRow> rows;
    for (int i = 0; i < a.num; ++i) {
        uint8_t* entry = static_cast<uint8_t*>(a.data) + size_t(i) * prop_element_stride(inner);
        NotifyRow row{};
        std::memcpy(&row.notify, entry + notify->offset, sizeof row.notify);
        std::memcpy(&row.time, entry + time->offset, sizeof row.time);
        if (row.notify) rows.push_back(row);
    }
    return rows;
}

void check_radius(World& w, Object* dummy, const std::string& socket, float sec, float reach,
                  float damage, int knockback, int strength, float interval, int hits) {
    check(w.get_bool(dummy, "bRadiusAttackCollisionTestActive"), "dummy radius not active");
    check(names().str(w.get_name(dummy, "RadiusAttackSocket")) == socket &&
          w.get_float(dummy, "RadiusDamageLeftTime") == sec &&
          w.get_float(dummy, "RadiusDamageLength") == reach &&
          w.get_float(dummy, "RadiusDamageValue") == damage &&
          scalar<int32_t>(w, dummy, "CurrentKnockBackParamID", PropKind::Int) == knockback &&
          w.get_byte(dummy, "CurrentDamageStrength") == strength &&
          w.get_float(dummy, "RadiusDamageRetriggerTime") == interval &&
          scalar<int32_t>(w, dummy, "RadiusDamageMaxTriggerCount", PropKind::Int) == hits, "wrong dummy radius arguments");
}

void check_slomo(World& w, uint64_t before, World::SlomoSubmission want) {
    const auto actual = w.last_slomo_submission();
    check(w.slomo_submissions() == before + 1 && actual.min_scale == want.min_scale &&
          actual.decrease == want.decrease && actual.freeze == want.freeze &&
          actual.increase == want.increase && actual.priority == want.priority, "wrong slomo submission");
}

void verify_radius(const ScenarioFrame& f, std::istream& row, Object* dummy) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    bool owned, old_rumble, new_rumble, old_active, new_active;
    row >> owned >> old_rumble >> new_rumble >> old_active >> new_active;
    check(bool(row), "malformed native vector");
    w.set_object(pawn, "DummyWeapon", owned ? dummy : nullptr);
    w.set_bool(pawn, "ActivateRumbleOnWeaponHit", old_rumble);
    w.set_bool(dummy, "bRadiusAttackCollisionTestActive", old_active);
    w.set_bool(dummy, "bMeleeAttackCollisionTestActive", true);
    w.set_weapon_hit_rumble_damage(pawn, 12.f);
    auto* previous = w.get_object(dummy, "RadiusAttackActorList");
    const auto submissions = w.slomo_submissions();
    const auto& trace = w.kismet()->trace_lines();
    const size_t start = trace.size();
    check(w.event_parms(pawn, "TriggerEnterHysteriaRadiusDamage", {}, {}, true), "native Hysteria call failed");
    check(w.get_bool(pawn, "ActivateRumbleOnWeaponHit") == new_rumble &&
          w.weapon_hit_rumble_damage(pawn) == 12.f &&
          w.get_bool(dummy, "bRadiusAttackCollisionTestActive") == new_active &&
          w.get_bool(dummy, "bMeleeAttackCollisionTestActive"), "radius flag write clobbered an unrelated field");
    if (owned) {
        std::string socket;
        float sec, reach, damage, interval;
        int knockback, strength, hits;
        World::SlomoSubmission want;
        row >> socket >> sec >> reach >> damage >> knockback >> strength >> interval >> hits
            >> want.min_scale >> want.decrease >> want.freeze >> want.increase >> want.priority;
        check(bool(row), "missing native setup vector");
        check_radius(w, dummy, socket, sec, reach, damage, knockback, strength, interval, hits);
        check_slomo(w, submissions, want);
        auto* tracker = w.get_object(dummy, "RadiusAttackActorList");
        check(tracker && tracker->outer == dummy && tracker != w.get_object(dummy, "MeleeAttackActorList"),
              "radius tracker is not separately weapon-owned");
        int order = 0;
        for (size_t i = start; i < trace.size(); ++i) {
            const auto& line = trace[i].second;
            if (found(line, "Hysteria native dispatched radius light"))
                check(++order == 1, "light out of order");
            if (found(line, "Alice dummy weapon initial radius ray"))
                check(++order == 2, "surface ray out of order");
            if (found(line, "Hysteria native submitted slomo"))
                check(++order == 3, "slomo out of order");
        }
        check(order == 3, "missing native dispatch stages");
    } else {
        check(trace.size() == start && w.slomo_submissions() == submissions &&
              w.get_object(dummy, "RadiusAttackActorList") == previous, "null dummy dispatched an effect");
    }
    w.set_object(pawn, "DummyWeapon", dummy);
}

void verify_clip(const ScenarioFrame& f, Object* dummy, std::istream& row) {
    auto& w = *f.world;
    int clip_id, radial_id, slomo_id, knockback, hits;
    float radial_time, slomo_time, effect_time, sec, reach;
    std::string name, weapon, socket, strength;
    bool attached, damage_authored;
    World::SlomoSubmission want;
    row >> clip_id >> name >> radial_id >> radial_time >> weapon >> socket >> sec >> reach
        >> damage_authored >> knockback >> strength >> hits >> slomo_id >> slomo_time
        >> want.min_scale >> want.decrease >> want.freeze >> want.increase >> effect_time >> attached;
    check(bool(row) && !damage_authored && strength == "EDSTR_Heavy", "invalid cooked clip vector");
    auto* clip = exported(f, "AliceGame", clip_id);
    check(names().str(w.get_name(clip, "SequenceName")) == name, "wrong sequence name");
    Object *radial = nullptr, *slomo = nullptr, *particle = nullptr;
    for (const auto& item : clip_notifies(w, clip)) {
        auto* notify = item.notify;
        if (notify->export_index == radial_id - 1) {
            check(item.time == radial_time, "wrong radial notify time");
            radial = notify;
        } else if (notify->export_index == slomo_id - 1) {
            check(item.time == slomo_time, "wrong slomo notify time");
            slomo = notify;
        } else if (item.time == effect_time) {
            particle = notify;
        }
    }
    check(radial && slomo && particle, "missing cooked Hysteria notify");
    check(w.get_bool(particle, "bAttach") == attached, "wrong Hysteria particle attachment");
    for (auto* notify : {radial, slomo}) {
        auto* selected = scalar<Object*>(w, notify, "WeaponClass", PropKind::Class);
        check(selected && selected->path() == "AliceGame." + weapon, "wrong authored weapon selection");
    }
    check(w.get_float(radial, "RadiusDamageValue") == w.get_float(radial->cls->cdo, "RadiusDamageValue"),
          "unexpected authored radius damage override");
    auto* equipped = w.get_object(f.game->pawn, "Weapon");
    check(npc_native_notify(w, f.game->pawn, radial), "clip radius dispatch failed");
    check_radius(w, dummy, socket, sec, reach, w.get_float(radial->cls->cdo, "RadiusDamageValue"),
                 knockback, 3, w.get_float(radial, "RetriggerTime"), hits);
    const auto slomo_before = w.slomo_submissions();
    want.priority = w.get_byte(slomo, "Priority");
    check(alice_melee_prediction_notify(w, f.game->pawn, slomo), "clip slomo dispatch failed");
    check_slomo(w, slomo_before, want);
    check(w.get_object(f.game->pawn, "Weapon") == equipped, "clip replaced Alice's equipped weapon");
    w.set_object(f.game->pawn, "DummyWeapon", nullptr);
    check(alice_melee_prediction_notify(w, f.game->pawn, slomo) &&
          w.slomo_submissions() == slomo_before + 1,
          "missing authored dummy fell back to the equipped weapon");
    w.set_object(f.game->pawn, "DummyWeapon", dummy);
}

const ScriptArray& name_array(const Property* p, const uint8_t* props) {
    check(p && p->pk == PropKind::Array && prop_inner(p) && prop_inner(p)->pk == PropKind::Name,
          "missing reflected name array");
    return *reinterpret_cast<const ScriptArray*>(props + p->offset);
}

std::vector<Object*> object_rows(const Property* p, const uint8_t* props) {
    std::vector<Object*> result;
    check(p && prop_inner(p) && (prop_inner(p)->pk == PropKind::Object ||
                                prop_inner(p)->pk == PropKind::Component), "missing reflected object array");
    const auto& a = *reinterpret_cast<const ScriptArray*>(props + p->offset);
    for (int i = 0; i < a.num; ++i) result.push_back(static_cast<Object**>(a.data)[i]);
    return result;
}

int export_id(const Object* o) { return o ? o->export_index + 1 : 0; }

void verify_archetype(const ScenarioFrame& f, std::istream& row) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    int game_cdo, cache_index, id, particle, enter, mesh, n;
    bool allowed, enabled, recover;
    float duration, trigger, reactive;
    row >> game_cdo >> cache_index >> id >> allowed >> enabled >> recover >> duration >> trigger >> reactive
        >> particle >> enter >> mesh >> n;
    check(bool(row) && n >= 0, "invalid archetype vector");
    auto* cdo = exported(f, "AliceGame", game_cdo);
    check(f.game->game->cls->cdo == cdo, "wrong live game CDO");
    auto* cache = w.prop_of(cdo, "AliceCachedArcheType");
    check(cache && cache_index >= 0, "missing cooked spawn cache");
    Object* cached = nullptr;
    if (cache->pk == PropKind::Array) {
        const auto entries = object_rows(cache, cdo->props);
        cached = entries.at(cache_index);
    } else {
        check(cache->pk == PropKind::Object && cache_index < cache->array_dim, "invalid cooked spawn cache");
        std::memcpy(&cached, cdo->props + cache->offset + cache_index * cache->elem_size, sizeof cached);
    }
    check(cached == exported(f, "AliceGame", id) && pawn->archetype == cached, "wrong live spawn template");
    check(w.get_bool(pawn, "bCanHysteria") == allowed && w.get_bool(pawn, "bEnableHysteria") == enabled &&
          w.get_bool(pawn, "bRecoverHealth") == recover, "live archetype flags lost");
    check(w.get_float(pawn, "HysteriaDuration") == duration && w.get_float(pawn, "TriggrHealth") == trigger &&
          w.get_float(pawn, "ReactiveHealth") == reactive, "live thresholds/duration lost");
    auto* live_mesh = apt::property(pawn, "Mesh").object();
    check(live_mesh && (live_mesh == exported(f, "AliceGame", mesh) ||
                        live_mesh->archetype == exported(f, "AliceGame", mesh)), "wrong live mesh template");
    check(export_id(w.get_object(pawn, "HysteriaParticle")) == particle &&
          export_id(w.get_object(pawn, "EnterHysteriaParticle")) == enter, "wrong live Hysteria particles");
    const auto& clips = name_array(w.prop_of(pawn, "TriggerAnimSequence"), pawn->props);
    check(clips.num == n, "wrong live trigger clip count");
    for (int i = 0; i < n; ++i) {
        std::string name;
        row >> name;
        check(names().str(static_cast<const Name*>(clips.data)[i]) == name, "wrong live trigger clip order");
    }
}

void verify_selection(const ScenarioFrame& f, std::istream& row, Object* move) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    int draw, draws, index, radial, count;
    float radial_time;
    std::string expected, prior;
    row >> draw >> draws >> index >> expected >> radial >> radial_time >> prior >> count;
    check(bool(row) && count >= 0, "invalid selection vector");
    auto* anim_prop = w.prop_of(move, "Anim");
    auto* anim_type = prop_struct_type(anim_prop);
    check(anim_type, "missing move animation config");
    const auto& anim = name_array(anim_type->find_prop(names().make("AnimationNames")),
                                  move->props + anim_prop->offset);
    check(anim.num == 1, "unexpected cooked configured move shape");
    if (prior != "-") static_cast<Name*>(anim.data)[0] = names().make_split(prior);

    auto* prop = w.prop_of(pawn, "TriggerAnimSequence");
    auto& clips = const_cast<ScriptArray&>(name_array(prop, pawn->props));
    struct RestoreClips {
        ScriptArray& field;
        ScriptArray saved;
        ~RestoreClips() { array_free(field); field = saved; }
    } restore{clips, clips};
    clips = {};
    array_resize(clips, count, sizeof(Name));
    for (int i = 0; i < count; ++i) {
        std::string clip;
        row >> clip;
        static_cast<Name*>(clips.data)[i] = names().make_split(clip);
    }
    // Invert the CRT recurrence to inject a draw without a production RNG hook.
    constexpr uint32_t inverse = 0xb9b33155u;
    static_assert(inverse * 214013u == 1u);
    const uint32_t next = uint32_t(draw < 0 ? 123 : draw) << 16;
    const uint32_t seed = (next - 2531011u) * inverse;
    core_natives_seed(seed);
    const auto& trace = w.kismet()->trace_lines();
    const auto first_trace = trace.size();
    check(w.event_parms(move, "SpecialMoveStarted", [](Function* fn, uint8_t* parms) {
        check(export_id(fn) == 12442 && !(fn->func_flags & FUNC_Native) && !fn->script.empty(),
              "expected cooked Hysteria move");
        auto* forced = fn->find_prop(names().make("bForced"));
        check(forced, "missing forced move argument");
        bool_set(forced, parms + forced->offset, true);
    }), "Hysteria move start failed");
    check(core_natives_crt_state() == (draws ? next : seed), "wrong CRT draw count");
    const auto selected = static_cast<const Name*>(anim.data)[0];
    check(names().str(selected) == expected, "wrong selected Hysteria clip");
    if (index >= 0) check(scalar<int32_t>(w, move, "Index", PropKind::Int) == index, "wrong selected index");
    if (radial) {
        auto* mesh = apt::property(pawn, "Mesh").object();
        check(mesh && mesh->props, "missing live skeletal mesh component");
        bool mounted = false;
        for (auto* set : object_rows(w.prop_of(mesh, "AnimSets"), mesh->props)) {
            if (!set || !set->props) continue;
            for (auto* clip : object_rows(w.prop_of(set, "Sequences"), set->props)) {
                if (!clip || w.get_name(clip, "SequenceName") != selected) continue;
                for (auto notify : clip_notifies(w, clip))
                    if (export_id(notify.notify) == radial && notify.time == radial_time) mounted = true;
            }
        }
        check(mounted, "selected radial notify not mounted at expected clip time");
        bool played = false;
        for (size_t i = first_trace; i < trace.size(); ++i) {
            const auto& line = trace[i].second;
            const auto clip = line.find(" clip " + expected + " length ");
            if (found(line, "PlayConfigAnim") && clip != std::string::npos)
                played |= std::stof(line.substr(clip + expected.size() + 14)) > 0.f;
        }
        check(played, "selected Hysteria clip was not bound to playback");
    }
}

// Observe the cooked entry and timer scripts at their call boundaries. Keep the
// real sound and timer natives. The move probe returns false to also verify
// that an admitted but failed move never retries through the fallback branch.
struct DispatchProbe {
    Vm& vm;
    Object* pawn;
    std::vector<std::string> calls;
    Object* particle = nullptr;
    Vec3 location{};
    Rot3 rotation{};
    bool destroy = false;
    std::string timer;
    float seconds = 0.f;
    bool loop = false;
    int move = 0, sound = 0;
    bool forced = false;
    struct Binding { Function* fn; NativeFn previous; uint32_t flags; };
    std::vector<Binding> bindings;
    static DispatchProbe* active;

    DispatchProbe(World& w, Object* p) : vm(const_cast<Vm&>(w.vm())), pawn(p) {
        active = this;
        bind("Engine.Actor.PlaySound", [](Vm& vm, Frame& f, Object* o, uint8_t* result) {
            if (o == active->pawn) {
                Frame args = f;
                active->sound = export_id(vm.get_object(args));
                active->calls.emplace_back("PlaySound");
            }
            active->bindings[0].previous(vm, f, o, result);
        });
        bind("Engine.Actor.SetTimer", [](Vm& vm, Frame& f, Object* o, uint8_t* result) {
            if (o == active->pawn) {
                Frame args = f;
                const float seconds = vm.get_float(args);
                const bool loop = vm.get_bool(args);
                auto name = names().str(vm.get_name(args));
                if (name == "PlayEnterHysteriaEffect2" || name == "PlayEnterHysteriaEffect3") {
                    check(!vm.get_object(args) && !vm.last_parm_given(), "fallback supplied a separate timer target");
                    active->timer = name;
                    active->seconds = seconds;
                    active->loop = loop;
                    active->calls.emplace_back("SetTimer");
                }
            }
            active->bindings[1].previous(vm, f, o, result);
        });
        bind("AliceGame.AliceGamePawn.DoSpecialMove", [](Vm& vm, Frame& f, Object* o, uint8_t* result) {
            const int move = vm.get_byte(f);
            const bool forced = vm.get_bool(f);
            vm.get_object(f);
            vm.get_int(f);
            vm.finish(f);
            if (o == active->pawn) {
                active->move = move;
                active->forced = forced;
                active->calls.emplace_back("DoSpecialMove");
            }
            if (result) put_bool(result, false);
        });
        bind("AliceGame.AlicePawn.PlayParticle", [](Vm& vm, Frame& f, Object* o, uint8_t*) {
            Vec3 location;
            Rot3 rotation;
            vm.get_struct(f, &location, sizeof location);
            vm.get_struct(f, &rotation, sizeof rotation);
            auto* particle = vm.get_object(f);
            const bool destroy = vm.get_bool(f);
            check(!vm.get_object(f), "particle used a base");
            vm.finish(f);
            if (o == active->pawn) {
                active->location = location;
                active->rotation = rotation;
                active->particle = particle;
                active->destroy = destroy;
                active->calls.emplace_back("PlayParticle");
            }
        });
        bind("AliceGame.AlicePawn.TriggerEnterHysteriaRadiusDamage", [](Vm& vm, Frame& f, Object* o, uint8_t* result) {
            if (o == active->pawn) active->calls.emplace_back("TriggerEnterHysteriaRadiusDamage");
            active->bindings[4].previous(vm, f, o, result);
        });
    }
    ~DispatchProbe() {
        for (const auto& b : bindings) {
            b.fn->func_flags = b.flags;
            vm.register_native(b.fn->path(), b.previous);
        }
        active = nullptr;
    }
    void bind(const char* path, NativeFn probe) {
        auto* fn = static_cast<Function*>(vm.linker().find(path, "Function"));
        check(fn, path);
        bindings.push_back({fn, vm.native_of(fn), fn->func_flags});
        check(vm.register_native(path, probe), path);
        fn->func_flags |= FUNC_Native;
    }
};
DispatchProbe* DispatchProbe::active = nullptr;

bool can_play(World& w, Object* pawn) {
    bool result = false;
    check(w.event_parms(pawn, "CanPlayHysteriaAnim", [](Function* fn, uint8_t*) {
        check(export_id(fn) == 4640 && !(fn->func_flags & FUNC_Native) && !fn->script.empty(),
              "expected cooked Hysteria animation predicate");
    }, [&](Function* fn, const uint8_t* parms) {
        result = bool_get(fn->return_prop, parms + fn->return_prop->offset);
    }), "animation predicate failed");
    return result;
}

void clear_fallback(World& w, Object* pawn) {
    for (const char* timer : {"PlayEnterHysteriaEffect2", "PlayEnterHysteriaEffect3"})
        w.clear_timer(pawn, names().make(timer), pawn);
}

void verify_dispatch(const ScenarioFrame& f, const std::string& rule, std::istream& row) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    const auto slomo = w.slomo_submissions();
    clear_fallback(w, pawn);
    DispatchProbe probe(w, pawn);
    if (rule == "particle") {
        std::string callback;
        Vec3 loc;
        Rot3 rot;
        int particle, radius;
        bool destroy;
        row >> callback >> loc.x >> loc.y >> loc.z >> rot.pitch >> rot.yaw >> rot.roll >> particle >> destroy >> radius;
        check(bool(row), "invalid particle vector");
        const auto old_loc = w.get_vec(pawn, "Location");
        const auto old_rot = w.get_rot(pawn, "Rotation");
        w.set_bool(pawn, "bInHysteriaMode", false);
        w.set_vec(pawn, "Location", loc);
        w.set_rot(pawn, "Rotation", rot);
        const bool ran = w.event(pawn, callback.c_str());
        w.set_vec(pawn, "Location", old_loc);
        w.set_rot(pawn, "Rotation", old_rot);
        check(ran && probe.calls == std::vector<std::string>{"PlayParticle", "TriggerEnterHysteriaRadiusDamage"},
              "third callback order differed");
        check(probe.location.x == loc.x && probe.location.y == loc.y && probe.location.z == loc.z &&
              probe.rotation.pitch == rot.pitch && probe.rotation.yaw == rot.yaw && probe.rotation.roll == rot.roll &&
              probe.destroy == destroy && export_id(probe.particle) == particle &&
              w.slomo_submissions() == slomo + radius, "third callback arguments differed");
        return;
    }
    int move = 0, sound, radius;
    float seconds;
    bool forced = false, loop, can_switch = false;
    std::string callback, name, target;
    std::vector<std::string> expected;
    if (rule == "entry") {
        row >> can_switch >> move >> forced;
        callback = "EntryHysteriaMode";
        expected = can_switch ? std::vector<std::string>{"DoSpecialMove", "PlayParticle"} :
                               std::vector<std::string>{"PlaySound", "SetTimer", "PlayParticle"};
        w.set_bool(pawn, "bCanCombat", can_switch);
        w.set_bool(pawn, "bInHysteriaMode", false);
        check(can_play(w, pawn) == can_switch, "typed controller veto differed");
    } else {
        row >> callback;
        expected = {"PlaySound", "SetTimer"};
    }
    row >> sound >> seconds >> loop >> name >> target >> radius;
    check(bool(row) && target == "self", "invalid timer vector");
    check(w.event(pawn, callback.c_str()), "cooked entry/timer script failed");
    check(probe.calls == expected && probe.move == move && probe.forced == forced && probe.sound == sound &&
          probe.seconds == seconds && probe.loop == loop && probe.timer == (name == "-" ? "" : name) &&
          w.slomo_submissions() == slomo + radius, "entry/timer ordered calls differed");
    if (rule == "entry") check(!probe.particle, "Wonderland regular Hysteria particle is not None");
    for (const char* timer : {"PlayEnterHysteriaEffect2", "PlayEnterHysteriaEffect3"}) {
        const auto key = names().make(timer);
        check(w.timer_rate(pawn, key, pawn) == (timer == name ? seconds : 0.f), "wrong self timer armed");
        if (timer == name) check(w.timer_count(pawn, key, pawn) == 0.f, "timer starts with elapsed time");
    }
    clear_fallback(w, pawn);
}

void verify_recovery(const ScenarioFrame& f, std::istream& row) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    int hp, max;
    bool recover;
    row >> hp >> max >> recover;
    check(bool(row) && w.get_bool(pawn, "bRecoverHealth") == recover, "wrong live recovery flag");
    scalar<int32_t>(w, pawn, "Health", PropKind::Int) = hp;
    scalar<int32_t>(w, pawn, "HealthMax", PropKind::Int) = max;
    w.set_float(pawn, "HealthRegen", 19.f);
    const auto* wait = w.prop_of(pawn, "HealthRegenWaitCount");
    check(wait && wait->elem_size == 4, "missing regen delay");
    constexpr uint32_t sentinel = 0x3f800000;
    std::memcpy(pawn->props + wait->offset, &sentinel, sizeof sentinel);
    auto unchanged = [&] {
        return scalar<int32_t>(w, pawn, "Health", PropKind::Int) == hp &&
               w.get_float(pawn, "HealthRegen") == 19.f &&
               !std::memcmp(pawn->props + wait->offset, &sentinel, sizeof sentinel);
    };
    w.set_bool(pawn, "bInHysteriaMode", false);
    w.set_bool(pawn, "bRecoverHealthAtHysterialBegin", true);
    check(w.event(pawn, "EntryHysteriaMode") && w.get_bool(pawn, "bInHysteriaMode") && unchanged(),
          "entry recovered health with recovery disabled");
    const auto effect2 = names().make("PlayEnterHysteriaEffect2");
    check(w.timer_rate(pawn, effect2, pawn) == .25f, "entry did not arm fallback timer");
    w.set_bool(pawn, "bRecoverHealthAtHysterialBegin", false);
    check(w.event(pawn, "LeaveHysteriaMode") && !w.get_bool(pawn, "bInHysteriaMode") && unchanged(),
          "exit recovered health with recovery disabled");
    check(w.timer_rate(pawn, effect2, pawn) == .25f, "leave cancelled fallback timer");
    clear_fallback(w, pawn);
}

}  // namespace

void run_hysteria_vectors(const ScenarioFrame& f, bool archetype) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    auto* manager = w.get_object(f.game->player_controller, "CheatManager");
    check(manager && manager->outer == f.game->player_controller &&
          w.get_bool(manager, "bCanHysteria"), "missing cooked standalone Hysteria guard");
    auto* dummy = w.get_object(pawn, "DummyWeapon");
    auto* equipped = w.get_object(pawn, "Weapon");
    auto* horse = w.new_subobject(f.linker->find_class("AliceGame.HobbyHorse"), pawn);
    check(dummy && horse, "missing weapon fixtures");
    // TV-0030 uses the generic CDO, not the live W2 Coalesced threshold.
    auto* cdo = pawn->cls->cdo;
    Object* move = nullptr;
    if (archetype) {
        move = w.new_subobject(f.linker->find_class("AliceGame.ASM_Hysteria"), pawn);
        check(move, "missing Hysteria special move fixture");
        w.set_object(move, "PawnOwner", pawn);
    } else {
        w.set_float(pawn, "TriggrHealth", 20.f);
        w.set_float(pawn, "ReactiveHealth", 50.f);
    }
    const char* prefix = archetype ? "TV-0030-archetype " : "TV-0030 ";
    std::string line;
    unsigned count = 0, failures = 0;
    while (std::getline(std::cin, line)) {
        std::istringstream row(line);
        std::string rule, id;
        row >> rule >> id;
        try {
            if (rule == "press") {
                int health;
                bool active, anytime, prior, expected;
                row >> health >> active >> anytime >> prior >> expected;
                check(bool(row), "invalid press vector");
                scalar<int32_t>(w, pawn, "Health", PropKind::Int) = health;
                w.set_bool(pawn, "bInHysteriaMode", active);
                w.set_bool(pawn, "bActivateHysterialAnytime", anytime);
                w.set_bool(pawn, "bHysteriaTriggered", prior);
                check(w.event(pawn, "TriggerHysteria"), "cooked TriggerHysteria failed");
                check(w.get_bool(pawn, "bHysteriaTriggered") == expected &&
                      w.get_bool(pawn, "bInHysteriaMode") == active, "press did not preserve the separate phase");
            } else if (rule == "tick") {
                verify_script_tick(f, manager, horse, row);
            } else if (rule == "native") {
                verify_radius(f, row, dummy);
            } else if (rule == "clip") {
                verify_clip(f, dummy, row);
            } else if (archetype && rule == "archetype") {
                verify_archetype(f, row);
            } else if (archetype && rule == "select") {
                verify_selection(f, row, move);
            } else if (archetype && (rule == "entry" || rule == "timer" || rule == "particle")) {
                verify_dispatch(f, rule, row);
            } else if (archetype && rule == "predicate") {
                bool expected;
                row >> expected;
                auto* pc = w.get_object(pawn, "Controller");
                w.set_object(pawn, "Controller", nullptr);
                bool actual = can_play(w, pawn);
                w.set_object(pawn, "Controller", pc);
                check(actual == expected, "untyped controller animation predicate differed");
            } else if (archetype && rule == "recovery") {
                verify_recovery(f, row);
            } else throw std::runtime_error("unknown Hysteria vector rule");
        } catch (const std::exception& e) {
            std::cerr << prefix << id << " FAIL " << e.what() << '\n';
            ++failures;
            continue;
        }
        std::cout << prefix << id << " PASS\n";
        ++count;
    }
    check(count == (archetype ? 19 : 31) && !failures, "incomplete TV-0030 Hysteria matrix");
    w.set_object(pawn, "Weapon", equipped);
    w.set_bool(pawn, "bCanHysteria", false);
    w.set_bool(pawn, "bInHysteriaMode", false);
    w.set_bool(pawn, "bHysteriaPlaying", false);
    w.set_bool(dummy, "bRadiusAttackCollisionTestActive", false);
    w.set_bool(dummy, "bMeleeAttackCollisionTestActive", false);
    w.set_float(dummy, "RadiusDamageLeftTime", -1.f);
    scalar<int32_t>(w, pawn, "Health", PropKind::Int) = 100;
    if (!archetype) {
        w.set_float(pawn, "TriggrHealth", w.get_float(cdo, "TriggrHealth"));
        w.set_float(pawn, "ReactiveHealth", w.get_float(cdo, "ReactiveHealth"));
    }
}

}  // namespace amr
