#include "w2_cp_fixture.h"
#include "w2_hysteria_vectors.h"
#include "core/game.h"
#include "core/player.h"
#include "core/kismet.h"
#include "core/level_collision.h"
#include "core/natives_kynapse.h"
#include "core/natives_engine.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/ui_bridge.h"
#include "core/ue_math.h"
#include "core/world.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace amr;

namespace {
constexpr const char* map = "Chapter1_W2_P";
constexpr const char* hub = "Chapter1_W2_HUB_01_S";
constexpr const char* rr1 = "Chapter1_W2_RR_01_S";
constexpr const char* rr2 = "Chapter1_W2_RR_02_S";
constexpr const char* rr3 = "Chapter1_W2_RR_03_S";
constexpr const char* npc = "Chapter1_W2_RR_02_NPC";

class Host final : public ScenarioHost {
public:
    bool zero_reopens = false;
    World* diagnostic_world = nullptr;
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& line) override {
        if (line == "gameplay package reopens 0") zero_reopens = true;
        std::cout << line << '\n';
    }
    void error(const std::string& line) override {
        std::cerr << line << '\n';
        if (diagnostic_world && line.rfind("Sphinx: ", 0) == 0)
            for (const auto& [message, occurrences] : diagnostic_world->event_errors())
                std::cerr << occurrences << ' ' << message << '\n';
    }
};

void require(bool condition, const char* why) {
    if (!condition) throw std::runtime_error(why);
}

int32_t health_field(const ScenarioFrame& f, const char* field) {
    const auto* p = f.world->prop_of(f.game->pawn, field);
    require(p && p->pk == PropKind::Int, "missing cooked health field");
    int32_t n = 0;
    std::memcpy(&n, f.game->pawn->props + p->offset, sizeof n);
    return n;
}

void verify_health(const ScenarioFrame& f, int32_t expected, int32_t maximum) {
    const int32_t hp = health_field(f, "Health"), cap = health_field(f, "HealthMax");
    const float regen = f.world->get_float(f.game->pawn, "HealthRegen");
    if (hp != expected || cap != maximum || regen != float(expected))
        throw std::runtime_error("authored health at fixture f" + std::to_string(f.frame) +
                                 ": hp=" + std::to_string(hp) + " max=" + std::to_string(cap) +
                                 " regen=" + std::to_string(regen) + " expected hp=" + std::to_string(expected));
}

Object* find(const ScenarioFrame& f, const char* package, int index) {
    for (const auto& pkg : f.linker->packages())
        if (pkg->name() == package) return f.linker->resolve(pkg.get(), index);
    return nullptr;
}

Object* object(const ScenarioFrame& f, const char* package, int index) {
    auto* o = find(f, package, index);
    if (!o) throw std::runtime_error(std::string("missing export ") + package + ':' + std::to_string(index));
    return o;
}

void receipt(const ScenarioFrame& f, const char* package, int index) {
    auto* o = object(f, package, index);
    std::cout << "fixture f" << f.frame << " " << package << ':' << index
              << " @0x" << std::hex << o->package->exports()[index-1].serial_offset << std::dec
              << ' ' << o->cls->path() << ' ' << o->path() << '\n';
}

void event(const ScenarioFrame& f, const char* package, int index) {
    receipt(f, package, index);
    auto* e = object(f, package, index);
    auto* originator = f.world->get_object(e, "Originator");
    const std::vector<int> out{0};
    require(f.world->kismet()->activate_event(e, originator ? originator : e->outer, f.game->pawn, &out),
            "authored event rejected");
}

void input(const ScenarioFrame& f, const char* package, int index, int pin = 0) {
    receipt(f, package, index);
    require(f.world->kismet()->activate_input(object(f, package, index), pin), "authored input rejected");
}

const std::array<const char*, 5> permits{
    "bCanClockBomb", "bCanHysteria", "bCanBlock", "bCanDeflect", "bCanDodge",
};

std::array<bool, 5> permit_state(const ScenarioFrame& f) {
    std::array<bool, 5> values{};
    for (size_t i = 0; i < permits.size(); ++i)
        values[i] = f.world->get_bool(f.game->pawn, permits[i]);
    return values;
}

void witness(const ScenarioFrame& f, int frame, const std::string& text) {
    const auto& lines = f.world->kismet()->trace_lines();
    if (std::none_of(lines.begin(), lines.end(), [&](const auto& line) {
            return line.first == frame && line.second.find(text) != std::string::npos;
        }))
        throw std::runtime_error("missing trace at f" + std::to_string(frame) + ": " + text);
}

int activations(const ScenarioFrame& f, const char* package, int index) {
    auto* o = object(f, package, index);
    auto* p = f.world->prop_of(o, "ActivateCount");
    require(p && p->pk == PropKind::Int, "missing ActivateCount");
    int32_t count = 0;
    std::memcpy(&count, o->props + p->offset, sizeof count);
    return count;
}

void death_inputs(const ScenarioFrame& f, size_t count, size_t from, size_t to) {
    const auto spawned = f.world->kismet()->spawned();
    require(spawned.size() == count, "unexpected Mini Grunt spawn count");
    for (size_t i = from; i < to; ++i) {
        // This is a staged death notification, not synthetic damage or a
        // counter write. The authored pawn-originator binding must accept it.
        require(f.world->kismet()->notify_death(spawned[i].pawn, f.game->pawn) == 1,
                "Mini Grunt death did not reach exactly one cooked listener");
        std::cout << "fixture f" << f.frame << " Mini Grunt death input " << i + 1 << '\n';
    }
}

float planar_delta(Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y); }

Object* object_variable(const ScenarioFrame& f, const char* package, int index) {
    auto* value = f.world->get_object(object(f, package, index), "ObjValue");
    require(value != nullptr, "unresolved object variable");
    return value;
}

void ability_cases(const ScenarioFrame& f) {
    auto& w = *f.world;
    Object* action = object(f, hub, 1986);
    auto* controller = f.game->player_controller;
    require(w.get_object(controller, "MyAlicePawn") == f.game->pawn, "wrong live Alice target");
    const auto authored = permit_state(f);
    auto* history_prop = w.prop_of(controller, "AbilityGot");
    require(history_prop && history_prop->pk == PropKind::Array, "missing ability history");
    const auto& history = *reinterpret_cast<const ScriptArray*>(controller->props + history_prop->offset);
    for (size_t i = 0; i < permits.size(); ++i) {
        w.set_byte(action, "AbilityToControl", uint8_t(4 + i));
        auto expected = permit_state(f);
        require(w.kismet()->activate_input(action, 0), "ability test grant rejected");
        const int acquired = history.num;
        for (bool add : {false, true}) {
            require(w.kismet()->activate_input(action, add ? 0 : 1), "ability test impulse rejected");
            expected[i] = add;
            require(permit_state(f) == expected, "ability Add/Remove corrupted a neighbor or missed its permit");
            require(history.num == acquired, "ability Remove or repeated Add changed acquisition history");
        }
    }
    // A real bHasImpulse on Add wins when Remove is the activated input.
    auto* inputs = w.prop_of(action, "InputLinks");
    auto* flags = prop_struct_type(prop_inner(inputs));
    auto* impulse = flags->find_prop(names().make("bHasImpulse"));
    auto* first = static_cast<uint8_t*>(reinterpret_cast<ScriptArray*>(action->props + inputs->offset)->data);
    bool_set(impulse, first + impulse->offset, true);
    require(w.kismet()->activate_input(action, 1), "simultaneous input test rejected");
    require(w.get_bool(f.game->pawn, "bCanDodge"), "Remove won over Add");
    bool_set(impulse, first + impulse->offset, false);
    w.set_object(controller, "MyAlicePawn", nullptr);
    require(w.kismet()->activate_input(action, 1), "missing-pawn action rejected");
    require(w.get_bool(f.game->pawn, "bCanDodge"), "missing-pawn action wrote the possessed pawn");
    w.set_object(controller, "MyAlicePawn", f.game->pawn);
    w.set_byte(action, "AbilityToControl", 7);
    for (size_t i = 0; i < permits.size(); ++i) w.set_bool(f.game->pawn, permits[i], authored[i]);
}
}

// Observe which authored cue CheckActors/Tick requests, without requiring
// audible playback in a headless fixture.
struct PadSoundProbe {
    PadSoundProbe(Vm& vm, Object* pad);
    ~PadSoundProbe();

    Vm& vm;
    Object* pad;
    NativeFn play_sound;
    std::vector<Object*> cues;
};
static PadSoundProbe* pad_sound_probe = nullptr;

static void observe_pad_sound(Vm& vm, Frame& frame, Object* self, uint8_t* result) {
    auto& probe = *pad_sound_probe;
    if (self == probe.pad) {
        Frame args = frame;
        probe.cues.push_back(vm.get_object(args));
    }
    probe.play_sound(vm, frame, self, result);
}

PadSoundProbe::PadSoundProbe(Vm& vm, Object* pad)
    : vm(vm), pad(pad), play_sound(vm.native_of(vm.find_function(pad, names().make("PlaySound")))) {
    require(play_sound && vm.register_native("Engine.Actor.PlaySound", observe_pad_sound),
            "cannot observe pad sounds");
    pad_sound_probe = this;
}

PadSoundProbe::~PadSoundProbe() {
    vm.register_native("Engine.Actor.PlaySound", play_sound);
    pad_sound_probe = nullptr;
}

static void mechanics_script_vectors(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto* alice = f.game->pawn;
    auto* pc = f.game->player_controller;
    const auto* cls = f.linker->find_class("Engine.SeqAct_Interp");
    std::vector<Object*> matinees;
    for (auto* object : f.linker->objects()) {
        if (object && object->kind == ObjKind::Object && object->props && object->is_a(cls) &&
            object->package && object->package->name() == rr3 &&
            !(object->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)))
            matinees.push_back(object);
    }
    require(matinees.size() >= 3, "missing RR_03 Matinee candidates");
    const auto by_id = [&](char id) -> Object* {
        return id >= 'A' && id <= 'C' ? matinees[id - 'A'] : nullptr;
    };
    auto* pad = object(f, rr3, 528);
    auto* frame = object(f, rr3, 713);
    auto* mirror = object(f, rr3, 714);
    PadSoundProbe sounds(const_cast<Vm&>(w.vm()), pad);
    auto* context = w.get_object(pad, "ClockBombTrigger");
    if (!context) {
        std::string why;
        context = w.spawn(f.linker->find_class("AliceGame.ClockBombContextActor"), pad, {},
                          w.get_vec(pad, "Location"), {}, nullptr, &why);
        if (!context) throw std::runtime_error("cannot stage Clock Bomb context actor: " + why);
        w.set_object(pad, "ClockBombTrigger", context);
    }
    require(frame && context, "missing MirrorPad components or context actor");
    auto* original_base = w.get_object(alice, "Base");
    const auto* touching = w.prop_of(pad, "Touching");
    require(touching && touching->pk == PropKind::Array, "missing pad Touching array");
    auto& contacts = *reinterpret_cast<ScriptArray*>(pad->props + touching->offset);
    require(!contacts.num, "vector pad already has contacts");
    auto* clone_type = f.linker->find_class("AliceGame.AliceClonePawn");
    auto* clone_template = w.get_object(alice, "CloneArcheType");
    std::string why;
    const auto far = w.get_vec(alice, "Location");
    auto* clone = w.spawn(clone_type, pc, {}, far, {}, clone_template, &why);
    auto* dying = w.spawn(clone_type, pc, {}, far, {}, clone_template, &why);
    require(clone && dying, "cannot stage cooked clone actors");
    require(w.event_parms(dying, "Detonate", {}, {}, true), "cannot stage clone Dying state");
    const auto* state = w.vm().current_state_frame(dying);
    require(state && state->state && state->state->name == names().make("Dying"),
            "clone did not enter the cooked Dying state");
    const auto clear_basing = [&] {
        update_actor_base(w, alice, original_base);
        update_actor_base(w, clone, nullptr);
        update_actor_base(w, dying, nullptr);
        array_resize(contacts, 0, sizeof(Object*));
        w.set_object(context, "Alice", nullptr);
        w.set_bool(alice, "bIsDoingContextAction", false);
    };
    std::string group, id;
    while (std::cin >> group >> id) {
        bool pass = false;
        if (group == "spin") {
            unsigned active, previous;
            bool blocking, permitted, expected;
            std::cin >> active >> previous >> blocking >> permitted >> expected;
            w.set_byte(alice, "SpecialMove", uint8_t(active));
            w.set_byte(alice, "PreviousSpecialMove", uint8_t(previous));
            w.set_bool(alice, "bInShield", blocking);
            w.set_bool(alice, "bCanDeflect", permitted);
            bool actual = false;
            const auto ok = w.event_parms(alice, "IsDoingDeflectSpinning", {}, [&](Function* fn, const uint8_t* parms) {
                actual = bool_get(fn->return_prop, parms + fn->return_prop->offset);
            });
            pass = ok && actual == expected;
        } else if (group == "skip") {
            bool cinematic, expected;
            char initial, selected;
            unsigned count;
            std::cin >> cinematic >> count >> initial >> expected >> selected;
            for (auto* op : matinees) w.set_bool(op, "bIsPlaying", false);
            for (unsigned j = 0; j < count; ++j) {
                char tag;
                bool playing, skippable, show_ui;
                std::cin >> tag >> playing >> skippable >> show_ui;
                auto* op = by_id(tag);
                require(op, "invalid Matinee vector tag");
                w.set_bool(op, "bIsPlaying", playing);
                w.set_bool(op, "bIsSkippable", skippable);
                w.set_bool(op, "bShowSkipUI", show_ui);
            }
            w.set_bool(pc, "bCinematicMode", cinematic);
            bool actual = false;
            Object* out = nullptr;
            const auto ok = w.event_parms(pc, "ShouldShowSkipUI", [&](Function* fn, uint8_t* parms) {
                const auto* p = fn->find_prop(names().make("outMatinee"));
                put_object(parms + p->offset, by_id(initial));
            }, [&](Function* fn, const uint8_t* parms) {
                const auto* p = fn->find_prop(names().make("outMatinee"));
                std::memcpy(&out, parms + p->offset, sizeof out);
                actual = bool_get(fn->return_prop, parms + fn->return_prop->offset);
            }, true);
            pass = ok && actual == expected && out == by_id(selected);
        } else if (group == "pad") {
            bool active, touched, hold, based_alice, based_clone, based_dying, overlap, expected, after_touch, changes;
            std::cin >> active >> touched >> hold >> based_alice >> based_clone >> based_dying >> overlap >>
                expected >> after_touch >> changes;
            clear_basing();
            w.set_bool(pad, "IsActived", active);
            w.set_bool(pad, "IsTouched", touched);
            w.set_bool(frame, "CollideActors", !active);
            w.set_bool(frame, "BlockActors", !active);
            w.set_bool(frame, "AlwaysCheckCollision", true);
            sounds.cues.clear();
            if (based_alice) update_actor_base(w, alice, pad);
            if (based_clone) update_actor_base(w, clone, pad);
            if (based_dying) update_actor_base(w, dying, pad);
            if (overlap) {
                array_resize(contacts, 1, sizeof(Object*));
                put_object(static_cast<uint8_t*>(contacts.data), alice);
            }
            if (hold) {
                w.set_object(context, "Alice", alice);
                w.set_bool(alice, "bIsDoingContextAction", true);
            }
            const auto checked = w.event(pad, "CheckActors");
            pass = checked && w.get_bool(pad, "IsActived") == expected &&
                   w.get_bool(pad, "IsTouched") == after_touch &&
                   w.get_bool(frame, "CollideActors") == !expected && w.get_bool(frame, "BlockActors") == !expected &&
                   (expected != active) == changes;
            if (changes) {
                auto* cue = w.get_object(pad, expected ? "MoveDownSound" : "MoveUpSound");
                pass = pass && !w.get_bool(frame, "AlwaysCheckCollision") &&
                       cue && sounds.cues == std::vector<Object*>{cue};
            } else {
                pass = pass && sounds.cues.empty();
            }
            if (!pass) {
                std::cerr << id << " CheckActors=" << checked << " active=" << w.get_bool(pad,"IsActived")
                          << " touched=" << w.get_bool(pad,"IsTouched") << " frame=" << w.get_bool(frame,"CollideActors")
                          << '/' << w.get_bool(frame,"BlockActors") << " clone based="
                          << (w.get_object(clone,"Base")==pad) << " clone live=" << w.is_live(clone) << '\n';
                const auto* components = w.prop_of(pad, "Components");
                const auto& list = *reinterpret_cast<ScriptArray*>(pad->props + components->offset);
                for (int i = 0; i < list.num; ++i) {
                    auto* component = static_cast<Object**>(list.data)[i];
                    if (auto* mesh = w.get_object(component, "StaticMesh"))
                        std::cerr << component->path() << " asset=" << mesh->path() << '\n';
                }
                for (const auto& error : w.event_errors()) std::cerr << error.first << '\n';
            }
        } else if (group == "pad-tick") {
            bool active, latched, expected_latch, stop, activate, deactivate;
            float old_z, delta, distance, move_time, expected_z;
            std::cin >> active >> old_z >> latched >> delta >> distance >> move_time >>
                expected_z >> expected_latch >> stop >> activate >> deactivate;
            clear_basing();
            w.set_bool(pad, "IsTouched", false);
            w.set_bool(pad, "IsActived", active);
            w.set_bool(pad, "IsActiveEventTrigged", latched);
            w.set_float(pad, "curTranslationZ", old_z);
            require(w.get_float(pad, "MoveDistance") == distance &&
                    w.get_float(pad, "MoveTime") == move_time, "unexpected authored pad movement");
            w.set_vec(mirror, "Translation", {0.f, 0.f, -old_z});
            if (active) update_actor_base(w, alice, pad);
            sounds.cues.clear();
            const auto before = w.kismet()->trace_lines().size();
            const auto ticked = w.event_parms(pad, "Tick", [&](Function* fn, uint8_t* parms) {
                const auto* p = fn->find_prop(names().make("DeltaTime"));
                require(p && p->pk == PropKind::Float, "missing pad Tick delta");
                put_float(parms + p->offset, delta);
            });
            const auto& trace = w.kismet()->trace_lines();
            const auto events = [&](std::string_view type) {
                return std::count_if(trace.begin() + before, trace.end(), [&](const auto& entry) {
                    return entry.second.find(type) != std::string::npos;
                });
            };
            const auto translation = w.get_vec(mirror, "Translation");
            auto* cue = w.get_object(pad, "StopMoveSound");
            pass = ticked && w.get_float(pad, "curTranslationZ") == expected_z &&
                   translation.x == 0.f && translation.y == 0.f && translation.z == -expected_z &&
                   w.get_bool(pad, "IsActiveEventTrigged") == expected_latch &&
                   (stop ? cue && sounds.cues == std::vector<Object*>{cue} : sounds.cues.empty()) &&
                   events("event AliceGame.SeqEvent_PadActivated ") == int(activate) &&
                   events("event AliceGame.SeqEvent_PadDeactivated ") == int(deactivate);
            if (!pass) {
                std::cerr << id << " Tick=" << ticked << " scalar=" << w.get_float(pad, "curTranslationZ")
                          << " mirror Z=" << translation.z << " sounds=" << sounds.cues.size() << '\n';
            }
        }
        if (!std::cin || !pass) throw std::runtime_error("TV-0057 " + id + " FAIL");
        std::cout << "TV-0057 " << id << " PASS\n";
    }
    clear_basing();
    for (auto* op : matinees) w.set_bool(op, "bIsPlaying", false);
    w.set_bool(pc, "bCinematicMode", false);

    // In contrast to the native query, the cooked cheat-manager path works
    // outside cinematic mode. A release must not show a new hint.
    auto* cheat = w.get_object(pc, "CheatManager");
    require(cheat, "missing Alice CheatManager for skip hint");
    auto* selected = object(f, rr3, 573);
    w.set_object(cheat, "CurrentMatinee", selected);
    w.set_bool(selected, "bIsPlaying", true);
    w.set_bool(selected, "bIsSkippable", true);
    w.set_bool(selected, "bShowSkipUI", true);
    w.set_float(selected, "SkipUIDuration", 3.f);
    const auto hide = names().make("HideSkipUI");
    const auto key = names().make("X");
    require(!w.get_bool(pc, "bCancelMatineeHintExisting"), "skip hint already visible");
    f.player->input_key(key, InputKeyPhase::Released);
    require(!w.get_bool(pc, "bCancelMatineeHintExisting") && !w.is_timer_active(pc, hide, nullptr),
            "key release showed the Matinee hint");
    f.player->input_key(key, InputKeyPhase::Pressed);
    require(w.get_bool(pc, "bCancelMatineeHintExisting"),
            "CurrentMatinee did not show the hint outside cinematic mode");
    require(w.timer_rate(pc, hide, nullptr) == 3.f, "CurrentMatinee did not arm HideSkipUI");
    require(w.event(pc, "HideSkipUI"), "could not restore skip hint state");
    w.clear_timer(pc, hide, nullptr);
    w.set_bool(selected, "bIsPlaying", false);
    w.set_bool(alice, "bInShield", false);
    w.set_byte(alice, "SpecialMove", 0);
    w.set_byte(alice, "PreviousSpecialMove", 0);
}

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::string lane = argv[1], mode = argv[2];
    const bool cp = lane == "cp3" || lane == "cp7" || lane == "cp-vectors";
    const bool mechanics_vectors = lane == "mechanics-vectors";
    const bool hysteria_archetype = lane == "hysteria-archetype-vectors";
    const bool vectors = lane == "hysteria-vectors" || hysteria_archetype || lane == "bootstrap-vectors" || mechanics_vectors;
    require(lane == "boot" || lane == "hub" || lane == "rr1" || lane == "rr2" || lane == "mechanics" || vectors || cp, "unknown fixture");
    require(mode == "retained" || mode == "nrm1", "unknown package mode");
    const char* packages = std::getenv("AMR_W2_PACKAGES");
    const char* cache = std::getenv("AMR_W2_COLLISION");
    const char* coalesced = std::getenv("AMR_W2_COALESCED");
    const char* manifest = std::getenv("AMR_W2_NATIVE_RETENTION");
    if (!packages || !cache || !coalesced || (mode == "nrm1" && !manifest) ||
        ((lane == "mechanics" || mechanics_vectors) && !std::getenv("AMR_W2_MECHANICS_COLLISION"))) return 77;

    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.levels = {map};
    opt.start = "playerstart";
    opt.ticks = lane == "rr2" ? 850 : lane == "hub" ? 110 : lane == "mechanics" ? 430 : mechanics_vectors ? 21 : vectors ? 11 : 360;
    opt.kismet_trace = true;
    opt.level_collision = 2;
    opt.level_collision_cache_dir = cache;
    opt.release_packages = mode == "nrm1";
    if (opt.release_packages) opt.native_retention_file = manifest;
    if (lane == "boot")
        opt.inputs.push_back({InputButton::None, "aBaseY", 121, 260, 1.f});
    if (lane == "mechanics") {
        opt.inputs.push_back({InputButton::LockOn, "", 18, 78, 1.f});
    }
    if (lane == "mechanics" || mechanics_vectors) {
        if (const char* cook = std::getenv("AMR_W2_MECHANICS_COOK_COLLISION")) opt.level_collision_cook_dir = cook;
        if (const char* level_cache = std::getenv("AMR_W2_MECHANICS_COLLISION")) opt.level_collision_cache_dir = level_cache;
    }
    opt.frames.ui_input = [&](const ScenarioFrame& f) {
        const int close = lane == "rr2" ? 295 : 100;
        if (lane != "boot" && f.frame == close)
            f.world->ui().set_buttons(ui_button(UiButton::Back));
        return true;
    };
    Vec3 idle_start{};
    std::array<bool, 5> initial{};
    int32_t initial_health_max = 0;
    Object* bomb = nullptr;
    Object* shot = nullptr;
    Object* shooter = nullptr;
    bool skipped_pad_cutscene = false;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        if (f.frame == 0) {
            require(f.game->pawn && f.world->is_live(f.game->pawn), "Alice pawn did not spawn");
            require(f.game->player_start && f.game->player_start->package->name() == map &&
                        names().str(f.game->player_start->name) == "PlayerStart_3",
                    "expected literal W2 PlayerStart_3");
            require(f.game->player_start->package->released() == opt.release_packages,
                    "startup package release state does not match the lane");
            initial = permit_state(f);
            if (lane == "rr2") initial_health_max = health_field(f, "HealthMax");
        }
        if ((lane == "hysteria-vectors" || hysteria_archetype) && f.frame == 10)
            run_hysteria_vectors(f, hysteria_archetype);
        if (lane == "bootstrap-vectors" && f.frame == 10) run_bootstrap_vectors(f);
        if (mechanics_vectors && f.frame == 10) {
            require(streaming_instance()->request("Chapter1_W2_RR_03", true), "RR_03 request failed");
            require(streaming_instance()->request(rr3, true), "RR_03_S request failed");
        }
        if (mechanics_vectors && f.frame == 20) mechanics_script_vectors(f);
        if (lane == "mechanics") {
            auto& w = *f.world;
            auto* pc = f.game->player_controller;
            auto* alice = f.game->pawn;
            if (f.frame == 10) {
                require(streaming_instance()->request("Chapter1_W2_RR_03", true), "RR_03 request failed");
                require(streaming_instance()->request(rr3, true), "RR_03_S request failed");
                input(f, hub, 1987);
                input(f, hub, 1986);
                input(f, rr1, 1026);
            }
            if (f.frame == 19)
                require(w.event_parms(pc, "GotoState", [&](Function* fn, uint8_t* parms) {
                    if (auto* p = fn->find_prop(names().make("NewState")))
                        put_name(parms + p->offset, names().make("PlayerLockOnTarget"));
                }, {}, true), "cannot stage the lock-on controller state");
            if (f.frame == 20)
                require(player_script_exec(w, pc, "TriggerBlock true"), "missing Block binding");
            if (f.frame == 21) {
                bool shield = false;
                w.event_parms(pc, "IsDeflecting", {}, [&](Function* fn, const uint8_t* parms) {
                    if (fn->return_prop) shield = bool_get(fn->return_prop, parms + fn->return_prop->offset);
                });
                require(shield, "cooked block did not raise the Umbrella");
                std::cout << "W2 mechanics umbrella up\n";
                // Put a real cooked DoomGrunt projectile on a deterministic
                // incoming segment rather than relying on AI aim/timing.
                const auto at = w.get_vec(alice, "Location");
                const auto rot = w.get_rot(alice, "Rotation");
                float forward[3];
                rot_to_vector(rot.pitch, rot.yaw, forward);
                const auto point = [&](float distance) {
                    return Vec3{at.x + forward[0]*distance, at.y + forward[1]*distance, at.z};
                };
                std::string why;
                shooter = w.spawn(f.linker->find_class("AliceGame.AliceGameDoomGrubPawn"), nullptr, {}, point(300.f), {}, nullptr, &why);
                if (!shooter) throw std::runtime_error("cannot stage projectile source: " + why);
                shot = w.spawn(f.linker->find_class("AliceGame.DoomGruntProjectile1"), shooter, {}, point(100.f), {},
                               nullptr, &why, shooter);
                if (!shot) throw std::runtime_error("cannot spawn cooked DoomGrunt projectile: " + why);
                w.set_vec(shot, "Velocity", Vec3{-forward[0]*600.f,-forward[1]*600.f,0});
                w.set_vec(shot, "Acceleration", Vec3{});
                w.set_vec(shot, "LastLocation", point(100.f));
                if (auto* trace = w.get_object(shot, "ProjTrace"))
                    w.set_float(trace, "RefSpeed", w.get_float(shot, "Speed"));
            }
            if (f.frame == 37) {
                auto* trace = w.get_object(shot, "ProjTrace");
                require(w.is_live(shot) && w.get_bool(trace, "bInRebounding"), "incoming projectile did not return");
                require(w.get_object(shot, "Instigator") == shooter && w.get_object(shot, "Owner") == shooter,
                        "rebound changed projectile attribution");
                std::cout << "W2 mechanics live DoomGrunt projectile returned\n";
            }
            if (f.frame == 75) player_script_exec(w, pc, "TriggerBlock false");
            if (f.frame == 112) {
                // Represent combat unlocked by the W1 route, which this W2-only
                // scenario does not replay.
                w.set_bool(alice, "bCanCombat", true);
                std::cout << "W2 mechanics Clock Bomb eligibility=" << w.get_bool(alice, "bCanClockBomb")
                          << " physics=" << int(w.get_byte(alice, "Physics"))
                          << " move=" << int(w.get_byte(alice, "SpecialMove")) << '\n';
                require(f.player->input_key(names().make("XboxTypeS_B"), InputKeyPhase::Pressed), "missing Clock Bomb binding");
                std::cout << "W2 mechanics placement timer="
                          << w.timer_rate(pc, names().make("SetupClockBomb"), pc) << '\n';
            }
            if (f.frame == 124)
                std::cout << "W2 mechanics setup move=" << int(w.get_byte(alice, "SpecialMove")) << '\n';
            if (f.frame == 165) {
                bomb = w.get_object(alice, "MyClonePawn");
                if (!w.is_live(bomb)) {
                    for (const auto& error : w.event_errors()) std::cerr << error.first << '\n';
                    for (const auto& line : w.kismet()->trace_lines())
                        if (line.first >= 111 && line.second.find("exec ") != std::string::npos)
                            std::cerr << line.second << '\n';
                }
                require(w.is_live(bomb), "Clock Bomb placement did not spawn a live clone");
                std::cout << "W2 mechanics clone spawned state=" << int(w.get_byte(bomb, "CloneState")) << '\n';
            }
            if (f.frame == 210) {
                require(w.is_live(bomb) && w.get_byte(bomb, "CloneState") == 2, "clone did not arm after landing");
                f.player->input_key(names().make("XboxTypeS_B"), InputKeyPhase::Released);
                require(f.player->input_key(names().make("XboxTypeS_B"), InputKeyPhase::Pressed), "missing detonate binding");
                std::cout << "W2 mechanics detonation request move=" << int(w.get_byte(alice,"SpecialMove"))
                          << " watch=" << w.get_bool(alice, "bHoldingWatch")
                          << " countdown=" << w.get_bool(alice, "bClockBombCountingDown") << '\n';
            }
            if (f.frame == 330) {
                if (w.get_object(alice, "MyClonePawn")) {
                    for (const auto& error : w.event_errors()) std::cerr << error.first << '\n';
                    std::cerr << "clone state=" << int(w.get_byte(bomb,"CloneState"))
                              << " move=" << int(w.get_byte(alice,"SpecialMove"))
                              << " health=" << w.get_float(bomb,"CountdownTime") << '\n';
                }
                require(!w.get_object(alice, "MyClonePawn"), "detonation did not clear the live clone");
                std::cout << "W2 mechanics detonation cleared clone\n";
                auto* pad = object(f, rr3, 528);
                auto at = w.get_vec(pad, "Location");
                at.z += 110.f;
                w.set_vec(alice, "Location", at);
                w.set_vec(alice, "Velocity", Vec3{});
                w.set_byte(alice, "Physics", 2);
            }
            if (f.frame == 365) {
                auto* pad = object(f, rr3, 528);
                require(w.get_object(alice, "Base") == pad, "Alice did not base on MirrorPad");
                require(w.get_bool(pad, "IsActived"), "based Alice did not depress MirrorPad");
                require(w.get_bool(pad, "IsActiveEventTrigged") &&
                        w.get_bool(object(f, rr3, 574), "bIsPlaying"),
                        "pad did not signal the authored elevator");
                const auto translation = w.get_vec(object(f, rr3, 714), "Translation");
                require(translation.z == -12.f, "MirrorPad 714 did not reach Translation.Z == -12");
                std::cout << "W2 mechanics RR_03 mirror pad activated (export 714 Translation.Z="
                          << translation.z << ")\n";
                // The staged arrival does not replay the earlier tutorial
                // gates. Exercise the exact authored cinematic actions.
                if (!skipped_pad_cutscene && !w.get_bool(pc, "bCinematicMode")) {
                    input(f, rr3, 582, 0);
                    input(f, rr3, 573, 0);
                }
            }
            if (f.frame > 330 && !skipped_pad_cutscene && w.get_bool(pc, "bCinematicMode") &&
                w.get_bool(object(f, rr3, 573), "bIsPlaying")) {
                f.player->input_key(names().make("X"), InputKeyPhase::Pressed);
                require(w.get_bool(pc, "bCancelMatineeHintExisting"), "Matinee key did not show the skip hint");
                f.player->input_key(names().make("XboxTypeS_Back"), InputKeyPhase::Pressed);
                require(!w.get_bool(pc, "bCancelMatineeHintExisting"), "Matinee cancel did not clear the hint");
                skipped_pad_cutscene = true;
            }
            if (f.frame == 395) {
                if (!skipped_pad_cutscene)
                    for (const auto& line : w.kismet()->trace_lines())
                        if (line.first >= 335 && (line.second.find("cinematic") != std::string::npos ||
                                                line.second.find("matinee") != std::string::npos))
                            std::cerr << line.second << '\n';
                require(skipped_pad_cutscene, "RR_03 pad cinematic never entered its skip window");
                require(!w.get_bool(pc, "bCinematicMode"), "Matinee completion did not clear cinematic mode");
                const auto& lines = w.kismet()->trace_lines();
                require(std::any_of(lines.begin(), lines.end(), [](const auto& line) {
                    return line.second.find("matinee skip Chapter1_W2_RR_03_S.") != std::string::npos;
                }), "cancel command did not advance an RR_03 Matinee");
                std::cout << "W2 mechanics RR_03 Matinee skip completed\n";
            }
        }
        if (lane == "boot") {
            if (f.frame == 10) {
                const auto* forest = level_collision_world();
                require(forest && forest->format == 3 && !forest->fallbacks() &&
                            forest->stats().terrain_triangles > 0, "missing W2 ALC3 terrain");
                require(streaming_instance()->level_visible(hub) &&
                            streaming_instance()->level_visible(rr1) &&
                            streaming_instance()->level_visible(rr2) &&
                            streaming_instance()->level_visible(npc), "W2 startup streaming incomplete");
                // Query a real cooked terrain triangle, filtered by source
                // so a nearby mesh cannot accidentally satisfy the witness.
                LineTraceQuery terrain_only;
                terrain_only.accept = [](const void*, Object*, Object*, CollisionSource source) {
                    return source == CollisionSource::Terrain;
                };
                bool terrain_hit = false;
                for (const auto& level : streaming_instance()->loaded_levels()) {
                    auto* geometry = forest->level(level);
                    if (!geometry || !geometry->stats().terrain_triangles) continue;
                    Vec3 corners[3];
                    const size_t first_terrain = geometry->triangle_count() - geometry->stats().terrain_triangles;
                    require(geometry->triangle_vertices(first_terrain, corners), "cannot read a terrain triangle");
                    const Vec3 center{(corners[0].x + corners[1].x + corners[2].x) / 3.f,
                                      (corners[0].y + corners[1].y + corners[2].y) / 3.f,
                                      (corners[0].z + corners[1].z + corners[2].z) / 3.f};
                    const auto hit = forest->trace({center.x, center.y, center.z + 64.f},
                                                   {center.x, center.y, center.z - 64.f},
                                                   {}, nullptr, -2.f, false, SweepContact::Any,
                                                   nullptr, &terrain_only);
                    if (!hit.hit || hit.source != CollisionSource::Terrain ||
                        std::abs(hit.location.z - center.z) > 0.1f) continue;
                    std::cout << "fixture terrain hit " << level << " at " << hit.location.x
                              << ' ' << hit.location.y << ' ' << hit.location.z << '\n';
                    terrain_hit = true;
                    break;
                }
                require(terrain_hit, "ALC3 terrain ray missed its cooked triangle");
                idle_start = f.world->get_vec(f.game->pawn, "Location");
                std::cout << "fixture terrain triangles " << forest->stats().terrain_triangles << '\n';
            }
            if (f.frame == 120)
                require(planar_delta(idle_start, f.world->get_vec(f.game->pawn, "Location")) < 0.1f,
                        "idle pawn drifted");
        }
        if (lane == "hub") {
            if (f.frame == 10) {
                for (int id : {1983, 1986, 1987, 1996, 2054, 2068, 2079, 2082, 2192, 241, 329, 330})
                    receipt(f, hub, id);
                require(f.world->get_bool(object_variable(f, hub, 2192), "bCollideActors"),
                        "umbrella cover already disabled before teleport");
                input(f, map, 615);
            }
            if (f.frame == 20) {
                auto* cover = object_variable(f, hub, 2192);
                require(f.world->get_byte(cover, "CollisionType") == 1 &&
                            !f.world->get_bool(cover, "bCollideActors") &&
                            !f.world->get_bool(cover, "bBlockActors"),
                        "teleport did not disable cover collision");
                require(f.world->get_object(object(f, hub, 2068), "Originator") == object(f, hub, 241),
                        "unexpected umbrella context originator");
                event(f, hub, 2068);
            }
            if (f.frame == 99) {
                require(activations(f, hub, 1983) == 0 && permit_state(f) == initial,
                        "umbrella pickup alone fired combat or granted permits");
                require(f.world->ui().focused() == f.world->get_object(object(f, hub, 329), "Movie"),
                        "umbrella lesson is not focused");
            }
            if (f.frame == 105) {
                require(activations(f, hub, 1983) == 1 && permit_state(f) == initial,
                        "umbrella close failed to broadcast, or granted Block/Deflect early");
                witness(f, 11, "DynamicBlockingVolume_12 type=1");
                witness(f, 21, "SkeletalMeshActorMAT_5 input 0 hidden 1");
                witness(f, 21, "DynamicBlockingVolume_12 type=1");
                event(f, hub, 2082);
            }
            if (f.frame == 108) {
                auto expected = initial;
                expected[2] = expected[3] = true;
                require(permit_state(f) == expected, "separate Deflect tutorial did not grant Block and Deflect");
                std::vector<char> order;
                for (const auto& line : f.world->kismet()->trace_lines())
                    if (line.first == 106 && line.second.find("ability Add ") != std::string::npos)
                        order.push_back(line.second.back());
                require(order == std::vector<char>{'6', '7'}, "Block and Deflect fired out of order");
                ability_cases(f);
            }
        }
        if (lane == "rr1") {
            if (f.frame == 20) {
                for (int id : {19, 69, 70, 1026, 1028, 1029, 1041, 1047}) receipt(f, rr1, id);
                auto* context = object(f, rr1, 19);
                require(f.world->get_object(object(f, rr1, 1047), "Originator") == context &&
                            f.world->get_bool(context, "bEnabled"), "wrong Clock Bomb context originator");
                const auto vars = f.world->kismet()->variables_matching(
                    object(f, rr1, 1029), f.linker->find_class("Engine.SeqVar_Object"), "Target");
                require(vars.size() == 1, "unexpected Clock Bomb pickup destroy link");
                bomb = f.world->get_object(vars.front(), "ObjValue");
                require(bomb && f.world->is_live(bomb), "missing live Clock Bomb pickup");
                event(f, rr1, 1047);
            }
            if (f.frame == 99) {
                auto expected = initial;
                expected[0] = true;
                require(permit_state(f) == expected, "Clock Bomb permission not acquired before movie close");
                // This placed InterpActor has bNoDelete. The cooked
                // OnDestroy deliberately calls ShutDown instead of Destroy.
                require(f.world->is_live(bomb) && f.world->get_bool(bomb, "bNoDelete") &&
                            f.world->get_bool(bomb, "bHidden") &&
                            !f.world->get_bool(bomb, "bCollideActors"),
                        "Clock Bomb pickup did not take the cooked shutdown path");
                require(!f.world->get_bool(object(f, rr1, 19), "bEnabled"), "Clock Bomb context not disabled");
                require(activations(f, rr1, 1028) == 0, "Clock Bomb close delay started early");
                require(f.world->ui().focused() == f.world->get_object(object(f, rr1, 69), "Movie"),
                        "Clock Bomb lesson is not focused");
            }
            if (f.frame == 140) {
                require(activations(f, rr1, 1028) == 1, "Clock Bomb acknowledgement did not start delay");
                witness(f, 102, "activate Engine.SeqAct_Delay SeqAct_Delay_8 [Main_Sequence]");
            }
        }
        if (lane == "rr2") {
            if (f.frame == 20) {
                for (int id : {907, 941, 945, 946, 947, 948, 949, 965, 966, 971, 987, 990, 995, 1002, 1003, 107, 109})
                    receipt(f, rr2, id);
                for (int id : {1443, 1444, 1445, 1446, 1447, 1448, 1449, 1450, 1451, 1453, 1603,
                               1604, 1662, 1665, 1697, 1705, 1708, 1709, 1720, 1721, 1722, 1723, 1724, 1725, 1726, 1727})
                    receipt(f, npc, id);
                for (int id : {576, 634, 694, 858}) receipt(f, map, id);
                require(f.world->kismet()->activate_named_output_link(object(f, rr2, 907), "BigMemOUT_CinComplete"),
                        "missing BigMem completion output");
            }
            if (f.frame == 100) {
                require(f.world->kismet()->spawned().size() == 6, "missing Mini Grunt brain input");
                for (const auto& actor : f.world->kismet()->spawned()) {
                    auto* brain = kynapse_controller_brain(*f.world, actor.controller);
                    require(brain && brain->state == 2, "Mini Grunt did not initialize naturally to state 2");
                }
            }
            if (f.frame == 290) {
                require(f.world->kismet()->spawned().size() == 6, "initial Hysteria wave not six");
                for (const auto& actor : f.world->kismet()->spawned()) {
                    auto* brain = kynapse_controller_brain(*f.world, actor.controller);
                    require(brain && brain->state == 3, "initial Mini Grunt did not enter Kismet control");
                }
                require(permit_state(f) == initial && !f.world->get_bool(object(f, rr2, 965), "bOpen"),
                        "Hysteria grant or its gate opened before the close");
                require(f.world->ui().focused() == f.world->get_object(object(f, rr2, 107), "Movie"),
                        "Hysteria lesson is not focused");
                const std::array<int, 6> frames{24, 47, 59, 69, 84, 90};
                const std::array<const char*, 6> names{"0", "2", "1", "5", "3", "8"};
                for (size_t i = 0; i < frames.size(); ++i)
                    witness(f, frames[i], std::string("factory Engine.SeqAct_ActorFactory SeqAct_ActorFactory_2 [W_DoomGrunt_Mini_Spawner_Seq_") + names[i] + "]");
                witness(f, 178, "OnToggleHidden Chapter1_W2_P.TheWorld.PersistentLevel.AliceGameDoomGeneralPawn");
                witness(f, 209, "-> GFxUI.GFxAction_OpenMovie GFxAction_OpenMovie_6");
                witness(f, 239, "activate GFxUI.GFxAction_OpenMovie GFxAction_OpenMovie_6");
            }
            if (f.frame == 316) verify_health(f, initial_health_max, initial_health_max);
            if (f.frame == 323) verify_health(f, 8, initial_health_max);
            if (f.frame == 355) {
                auto expected = initial;
                expected[1] = true;
                require(permit_state(f) == expected, "Hysteria was not granted on the delayed close branch");
                require(f.world->ui().kismet_tutorial() == "Tut_Hysteria" &&
                            f.world->get_bool(object(f, rr2, 965), "bOpen"),
                        "Hysteria tutorial did not open its context gate");
                for (const auto& actor : f.world->kismet()->spawned()) {
                    auto* brain = kynapse_controller_brain(*f.world, actor.controller);
                    require(brain && brain->state == 2, "movie close did not release all six Sphinx brains");
                }
                witness(f, 301, "tutorial Tut_Hysteria on");
                witness(f, 313, "ability Add 5");
                witness(f, 316, "exec sethealth 100 -> AliceGame.AliceCheatManager.sethealth");
                witness(f, 323, "exec health 8 -> AliceGame.AliceCheatManager.Health");
                require(activations(f, rr2, 965) == 1, "commands synthesized Hysteria context");
                verify_health(f, 8, initial_health_max);
                require(f.world->get_bool(f.game->pawn, "bEverAboveRetriggerHealth"),
                        "authored console commands did not establish the health history");
                auto* manager = f.world->get_object(f.game->player_controller, "CheatManager");
                require(manager && manager->outer == f.game->player_controller,
                        "cooked standalone bootstrap did not create its manager");
                require(f.player->input_key(names().make("XboxTypeS_LeftThumbstick"), InputKeyPhase::Pressed),
                        "base stick-click binding did not dispatch");
                require(f.world->get_bool(f.game->pawn, "bHysteriaTriggered") &&
                            !f.world->get_bool(f.game->pawn, "bInHysteriaMode"),
                        "press did not preserve the separate phase");
            }
            if (f.frame == 360) {
                require(f.world->get_bool(f.game->pawn, "bInHysteriaMode") &&
                            f.world->get_bool(f.game->pawn, "bHysteriaPlaying"),
                        "live PlayerTick did not enter Hysteria");
                witness(f, 356, "EC_Hysteria.Started active=0 playing=0");
                auto* pawn = f.game->pawn;
                require(f.world->timer_rate(pawn, names().make("PlayEnterHysteriaEffect2"), pawn) == .25f &&
                        !f.world->is_timer_active(pawn, names().make("PlayEnterHysteriaEffect3"), pawn),
                        "entry armed more than the first fallback timer");
                const auto views = f.world->ui().runtime().views();
                require(std::any_of(views.begin(), views.end(), [&](const UiView& view) {
                    return view.asset == UiAsset::Hud && view.hud.hysteria_active &&
                           view.hud.hysteria_duration ==
                               f.world->get_float(f.game->pawn, "HysteriaDuration");
                }), "live HUD missed HysteriaInto duration");
            }
            if (f.frame == 408) {
                require(f.world->ui().kismet_tutorial().empty(), "Hysteria context did not dismiss tutorial");
                witness(f, 372, "Hysteria native dispatched radius light");
                witness(f, 372, "Hysteria native submitted slomo");
                auto* pawn = f.game->pawn;
                require(!f.world->is_timer_active(pawn, names().make("PlayEnterHysteriaEffect2"), pawn) &&
                        !f.world->is_timer_active(pawn, names().make("PlayEnterHysteriaEffect3"), pawn),
                        "fallback timers were not one-shot");
                witness(f, 387, "tutorial Tut_Hysteria off");
                death_inputs(f, 6, 0, 2);
            }
            if (f.frame == 410) {
                require(activations(f, npc, 1708) == 2 && activations(f, npc, 1665) == 0,
                        "first wave threshold fired early");
                death_inputs(f, 6, 2, 3);
            }
            if (f.frame == 528) death_inputs(f, 9, 3, 8);
            if (f.frame == 530) {
                require(activations(f, npc, 1708) == 6 && activations(f, npc, 1709) == 8 &&
                            activations(f, npc, 1665) == 0, "total encounter threshold fired early");
                witness(f, 411, "SeqCond_Increment_1 [Prefabs] A=3 B=3");
                witness(f, 413, "factory Engine.SeqAct_ActorFactory SeqAct_ActorFactory_2 [W_DoomGrunt_Mini_Spawner_Seq_4]");
                witness(f, 458, "factory Engine.SeqAct_ActorFactory SeqAct_ActorFactory_2 [W_DoomGrunt_Mini_Spawner_Seq_9]");
                witness(f, 473, "factory Engine.SeqAct_ActorFactory SeqAct_ActorFactory_2 [W_DoomGrunt_Mini_Spawner_Seq]");
                death_inputs(f, 9, 8, 9);
            }
            if (f.frame == 600) {
                require(activations(f, npc, 1709) == 9 && activations(f, npc, 1665) == 1,
                        "nine deaths did not finish the sequence exactly once");
                witness(f, 531, "finish sequence Engine.PrefabSequenceContainer Prefabs [Main_Sequence] output [0] \"Hysteria NPCs DONE\"");
            }
            if (f.frame == 650) {
                require(!streaming_instance()->level_loaded(npc) && !find(f, npc, 1453) &&
                            f.world->get_bool(object_variable(f, map, 858), "bDisabled"),
                        "HysteriaNPC_Done did not independently unload the NPC level");
                require(f.world->get_bool(f.game->player_controller, "bCinematicMode"),
                        "door cinematic mode did not start");
                witness(f, 622, "cinematic on");
                witness(f, 622, "EC_Hysteria.Finished active=1");
                require(!f.world->get_bool(f.game->pawn, "bInHysteriaMode") &&
                            !f.world->get_bool(f.game->pawn, "bHysteriaPlaying"),
                        "live cinematic path did not exit Hysteria");
            }
            if (f.frame == 810) {
                require(!streaming_instance()->level_loaded(npc) &&
                            !f.world->get_bool(f.game->player_controller, "bCinematicMode"),
                        "door completion failed or NPC level reloaded");
                witness(f, 780, "cinematic off");
                witness(f, 780, "Chapter1_W2_RR_02_S.TheWorld.PersistentLevel.Trigger_0 type=4");
            }
        }
        return true;
    };

    Host host;
    if (cp) {
        configure_w2_cp(opt, lane);
        auto begin = opt.frames.begin;
        opt.frames.begin = [&, begin](const ScenarioFrame& f, float* dt) {
            host.diagnostic_world = f.world;
            return begin(f, dt);
        };
    }
    ScenarioStats stats;
    if (run_scenario(host, opt, &stats) != 0) throw std::runtime_error(stats.error);
    require(stats.ticks_done == opt.ticks && stats.have_pawn, "unexpected tick or pawn count");
    require(stats.script_error_groups == 0 && host.zero_reopens && stats.stream_failed == 0,
            "script, package reopen, or streaming errors");
    if (lane == "boot")
        require(planar_delta(idle_start, stats.pawn_location) > 250.f &&
                    std::abs(stats.pawn_location.z - idle_start.z) < 100.f,
                "walking did not move Alice while keeping floor support");
    std::cout << "W2 " << lane << ' ' << mode << " verified\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "W2 fixture: " << e.what() << '\n';
    return 1;
}
