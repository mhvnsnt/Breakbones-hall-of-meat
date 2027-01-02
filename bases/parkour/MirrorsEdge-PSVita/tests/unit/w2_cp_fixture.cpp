#include "w2_cp_fixture.h"
#include "core/actor_collision.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/props.h"
#include "core/streaming.h"
#include "core/ui_bridge.h"
#include "core/world.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace amr;
namespace {
constexpr auto map = "Chapter1_W2_P";
constexpr auto pad_pkg = "Chapter1_W2_CP_02_S";
constexpr auto cp3 = "Chapter1_W2_CP_03_NPC";
constexpr auto cp7 = "Chapter1_W2_CP_07_NPC";
constexpr auto exit_pkg = "Chapter1_W2_CP_07_S";

void check(bool ok, const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}

Object* find(const ScenarioFrame& f, const char* package, int id) {
    for (const auto& p : f.linker->packages())
        if (p->name() == package) return f.linker->resolve(p.get(), id);
    return nullptr;
}

Object* obj(const ScenarioFrame& f, const char* package, int id) {
    auto* o = find(f, package, id);
    check(o && o->props, std::string("missing ") + package + ':' + std::to_string(id));
    return o;
}

int32_t number(const ScenarioFrame& f, Object* o, const char* field) {
    auto* p = f.world->prop_of(o, field);
    check(p && p->pk == PropKind::Int, std::string("missing int ") + field);
    int32_t n;
    std::memcpy(&n, o->props + p->offset, 4);
    return n;
}

int count(const ScenarioFrame& f, const char* pkg, int id) {
    return number(f, obj(f, pkg, id), "ActivateCount");
}

int value(const ScenarioFrame& f, const char* pkg, int id) {
    return number(f, obj(f, pkg, id), "ValueA");
}

const ScriptArray* array(const Object* o, const char* field, const Property** inner = nullptr) {
    auto* p = o->cls->find_prop(names().make(field));
    if (!p || p->pk != PropKind::Array) return nullptr;
    if (inner) *inner = prop_inner(p);
    return reinterpret_cast<const ScriptArray*>(o->props + p->offset);
}

struct Row {
    const Struct* type;
    const uint8_t* data;
    const Property* prop(const char* field) const { return type->find_prop(names().make(field)); }
    template<class T> T get(const char* field) const {
        T out{};
        auto* p = prop(field);
        if (p) std::memcpy(&out, data + p->offset, sizeof out);
        return out;
    }
    bool bit(const char* field) const {
        auto* p = prop(field);
        return p && bool_get(p, data + p->offset);
    }
    std::string str(const char* field) const {
        auto* p = prop(field);
        return p ? str_get(*reinterpret_cast<const ScriptArray*>(data + p->offset)) : std::string{};
    }
    std::vector<Row> rows(const char* field) const;
};

std::vector<Row> rows(const ScriptArray* a, const Property* inner) {
    std::vector<Row> result;
    if (!a || !inner) return result;
    for (int32_t i = 0; i < a->num; ++i)
        result.push_back({prop_struct_type(inner), static_cast<const uint8_t*>(a->data) +
                                                   size_t(i) * prop_element_stride(inner)});
    return result;
}
std::vector<Row> Row::rows(const char* field) const {
    auto* p = prop(field);
    return p ? ::rows(reinterpret_cast<const ScriptArray*>(data + p->offset), prop_inner(p))
             : std::vector<Row>{};
}
std::vector<Row> rows(Object* o, const char* field) {
    const Property* inner = nullptr;
    auto* a = array(o, field, &inner);
    return rows(a, inner);
}

Object* spawned(const ScenarioFrame& f, const char* pkg, int factory) {
    auto* o = obj(f, pkg, factory);
    for (auto v : rows(o, "VariableLinks")) {
        if (v.str("LinkDesc") != "Spawned") continue;
        auto vars = v.get<ScriptArray>("LinkedVariables");
        for (int32_t i = 0; i < vars.num; ++i) {
            Object* var = static_cast<Object* const*>(vars.data)[i];
            if (!var) continue;
            if (auto* a = f.world->get_object(var, "ObjValue")) return a;
            const auto name = f.world->get_name(var, "FindVarName");
            if (name.none()) continue;
            for (auto* candidate : f.world->kismet()->sequence_objects(o->outer))
                if (f.world->get_name(candidate, "VarName") == name)
                    if (auto* a = f.world->get_object(candidate, "ObjValue")) return a;
        }
    }
    return nullptr;
}

void death(const ScenarioFrame& f, const char* pkg, int factory) {
    auto* a = spawned(f, pkg, factory);
    check(a && f.world->is_live(a), "factory did not produce live pawn " + std::to_string(factory));
    check(f.world->kismet()->notify_death(a, f.game->pawn) > 0,
          "no death listeners for factory " + std::to_string(factory));
    check(f.world->destroy(a), "cannot remove test pawn");
    std::cout << "cp witness f" << f.frame << " death factory " << factory << '\n';
}

void touch(const ScenarioFrame& f, const char* pkg, int id, int origin) {
    auto* ev = obj(f, pkg, id);
    auto* actor = obj(f, pkg, origin);
    check(f.world->get_object(ev, "Originator") == actor, "touch originator differs");
    const int before = number(f, ev, "TriggerCount");
    f.world->kismet()->notify_touch(actor, f.game->pawn, true);
    check(number(f, ev, "TriggerCount") == before + 1, "touch rejected at export " + std::to_string(id));
    std::cout << "cp witness f" << f.frame << " touch " << id << " origin " << origin << '\n';
}

void press_pad(const ScenarioFrame& f) {
    auto& w = *f.world;
    Object* pad = obj(f, pad_pkg, 960);
    check(w.get_object(obj(f, pad_pkg, 1055), "Originator") == pad, "wrong pressure pad originator");
    auto* touching = w.prop_of(pad, "Touching");
    auto& contacts = *reinterpret_cast<ScriptArray*>(pad->props + touching->offset);
    check(!contacts.num, "pressure pad has other contacts");
    // Supply the contact and base normally produced by the movement solver.
    // CheckActors and Tick decide if that contact actually activates the pad.
    auto* base = w.get_object(f.game->pawn, "Base");
    update_actor_base(w, f.game->pawn, pad);
    array_resize(contacts, 1, sizeof(Object*));
    std::memcpy(contacts.data, &f.game->pawn, sizeof(Object*));
    check(w.event(pad, "Touch"), "pressure pad Touch failed");
    check(w.event(pad, "CheckActors"), "pressure pad CheckActors failed");
    check(w.get_bool(pad, "IsActived"), "pressure pad did not accept Alice's contact");
    for (int i = 0; i < 16 && !w.get_bool(pad, "IsActiveEventTrigged"); ++i)
        check(w.event_parms(pad, "Tick", [&](Function* fn, uint8_t* parms) {
            auto* p = fn->find_prop(names().make("DeltaTime"));
            const float dt = 1.f / 30.f;
            std::memcpy(parms + p->offset, &dt, sizeof dt);
        }), "pressure pad Tick failed");
    check(w.get_bool(pad, "IsActiveEventTrigged"), "pressure pad never emitted PadActivated");
    array_resize(contacts, 0, sizeof(Object*));
    update_actor_base(w, f.game->pawn, base);
    check(w.event(pad, "CheckActors"), "pressure pad release failed");
}

void frame_cp3(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto* s = streaming_instance();
    switch (f.frame) {
    case 10:
        for (auto* p : {pad_pkg, cp3}) check(s->request(p, true), std::string("request failed ") + p);
        break;
    case 20:
        for (auto* p : {pad_pkg, cp3}) {
            check(s->level_visible(p), std::string("not visible ") + p);
            check(obj(f, p, p == pad_pkg ? 960 : 4298)->package->released() == obj(f, map, 1016)->package->released(),
                  "stream package release state differs");
        }
        check(!spawned(f, cp3, 2802), "room 1 EyePot already spawned");
        touch(f, map, 724, 1016);
        break;
    case 80:
        check(count(f, map, 527) == 1 && count(f, map, 474) == 1 &&
              spawned(f, cp3, 2802), "room 1 checkpoint did not spawn EyePot");
        std::cout << "cp witness checkpoint Finished spawned EyePot\n";
        touch(f, cp3, 3045, 4298);
        press_pad(f);
        break;
    case 100: {
        auto* act = obj(f, pad_pkg, 1014);
        check(w.get_bool(act, "bIsSkippable") && w.get_bool(act, "bShowSkipUI"), "Matinee not skippable");
        check(w.get_bool(act, "bIsPlaying") && w.get_bool(f.game->player_controller, "bCinematicMode"),
              "pressure-pad cinematic did not start");
        check(!w.get_bool(f.game->pawn, "bHidden"), "pad cinematic hid Alice");
        f.player->input_key(names().make("X"), InputKeyPhase::Pressed);
        check(w.get_bool(f.game->player_controller, "bCancelMatineeHintExisting"),
              "Matinee 1014 did not show its skip hint");
        break;
    }
    case 122:
        death(f, cp3, 2791);
        break;
    case 143:
        check(value(f, cp3, 2986) == 1 && count(f, cp3, 2906) == 0, "room 1 ended early");
        death(f, cp3, 2802);
        break;
    case 167:
        check(value(f, cp3, 2986) == 2 && count(f, cp3, 2906) == 1 &&
              count(f, cp3, 2957) == 0, "room 1 did not end independently");
        break;
    case 196:
        press_pad(f);
        break;
    case 205:
        check(number(f, obj(f, pad_pkg, 1055), "TriggerCount") == 2 && count(f, pad_pkg, 1013) == 2 &&
              count(f, pad_pkg, 1014) == 1 && count(f, pad_pkg, 1018) == 2,
              "pad repeat did not pass only the independent Matinee link");
        check(!w.get_bool(obj(f, pad_pkg, 1014), "bIsPlaying") &&
              !w.get_bool(f.game->player_controller, "bCinematicMode"), "pad Matinee did not complete");
        check(spawned(f, cp3, 2807) && spawned(f, cp3, 2813), "room 2 EyePots not staged");
        core_natives_seed(1);
        touch(f, cp3, 3044, 4299);
        break;
    case 215:
        check(count(f, cp3, 2957) == 1, "room 2 first selection missing or premature second draw");
        break;
    case 241:
        check(count(f, cp3, 2957) == 2, "room 2 missing two gate passes");
        break;
    case 310:
        death(f, cp3, 2807);
        break;
    case 319:
        check(count(f, cp3, 2956) == 0 && value(f, cp3, 2987) == 1, "EyePot death started MiniGrunt group");
        break;
    case 321: {
        int n = 0;
        for (int id : {2792, 2793, 2798}) {
            if (!spawned(f, cp3, id)) continue;
            if (!n) death(f, cp3, id);
            ++n;
        }
        check(n == 2, "RandomSwitch did not spawn distinct MiniGrunts");
        break;
    }
    case 361: {
        check(count(f, cp3, 2956) == 1 && value(f, cp3, 2987) == 2, "first grunt death did not draw the bonus wave");
        int singles = 0;
        for (int id : {2792, 2793, 2798})
            if (w.is_live(spawned(f, cp3, id))) { death(f, cp3, id); ++singles; }
        check(singles == 1, "wrong surviving single grunt count");
        const std::vector<std::vector<int>> groups{{2795, 2797, 2790}, {2794, 2796, 2799}};
        const int chosen = w.is_live(spawned(f, cp3, 2795)) ? 0 : 1;
        for (int id : groups[1-chosen]) check(!spawned(f, cp3, id), "both reinforcement groups spawned");
        for (int i = 0; i < 2; ++i) death(f, cp3, groups[chosen][i]);
        break;
    }
    case 410:
        check(count(f, cp3, 2813) == 1, "room 2 EyePot fight respawned the actor");
        death(f, cp3, 2813);
        break;
    case 420:
        check(value(f, cp3, 2987) == 6 && count(f, cp3, 2905) == 0, "room 2 completed before seven deaths");
        death(f, cp3, w.is_live(spawned(f, cp3, 2790)) ? 2790 : 2799);
        break;
    case 439:
        check(value(f, cp3, 2987) == 7 && count(f, cp3, 2905) == 1 &&
              count(f, cp3, 2786) == 0 && s->level_loaded(cp3), "room 2 exit delay was bypassed");
        break;
    case 495:
        check(!s->level_loaded(cp3) && !find(f, cp3, 2905) &&
              w.get_bool(obj(f, map, 316), "bDisabled") &&
              count(f, map, 578) == 1 && count(f, map, 547) == 1,
              "CP_03 unload did not complete through the streaming action");
        std::cout << "cp witness CP_03 two distinct draws, one group, exact 2/7 gates, and separate unload completion\n";
        break;
    default:
        break;
    }
}

void destroy_hive(const ScenarioFrame& f, int event, int variable) {
    auto& w = *f.world;
    Object* hive = w.get_object(obj(f, cp7, variable), "ObjValue");
    auto* template_event = obj(f, cp7, event);
    const auto& events = w.kismet()->sequence_objects(template_event->outer);
    check(w.is_live(hive) && std::any_of(events.begin(), events.end(), [&](Object* e) {
        return e->cls == template_event->cls && w.get_object(e, "Originator") == hive;
    }), "hive has no loaded-and-visible Destroyed binding " + std::to_string(event));
    check(w.destroy(hive), "hive destruction failed " + std::to_string(event));
    std::cout << "cp witness f" << f.frame << " hive Destroyed event " << event << '\n';
}

void frame_cp7(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto* s = streaming_instance();
    switch (f.frame) {
    case 10:
        for (auto* p : {exit_pkg, cp7}) check(s->request(p, true), std::string("request failed ") + p);
        break;
    case 20:
        for (auto* p : {exit_pkg, cp7}) check(s->level_visible(p), std::string("not visible ") + p);
        check(!w.get_bool(obj(f, exit_pkg, 7), "IsAvailable"), "CP_07 switch starts available");
        touch(f, cp7, 5214, 7502);
        break;
    case 195:
        for (int id : {4816, 4819, 4822, 4824, 4825, 4832})
            check(w.is_live(spawned(f, cp7, id)), "initial CP_07 spawn missing: " + std::to_string(id));
        death(f, cp7, 4816);
        death(f, cp7, 4819);
        break;
    case 207:
        check(value(f, cp7, 5140) == 0 && value(f, cp7, 5139) == 0, "fly death counted as combat death");
        check(count(f, cp7, 4946) == 1, "fly death did not arm replacement");
        destroy_hive(f, 5164, 5454);
        destroy_hive(f, 5165, 5462);
        death(f, cp7, 4832);
        break;
    case 224:
        check(value(f, cp7, 5140) == 3 && value(f, cp7, 5139) == 3 &&
              !spawned(f, cp7, 4838), "wave gate opened before four events");
        death(f, cp7, 4825);
        break;
    case 241:
        check(value(f, cp7, 5140) == 4 && value(f, cp7, 5139) == 4 &&
              w.is_live(spawned(f, cp7, 4838)) && w.is_live(spawned(f, cp7, 4828)) &&
              !spawned(f, cp7, 4827) && !spawned(f, cp7, 4826), "reinforcement order/delay wrong");
        break;
    case 385: {
        check(count(f, cp7, 4816) == 2 && count(f, cp7, 4819) == 1 &&
              w.is_live(spawned(f, cp7, 4816)), "live/destroyed hive retry gates differ");
        check(value(f, cp7, 5140) == 4 && value(f, cp7, 5139) == 4, "replacement changed encounter count");
        destroy_hive(f, 5163, 5446);
        death(f, cp7, 4824);
        break;
    }
    case 400:
        death(f, cp7, 4827);
        death(f, cp7, 4838);
        death(f, cp7, 4828);
        break;
    case 466:
        check(value(f, cp7, 5140) == 6 && value(f, cp7, 5139) == 9 &&
              count(f, cp7, 4814) == 0, "final gate opened before ten events");
        death(f, cp7, 4826);
        break;
    case 480:
        check(value(f, cp7, 5139) == 10 && count(f, cp7, 4814) == 1, "ten-event combat finish missing");
        check(w.get_bool(obj(f, exit_pkg, 7), "IsAvailable") &&
              w.get_bool(obj(f, exit_pkg, 2752), "bIsPlaying"), "CP_07 exit switch/Matinee did not activate");
        break;
    case 523:
        check(!w.get_bool(obj(f, exit_pkg, 2752), "bIsPlaying") && s->level_loaded(cp7),
              "CP_07 exit did not complete independently of unload");
        std::cout << "cp witness CP_07 final count 10, exit completed, no direct unload\n";
        break;
    default:
        break;
    }
}
} // namespace

void configure_w2_cp(ScenarioOptions& opt, const std::string& lane) {
    if (auto* cache = std::getenv("AMR_W2_CP_COLLISION")) opt.level_collision_cache_dir = cache;
    if (auto* cook = std::getenv("AMR_W2_CP_COOK_COLLISION")) opt.level_collision_cook_dir = cook;
    if (auto* save = std::getenv("AMR_W2_CP_SAVE_DIR")) opt.save_dir = save;
    opt.ticks = lane == "cp3" ? 505 : lane == "cp7" ? 530 : 22;
    opt.frames.ui_input = [](const ScenarioFrame& f) {
        if (f.frame == 2) f.world->ui().set_buttons(ui_button(UiButton::Back));
        return true;
    };
    opt.frames.begin = [lane](const ScenarioFrame& f, float*) {
        try {
            if (lane == "cp3") frame_cp3(f);
            if (lane == "cp7") frame_cp7(f);
            if (lane == "cp-vectors") {
                if (f.frame == 10)
                    for (auto* p : {pad_pkg, cp3, cp7, exit_pkg}) check(streaming_instance()->request(p, true), p);
                if (f.frame == 20) run_w2_cp_vectors(f);
            }
        } catch (const std::exception&) {
            for (const auto& [frame, line] : f.world->kismet()->trace_lines())
                if (frame >= 10) std::cerr << line << '\n';
            for (const auto& [error, n] : f.world->event_errors()) std::cerr << n << ' ' << error << '\n';
            throw;
        }
        return true;
    };
}


void run_w2_cp_vectors(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto& k = *w.kismet();
    // Read only the recovered CP_World tables. The supplied gap is never
    // consumed as a package body or presented as a playable level.
    const char* dir = std::getenv("AMR_W2_PACKAGES");
    check(dir != nullptr, "missing CP_World data directory");
    auto world_meta = Package::load_file(std::string(dir) + "/Chapter1_W2_CP_World.upk",
                                         Package::Mode::kStream, nullptr);
    check(bool(world_meta), "cannot read CP_World recovered tables");
    const auto& sum = world_meta->summary();
    std::cout << "cp meta " << sum.version << ' ' << sum.header_size << ' ' << sum.name_count
              << ' ' << sum.import_count << ' ' << sum.export_count << '\n';
    for (size_t i = 0; i < world_meta->exports().size(); ++i) {
        const auto& exp = world_meta->exports()[i];
        std::cout << "cp serial " << std::quoted(names().str(exp.name)) << ' '
                  << std::quoted(world_meta->class_name_of_export(i)) << ' '
                  << exp.serial_offset << ' ' << exp.serial_size << '\n';
    }
    for (auto* package : {map, pad_pkg, cp3, cp7, exit_pkg}) {
        for (const auto& pkg : f.linker->packages()) {
            if (pkg->name() != package) continue;
            for (size_t i = 0; i < pkg->exports().size(); ++i) {
                auto* o = find(f, package, int(i + 1));
                if (!o || !o->props || !o->cls) continue;
                const auto cls = o->cls->path();
                if (cls.find("Seq") == std::string::npos && cls != "Engine.InterpData") continue;
                std::cout << "cp node " << package << ' ' << i+1 << ' ' << cls << ' '
                          << std::quoted(names().str(o->name)) << ' '
                          << (o->outer ? o->outer->export_index + 1 : 0) << '\n';
                auto outputs = rows(o, "OutputLinks");
                auto inputs = rows(o, "InputLinks");
                auto vars = rows(o, "VariableLinks");
                for (size_t pin = 0; pin < outputs.size(); ++pin) {
                    const auto& row = outputs[pin];
                    std::cout << "cp output " << package << ' ' << i+1 << ' ' << pin << ' '
                              << std::quoted(row.str("LinkDesc")) << ' ' << row.bit("bDisabled")
                              << ' ' << row.bit("bDisabledPIG") << ' '
                              << (row.get<Object*>("LinkedOp") ? row.get<Object*>("LinkedOp")->export_index + 1 : 0);
                    for (auto edge : row.rows("Links")) {
                        auto* t = edge.get<Object*>("LinkedOp");
                        if (t) std::cout << ' ' << t->export_index + 1 << ' ' << edge.get<int32_t>("InputLinkIdx");
                    }
                    std::cout << '\n';
                }
                for (size_t pin = 0; pin < inputs.size(); ++pin) {
                    const auto& row = inputs[pin];
                    auto* entry = row.get<Object*>("LinkedOp");
                    std::cout << "cp input " << package << ' ' << i+1 << ' ' << pin << ' '
                              << std::quoted(row.str("LinkDesc")) << ' ' << (entry ? entry->export_index + 1 : 0)
                              << ' ' << row.get<float>("ActivateDelay") << '\n';
                }
                for (const auto& v : vars) {
                    const auto linked = v.get<ScriptArray>("LinkedVariables");
                    std::cout << "cp var " << package << ' ' << i+1 << ' ' << std::quoted(v.str("LinkDesc"));
                    for (int32_t j = 0; j < linked.num; ++j) {
                        auto* l = static_cast<Object* const*>(linked.data)[j];
                        std::cout << ' ' << (l ? l->export_index + 1 : 0);
                    }
                    std::cout << '\n';
                }
                for (auto field : {"Originator", "ObjValue", "Factory"})
                    if (auto* target = w.get_object(o, field))
                        std::cout << "cp field " << package << ' ' << i+1 << ' ' << field << ' ' << target->export_index + 1 << '\n';
                for (auto field : {"AutoCloseCount", "CurrentCloseCount", "ValueA", "ValueB", "IntValue",
                                   "MaxTriggerCount", "IncrementAmount"})
                    if (auto* p = w.prop_of(o, field); p && p->pk == PropKind::Int)
                        std::cout << "cp field " << package << ' ' << i+1 << ' ' << field << ' ' << number(f, o, field) << '\n';
                for (auto field : {"Duration", "InterpLength"})
                    if (w.prop_of(o, field))
                        std::cout << "cp field " << package << ' ' << i+1 << ' ' << field << ' '
                                  << std::setprecision(9) << w.get_float(o, field) << '\n';
                if (package == map && i + 1 == 578) {
                    for (auto level : rows(o, "Levels")) {
                        auto name = names().str(level.get<Name>("LevelName"));
                        if (auto* object = level.get<Object*>("Level"); name.empty() && object)
                            name = names().str(w.get_name(object, "PackageName"));
                        std::cout << "cp field " << package << ' ' << i+1 << " UnloadLevel "
                                  << std::quoted(name) << '\n';
                    }
                }
                for (auto field : {"EventName", "LevelName", "FindVarName", "VarName"})
                    if (w.prop_of(o, field))
                        std::cout << "cp field " << package << ' ' << i+1 << ' ' << field << ' '
                                  << std::quoted(names().str(w.get_name(o, field))) << '\n';
                for (auto field : {"bOpen", "bAutoDisableLinks", "bLooping", "bShowSkipUI", "bIsSkippable",
                                   "bHidePlayer", "DefaultValue", "bValue"})
                    if (w.prop_of(o, field))
                        std::cout << "cp field " << package << ' ' << i+1 << ' ' << field << ' '
                                  << w.get_bool(o, field) << '\n';
            }
        }
    }

    auto* template_switch = obj(f, cp3, 2957);
    auto& vm = const_cast<Vm&>(w.vm());
    auto make = [&](const char* cls, Object* outer) {
        auto* o = vm.new_object(f.linker->find_class(cls), outer, {});
        check(o && o->props, cls);
        return o;
    };
    auto set_array = [&](Object* o, const char* field, int n) -> ScriptArray& {
        const Property* inner = nullptr;
        auto* a = const_cast<ScriptArray*>(array(o, field, &inner));
        check(a && inner, field);
        prop_destroy(o->cls->find_prop(names().make(field)), reinterpret_cast<uint8_t*>(a));
        array_resize(*a, n, prop_element_stride(inner));
        return *a;
    };
    auto set_bit = [](Row row, const char* field, bool value) {
        auto* p = row.prop(field);
        check(p && p->pk == PropKind::Bool, field);
        bool_set(p, const_cast<uint8_t*>(row.data) + p->offset, value);
    };
    auto put = [](Row row, const char* field, auto value) {
        auto* p = row.prop(field);
        check(p != nullptr, field);
        std::memcpy(const_cast<uint8_t*>(row.data) + p->offset, &value, sizeof value);
    };
    std::string id;
    while (std::cin >> id) {
        uint32_t seed;
        if (id == "R13") {
            std::cin >> seed;
            core_natives_seed(seed);
            const auto draw = core_natives_crt_rand();
            std::cout << "cp rng " << id << ' ' << draw << ' ' << core_natives_crt_state() << '\n';
            continue;
        }
        int reset, in, loop, autodisable, n, stored, linked;
        std::cin >> seed >> reset >> in >> loop >> autodisable >> n >> stored >> linked;
        auto* seq = make("Engine.Sequence", nullptr);
        auto* op = vm.new_object(template_switch->cls, seq, {});
        check(op != nullptr, "synthetic RandomSwitch");
        w.set_object(op, "ParentSequence", seq);
        set_array(seq, "SequenceObjects", 1);
        static_cast<Object**>(const_cast<ScriptArray*>(array(seq, "SequenceObjects"))->data)[0] = op;
        set_array(op, "OutputLinks", n);
        set_array(op, "InputLinks", 2);
        for (auto row : rows(op, "OutputLinks")) {
            uint32_t flags;
            std::cin >> flags;
            set_bit(row, "bDisabled", flags & 0x40000000u);
            set_bit(row, "bDisabledPIG", flags & 0x10000000u);
        }
        auto& history = set_array(op, "AutoDisabledIndices", stored);
        for (int i = 0; i < stored; ++i) std::cin >> static_cast<int32_t*>(history.data)[i];
        w.set_bool(op, "bAutoDisableLinks", autodisable);
        w.set_bool(op, "bLooping", loop);
        // Use one link with a null slot between populated int variables.
        set_array(op, "VariableLinks", 1);
        const auto vlink = rows(op, "VariableLinks").front();
        put(vlink, "PropertyName", names().make("Indices"));
        set_bit(vlink, "bWriteable", true);
        auto& targets = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(vlink.data) +
                                                      vlink.prop("LinkedVariables")->offset);
        array_resize(targets, linked ? linked+1 : 0, sizeof(Object*));
        std::vector<Object*> ints;
        for (int i = 0; i < linked; ++i) {
            ints.push_back(make("Engine.SeqVar_Int", seq));
            static_cast<Object**>(targets.data)[i ? i+1 : 0] = ints.back();
        }
        check(bool(std::cin) && k.adopt_sequence(seq, nullptr), "cannot adopt RandomSwitch fixture");
        if (in && reset) set_bit(rows(op, "InputLinks")[0], "bHasImpulse", true);
        core_natives_seed(seed);
        check(k.activate_input(op, reset ? 1 : 0), "RandomSwitch input rejected");
        const auto following = core_natives_crt_state();
        int selected = -1;
        const auto out = rows(op, "OutputLinks");
        for (size_t i = 0; i < out.size(); ++i)
            if (out[i].bit("bHasImpulse")) {
                check(selected < 0, "multiple RandomSwitch impulses");
                selected = int(i);
            }
        std::cout << "cp rng " << id << ' ' << selected << ' ' << following << ' ' << history.num;
        for (int i = 0; i < history.num; ++i) std::cout << ' ' << static_cast<const int32_t*>(history.data)[i];
        for (auto* v : ints) std::cout << ' ' << number(f, v, "IntValue");
        for (auto row : out)
            std::cout << ' ' << ((row.bit("bDisabled") ? 0x40000000u : 0) | (row.bit("bDisabledPIG") ? 0x10000000u : 0));
        std::cout << '\n';
    }
}
