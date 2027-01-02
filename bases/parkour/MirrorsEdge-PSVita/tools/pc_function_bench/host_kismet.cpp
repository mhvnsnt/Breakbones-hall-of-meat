// The actions of the sequences. The class is opened to reach the step that stands for the native part of an action.
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#define private public
#include "core/kismet.h"
#undef private
#include "core/me_fade.h"
#include "core/me_parkour.h"
#include "core/me_training.h"
#include "host.h"

namespace pcbench {
using namespace amr;
namespace {
// What a variable of an action can point at. 0 is "no variable", 1 is a variable that holds nothing.
const char* const LABELS[] = {"pawn", "pc", "bot", "ctrl", "other", "heli", "pilot"};

struct Action {
    Bench& b;
    Object* op;
    Kismet kismet;
    std::vector<Object*> made;

    explicit Action(Bench& bench) : b(bench), op(bench.object("self")), kismet(bench.world.linker(), bench.vm, bench.world) {
        b.answer = [this](Object* object, const char* name, const Bench::Write& write, const Bench::Read& read) {
            auto* fn = b.vm.find_function(object, names().make(name));
            if (!fn) throw std::runtime_error(std::string("no script function ") + name);
            std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
            if (write) write(fn, parms.data());
            for (const Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                uint8_t* at = parms.data() + p->offset;
                const std::string key = std::string(name) + "." + names().str(p->name);
                if (p->prop_flags & CPF_ReturnParm) {
                    if (p->pk == PropKind::Bool) bool_set(p, at, b.loose("answer." + std::string(name)));
                } else if (p->pk == PropKind::Bool) b.loose("event." + key) = bool_get(p, at);
                else if (p->pk == PropKind::Float || p->pk == PropKind::Int) std::memcpy(&b.loose("event." + key), at, 4);
            }
            if (read) read(fn, parms.data());
        };
    }
    ScriptArray& array(Object* o, const char* name, int* stride, Struct** type) {
        auto* p = b.world.prop_of(o, name);
        *stride = prop_element_stride(prop_inner(p));
        *type = prop_struct_type(prop_inner(p));
        return *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    }
    // Puts the variables of the row on the links of the action.
    void link() {
        int stride;
        Struct* type;
        auto& links = array(op, "VariableLinks", &stride, &type);
        size_t used = 0;
        for (int i = 0; i < links.num; ++i) {
            auto* at = static_cast<uint8_t*>(links.data) + i * stride;
            std::string desc = str_get(*reinterpret_cast<ScriptArray*>(at + type->find_prop(names().make("LinkDesc"))->offset));
            auto& vars = *reinterpret_cast<ScriptArray*>(at + type->find_prop(names().make("LinkedVariables"))->offset);
            std::vector<Object*> list;
            for (int n = 0; n < 3; ++n) {
                const uint32_t v = b.loose("link." + desc + "." + std::to_string(n));
                if (!v) continue;
                if (used == made.size()) made.push_back(b.world.new_subobject(b.world.linker().find_class("Engine.SeqVar_Object"), nullptr));
                b.world.set_object(made[used], "ObjValue", v == 1 ? nullptr : b.object(LABELS[v - 2]));
                list.push_back(made[used++]);
            }
            array_resize(vars, int(list.size()), sizeof(Object*));
            if (!list.empty()) std::memcpy(vars.data, list.data(), list.size() * sizeof(Object*));
        }
        kismet.populate_variables(op);
    }
    // The same for an action whose Targets the case fills.
    void link_targets() {
        int stride;
        Struct* type;
        std::vector<Object*> list;
        const auto& targets = array(op, "Targets", &stride, &type);
        for (int i = 0; i < targets.num; ++i) {
            if (size_t(i) == made.size()) made.push_back(b.world.new_subobject(b.world.linker().find_class("Engine.SeqVar_Object"), nullptr));
            b.world.set_object(made[size_t(i)], "ObjValue", static_cast<Object**>(targets.data)[i]);
            list.push_back(made[size_t(i)]);
        }
        auto& links = array(op, "VariableLinks", &stride, &type);
        auto& vars = *reinterpret_cast<ScriptArray*>(static_cast<uint8_t*>(links.data) + type->find_prop(names().make("LinkedVariables"))->offset);
        array_resize(vars, int(list.size()), sizeof(Object*));
        if (!list.empty()) std::memcpy(vars.data, list.data(), list.size() * sizeof(Object*));
    }
    int inputs() {
        int stride;
        Struct* type;
        return array(op, "InputLinks", &stride, &type).num;
    }
    int input() {
        int stride;
        Struct* type;
        auto& links = array(op, "InputLinks", &stride, &type);
        auto* flag = type->find_prop(names().make("bHasImpulse"));
        for (int i = 0; i < links.num; ++i)
            if (bool_get(flag, static_cast<uint8_t*>(links.data) + i * stride + flag->offset)) return i;
        return links.num;
    }
};

// Activated, and DeActivated where the class has its own.
const Register x1("action", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link();
        if (a->b.given("seed")) core_natives_seed(a->b.loose("seed"));
        a->kismet.run_native_activated(a->op, a->input());
    };
});
const Register x_blur("blur_time", [](Bench& b) {
    return [&b] { td_set_blur_time(b.world, b.object("info"), b.object("self")); };
});
// UpdateOp of an action that lasts.
const Register x2("action_update", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link();
        bool finished = false, output = false;
        a->kismet.run_native_update(a->op, a->input(), 1.f / 30, &finished, &output, false);
        a->b.loose("ret") = finished;
    };
});
// The same for actions that read their Targets, which the case fills.
const Register x3("action_targets", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link_targets();
        a->kismet.run_native_activated(a->op, a->input());
    };
});
const Register x4("update_targets", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        bool finished = false, output = false;
        a->kismet.run_native_update(a->op, a->input(), 1.f / 30, &finished, &output, false);
        a->b.loose("ret") = finished;
    };
});
// One update of a running action with what the end of it does. The case gives the flags that Activated left.
const Register x5("step", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        Kismet::ActiveOp running;
        running.op = a->op;
        running.input = 0;
        running.started = true;
        bool output = false;
        a->b.loose("ret") = a->kismet.step_active(running, 1.f / 30, &output);
    };
});
const Register x8("fade_step", [](Bench& b) {
    return [&b] { b.loose("ret") = me_fade_node_ended(b.world, b.object("self")); };
});
// The end of a level whose only sequence holds the object.
const Register x9("level_leaves", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        auto* seq = a->b.object("seq");
        for (const auto& [owner, name] : {std::pair("self", "SpawnedChoppers"), std::pair("team", "Members")}) {  // the row before emptied it
            int stride;
            Struct* type;
            const auto at = a->b.objects.find(owner);
            if (at != a->b.objects.end() && a->b.world.prop_of(at->second, name)) a->array(at->second, name, &stride, &type).num = 3;
        }
        a->kismet.roots_ = {seq};
        a->kismet.objects_of_[seq] = {};
        a->kismet.objects_of_[seq].append(a->op, a->kismet.seq_var_class_);
        const std::map<std::string, Object*> all = a->b.objects;
        a->kismet.clean_up_level(seq->outer);
        for (const auto& [label, object] : all) 
            if (!a->b.world.is_live(object)) a->b.loose("gone." + label) = 1;
    };
});
const Register x10("factory_ends", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] { a->kismet.actor_factory_ended(a->op); };
});
const Register x11("everyone_died", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] { a->kismet.activate_output_link(a->op, 2); };
});
const Register x12("cutscene_actors", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link();
        a->kismet.find_cutscene_actors(a->op);
    };
});
const Register x13("case_language", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        static const char* const names[] = {"int", "fra", "deu", "esn", "ita"};
        a->kismet.fire_output(a->op, td_language_output(names[a->b.loose("language")]));
    };
});
const Register x_sign("sign_subtitle", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    auto db = std::make_shared<ConfigDb>();
    db->files.resize(1);
    db->files[0].stem = "TdGame";
    b.world.set_game_config(*db);
    return [a, db] {
        Bench& b = a->b;
        for (const char* option : {"bSubtitlesEnabled", "bSubtitlesForcedOff"})
            b.world.set_bool(b.world.game_engine(), option, b.world.get_bool(b.object("engine"), option));
        db->files[0].name = b.loose("language") ? "TdGame.fra" : "TdGame.int";
        int stride;
        Struct* type;
        auto& lines = a->array(a->op, "Subtitles", &stride, &type);
        const char* const texts[] = {"0", "1", "2"};
        for (int i = 0; i < lines.num; ++i)
            str_set(*reinterpret_cast<ScriptArray*>(static_cast<uint8_t*>(lines.data) + i * stride + type->find_prop(names().make("Text"))->offset), texts[i]);
        a->kismet.clear_subtitles();
        a->kismet.trigger_subtitle(a->op);
        const auto& shown = a->kismet.subtitles_;
        if (shown.empty()) return;
        b.loose("event.shown") = 1;
        b.number("event.priority") = shown[0].priority;
        b.loose("event.wrap") = shown[0].manual_wrap;
        b.loose("event.translation") = shown[0].translation;
        // A line that ours drops has no time of its own: it starts with the next one.
        float next = shown.back().start + shown.back().duration;
        b.number("event.time.3") = next;
        for (int i = 2, n = int(shown.size()) - 1; i >= 0; --i) {
            if (n >= 0 && shown[size_t(n)].text == texts[i]) next = shown[size_t(n--)].start;
            b.number("event.time." + std::to_string(i)) = next;
        }
    };
});
const Register x_sound("play_sound", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] { a->kismet.td_play_sound_activated(a->op, 0, true); };
});
const Register x14("animation_starts", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] { start_me_action_anim(a->b.world, a->op, {a->b.object("bot")}); };
});
// The start of an action by its input, with the scripts that belong to it.
const Register x6("start", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link();
        a->kismet.active_ops_.clear();
        a->kismet.activate_input(a->op, a->input() % a->inputs());
    };
});
const Register x7("start_targets", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link_targets();
        a->kismet.active_ops_.clear();
        a->kismet.activate_input(a->op, a->input() % a->inputs());
    };
});
}  // namespace
}  // namespace pcbench
