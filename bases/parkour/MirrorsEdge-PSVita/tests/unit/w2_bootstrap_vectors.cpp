#include "w2_hysteria_vectors.h"

#include "core/game.h"
#include "core/natives_kynapse.h"
#include "core/player.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/script_profile.h"
#include "core/ui_bridge.h"
#include "core/world.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace amr {
namespace {

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

// Exercise cooked handlers and observe their first dispatch order without
// intercepting/replacing their script. Each console vector step is synchronous.
template<class Invoke>
std::vector<std::string> calls(const ScenarioFrame& f, Invoke invoke) {
    const auto close = [](std::FILE* file) { if (file) std::fclose(file); };
    const std::unique_ptr<std::FILE, decltype(close)> output(std::tmpfile(), close);
    check(bool(output), "cannot open script profile");
    struct Exclusive {
        bool old = perf::exclusive_on;
        Exclusive() { perf::exclusive_on = true; }
        ~Exclusive() { perf::exclusive_on = old; }
    } exclusive;
    script_profile::Session session(output.get());
    {
        script_profile::Tick tick(f.frame);
        invoke();
    }
    check(session.finish(), "cannot finish script profile");
    std::rewind(output.get());
    std::vector<std::string> symbols;
    std::set<unsigned> invoked;
    char line[2048];
    while (std::fgets(line, sizeof line, output.get())) {
        std::istringstream row(line);
        std::string kind;
        unsigned index;
        row >> kind;
        if (kind == "symbol") {
            std::string path;
            row >> index >> path;
            symbols.resize(std::max(symbols.size(), size_t(index) + 1));
            symbols[index] = path;
        } else if (kind == "code_tick") {
            int frame;
            row >> frame >> index;
            invoked.insert(index);
        } else if (kind == "native") {
            unsigned caller;
            row >> caller >> index;
            invoked.insert(index);
        }
    }
    // IDs are allocated at first encounter in this single invocation.
    std::vector<std::string> order;
    for (unsigned index : invoked) order.push_back(symbols.at(index));
    return order;
}

auto locate(const std::vector<std::string>& order, std::string_view suffix) {
    return std::find_if(order.begin(), order.end(), [&](const auto& path) {
        return path.size() >= suffix.size() &&
               std::string_view(path).substr(path.size() - suffix.size()) == suffix;
    });
}

void write_int(World& w, Object* o, const char* field, int n) {
    const auto* p = w.prop_of(o, field);
    check(p && p->pk == PropKind::Int, field);
    put_int(o->props + p->offset, n);
}

int read_int(World& w, Object* o, const char* field) {
    const auto* p = w.prop_of(o, field);
    check(p && p->pk == PropKind::Int, field);
    int32_t n;
    std::memcpy(&n, o->props + p->offset, sizeof n);
    return n;
}

Object* exported(const ScenarioFrame& f, const char* package, int index) {
    for (const auto& pkg : f.linker->packages())
        if (pkg->name() == package) return f.linker->resolve(pkg.get(), index);
    return nullptr;
}

struct ArrayRestore {
    const Property* property;
    uint8_t* addr;
    ScriptArray saved{};
    ArrayRestore(World& w, Object* o, const char* field) : property(w.prop_of(o, field)) {
        check(property && property->pk == PropKind::Array, field);
        addr = o->props + property->offset;
        prop_copy(property, reinterpret_cast<uint8_t*>(&saved), addr);
    }
    ~ArrayRestore() {
        prop_destroy(property, addr);
        std::memcpy(addr, &saved, sizeof saved);
    }
};

void console(const ScenarioFrame& f, std::istringstream& row) {
    auto& w = *f.world;
    auto* pc = f.game->player_controller;
    auto* pawn = f.game->pawn;
    auto* game = f.game->game;
    auto* action = exported(f, "Chapter1_W2_RR_02_S", 948);
    check(action, "cooked console action not loaded");
    ArrayRestore commands(w, action, "Commands");
    const auto* inner = prop_inner(commands.property);
    check(inner && inner->pk == PropKind::Str, "Commands is not a string array");
    auto* player = w.get_object(pc, "Player");
    auto* cheats = w.get_object(pc, "CheatManager");
    auto* hud = w.get_object(game, "GFxHUDMenu");
    auto* checkpoint = w.get_object(game, "MyCheckPointManager");
    auto* last = w.get_object(checkpoint, "LastCheckPoint");
    check(player && cheats && hud, "console fixture lacks live Player, CheatManager or HUD");
    int hp, max_hp, count;
    float regen, wait;
    bool want_hud, has_player, has_cheats;
    row >> hp >> max_hp >> regen >> wait >> want_hud >> has_player >> has_cheats >> count;
    check(bool(row), "invalid console vector");
    write_int(w, pawn, "Health", hp);
    write_int(w, pawn, "HealthMax", max_hp);
    w.set_float(pawn, "HealthRegen", regen);
    w.set_float(pawn, "HealthRegenWaitCount", wait);
    w.set_object(game, "GFxHUDMenu", want_hud ? hud : nullptr);
    w.set_object(pc, "Player", has_player ? player : nullptr);
    w.set_object(pc, "CheatManager", has_cheats ? cheats : nullptr);
    try {
        for (int i = 0; i < count; ++i) {
            std::string command, outcome, receiver;
            bool expected_hud;
            row >> std::quoted(command) >> outcome >> receiver >> hp >> regen >> wait >> expected_hud;
            check(bool(row), "invalid console step");
            prop_destroy(commands.property, commands.addr);
            auto& arr = *reinterpret_cast<ScriptArray*>(commands.addr);
            array_resize(arr, 1, prop_element_stride(inner));
            str_set(*static_cast<ScriptArray*>(arr.data), command);
            const auto before_hud = w.ui().runtime().event_count();
            const auto order = calls(f, [&] {
                check(w.call_with_object(pc, names().make("OnConsoleCommand"), action, "TV-0055"),
                      "cooked OnConsoleCommand dispatch failed");
            });
            const auto set = locate(order, ".AliceCheatManager.sethealth");
            const auto health = locate(order, ".AliceCheatManager.Health");
            const auto dispatch = std::min(set, health);
            const auto message = locate(order, ".ClientMessage");
            const auto update = locate(order, ".UpdateAliceHealth");
            const bool handled = outcome == "handled";
            check((dispatch != order.end()) == handled, "unexpected cheat command dispatch");
            check((locate(order, ".ConsoleCommand") != order.end()) == (outcome != "filtered"),
                  "cooked set/setnopec filter mismatch");
            check((message != order.end()) == handled && (!handled || dispatch < message),
                  "missing or misordered ClientMessage");
            check((update != order.end()) == expected_hud && (!expected_hud || message < update),
                  "missing or misordered UpdateAliceHealth");
            check((w.ui().runtime().event_count() != before_hud) == expected_hud, "unexpected GFx health update");
            if (expected_hud) {
                const auto views = w.ui().runtime().views();
                check(std::any_of(views.begin(), views.end(), [&](const auto& view) {
                    return view.asset == UiAsset::Hud && view.hud.health == hp && view.hud.health_max == max_hp;
                }), "GFx health and maximum mismatch");
            }
            check(w.get_float(pawn, "HealthRegen") == regen && w.get_float(pawn, "HealthRegenWaitCount") == wait &&
                  read_int(w, pawn, "Health") == hp && read_int(w, pawn, "HealthMax") == max_hp,
                  "HP/regen/wait/maximum mismatch");
            check(w.get_object(checkpoint, "LastCheckPoint") == last &&
                  std::none_of(order.begin(), order.end(), [](const auto& name) {
                      return name.find("CheckPoint") != std::string::npos || name.find("SaveGame") != std::string::npos;
                  }), "console command touched the checkpoint path");
        }
    } catch (...) {
        w.set_object(game, "GFxHUDMenu", hud);
        w.set_object(pc, "Player", player);
        w.set_object(pc, "CheatManager", cheats);
        throw;
    }
    w.set_object(game, "GFxHUDMenu", hud);
    w.set_object(pc, "Player", player);
    w.set_object(pc, "CheatManager", cheats);
    write_int(w, pawn, "HealthMax", 100);
}

void offline(const ScenarioFrame& f, std::istringstream& row) {
    auto& w = *f.world;
    int mode;
    bool game_present, preexisting, present, construct, want_init;
    std::string branch;
    row >> mode >> game_present >> preexisting >> branch >> present >> construct >> want_init;
    check(bool(row), "invalid offline vector");
    auto* wi = w.world_info();
    auto* pc = w.new_subobject(f.game->player_controller->cls, f.game->player_controller);
    check(pc, "could not allocate controller fixture");
    auto* game = w.get_object(wi, "Game");
    const uint8_t old_mode = w.get_byte(wi, "NetMode");
    auto* prior = preexisting ? w.new_subobject(f.linker->find_class("AliceGame.AliceCheatManager"), pc) : nullptr;
    w.set_object(pc, "WorldInfo", wi);
    w.set_object(pc, "CheatManager", prior);
    w.set_byte(wi, "NetMode", uint8_t(mode));
    w.set_object(wi, "Game", game_present ? game : nullptr);
    const auto order = calls(f, [&] { check(w.event(pc, "PostBeginPlay"), "PostBeginPlay failed"); });
    w.set_object(wi, "Game", game);
    w.set_byte(wi, "NetMode", old_mode);
    auto* manager = w.get_object(pc, "CheatManager");
    check((manager != nullptr) == present && (manager && manager != prior) == construct,
          "incorrect offline cheat manager allocation");
    check(locate(order, "." + branch) != order.end(), "wrong base PostBeginPlay branch");
    check((locate(order, ".InitCheatManager") != order.end()) == want_init, "wrong InitCheatManager call count");
    if (construct)
        check(manager->cls == f.linker->find_class("AliceGame.AliceCheatManager") &&
              manager->outer == pc && w.get_object(manager, "Outer") == pc &&
              w.get_bool(manager, "bCanHysteria"), "manager class, Outer or cooked default is wrong");
}

void binding(const ScenarioFrame& f, std::istringstream& row) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    auto* input = w.get_object(f.game->player_controller, "PlayerInput");
    auto* layout = w.get_object(input, "layout");
    check(layout, "cooked InitControlLayout did not allocate its layout");
    ArrayRestore bindings(w, input, "Bindings");
    int applied;
    bool trigger, camera;
    std::string key, phase;
    row >> applied >> key >> phase >> trigger >> camera;
    check(bool(row), "invalid input vector");
    if (applied)
        check(w.event_parms(input, "setControlLayout", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props)
                if (p->pk == PropKind::Int && (p->prop_flags & CPF_Parm)) put_int(parms + p->offset, applied);
        }) && read_int(w, layout, "LayoutIndex") == applied, "cooked layout application failed");
    write_int(w, pawn, "Health", 8);
    w.set_bool(pawn, "bHysteriaTriggered", false);
    w.set_bool(pawn, "bInHysteriaMode", false);
    const auto order = calls(f, [&] {
        f.player->input_key(names().make(key), phase == "pressed" ? InputKeyPhase::Pressed :
                            phase == "released" ? InputKeyPhase::Released : InputKeyPhase::Repeat);
    });
    check((locate(order, ".AlicePawn.TriggerHysteria") != order.end()) == trigger,
          "binding did not route to the expected trigger receiver");
    check((locate(order, ".ToggleCloseFollowCamera") != order.end()) == camera, "camera release clause mismatch");
    check(w.get_bool(pawn, "bHysteriaTriggered") == trigger && !w.get_bool(pawn, "bInHysteriaMode"),
          "input did not leave Hysteria at the pending boundary");
    w.set_bool(pawn, "bHysteriaTriggered", false);
}

void brain_control(const ScenarioFrame& f, std::istringstream& row) {
    auto& w = *f.world;
    int initial, init, hold, after, final;
    bool cached, compatible, outstanding, accept, stop, translate;
    row >> initial >> init >> cached >> compatible >> hold >> outstanding >> after >> final >> accept >> stop >> translate;
    check(bool(row), "invalid Sphinx vector");
    KynapseEntity entity;
    entity.has_brain = true;
    entity.pawn = f.game->pawn;
    entity.brain.state = initial;
    entity.brain.compatible = compatible;
    if (init >= 0) entity.brain.finish_init(init != 0);
    check(entity.brain.state == after, "incorrect Sphinx init state");
    // Run the real resolver against a spare controller, so a failed resolver
    // can't accidentally pass a filtered pointer from this fixture.
    auto* pc = w.new_subobject(f.game->player_controller->cls, f.game->player_controller);
    w.set_object(pc, "Pawn", entity.pawn);
    if (cached) kynapse_cache_entity(pc, entity);
    auto* brain = kynapse_controller_brain(w, pc);
    bool stopped = false, translated = false;
    const bool accepted = hold >= 0 && kynapse_set_kismet_control(brain, hold != 0, [&] {
        check(brain->state == after && !translated, "Goto stopped after state or root motion changed");
        stopped = outstanding;
    }, [&] {
        check(brain->state == 2, "root motion set before entering normal state");
        translated = true;
    });
    const auto* post = kynapse_entity(pc);
    const auto state = post ? post->brain.state : entity.brain.state;
    kynapse_clear_entity(pc);
    check(state == final && accepted == accept && stopped == stop && translated == translate,
          "incorrect Sphinx control state or side effects");
}
}

void run_bootstrap_vectors(const ScenarioFrame& f) {
    std::string line;
    unsigned count = 0, failures = 0;
    while (std::getline(std::cin, line)) {
        std::istringstream row(line);
        std::string rule, id;
        row >> rule >> id;
        try {
            if (rule == "console_hp") console(f, row);
            else if (rule == "offline_setup") offline(f, row);
            else if (rule == "input_binding") binding(f, row);
            else if (rule == "sphinx_state") brain_control(f, row);
            else throw std::runtime_error("unknown bootstrap vector rule");
        } catch (const std::exception& e) {
            std::cerr << "TV-0055 " << id << " FAIL " << e.what() << '\n';
            ++failures;
            continue;
        }
        std::cout << "TV-0055 " << id << " PASS\n";
        ++count;
    }
    check(count == 38 && !failures, "incomplete TV-0055 bootstrap matrix");
}
}
