// The birth of a policeman: his moves.
// The file of the script actions is included, to reach what it keeps to itself. The scripts called with an object are
// noted by their name, as the other ones are.
#include <array>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/world.h"
#include "host.h"
#define private public
#include "core/kismet.h"
#undef private
#define call_with_object(o, n, arg, what) event(o, what)
#include "core/kismet.cpp"
#undef call_with_object

using namespace amr;
using pcbench::Bench;

namespace {
// Entry i of MoveClasses is a class of its own on both sides, or none (`class.I` of the case).
const pcbench::Register moves("init_moves", [](Bench& b) {
    auto* pawn = b.object("pawn");
    auto* base = b.world.linker().find_class("TdGame.TdMove");
    std::vector<Class*> kinds;
    for (auto* o : b.world.linker().objects())
        if (o && o->kind == ObjKind::Class && class_is_a(static_cast<Class*>(o), base)) kinds.push_back(static_cast<Class*>(o));
    Function* fn = b.world.linker().find_function(pawn->cls, names().make("InitMoveObjects"));
    return [&b, pawn, fn, kinds] {
        const auto array = [&](const char* key) -> ScriptArray& {
            return *reinterpret_cast<ScriptArray*>(pawn->props + b.world.prop_of(pawn, key)->offset);
        };
        auto& classes = array("MoveClasses");
        constexpr int count = 49;
        if (int(kinds.size()) < count) throw std::runtime_error("too few classes of moves");
        array_resize(classes, count, sizeof(Object*));
        const auto key = [](const char* name, int i) { return name + std::to_string(i); };
        for (int i = 0; i < count; ++i) static_cast<Object**>(classes.data)[i] = b.loose(key("class.", i)) ? kinds[size_t(i)] : nullptr;
        b.vm.call(pawn, fn, nullptr, true);
        const auto& made = array("Moves");
        b.loose("count") = uint32_t(made.num);
        auto** move = static_cast<Object**>(made.data);
        for (int i = 0; i < count; ++i) {
            uint32_t first = 0, kind = 0, owners = 0;
            if (move[i]) {
                while (move[first] != move[i]) ++first;
                ++first;
                for (int k = 0; k < count; ++k) if (kinds[size_t(k)] == move[i]->cls) kind = uint32_t(k + 1);
                owners = (b.world.get_object(move[i], "PawnOwner") == pawn) + 2 * (b.world.get_object(move[i], "BotOwner") == pawn);
            }
            b.loose(key("move.", i)) = first | kind << 8 | owners << 16;
        }
    };
});

std::pair<uint8_t*, int> links(Bench& b, Object* op, const char* name, size_t count) {
    auto* p = b.world.prop_of(op, name);
    const int stride = prop_element_stride(prop_inner(p));
    auto& a = *reinterpret_cast<ScriptArray*>(op->props + p->offset);
    array_resize(a, 0, stride);
    array_resize(a, int(count), stride);
    return {static_cast<uint8_t*>(a.data), stride};
}
std::pair<uint8_t*, int> output_links(Bench& b, Kismet& k, Object* op, const std::vector<std::string>& names) {
    const auto [at, step] = links(b, op, "OutputLinks", names.size());
    for (size_t i = 0; i < names.size(); ++i) str_set(*reinterpret_cast<ScriptArray*>(at + int(i) * step + k.n_.ol_desc->offset), names[i]);
    return {at, step};
}
void variable_links(Bench& b, Kismet& k, Object* op, const std::vector<std::pair<std::string, std::vector<std::string>>>& names) {
    const auto [at, step] = links(b, op, "VariableLinks", names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        str_set(*reinterpret_cast<ScriptArray*>(at + int(i) * step + k.n_.vl_desc->offset), names[i].first);
        auto& held = *reinterpret_cast<ScriptArray*>(at + int(i) * step + k.n_.vl_vars->offset);
        array_resize(held, int(names[i].second.size()), sizeof(Object*));
        for (size_t j = 0; j < names[i].second.size(); ++j) static_cast<Object**>(held.data)[j] = b.object(names[i].second[j]);
    }
}

// One update of the action that makes policemen, after the input `pin` (none: 0).
const pcbench::Register factory("factory_update", [](Bench& b) {
    auto* op = b.object("op");
    ai_arrival = AiArrival::Together;
    auto k = std::make_shared<Kismet>(b.world.linker(), b.vm, b.world);
    const auto [out, step] = output_links(b, *k, op, {"Finished", "Aborted", "All Dead", "Spawned 1", "Spawned 2"});
    variable_links(b, *k, op, {{"Spawned 1", {"var1"}}, {"Spawned 2", {"var2"}}});
    return [&b, k, op, out = out, step = step] {
        const auto flag = [&](int i) -> uint32_t& { return b.loose("outs+" + std::to_string(44 * i + 24)); };
        for (int i = 0; i < 5; ++i) {
            bool_set(k->n_.ol_impulse, out + i * step + k->n_.ol_impulse->offset, false);
            bool_set(k->n_.ol_disabled, out + i * step + k->n_.ol_disabled->offset, flag(i) & 2);
        }
        if (const int pin = int(b.loose("pin"))) k->actor_factory_activated(op, pin);
        bool produced = false;
        b.loose("ret") = k->actor_factory_update(op, b.number("dt"), &produced);
        for (int i = 0; i < 5; ++i) b.loose("fired." + std::to_string(i)) = bool_get(k->n_.ol_impulse, out + i * step + k->n_.ol_impulse->offset);
    };
});

// What an action gets from the variable of a team: nothing 0, the team it has 1, a new one 2.
const pcbench::Register team("team_var", [](Bench& b) {
    ai_arrival = AiArrival::Together;
    auto k = std::make_shared<Kismet>(b.world.linker(), b.vm, b.world);
    auto *var = b.object("var"), *had = b.object("team");
    str_set(*reinterpret_cast<ScriptArray*>(var->props + b.world.prop_of(var, "TeamName")->offset), "Pusher_Cops");
    return [&b, k, var, had] {
        auto* got = k->var_object(var);
        b.loose("got") = !got ? 0 : got == had ? 1 : 2;
        const bool made = got && got != had;
        b.loose("side") = made ? b.world.get_byte(got, "Side") : 0;
        b.loose("named") = made && str_field(b.world, got, "TeamName") == "Pusher_Cops";
        b.loose("kept") = got && b.world.get_object(var, "Team") == got;
    };
});

// The template of a policeman: none 0, else the class that is chosen.
const pcbench::Register choice("factory_template", [](Bench& b) {
    auto& lk = b.world.linker();
    auto *op = b.object("op"), *factory = b.object("factory");
    const std::array<Class*, 4> kinds{nullptr, lk.find_class("TdGame.AITemplate_Default"), lk.find_class("TdGame.AITemplate_Assault"), lk.find_class("TdGame.AITemplate_PatrolCop")};
    for (int i = 1; i < 4; ++i) if (!kinds[size_t(i)]) throw std::runtime_error("a template is missing");
    return [&b, &lk, op, factory, kinds] {
        *reinterpret_cast<Object**>(op->props + b.world.prop_of(op, "BotTemplate")->offset) = kinds[b.loose("of_action")];
        *reinterpret_cast<Object**>(factory->props + b.world.prop_of(factory, "Template")->offset) = kinds[b.loose("of_factory")];
        b.loose("chosen") = uint32_t(std::find(kinds.begin(), kinds.end(), td_factory_template(lk, op, factory)) - kinds.begin());
    };
});

// A helicopter is made: the variables, the outputs, its crew and the list of the action.
const pcbench::Register chopper("chopper_made", [](Bench& b) {
    auto* op = b.object("op");
    auto k = std::make_shared<Kismet>(b.world.linker(), b.vm, b.world);
    const auto [out, step] = output_links(b, *k, op, {"Finished", "Aborted", "Spawned 1"});
    variable_links(b, *k, op, {{"Spawned 1", {"var1"}}, {"Crew", {"crew1", "crew2"}}});
    return [&b, k, op, out = out, step = step] {
        auto& w = b.world;
        for (int i = 0; i < 3; ++i) {
            bool_set(k->n_.ol_impulse, out + i * step + k->n_.ol_impulse->offset, false);
            bool_set(k->n_.ol_disabled, out + i * step + k->n_.ol_disabled->offset, b.loose("outs+" + std::to_string(44 * i + 24)) & 2);
        }
        auto& list = *reinterpret_cast<ScriptArray*>(op->props + w.prop_of(op, "SpawnedChoppers")->offset);
        array_resize(list, 0, sizeof(Object*));
        set_int_field(w, op, "SpawnedCount", int_field(w, op, "SpawnedCount") - 1);  // ours counts here, the PC before
        bool produced = false;
        k->actor_factory_publish(op, b.object("factory"), b.object("pawn"), 0, false, &produced);
        for (int i = 0; i < 3; ++i) b.loose("fired." + std::to_string(i)) = bool_get(k->n_.ol_impulse, out + i * step + k->n_.ol_impulse->offset);
        b.loose("listed") = list.num == 1 && *static_cast<Object**>(list.data) == b.object("pawn");
    };
});

const pcbench::Register gate("physx_gate", [](Bench& b) {
    auto* op = b.object("op");
    auto k = std::make_shared<Kismet>(b.world.linker(), b.vm, b.world);
    uint8_t* out = output_links(b, *k, op, {"Out"}).first;
    return [&b, k, op, out] {
        bool_set(k->n_.ol_impulse, out + k->n_.ol_impulse->offset, false);
        bool_set(k->n_.ol_disabled, out + k->n_.ol_disabled->offset, b.loose("outs+24") & 2);
        if (b.loose("pins+12")) k->run_native_activated(op, 0);
        b.loose("fired.0") = bool_get(k->n_.ol_impulse, out + k->n_.ol_impulse->offset);
    };
});
}  // namespace
